#include "rcx/wires.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace rcx
{
    namespace
    {
        constexpr double kPicofarad = 1e-12;

        bool opposite(le::RoutingDirection a, le::RoutingDirection b)
        {
            using enum le::RoutingDirection;
            return (a == H && b == V) || (a == V && b == H);
        }

        // The resistance of a default via with a shape on the cut layer, for
        // a LEF that gives it there and not on the layer.
        double via_resistance(const le::Root &root, le::TechnologyId technology, const std::string &cut)
        {
            for (const le::ViaId id : root.get_technology_vias(technology))
            {
                const le::ViaData &via = *root.get_via(id);
                if (!via.is_default || !via.resistance || *via.resistance <= 0.0)
                    continue;
                for (const le::ViaLayerId layer : root.get_via_layers(id))
                    if (root.get_via_layer(layer)->layer_name == cut)
                        return *via.resistance;
            }
            return 0.0;
        }

        std::expected<std::uint32_t, std::string> find_layer(const std::vector<WireLayer> &layers, const std::string &name, const char *what)
        {
            const auto it = std::ranges::find(layers, name, &WireLayer::name);
            if (it == layers.end())
                return std::unexpected(std::format("{} {} isn't a routing layer", what, name));
            return std::uint32_t(it - layers.begin());
        }

        // Checks a layer that wires go on has what an estimate needs.
        std::expected<void, std::string> check(const WireLayer &layer)
        {
            std::string missing;
            const auto add = [&](const char *what, const char *flag) {
                missing += std::format("{}{} (update_layer {})", missing.empty() ? "" : ", ", what, flag);
            };
            if (layer.width_um <= 0.0)
                add("WIDTH", "-width");
            if (layer.ohms <= 0.0 && layer.width_um > 0.0)
                add("RESISTANCE RPERSQ", "-resistance, in ohms per square");
            if (layer.farads <= 0.0 && layer.width_um > 0.0)
                add("CAPACITANCE CPERSQDIST or EDGECAPACITANCE", "-capacitance, in pF per square micron, or -edge_cap, in pF per micron");
            if (!missing.empty())
                return std::unexpected(std::format("layer {} has no {}: the LEF doesn't give it", layer.name, missing));
            return {};
        }
    }

    const LayerPair &Wires::pair_for(std::int64_t length) const
    {
        const auto above = std::ranges::upper_bound(pairs, length, {}, &LayerPair::min_length);
        return above == pairs.begin() ? pairs.front() : *(above - 1);
    }

    std::expected<Wires, std::string> read_wires(const le::Root &root, le::TechnologyId technology, const Options &options)
    {
        const le::TechnologyData *data = root.get_technology(technology);
        if (!data)
            return std::unexpected("there is no technology: read a technology LEF first");
        if (data->database_units_microns <= 0)
            return std::unexpected("the technology has no database units");
        Wires wires{.dbu_per_um = data->database_units_microns, .layers = {}, .via_ohms = {}, .pairs = {}};

        double cuts = 0.0; // of the cut layers since the last routing layer
        for (const le::LayerId id : root.get_technology_layers(technology))
        {
            const le::LayerData &layer = *root.get_layer(id);
            if (layer.type == "CUT")
            {
                const double ohms = layer.resistance.value_or(0.0);
                cuts += ohms > 0.0 ? ohms : via_resistance(root, technology, layer.name);
            }
            if (layer.type != "ROUTING")
                continue;
            if (!wires.layers.empty())
                wires.via_ohms.push_back(cuts);
            cuts = 0.0;
            WireLayer wire{.id = id, .name = layer.name, .direction = layer.direction};
            wire.width_um = double(layer.width.value_or(0)) / wires.dbu_per_um;
            if (wire.width_um > 0.0)
            {
                wire.ohms = layer.resistance.value_or(0.0) / wire.width_um;
                // Both edges. A wire's two ends are left out: they meet a via
                // or another wire, and would make the total depend on how many
                // segments it's split into.
                wire.farads = layer.cap_multiplier.value_or(1.0) *
                              (layer.capacitance.value_or(0.0) * wire.width_um + 2.0 * layer.edge_cap.value_or(0.0)) * kPicofarad;
            }
            wires.layers.push_back(std::move(wire));
        }
        if (wires.layers.size() < 2)
            return std::unexpected("the technology has fewer than two routing layers");

        const std::uint32_t count = std::uint32_t(wires.layers.size());
        std::uint32_t lowest = count > 2 ? 1 : 0, highest = count > 4 ? count - 3 : count - 1;
        if (!options.min_layer.empty())
        {
            const auto layer = find_layer(wires.layers, options.min_layer, "the lowest layer");
            if (!layer)
                return std::unexpected(layer.error());
            lowest = *layer;
        }
        if (!options.max_layer.empty())
        {
            const auto layer = find_layer(wires.layers, options.max_layer, "the highest layer");
            if (!layer)
                return std::unexpected(layer.error());
            highest = *layer;
        }
        else
            highest = std::max(highest, std::min(lowest + 1, count - 1));

        double last = 0.0;
        for (const double length : options.pair_lengths_um)
        {
            if (!std::isfinite(length) || length <= last)
                return std::unexpected("the lengths that move a branch to the next pair of layers must be above 0 and rising");
            last = length;
        }
        // Much shorter ones add nodes, by the million on a long wire, and
        // nothing else.
        if (!std::isfinite(options.max_segment_um) || options.max_segment_um < 1.0)
            return std::unexpected("the longest segment must be 1 micron or more");

        // Neighbouring layers of opposite directions, from the bottom. A layer
        // running the same way as the next one is left out.
        for (std::uint32_t layer = lowest; layer < highest && wires.pairs.size() <= options.pair_lengths_um.size();)
        {
            const WireLayer &lower = wires.layers[layer], &upper = wires.layers[layer + 1];
            if (!opposite(lower.direction, upper.direction))
            {
                ++layer;
                continue;
            }
            for (const WireLayer *wire : {&lower, &upper})
                if (const auto checked = check(*wire); !checked)
                    return std::unexpected(checked.error());
            const bool lower_first = lower.direction == le::RoutingDirection::H;
            const double from = wires.pairs.empty() ? 0.0 : options.pair_lengths_um[wires.pairs.size() - 1];
            wires.pairs.push_back({.horizontal = lower_first ? layer : layer + 1,
                                   .vertical = lower_first ? layer + 1 : layer,
                                   .min_length = std::int64_t(std::llround(from * wires.dbu_per_um))});
            layer += 2;
        }
        if (wires.pairs.empty())
            return std::unexpected(std::format("there are no two neighbouring routing layers from {} to {}, one horizontal and one vertical",
                                               wires.layers[lowest].name, wires.layers[highest].name));
        return wires;
    }
}
