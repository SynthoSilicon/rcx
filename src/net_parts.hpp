#pragma once
// What an estimate has for each net, before it's written anywhere.

#include "rcx/network.hpp"
#include "rcx/options.hpp"

#include <le/extension.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

namespace rcx
{
    /// @brief The lowest layer that the options put wires on, an index into
    /// Wires::layers: lengths are told in tracks of it.
    std::uint32_t track_layer(const Wires &wires);

    struct NetParts
    {
        le::OccurrenceOf<le::NetId> net;
        std::int64_t length = 0; // dbu
        /// @brief As network_parts() has them.
        std::vector<Rc> parts;
        /// @brief What the corner has for the net already, from something other
        /// than rcx; invalid if nothing.
        le::NetParasiticsId other;
    };
    struct DesignParts
    {
        std::string name; // the design's
        Wires wires; // for trees
        std::vector<NetParts> nets;
        /// @brief Their wires come from global routes, and `unrouted` more have none.
        bool from_routes = false;
        std::size_t unrouted = 0;
        /// @brief What made those routes.
        std::vector<std::string> routers;
        /// @brief How many more would have one if all their cells were placed.
        std::size_t unplaced = 0;
        /// @brief The corner's networks of power and ground nets.
        std::vector<le::NetParasiticsId> supplies;
    };

    /// @brief Every net of the current Layout's design that estimate() would
    /// make a network for, or if the Layout has global routes, those with one, and
    /// what is there already at the RcCorner options.corner.
    /// Options::model_corner must be chosen.
    std::expected<DesignParts, std::string> design_parts(const le::ext::ReadView &view, const Options &options, le::RcCornerId corner,
                                                         const std::optional<Model> &model);
}
