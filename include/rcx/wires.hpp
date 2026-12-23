#pragma once
// R and C of wires and vias from the LEF, and which layers a branch goes on.

#include "rcx/options.hpp"

#include <le/extension.hpp>

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace rcx
{
    struct WireLayer
    {
        le::LayerId id;
        std::string name;
        le::RoutingDirection direction = le::RoutingDirection::NONE;
        double width_um = 0.0;
        /// @brief Of a wire of the default width, per micron.
        double ohms = 0.0;
        double farads = 0.0;

        friend bool operator==(const WireLayer &, const WireLayer &) = default;
    };

    /// @brief Two layers wires run on together. Indices into Wires::layers.
    struct LayerPair
    {
        std::uint32_t horizontal = 0;
        std::uint32_t vertical = 0;
        /// @brief The shortest branch that goes on it.
        std::int64_t min_length = 0;

        friend bool operator==(const LayerPair &, const LayerPair &) = default;
    };

    /// @brief Everything an estimate takes from the Technology.
    struct Wires
    {
        double dbu_per_um = 0.0;
        /// @brief Every routing layer, from the bottom. Those in no pair may
        /// have no R or C.
        std::vector<WireLayer> layers;
        /// @brief via_ohms[i]: one via between layers[i] and layers[i + 1];
        /// 0 if the LEF doesn't say.
        std::vector<double> via_ohms;
        /// @brief From the bottom; never empty.
        std::vector<LayerPair> pairs;

        /// @brief The pair for a branch of `length` dbu.
        const LayerPair &pair_for(std::int64_t length) const;

        friend bool operator==(const Wires &, const Wires &) = default;
    };

    /// @brief Reads them. An error names the layer and what it lacks.
    std::expected<Wires, std::string> read_wires(const le::Root &root, le::TechnologyId technology, const Options &options);
}
