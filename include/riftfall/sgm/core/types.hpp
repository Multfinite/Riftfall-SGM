#pragma once

// Flow graph node/edge classification (spec v2.0 §4.2).
//
// Numeric values are fixed explicitly because SHM sections store them as
// uint8 (TIN_VERTEX.kind, FLOW_NODE.kind, FLOW_EDGE.kind in §4.3).
// FlowNode / FlowEdge / FlowGraph structs are not defined here (W8/W9).

#include <cstdint>
#include <optional>
#include <string_view>

namespace riftfall::sgm::core {

enum class NodeKind : std::uint8_t {
    Regular = 0,
    Ponor = 1,
    Spring = 2,
    Confluence = 3,
    Ocean = 4
};

enum class FlowEdgeKind : std::uint8_t {
    Surface = 0,      // steepest descent over TIN
    Subterranean = 1  // directed edge from CONNECTS (SUBTERRANEAN/PORTAL)
};

// Canonical token names (exact enumerator spelling). Unknown values -> "Unknown".
constexpr std::string_view to_string(NodeKind kind) noexcept {
    switch (kind) {
        case NodeKind::Regular:
            return "Regular";
        case NodeKind::Ponor:
            return "Ponor";
        case NodeKind::Spring:
            return "Spring";
        case NodeKind::Confluence:
            return "Confluence";
        case NodeKind::Ocean:
            return "Ocean";
    }
    return "Unknown";
}

constexpr std::string_view to_string(FlowEdgeKind kind) noexcept {
    switch (kind) {
        case FlowEdgeKind::Surface:
            return "Surface";
        case FlowEdgeKind::Subterranean:
            return "Subterranean";
    }
    return "Unknown";
}

// Case-sensitive parse of the canonical token names; std::nullopt otherwise.
constexpr std::optional<NodeKind> parse_node_kind(std::string_view name) noexcept {
    if (name == "Regular") return NodeKind::Regular;
    if (name == "Ponor") return NodeKind::Ponor;
    if (name == "Spring") return NodeKind::Spring;
    if (name == "Confluence") return NodeKind::Confluence;
    if (name == "Ocean") return NodeKind::Ocean;
    return std::nullopt;
}

constexpr std::optional<FlowEdgeKind> parse_flow_edge_kind(std::string_view name) noexcept {
    if (name == "Surface") return FlowEdgeKind::Surface;
    if (name == "Subterranean") return FlowEdgeKind::Subterranean;
    return std::nullopt;
}

} // namespace riftfall::sgm::core
