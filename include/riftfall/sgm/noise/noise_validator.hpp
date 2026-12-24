#pragma once

// Noise-stack core validator (spec v2.0 §6.7 "Валидатор ядра (после
// компиляции)", Appendix B noise invariants B9-B15).
//
// HEADER-ONLY (all definitions inline): the M1 offline build compiles each
// tests/test_*.cpp as its own TU via GLOB and does not compile library .cpp
// files without CMake changes; CMakeLists.txt is intentionally untouched.
//
// The validator is a separate diagnostics layer that runs after compilation
// (`validate_plan`) or on the merged configuration (`validate_merged` /
// `validate_config`). It mirrors the compiler's structural checks so callers
// can verify a CompiledPlan or a merged MapConfig independently of the path
// that produced it; every failure message carries a `rule <N>:` tag for the
// §6.7 rule (1..11), or a `plugin.validate:` / `seed_mask op:` / `merge:` tag
// for plugin-owned, §6.5 seed-mask-op and config-merge diagnostics.
//
// API:
//   ValidationContext
//     field_exists         - rule 7 injectable field-existence predicate
//                            (flecs-backed in runtime; fake in unit tests).
//                            Empty callback -> only the non-empty field name
//                            is checked ("cannot verify existence" is skipped
//                            and documented, since the core is std-only).
//     warp_plugin          - rule 9 type_name -> plugin resolver used by
//                            validate_plan (CompiledPlan.warps only stores the
//                            named type, the type table is gone). Empty
//                            callback -> rule 9 is not evaluated in
//                            validate_plan; validate_merged/validate_config
//                            and the compiler always enforce it.
//     registry             - registry override for validate_merged /
//                            validate_config; null -> instance().
//                            [G] In P0 validate_config does not consume
//                            options.registry and a merged MapConfig carries
//                            only plugin ids; ctx.registry is nominal (the
//                            single instance()). Real registry selection and
//                            injection is deferred to W12 / future wiring.
//     require_plugin_params - when true, a compiled layer whose plugin is
//                            non-null but whose parsed `params` is empty is a
//                            failure ("params are not parsed"); default false
//                            (C1/B1 parse hook may be absent in P0).
//   validate_plan(plan, ctx)          - structural rules on CompiledPlan +
//                                       plugin.validate aggregation.
//   validate_plugin_params(plan, ctx) - plugin.validate aggregation only.
//   validate_merged(merged, ctx)      - all config-level rules on a merged
//                                       MapConfig (rejects unresolved merge
//                                       channels; call validate_config first).
//   validate_config(root, options, ctx) - merge (W4 NoiseStackCompiler::merge)
//                                       then validate_merged. `extends` cycle
//                                       (rule 11) is detected here; only a
//                                       real cycle is tagged `rule 11:`.
//                                       Other merge failures (empty path,
//                                       missing resolver, depth limit,
//                                       resolver error, parent version) get
//                                       `merge:`, and duplicate noise_type
//                                       definitions get `rule 4:` (normalized
//                                       with validate_merged).
//                                       [G] P0 options.registry is not
//                                       consumed by validate_config; ctx.
//                                       registry is nominal (single instance),
//                                       selection/injection deferred to W12.
//
// Rule coverage by input (spec §6.7, 11 rules):
//   Rule 1  version == 2              : merged/config. NOT in plan (CompiledPlan
//                                       has no version field) [G].
//   Rule 2  layers non-empty; first
//           apply.mode Set; Set only
//           on the first layer        : plan + merged/config.
//   Rule 3  stage Bake before Runtime : plan + merged/config.
//   Rule 4  type_name exists after
//           merge                     : merged/config (type table). In plan:
//                                       type_name non-empty + plugin non-null;
//                                       the type table is not retained in
//                                       CompiledPlan [G].
//   Rule 5  seed XOR seed_mask        : merged/config + compile path. In plan
//                                       SeedSource is a tagged struct (kind
//                                       discriminant: PassThrough /
//                                       ConstantSeed / Mask = one source), so
//                                       both cannot coexist structurally [G].
//           seed_mask op xor|add|mul
//           (§6.5)                    : merged + plan + compile. Diagnostic
//                                       tag is "seed_mask op:" (NOT rule 5,
//                                       which is only the seed/seed_mask
//                                       source exclusivity) [G]. SeedMaskSpec
//                                       keeps `op` as a string
//                                       (seed_resolver.hpp); only "xor",
//                                       "add" and "mul" are accepted.
//   Rule 6  ChunkCoord => !Bake       : plan (SeedSource.mask) + merged/config.
//   Rule 7  Field => non-empty field
//           and field_exists(field)   : plan + merged/config (injectable
//                                       ctx.field_exists).
//   Rule 8  plugin non-null and
//           allowed_stages().contains
//           (stage)                   : plan + merged/config.
//   Rule 9  domain_warp contains_warp : merged/config (registry by type). In
//                                       plan only when ctx.warp_plugin is set.
//   Rule 10 params_mode_replace =>
//           params present non-null
//           map                       : merged/config + compile path. In plan
//                                       CompiledLayer has no
//                                       params_mode_replace flag [G]. The
//                                       "complete" half is plugin-owned and is
//                                       enforced by plugin.validate (B14).
//   Rule 11 unique layer ids +
//           extends without cycles    : plan/merged (ids) + validate_config
//                                       merge cycle detection. In plan extends
//                                       is not retained [G].
//
// Out of scope [G] (NOT part of the 11 rules §6.7): unknown mask / post /
// falloff names (§6.6) are not validated here; the AST stores them as strings
// and preserves them. They remain C1/W6 remainder: C1 parses strings into
// enums, and the W6 evaluator rejects unknown op/falloff/mask at
// evaluate/parse.
//
// plugin.validate aggregation (spec §6.7 "Ядро не знает про поля плагинов"):
//   For every CompiledLayer with a non-null plugin and parsed `params`,
//   plugin->validate(*params) is called. Failure format:
//     "plugin.validate: layer '<layer_id>': <plugin_id>: <error>"
//   If <error> already starts with "<plugin_id>: " (builtin plugins do this),
//   the prefix is not duplicated. When `params` is empty (P0: C1/B1 parse hook
//   not wired), defaults are NEVER substituted and the layer is skipped unless
//   ctx.require_plugin_params is true.

