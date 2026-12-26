#pragma once
// Where a net's wires go: a tree made over its pins, or a router's global route
// moved to the pins and joined to them.

#include "rcx/nearby_metal.hpp"
#include "rcx/wires.hpp"

#include <le/extension.hpp>

#include <compare>
#include <cstdint>
#include <expected>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace rcx
{
    /// @brief A pin or port of a net: where a wire reaches it.
    struct Terminal
    {
        le::Point at;
        /// @brief Its routing layer, an index into Wires::layers.
        std::uint32_t layer = 0;
    };

    /// @brief A net's wires from a global router. Those on one layer are joined
    /// where they touch, and layers only by a via. Layers are indices into
    /// Wires::layers.
    struct NetRoute
    {
        struct Wire
        {
            std::uint32_t layer = 0;
            le::Point from, to; // straight
            /// @brief 0: the layer's own.
            double width_um = 0.0;
        };
        /// @brief From one routing layer up to another, and to the wires of any
        /// layer that it passes.
        struct Via
        {
            le::Point at;
            std::uint32_t from = 0, to = 0;
            std::uint32_t cuts = 1;
        };
        std::vector<Wire> wires;
        std::vector<Via> vias;
    };

    struct Topology
    {
        /// @brief Places where wires, pins and vias meet. All the layers in use at
        /// one are joined by vias, so where wires cross without one there are
        /// two of them in the same place.
        std::vector<le::Point> points;
        /// @brief A straight wire between two of the points.
        struct Wire
        {
            std::uint32_t from = 0, to = 0;
            std::uint32_t layer = 0;
            std::int64_t length = 0;
            double width_um = 0.0; // 0: the layer's own
        };
        std::vector<Wire> wires;

        /// @brief A layer that a wire, pin or via uses at a point.
        struct Junction
        {
            std::uint32_t point = 0;
            std::uint32_t layer = 0;

            friend auto operator<=>(const Junction &, const Junction &) = default;
        };
        std::vector<Junction> junctions;
        /// @brief Each terminal's, in the order given.
        std::vector<Junction> terminals;
        /// @brief How many cuts a via has, if more than one, by its point and the
        /// layer below it.
        std::map<Junction, std::uint32_t> cuts;

        /// @brief The length of the wires, in dbu.
        std::int64_t length = 0;
        /// @brief How far each terminal is from the route as it was given, in dbu;
        /// empty for a tree.
        std::vector<std::int64_t> from_route;
    };

    /// @brief A short tree over the terminals. Every branch goes on a pair of
    /// layers by its length, its horizontal part on one and its vertical part on
    /// the other. The same for the same terminals in any order.
    Topology tree_topology(std::span<const Terminal> terminals, const Wires &wires);

    /// @brief A route with its wires moved sideways to the terminals beside them,
    /// and wires from each terminal to the nearest point of it or of a terminal
    /// that is joined already, on layers as a tree's. What leads to no terminal is
    /// left out. The same for the same metal, however it's cut into wires. An
    /// error if the route is in more than one piece, or has a wire that isn't
    /// straight or a layer that isn't there.
    std::expected<Topology, std::string> route_topology(std::span<const Terminal> terminals, const Wires &wires, const NetRoute &route);

    /// @brief The wires of a topology.
    std::vector<Span> wire_spans(const Topology &topology);

    namespace detail
    {
        /// @brief The nearest point of a route to a place, in dbu along x and y.
        struct Nearest
        {
            std::int64_t distance = 0;
            std::uint32_t layer = 0; // the lowest, of those as near
            le::Point at;

            friend auto operator<=>(const Nearest &a, const Nearest &b)
            {
                return std::tie(a.distance, a.layer, a.at.x, a.at.y) <=> std::tie(b.distance, b.layer, b.at.x, b.at.y);
            }
            friend bool operator==(const Nearest &, const Nearest &) = default;
        };
        // Those of each place: the first looks at every wire, and the second at
        // those in the cells of a grid around the place. The same results.
        std::vector<Nearest> nearest_small(std::span<const NetRoute::Wire> wires, std::span<const le::Point> places);
        std::vector<Nearest> nearest_large(std::span<const NetRoute::Wire> wires, std::span<const le::Point> places);
    }
}
