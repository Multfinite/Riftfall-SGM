#pragma once

// Noise stack compiler (spec v2.0 §6.3, §6.4, §6.5, §6.7 rules 1-11).
//
// HEADER-ONLY (all definitions inline): the M1 offline build compiles each
// tests/test_*.cpp as its own TU via GLOB and does not compile library .cpp
// files without CMake changes; CMakeLists.txt is intentionally untouched.
//
// Pipeline (spec §6.7 "Компилятор"):
//   1. merge extends chain + noise_types/override_noise_types/
//      replace_noise_types + override_noise_stack/replace_noise_stack (§6.4);
//   2. resolve plugins by type name via NoisePluginRegistry;
//   3. compile layers: merge params, build SeedSource (§6.5), check stage
//      capability vs plugin.allowed_stages() (§6.7 rules 8-9);
//   4. carry stack post ops (§6.6 order: layer.post -> apply.mode, stack.post
//      after all layers; preserved verbatim in CompiledPlan/CompiledLayer);
//   5. compute yaml_hash.
//
// yaml_hash [G]: owner override Q1 — 64-bit FNV-1a (noise_hash.hpp fnv1a64),
// NOT sha256. Input is the canonical serialization of the MERGED MapConfig
// ("riftfall.noise_stack.canonical/2", see detail::canonical_config_value):
//   - a ParamValue map with sorted keys:
//       "domain_warp": sequence of {"type": string}
//       "format": "riftfall.noise_stack.canonical/2"
//       "layers": sequence (declaration order preserved) of layer maps:
//           {"apply": {"mask": mask|null, "mode": string, "weight": number},
//            "id": string, "params": value|null,
//            "params_mode_replace": bool,
//            "post": sequence of {"op": string, "params": value,
//                                 "weight": number},
//            "seed": string(decimal uint64)|null,
//            "seed_mask": {"field": string, "op": string,
//                          "salt": string(decimal uint64), "type": string}|null,
//            "stage": "bake"|"runtime", "type": string}
//       "map_id": string
//       "noise_types": sequence sorted by name of
//           {"name": string, "params": value, "plugin": string}
//       "post": sequence of {"op": string, "params": value, "weight": number}
//       "version": number
//   - mask maps: {"children": [mask...], "falloff": string, "params": value,
//                 "type": string}
//   - serialized with ParamValue canonical format (`param-canon/2` in
//     noise_stack_ast.hpp): map keys sorted, length-prefixed strings,
//     bit-exact IEEE-754 binary64 number tokens (hex bits, -0.0 -> +0.0,
//     canonical nan/inf), independent of libstdc++/MSVC/locale.
// Properties: independent of map insertion order / vector order of
// noise_types (sorted) / pointers / resolver paths; deterministic across
// runs; any change to a type, param, layer, seed, mask, post or warp changes
// the hash. `generator_seed` is NOT part of yaml_hash: it is carried
// separately in CompiledPlan and NoiseStackHash (spec §4.3/§6.5).
//
// Params parsing [G]: CompiledLayer keeps the merged raw params as ParamValue
// (`raw_params`) for the C1/B1 YAML adapter. `parse_params` in CompileOptions
// is an optional hook (C1 wires it to construct YAML::Node and call
// plugin->parse_params). When the hook is absent (P0 default), `params` stays
// empty and `raw_params` is preserved; default_params() is NEVER silently
// substituted as final parsed params. When a hook IS configured, compilation
// is STRICT by default (spec §6.7 step 3 parse+validate): a hook failure OR
// a success with a null ParamsPtr fails compilation with layer/plugin/reason
// (never a silent empty params / false green). The explicit P0 stub opt-in
// `CompileOptions::allow_params_parse_failure = true` tolerates hook failure
// or null and leaves `params` empty with `raw_params` preserved. On success
// with non-null params, plugin->validate() is run and a validation failure
// fails compilation.
//
// Rule 7 [G]: the compiler checks only that a Field seed_mask has a non-empty
// field name. `field_exists` is NOT consulted here; it is checked only when a
// validation context with an injectable predicate is passed to the W5
// validator (ValidationContext.field_exists in validate_plan/validate_merged).
// Real field existence against flecs/components is runtime work (W12).
//
// Merge rules [G] where the spec leaves room:
// - override_noise_types: target must exist (else failure); plugin is replaced
//   only when non-empty; params are recursively merged (maps merge key-by-key,
//   nested maps merge recursively, scalars replace; an empty map overlay is a
//   no-op, and a null overlay is a no-op — null means "not set", consistent
//   with rule 10, so `params: null` never erases existing type params).
// - replace_noise_types: full replacement (plugin + params); an unknown name
//   is added.
// - noise_types: new definitions only; a duplicate name (same or parent
//   config) is a failure (use override_/replace_ channels).
// - override_noise_stack.layers: an entry whose `id` matches an existing
//   layer replaces that layer in place (whole NoiseLayerSpec, defaults apply
//   to omitted fields); unmatched ids are appended in order (Q9).
// - override_noise_stack.domain_warp / .post: when present, replace the
//   accumulated list; absent keeps it.
// - replace_noise_stack: present lists fully replace layers/domain_warp/post.
// - A map with `extends` inherits the resolved parent; its own non-empty
//   plain domain_warp/layers/post replace the parent's corresponding list
//   before override_noise_stack is applied.
// - Seed mask `op` must be xor|add|mul (seed_resolver.hpp defers op
//   validation to compiler/validator); unknown op is a failure.
// - Rule 10: with params_mode_replace == true, layer.params must be present
//   and be a Map (null = absent; scalar/sequence/other are rejected).
// - Rule 1: version == 2 is enforced on the root (compile_merged /
//   validate_merged) AND on each resolved parent in resolve_chain, so a
//   parent with version != 2 fails merge/compile instead of being masked by
//   the child's version.

