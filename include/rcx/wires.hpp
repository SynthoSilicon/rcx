#pragma once
// R and C of wires and vias, from the LEF or a model, and which layers a
// branch goes on.

#include "rcx/model.hpp"
#include "rcx/options.hpp"

#include <le/extension.hpp>

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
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
        /// @brief From one track to the next; 0 if the LEF doesn't say.
        double pitch_um = 0.0;
        /// @brief Of a wire of the default width, per micron.
        double ohms = 0.0;
        /// @brief To ground and to other signals' wires, which only a model
        /// tells apart: the LEF's is all to ground.
        double ground_farads = 0.0;
        double coupling_farads = 0.0;
        /// @brief How much more a wire has to ground for each micron that it's
        /// wider, per micron of length. 0 with a model, which doesn't say.
        double area_farads = 0.0;
        /// @brief In place of those two, from a model that says what they are by
        /// the metal around a wire. See NearbyMetal.
        std::optional<CapacitanceTable> table = std::nullopt;
        /// @brief The model's RouteFactors for what the table gives. The values
        /// above have theirs in them already.
        double ground_factor = 1.0, coupling_factor = 1.0;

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

    /// @brief Everything an estimate takes from the Technology and the model.
    struct Wires
    {
        double dbu_per_um = 0.0;
        /// @brief Every routing layer, from the bottom. Those in no pair may
        /// have no R or C.
        std::vector<WireLayer> layers;
        /// @brief via_ohms[i]: one via between layers[i] and layers[i + 1];
        /// 0 if the LEF or the model doesn't say.
        std::vector<double> via_ohms;
        /// @brief Those vias' capacitance to ground, which only a model has.
        std::vector<double> via_farads;
        /// @brief The cut layers between the two, by name.
        std::vector<std::vector<std::string>> via_cuts;
        /// @brief From the bottom; never empty.
        std::vector<LayerPair> pairs;
        /// @brief The layers in no pair that global routes have wires on, rising.
        std::vector<std::uint32_t> route_layers = {};

        /// @brief Whether wires go on a layer.
        bool has_wires(std::uint32_t layer) const;

        /// @brief The pair for a branch of `length` dbu.
        const LayerPair &pair_for(std::int64_t length) const;

        friend bool operator==(const Wires &, const Wires &) = default;
    };

    /// @brief Reads them, with R and C from the model if there is one, times its
    /// route factors for `wiring`: options.model_corner says which corner.
    /// `route_layers` are those that global routes have wires on, whether or not
    /// the options choose them too. An error names the layer and what it lacks.
    std::expected<Wires, std::string> read_wires(const le::Root &root, le::TechnologyId technology, const Options &options,
                                                 const std::optional<Model> &model, Wiring wiring = Wiring::TREE,
                                                 std::span<const le::LayerId> route_layers = {});

    /// @brief Which of a model's corners an estimate at the RcCorner of that
    /// name uses: Options::model_corner.
    std::expected<std::string, std::string> choose_corner(const Model &model, const Options &options, const std::string &rc_corner);
}