#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/core/stage.hpp"
#include "riftfall/sgm/noise/noise_plugin.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"
#include "riftfall/sgm/noise/noise_stack_compiler.hpp"
#include "riftfall/sgm/noise/seed_resolver.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace riftfall::sgm::noise {

struct ValidationContext {
    // Rule 7: field existence (flecs-backed in runtime, fake in tests).
    std::function<bool(std::string_view field)> field_exists;
    // Rule 9 for CompiledPlan: maps domain_warp `type` (named noise type) to
    // its resolved plugin after merge.
    std::function<const NoisePlugin*(std::string_view type_name)> warp_plugin;
    // Registry override for config-level validation; null -> instance().
    const NoisePluginRegistry* registry = nullptr;
    // When true, missing parsed params on a compiled layer is an error.
    bool require_plugin_params = false;
};

namespace detail {

inline std::string validator_plugin_error(std::string_view layer_id,
                                          std::string_view plugin_id,
                                          std::string_view error) {
    std::string out = "plugin.validate: layer '";
    out += layer_id;
    out += "': ";
    const std::string prefix = std::string(plugin_id) + ": ";
    if (error.rfind(prefix, 0) == 0) {
        out += error;
    } else {
        out += prefix;
        out += error;
    }
    return out;
}

inline core::Result<void> validate_plugin_params_impl(
    const CompiledPlan& plan, const ValidationContext& ctx) {
    using R = core::Result<void>;
    for (const auto& layer : plan.layers) {
        if (layer.plugin == nullptr) continue;  // rule 8 reports null plugin
        if (!layer.params.has_value() || layer.params->get() == nullptr) {
            if (ctx.require_plugin_params) {
                return R::failure(validator_plugin_error(
                    layer.id, layer.plugin->id(),
                    "params are not parsed (require_plugin_params)"));
            }
            continue;  // P0: do not substitute default_params()
        }
        const auto result = layer.plugin->validate(**layer.params);
        if (!result.ok()) {
            return R::failure(validator_plugin_error(
                layer.id, layer.plugin->id(), result.error()));
        }
    }
    return R::success();
}

// Seed mask `op` (§6.5): xor | add | mul only, matching the compiler check
// (W4 detail::validate_seed_mask). Tag [G]: "seed_mask op:" is used instead of
// "rule 5:" because rule 5 is exclusively the seed/seed_mask source
// exclusivity. SeedMaskSpec stores `op` as a string (seed_resolver.hpp).
inline core::Result<void> validate_seed_mask_op(std::string_view layer_id,
                                                std::string_view op) {
    if (op != "xor" && op != "add" && op != "mul") {
        return core::Result<void>::failure(
            "seed_mask op: layer '" + std::string(layer_id) +
            "': op must be xor|add|mul, got '" + std::string(op) + "'");
    }
    return core::Result<void>::success();
}

inline core::Result<void> validate_plan_impl(const CompiledPlan& plan,
                                             const ValidationContext& ctx) {
    using R = core::Result<void>;

    // Rule 2 (first half): layers non-empty.
    if (plan.layers.empty()) {
        return R::failure("rule 2: noise stack has no layers");
    }

    std::set<std::string> ids;
    bool seen_runtime = false;

    for (std::size_t i = 0; i < plan.layers.size(); ++i) {
        const CompiledLayer& layer = plan.layers[i];

        // Rule 11: unique non-empty layer ids.
        if (layer.id.empty()) {
            return R::failure("rule 11: layer at index " +
                              std::to_string(i) + " has empty id");
        }
        if (!ids.insert(layer.id).second) {
            return R::failure("rule 11: duplicate layer id: '" + layer.id + "'");
        }

        // Rule 2: first layer Set, Set only on the first layer.
        if (i == 0) {
            if (layer.apply.mode != ApplyMode::Set) {
                return R::failure("rule 2: layer '" + layer.id +
                                  "': first layer must use apply.mode set");
            }
        } else if (layer.apply.mode == ApplyMode::Set) {
            return R::failure(
                "rule 2: layer '" + layer.id +
                "': apply.mode set is allowed only on the first layer");
        }

        // Rule 3: Bake layers precede Runtime layers.
        if (layer.stage == core::Stage::Runtime) {
            seen_runtime = true;
        } else if (seen_runtime) {
            return R::failure("rule 3: layer '" + layer.id +
                              "': stage bake must precede all runtime layers");
        }

        // Rule 4 (plan part): type name retained + plugin resolved.
        if (layer.type_name.empty()) {
            return R::failure("rule 4: layer '" + layer.id +
                              "': type_name is empty");
        }

        // Rule 8: plugin present and allowed at layer stage.
        if (layer.plugin == nullptr) {
            return R::failure("rule 8: layer '" + layer.id +
                              "': plugin is null");
        }
        if (!layer.plugin->allowed_stages().contains(layer.stage)) {
            return R::failure("rule 8: layer '" + layer.id + "': plugin '" +
                              std::string(layer.plugin->id()) +
                              "' is not allowed at stage '" +
                              std::string(stage_to_string(layer.stage)) + "'");
        }

        // Rules 5/op, 6-7: seed mask constraints on the resolved SeedSource.
        if (layer.seed_source.kind == SeedSourceKind::Mask) {
            const SeedMaskSpec& sm = layer.seed_source.mask;
            const auto op_check = validate_seed_mask_op(layer.id, sm.op);
            if (!op_check.ok()) return R::failure(op_check.error());
            if (sm.type == SeedMaskType::ChunkCoord &&
                layer.stage == core::Stage::Bake) {
                return R::failure(
                    "rule 6: layer '" + layer.id +
                    "': seed_mask type chunk_coord is forbidden on stage bake");
            }
            if (sm.type == SeedMaskType::Field) {
                if (sm.field.empty()) {
                    return R::failure(
                        "rule 7: layer '" + layer.id +
                        "': seed_mask type field requires a non-empty field "
                        "name");
                }
                if (ctx.field_exists && !ctx.field_exists(sm.field)) {
                    return R::failure("rule 7: layer '" + layer.id +
                                      "': seed_mask field '" + sm.field +
                                      "' does not exist");
                }
            }
        }
    }

    // Rule 9: domain_warp capability (via injected type -> plugin resolver).
    // [G] Skipped when ctx.warp_plugin is empty (default ctx); caller must pass
    // ctx.warp_plugin to enforce it. Compile (W4) always enforces rule 9.
    if (ctx.warp_plugin) {
        for (const auto& warp : plan.warps) {
            const NoisePlugin* plugin = ctx.warp_plugin(warp.type);
            if (plugin == nullptr) {
                return R::failure("rule 9: domain_warp: unknown noise type '" +
                                  warp.type + "'");
            }
            if (!plugin->allowed_stages().contains_warp()) {
                return R::failure("rule 9: domain_warp: plugin '" +
                                  std::string(plugin->id()) +
                                  "' is not allowed as domain warp (type '" +
                                  warp.type + "')");
            }
        }
    }

    // Plugin-owned field validation (aggregation).
    return validate_plugin_params_impl(plan, ctx);
}

inline core::Result<void> validate_merged_impl(const MapConfig& cfg,
                                               const ValidationContext& ctx) {
    using R = core::Result<void>;

    // validate_merged expects a merged config: unresolved merge channels mean
    // the effective stack is not known yet.
    if (cfg.extends.has_value() || !cfg.override_noise_types.empty() ||
        !cfg.replace_noise_types.empty() || cfg.override_noise_stack.has_value() ||
        cfg.replace_noise_stack.has_value()) {
        return R::failure(
            "validate_merged: config has unresolved merge channels; call "
            "validate_config (or NoiseStackCompiler::merge) first");
    }

    // Rule 1: version == 2.
    if (cfg.version != 2) {
        return R::failure("rule 1: noise_stack version must be 2, got " +
                          std::to_string(cfg.version));
    }

    // Noise type table (rule 4: names must be unique and resolvable).
    std::map<std::string, const NoiseTypeSpec*> types;
    for (const auto& t : cfg.noise_types) {
        if (t.name.empty()) {
            return R::failure("rule 4: noise type has empty name");
        }
        if (t.plugin.empty()) {
            return R::failure("rule 4: noise type '" + t.name +
                              "' has empty plugin");
        }
        if (!types.emplace(t.name, &t).second) {
            return R::failure("rule 4: duplicate noise type definition: '" +
                              t.name + "'");
        }
    }

    const NoisePluginRegistry& registry =
        ctx.registry != nullptr ? *ctx.registry : NoisePluginRegistry::instance();

    // Rule 2 (first half): layers non-empty.
    if (cfg.layers.empty()) {
        return R::failure("rule 2: noise stack has no layers");
    }

    std::set<std::string> ids;
    bool seen_runtime = false;

    for (std::size_t i = 0; i < cfg.layers.size(); ++i) {
        const NoiseLayerSpec& ls = cfg.layers[i];

        // Rule 11: unique non-empty layer ids.
        if (ls.id.empty()) {
            return R::failure("rule 11: layer at index " +
                              std::to_string(i) + " has empty id");
        }
        if (!ids.insert(ls.id).second) {
            return R::failure("rule 11: duplicate layer id: '" + ls.id + "'");
        }

        // Rule 2: first layer Set, Set only on the first layer.
        if (i == 0) {
            if (ls.apply.mode != ApplyMode::Set) {
                return R::failure("rule 2: layer '" + ls.id +
                                  "': first layer must use apply.mode set");
            }
        } else if (ls.apply.mode == ApplyMode::Set) {
            return R::failure(
                "rule 2: layer '" + ls.id +
                "': apply.mode set is allowed only on the first layer");
        }

        // Rule 3: Bake layers precede Runtime layers.
        if (ls.stage == core::Stage::Runtime) {
            seen_runtime = true;
        } else if (seen_runtime) {
            return R::failure("rule 3: layer '" + ls.id +
                              "': stage bake must precede all runtime layers");
        }

        // Rule 4: type_name exists after merge.
        const auto type_it = types.find(ls.type);
        if (type_it == types.end()) {
            return R::failure("rule 4: layer '" + ls.id +
                              "': unknown noise type '" + ls.type + "'");
        }
        const NoiseTypeSpec& ts = *type_it->second;

        // Rule 8: plugin resolves and is allowed at this stage.
        const NoisePlugin* plugin = registry.find(ts.plugin);
        if (plugin == nullptr) {
            return R::failure("rule 4: layer '" + ls.id + "': type '" + ls.type +
                              "' resolves unknown noise plugin '" + ts.plugin +
                              "'");
        }
        if (!plugin->allowed_stages().contains(ls.stage)) {
            return R::failure("rule 8: layer '" + ls.id + "': plugin '" +
                              std::string(plugin->id()) +
                              "' is not allowed at stage '" +
                              std::string(stage_to_string(ls.stage)) + "'");
        }

        // Rule 5: seed and seed_mask are mutually exclusive.
        if (ls.seed.has_value() && ls.seed_mask.has_value()) {
            return R::failure("rule 5: layer '" + ls.id +
                              "': seed and seed_mask are mutually exclusive");
        }

        // Rules 5/op, 6-7: seed mask constraints.
        if (ls.seed_mask.has_value()) {
            const SeedMaskSpec& sm = *ls.seed_mask;
            const auto op_check = validate_seed_mask_op(ls.id, sm.op);
            if (!op_check.ok()) return R::failure(op_check.error());
            if (sm.type == SeedMaskType::ChunkCoord &&
                ls.stage == core::Stage::Bake) {
                return R::failure(
                    "rule 6: layer '" + ls.id +
                    "': seed_mask type chunk_coord is forbidden on stage bake");
            }
            if (sm.type == SeedMaskType::Field) {
                if (sm.field.empty()) {
                    return R::failure(
                        "rule 7: layer '" + ls.id +
                        "': seed_mask type field requires a non-empty field "
                        "name");
                }
                if (ctx.field_exists && !ctx.field_exists(sm.field)) {
                    return R::failure("rule 7: layer '" + ls.id +
                                      "': seed_mask field '" + sm.field +
                                      "' does not exist");
                }
            }
        }

        // Rule 10: params_mode_replace requires explicit map params
        // ("null" means absent; scalar/sequence is not a params map).
        // "Complete" is plugin-owned (B14) and checked by plugin.validate.
        if (ls.params_mode_replace) {
            if (!ls.params.has_value() || !ls.params->is_map()) {
                return R::failure(
                    "rule 10: layer '" + ls.id +
                    "': params_mode_replace requires explicit params "
                    "(non-null map)");
            }
        }
    }

    // Rule 9: domain_warp plugin must allow DomainWarp.
    for (const auto& warp : cfg.domain_warp) {
        const auto type_it = types.find(warp.type);
        if (type_it == types.end()) {
            return R::failure("rule 9: domain_warp: unknown noise type '" +
                              warp.type + "'");
        }
        const NoiseTypeSpec& ts = *type_it->second;
        const NoisePlugin* plugin = registry.find(ts.plugin);
        if (plugin == nullptr) {
            return R::failure("rule 9: domain_warp: unknown noise plugin '" +
                              ts.plugin + "' (type '" + warp.type + "')");
        }
        if (!plugin->allowed_stages().contains_warp()) {
            return R::failure("rule 9: domain_warp: plugin '" +
                              std::string(plugin->id()) +
                              "' is not allowed as domain warp (type '" +
                              warp.type + "')");
        }
    }

    return R::success();
}

} // namespace detail