#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/noise/noise_hash.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace riftfall::sgm::noise {

// Compiled layer (spec §6.7). `plugin` is a non-owning pointer into the
// registry (valid until the next register_plugin call, see noise_plugin.hpp).
struct CompiledLayer {
    std::string id;
    core::Stage stage = core::Stage::Bake;
    const NoisePlugin* plugin = nullptr;
    std::string type_name;
    // Merged raw params (type params recursively merged with layer.params,
    // or fully replaced by layer.params when params_mode_replace == true).
    ParamValue raw_params = ParamValue::map();
    // Parsed plugin params. Empty in P0 (until C1/B1 wires parse_params);
    // never populated with default_params() as a silent fallback.
    std::optional<ParamsPtr> params;
    SeedSource seed_source;
    ApplySpec apply;
    std::vector<PostOpSpec> post;  // layer.post runs before apply.mode (§6.6)
};

// Compiled plan (spec §6.7).
struct CompiledPlan {
    std::string map_id;
    std::uint64_t generator_seed = 0;
    std::vector<CompiledLayer> layers;
    std::vector<DomainWarpSpec> warps;
    std::vector<PostOpSpec> post;  // stack.post runs after all layers (§6.6)
    std::uint64_t yaml_hash = 0;
};

// Compiler inputs (resolver + optional plugin parse hook + registry override).
struct CompileOptions {
    using ExtendsResolver =
        std::function<core::Result<MapConfig>(const std::string& path)>;
    using ParseParamsFn =
        std::function<core::Result<ParamsPtr>(const NoisePlugin& plugin,
                                              const ParamValue& raw_params)>;

    ExtendsResolver extends_resolver;
    ParseParamsFn parse_params;  // empty -> CompiledLayer::params stays empty
    // Strict by default (spec §6.7 step 3 parse+validate): when parse_params
    // is set, a hook failure or a success with a null ParamsPtr fails
    // compilation. P0 stubs ("requires yaml-cpp adapter") must explicitly
    // opt in with true to keep the old tolerant behavior (params stays
    // empty, raw_params preserved).
    bool allow_params_parse_failure = false;
    const NoisePluginRegistry* registry = nullptr;  // null -> instance()
};

namespace detail {

// ---------------------------------------------------------------------------
// Param merge (recursive map merge, scalar replace; empty-map overlay no-op).
// ---------------------------------------------------------------------------

inline ParamValue merge_param_values(const ParamValue& base,
                                     const ParamValue& overlay) {
    // "not set" overlays never erase base values: null means absent (rule 10)
    // and an empty map is a no-op (e.g. `params: null` on a layer or type
    // override keeps the base params instead of replacing them with Null).
    if (overlay.is_null()) return base;
    if (overlay.is_map() && overlay.as_map().empty()) return base;
    if (base.is_map() && overlay.is_map()) {
        ParamValue::Map out = base.as_map();
        for (const auto& [key, val] : overlay.as_map()) {
            const auto it = out.find(key);
            if (it == out.end()) {
                out.emplace(key, val);
            } else {
                it->second = merge_param_values(it->second, val);
            }
        }
        return ParamValue::map(std::move(out));
    }
    return overlay;
}

// ---------------------------------------------------------------------------
// Canonical configuration value + serialization (see file header [G]).
// ---------------------------------------------------------------------------

inline ParamValue seed_mask_to_canonical(const SeedMaskSpec& sm) {
    ParamValue::Map m;
    m.emplace("field", ParamValue::string(sm.field));
    m.emplace("op", ParamValue::string(sm.op));
    m.emplace("salt", ParamValue::string(std::to_string(sm.salt)));
    m.emplace("type", ParamValue::string(std::string(seed_mask_type_to_string(sm.type))));
    return ParamValue::map(std::move(m));
}

inline ParamValue mask_to_canonical(const MaskSpec& spec) {
    ParamValue::Sequence children;
    children.reserve(spec.children.size());
    for (const auto& child : spec.children)
        children.push_back(mask_to_canonical(child));
    ParamValue::Map m;
    m.emplace("children", ParamValue::sequence(std::move(children)));
    m.emplace("falloff", ParamValue::string(spec.falloff));
    m.emplace("params", spec.params);
    m.emplace("type", ParamValue::string(spec.type));
    return ParamValue::map(std::move(m));
}

inline ParamValue apply_to_canonical(const ApplySpec& a) {
    ParamValue::Map m;
    m.emplace("mask", a.mask.has_value() ? mask_to_canonical(*a.mask) : ParamValue::null());
    m.emplace("mode", ParamValue::string(std::string(apply_mode_to_string(a.mode))));
    m.emplace("weight", ParamValue::number(a.weight));
    return ParamValue::map(std::move(m));
}

inline ParamValue post_to_canonical(const PostOpSpec& p) {
    ParamValue::Map m;
    m.emplace("op", ParamValue::string(p.op));
    m.emplace("params", p.params);
    m.emplace("weight", ParamValue::number(p.weight));
    return ParamValue::map(std::move(m));
}

inline ParamValue layer_to_canonical(const NoiseLayerSpec& l) {
    ParamValue::Sequence post_seq;
    post_seq.reserve(l.post.size());
    for (const auto& p : l.post) post_seq.push_back(post_to_canonical(p));

    ParamValue::Map m;
    m.emplace("apply", apply_to_canonical(l.apply));
    m.emplace("id", ParamValue::string(l.id));
    m.emplace("params", l.params.has_value() ? *l.params : ParamValue::null());
    m.emplace("params_mode_replace", ParamValue::boolean(l.params_mode_replace));
    m.emplace("post", ParamValue::sequence(std::move(post_seq)));
    m.emplace("seed", l.seed.has_value()
                          ? ParamValue::string(std::to_string(*l.seed))
                          : ParamValue::null());
    m.emplace("seed_mask", l.seed_mask.has_value()
                               ? seed_mask_to_canonical(*l.seed_mask)
                               : ParamValue::null());
    m.emplace("stage", ParamValue::string(std::string(stage_to_string(l.stage))));
    m.emplace("type", ParamValue::string(l.type));
    return ParamValue::map(std::move(m));
}

inline ParamValue canonical_config_value(const MapConfig& cfg) {
    // Types are a name-keyed dictionary: sort by name (with deterministic
    // tie-breakers) so hash does not depend on definition order.
    std::vector<const NoiseTypeSpec*> types;
    types.reserve(cfg.noise_types.size());
    for (const auto& t : cfg.noise_types) types.push_back(&t);
    std::sort(types.begin(), types.end(),
              [](const NoiseTypeSpec* a, const NoiseTypeSpec* b) {
                  if (a->name != b->name) return a->name < b->name;
                  if (a->plugin != b->plugin) return a->plugin < b->plugin;
                  return canonical_serialize(a->params) < canonical_serialize(b->params);
              });

    ParamValue::Sequence type_seq;
    type_seq.reserve(types.size());
    for (const NoiseTypeSpec* t : types) {
        ParamValue::Map m;
        m.emplace("name", ParamValue::string(t->name));
        m.emplace("params", t->params);
        m.emplace("plugin", ParamValue::string(t->plugin));
        type_seq.push_back(ParamValue::map(std::move(m)));
    }

    ParamValue::Sequence warp_seq;
    warp_seq.reserve(cfg.domain_warp.size());
    for (const auto& w : cfg.domain_warp) {
        ParamValue::Map m;
        m.emplace("type", ParamValue::string(w.type));
        warp_seq.push_back(ParamValue::map(std::move(m)));
    }

    ParamValue::Sequence layer_seq;
    layer_seq.reserve(cfg.layers.size());
    for (const auto& l : cfg.layers) layer_seq.push_back(layer_to_canonical(l));

    ParamValue::Sequence post_seq;
    post_seq.reserve(cfg.post.size());
    for (const auto& p : cfg.post) post_seq.push_back(post_to_canonical(p));

    ParamValue::Map root;
    root.emplace("domain_warp", ParamValue::sequence(std::move(warp_seq)));
    root.emplace("format", ParamValue::string("riftfall.noise_stack.canonical/2"));
    root.emplace("layers", ParamValue::sequence(std::move(layer_seq)));
    root.emplace("map_id", ParamValue::string(cfg.map_id));
    root.emplace("noise_types", ParamValue::sequence(std::move(type_seq)));
    root.emplace("post", ParamValue::sequence(std::move(post_seq)));
    root.emplace("version", ParamValue::number(static_cast<double>(cfg.version)));
    return ParamValue::map(std::move(root));
}

// ---------------------------------------------------------------------------
// Config merge (§6.4).
// ---------------------------------------------------------------------------

inline core::Result<void> apply_override_patch(MapConfig& cfg,
                                               const NoiseStackPatch& patch) {
    if (patch.layers.has_value()) {
        for (const auto& layer : *patch.layers) {
            if (layer.id.empty()) {
                return core::Result<void>::failure(
                    "override_noise_stack layer has empty id");
            }
            bool replaced = false;
            for (auto& existing : cfg.layers) {
                if (existing.id == layer.id) {
                    existing = layer;  // whole-entry replacement, position kept
                    replaced = true;
                    break;
                }
            }
            if (!replaced) cfg.layers.push_back(layer);  // new ids go to the end
        }
    }
    if (patch.domain_warp.has_value()) cfg.domain_warp = *patch.domain_warp;
    if (patch.post.has_value()) cfg.post = *patch.post;
    return core::Result<void>::success();
}

inline core::Result<void> apply_replace_patch(MapConfig& cfg,
                                              const NoiseStackPatch& patch) {
    if (patch.layers.has_value()) cfg.layers = *patch.layers;
    if (patch.domain_warp.has_value()) cfg.domain_warp = *patch.domain_warp;
    if (patch.post.has_value()) cfg.post = *patch.post;
    return core::Result<void>::success();
}

inline core::Result<MapConfig> resolve_chain(
    const MapConfig& cfg, const CompileOptions::ExtendsResolver& resolver,
    std::vector<std::string>& active_paths, std::size_t depth) {
    using Res = core::Result<MapConfig>;

    std::optional<MapConfig> parent;
    const bool has_parent = cfg.extends.has_value();
    if (has_parent) {
        const std::string& path = *cfg.extends;
        if (path.empty()) return Res::failure("extends path is empty");
        if (!resolver) {
            return Res::failure("extends resolver is not configured (extends '" +
                                path + "')");
        }
        if (depth >= 64) {
            return Res::failure("extends chain too deep at '" + path + "'");
        }
        for (const auto& active : active_paths) {
            if (active == path) {
                return Res::failure("extends cycle detected at '" + path + "'");
            }
        }
        core::Result<MapConfig> parent_cfg = resolver(path);
        if (!parent_cfg.ok()) {
            return Res::failure("failed to resolve extends '" + path + "': " +
                                parent_cfg.error());
        }
        // Rule 1 on EVERY parent node of the chain: the root child is checked
        // by rule 1 in compile_merged/validate_merged, but each resolved parent
        // must also declare version 2 (a parent's version is not masked by the
        // child's). Checked here, before recursing into the parent's parents.
        if (parent_cfg.value().version != 2) {
            return Res::failure("parent config '" + path +
                                "': noise_stack version must be 2, got " +
                                std::to_string(parent_cfg.value().version));
        }
        active_paths.push_back(path);
        core::Result<MapConfig> resolved =
            resolve_chain(parent_cfg.value(), resolver, active_paths, depth + 1);
        active_paths.pop_back();
        if (!resolved.ok()) return Res::failure(resolved.error());
        parent = std::move(resolved).value();
    }

    MapConfig result;
    if (parent) result = std::move(*parent);

    // Identity: child's version governs (default 2); non-empty child map_id
    // overrides the parent's.
    result.version = cfg.version;
    if (!cfg.map_id.empty()) result.map_id = cfg.map_id;
    result.extends.reset();

    // Plain stack lists. A root config supplies them; a child with extends
    // replaces the parent's list only when non-empty (hidden lists keep the
    // parent's; use override_noise_stack/replace_noise_stack for finer control).
    if (!has_parent || !cfg.domain_warp.empty()) result.domain_warp = cfg.domain_warp;
    if (!has_parent || !cfg.layers.empty()) result.layers = cfg.layers;
    if (!has_parent || !cfg.post.empty()) result.post = cfg.post;

    // Type table: name -> final type.
    std::map<std::string, NoiseTypeSpec> types;
    for (const auto& t : result.noise_types) {
        if (t.name.empty()) {
            return Res::failure("noise type has empty name");
        }
        if (!types.emplace(t.name, t).second) {
            return Res::failure("duplicate noise type definition: '" + t.name + "'");
        }
    }

    // Stage: noise_types (new definitions).
    for (const auto& t : cfg.noise_types) {
        if (t.name.empty()) return Res::failure("noise_type has empty name");
        if (types.find(t.name) != types.end()) {
            return Res::failure("duplicate noise type definition: '" + t.name + "'");
        }
        types.emplace(t.name, t);
    }

    // Stage: override_noise_types (recursive merge, plugin replaced if given).
    for (const auto& o : cfg.override_noise_types) {
        if (o.name.empty()) {
            return Res::failure("override_noise_types entry has empty name");
        }
        const auto it = types.find(o.name);
        if (it == types.end()) {
            return Res::failure("override_noise_types: unknown noise type '" +
                                o.name + "'");
        }
        NoiseTypeSpec& dst = it->second;
        if (!o.plugin.empty()) dst.plugin = o.plugin;
        dst.params = merge_param_values(dst.params, o.params);
    }

    // Stage: replace_noise_types (full replacement; unknown name is added).
    for (const auto& r : cfg.replace_noise_types) {
        if (r.name.empty()) {
            return Res::failure("replace_noise_types entry has empty name");
        }
        const auto it = types.find(r.name);
        if (it == types.end()) {
            types.emplace(r.name, r);
        } else {
            it->second = r;
        }
    }

    result.noise_types.clear();
    result.noise_types.reserve(types.size());
    for (const auto& [name, t] : types) {
        (void)name;
        result.noise_types.push_back(t);
    }

    // Stage: override_noise_stack.
    if (cfg.override_noise_stack.has_value()) {
        const auto st = apply_override_patch(result, *cfg.override_noise_stack);
        if (!st.ok()) return Res::failure(st.error());
    }

    // Stage: replace_noise_stack.
    if (cfg.replace_noise_stack.has_value()) {
        const auto st = apply_replace_patch(result, *cfg.replace_noise_stack);
        if (!st.ok()) return Res::failure(st.error());
    }

    // A merged config carries no unresolved operations.
    result.extends.reset();
    result.override_noise_types.clear();
    result.replace_noise_types.clear();
    result.override_noise_stack.reset();
    result.replace_noise_stack.reset();

    return Res::success(std::move(result));
}

inline core::Result<MapConfig> merge_impl(const MapConfig& root,
                                          const CompileOptions& options) {
    std::vector<std::string> active_paths;
    return resolve_chain(root, options.extends_resolver, active_paths, 0);
}

// ---------------------------------------------------------------------------
// Seed mask validation (§6.5 / §6.7 rules 5-7).
// ---------------------------------------------------------------------------

inline core::Result<void> validate_seed_mask(const std::string& layer_id,
                                             const SeedMaskSpec& sm,
                                             core::Stage stage) {
    if (sm.op != "xor" && sm.op != "add" && sm.op != "mul") {
        return core::Result<void>::failure(
            "layer '" + layer_id + "': seed_mask op must be xor|add|mul, got '" +
            sm.op + "'");
    }
    if (sm.type == SeedMaskType::ChunkCoord && stage == core::Stage::Bake) {
        return core::Result<void>::failure(
            "layer '" + layer_id +
            "': seed_mask type chunk_coord is forbidden on stage bake");
    }
    // Rule 7: only the non-empty field name is checked here. Field existence
    // (ctx.field_exists) is a W5 validator / runtime (flecs, W12) concern.
    if (sm.type == SeedMaskType::Field && sm.field.empty()) {
        return core::Result<void>::failure(
            "layer '" + layer_id +
            "': seed_mask type field requires a non-empty field name");
    }
    return core::Result<void>::success();
}

// ---------------------------------------------------------------------------
// Layer / plan compilation (§6.7 steps 2-5 + core validator rules 1-11).
// ---------------------------------------------------------------------------

inline core::Result<CompiledPlan> compile_merged(const MapConfig& merged,
                                                 const CompileOptions& options,
                                                 std::uint64_t generator_seed) {
    using Res = core::Result<CompiledPlan>;

    if (merged.version != 2) {
        return Res::failure("noise_stack version must be 2, got " +
                            std::to_string(merged.version));
    }
    if (merged.layers.empty()) {
        return Res::failure("noise stack has no layers");
    }

    std::map<std::string, const NoiseTypeSpec*> types;
    for (const auto& t : merged.noise_types) types.emplace(t.name, &t);

    const NoisePluginRegistry& registry =
        options.registry != nullptr ? *options.registry
                                    : NoisePluginRegistry::instance();

    CompiledPlan plan;
    plan.map_id = merged.map_id;
    plan.generator_seed = generator_seed;

    std::set<std::string> layer_ids;
    bool seen_runtime = false;

    for (std::size_t i = 0; i < merged.layers.size(); ++i) {
        const NoiseLayerSpec& ls = merged.layers[i];

        // Rule 11 (unique ids) + non-empty id.
        if (ls.id.empty()) {
            return Res::failure("layer at index " + std::to_string(i) +
                                " has empty id");
        }
        if (!layer_ids.insert(ls.id).second) {
            return Res::failure("duplicate layer id: '" + ls.id + "'");
        }

        // Rule 2: first layer Set, Set only on the first layer.
        if (i == 0) {
            if (ls.apply.mode != ApplyMode::Set) {
                return Res::failure("layer '" + ls.id +
                                    "': first layer must use apply.mode set");
            }
        } else if (ls.apply.mode == ApplyMode::Set) {
            return Res::failure("layer '" + ls.id +
                                "': apply.mode set is allowed only on the first layer");
        }

        // Rule 3: Bake layers precede Runtime layers.
        if (ls.stage == core::Stage::Runtime) {
            seen_runtime = true;
        } else if (seen_runtime) {
            return Res::failure("layer '" + ls.id +
                                "': stage bake must precede all runtime layers");
        }

        // Rule 4: type_name exists after merge.
        const auto type_it = types.find(ls.type);
        if (type_it == types.end()) {
            return Res::failure("layer '" + ls.id + "': unknown noise type '" +
                                ls.type + "'");
        }
        const NoiseTypeSpec& ts = *type_it->second;

        // Plugin resolution.
        const NoisePlugin* plugin = registry.find(ts.plugin);
        if (plugin == nullptr) {
            return Res::failure("layer '" + ls.id + "': unknown noise plugin '" +
                                ts.plugin + "' (type '" + ls.type + "')");
        }

        // Rule 8: plugin allowed_stages().contains(stage).
        if (!plugin->allowed_stages().contains(ls.stage)) {
            return Res::failure("layer '" + ls.id + "': plugin '" +
                                std::string(plugin->id()) +
                                "' is not allowed at stage '" +
                                std::string(stage_to_string(ls.stage)) + "'");
        }

        // Rule 5: seed and seed_mask are mutually exclusive (§6.5).
        if (ls.seed.has_value() && ls.seed_mask.has_value()) {
            return Res::failure("layer '" + ls.id +
                                "': seed and seed_mask are mutually exclusive");
        }

        SeedSource seed_source;
        if (ls.seed.has_value()) {
            // Constant seed: layer_seed = generator_seed XOR constant.
            seed_source.kind = SeedSourceKind::ConstantSeed;
            seed_source.constant = *ls.seed;
        } else if (ls.seed_mask.has_value()) {
            // Rules 6-7 + op validation.
            const auto sv = validate_seed_mask(ls.id, *ls.seed_mask, ls.stage);
            if (!sv.ok()) return Res::failure(sv.error());
            seed_source.kind = SeedSourceKind::Mask;
            seed_source.mask = *ls.seed_mask;
        } else {
            seed_source.kind = SeedSourceKind::PassThrough;  // default sentinel
        }

        // Rule 10: params_mode_replace requires explicit map params
        // ("null" means absent; scalar/sequence is not a params map).
        if (ls.params_mode_replace) {
            if (!ls.params.has_value() || !ls.params->is_map()) {
                return Res::failure(
                    "layer '" + ls.id +
                    "': params_mode_replace requires explicit params "
                    "(non-null map)");
            }
        }

        // Merge type params with layer params (recursive) or full replace.
        ParamValue raw = ts.params;
        if (ls.params.has_value()) {
            raw = ls.params_mode_replace
                      ? *ls.params
                      : merge_param_values(ts.params, *ls.params);
        }

        CompiledLayer layer;
        layer.id = ls.id;
        layer.stage = ls.stage;
        layer.plugin = plugin;
        layer.type_name = ls.type;
        layer.raw_params = raw;

        // Parsed params via optional hook (C1/B1). No hook: params stays
        // empty and raw_params is preserved. With a hook, STRICT by default:
        // hook failure or null ParamsPtr fails compilation (spec §6.7 step 3);
        // allow_params_parse_failure=true is the explicit P0 stub opt-in.
        if (options.parse_params) {
            auto parsed = options.parse_params(*plugin, raw);
            const std::string plugin_id(plugin->id());
            if (!parsed.ok()) {
                if (!options.allow_params_parse_failure) {
                    return Res::failure("layer '" + ls.id + "': plugin '" +
                                        plugin_id +
                                        "' parse_params failed: " +
                                        parsed.error());
                }
            } else if (parsed.value() == nullptr) {
                if (!options.allow_params_parse_failure) {
                    return Res::failure("layer '" + ls.id + "': plugin '" +
                                        plugin_id +
                                        "' parse_params returned null params");
                }
            } else {
                const auto valid = plugin->validate(*parsed.value());
                if (!valid.ok()) {
                    return Res::failure("layer '" + ls.id + "': plugin '" +
                                        plugin_id + "' validate failed: " +
                                        valid.error());
                }
                layer.params.emplace(std::move(parsed.value()));
            }
        }

        layer.seed_source = seed_source;
        layer.apply = ls.apply;
        layer.post = ls.post;
        plan.layers.push_back(std::move(layer));
    }

    // Domain warps: type exists, plugin exists, contains_warp() (rule 9).
    for (const auto& warp : merged.domain_warp) {
        const auto type_it = types.find(warp.type);
        if (type_it == types.end()) {
            return Res::failure("domain_warp: unknown noise type '" + warp.type +
                                "'");
        }
        const NoiseTypeSpec& ts = *type_it->second;
        const NoisePlugin* plugin = registry.find(ts.plugin);
        if (plugin == nullptr) {
            return Res::failure("domain_warp: unknown noise plugin '" + ts.plugin +
                                "' (type '" + warp.type + "')");
        }
        if (!plugin->allowed_stages().contains_warp()) {
            return Res::failure("domain_warp: plugin '" +
                                std::string(plugin->id()) +
                                "' is not allowed as domain warp (type '" +
                                warp.type + "')");
        }
        plan.warps.push_back(warp);
    }

    // Stack post ops preserved in order (run after all layers, §6.6).
    plan.post = merged.post;

    // Step 5: yaml_hash from canonical merged config (owner override Q1).
    plan.yaml_hash = fnv1a64(canonical_serialize(canonical_config_value(merged)));

    return Res::success(std::move(plan));
}

} // namespace detail