// Structural validation of a CompiledPlan (rules 2, 3, 4-plan, 5/op, 6, 7, 8,
// 9-if-ctx.warp_plugin, 11-ids) + plugin.validate aggregation.
// [G] Rule 9 is skipped when ctx.warp_plugin is empty (default ctx); caller
// must pass ctx.warp_plugin to evaluate it. Compile (W4) always enforces
// rule 9.
inline core::Result<void> validate_plan(const CompiledPlan& plan,
                                        const ValidationContext& ctx = {}) {
    return detail::validate_plan_impl(plan, ctx);
}

// plugin.validate aggregation only (spec §6.7 plugin-owned fields).
inline core::Result<void> validate_plugin_params(const CompiledPlan& plan,
                                                 const ValidationContext& ctx = {}) {
    return detail::validate_plugin_params_impl(plan, ctx);
}

// Validation of a MERGED MapConfig (all config-level rules 1-11 except that
// merge-only concerns are handled by validate_config; see coverage table).
inline core::Result<void> validate_merged(const MapConfig& merged,
                                          const ValidationContext& ctx = {}) {
    return detail::validate_merged_impl(merged, ctx);
}

// Merge a root MapConfig (W4 NoiseStackCompiler::merge, including extends
// cycle detection -> rule 11) and validate the merged result.
// [G] options.registry is not consumed here in P0: ctx.registry is nominal
// (single instance()); real registry selection/injection is deferred to W12.
inline core::Result<void> validate_config(const MapConfig& root,
                                          const CompileOptions& options = {},
                                          const ValidationContext& ctx = {}) {
    auto merged = NoiseStackCompiler::merge(root, options);
    if (!merged.ok()) {
        const std::string& error = merged.error();
        // Rule 11 is ONLY an extends cycle (W4 resolve_chain reports
        // "extends cycle detected at '...'", including self-cycles, and
        // propagates it verbatim). Other extends failures (empty path,
        // missing resolver, depth limit, resolver error, parent version) are
        // merge failures, not rule 11.
        if (error.rfind("extends cycle detected at '", 0) == 0) {
            return core::Result<void>::failure("rule 11: " + error);
        }
        // Normalize duplicate noise type definitions from merge to rule 4 so
        // the message matches validate_merged ("rule 4: duplicate ...").
        if (error.rfind("duplicate noise type", 0) == 0) {
            return core::Result<void>::failure("rule 4: " + error);
        }
        return core::Result<void>::failure("merge: " + error);
    }
    return detail::validate_merged_impl(merged.value(), ctx);
}

} // namespace riftfall::sgm::noise