// Noise stack compiler (spec §6.7). Static, header-only.
class NoiseStackCompiler {
public:
    using ExtendsResolver = CompileOptions::ExtendsResolver;
    using ParseParamsFn = CompileOptions::ParseParamsFn;

    // Resolve extends chain and apply §6.4 merge order, returning the merged
    // MapConfig (extends/override/replace channels cleared, types sorted).
    static core::Result<MapConfig> merge(const MapConfig& root,
                                         const CompileOptions& options) {
        return detail::merge_impl(root, options);
    }

    static core::Result<MapConfig> merge(const MapConfig& root,
                                         const ExtendsResolver& resolver) {
        CompileOptions options;
        options.extends_resolver = resolver;
        return detail::merge_impl(root, options);
    }

    // Compile a config to a CompiledPlan.
    static core::Result<CompiledPlan> compile(const MapConfig& root,
                                              const CompileOptions& options,
                                              std::uint64_t generator_seed) {
        auto merged = detail::merge_impl(root, options);
        if (!merged.ok()) {
            return core::Result<CompiledPlan>::failure(merged.error());
        }
        return detail::compile_merged(merged.value(), options, generator_seed);
    }

    static core::Result<CompiledPlan> compile(const MapConfig& root,
                                              const ExtendsResolver& resolver,
                                              std::uint64_t generator_seed) {
        CompileOptions options;
        options.extends_resolver = resolver;
        return compile(root, options, generator_seed);
    }

    // Convenience for configs without extends.
    static core::Result<CompiledPlan> compile(const MapConfig& root,
                                              std::uint64_t generator_seed) {
        return compile(root, CompileOptions{}, generator_seed);
    }

    // Canonical serialization of a MERGED MapConfig [G] (see file header).
    // Override/extends-only fields are intentionally not serialized; they are
    // consumed by merge() and cleared in the merged result.
    static std::string canonical_config_string(const MapConfig& merged_config) {
        return canonical_serialize(detail::canonical_config_value(merged_config));
    }

    static std::uint64_t hash_config(const MapConfig& merged_config) {
        return fnv1a64(canonical_config_string(merged_config));
    }
};

} // namespace riftfall::sgm::noise
