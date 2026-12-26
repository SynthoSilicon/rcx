#include "rcx/wires.hpp"

#include "rcx/nearby_metal.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <tuple>
#include <utility>

namespace rcx
{
    namespace
    {
        constexpr double kPicofarad = 1e-12, kFemtofarad = 1e-15;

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

        template <class T>
        const T *find(const std::vector<T> &all, const std::string &name)
        {
            const auto it = std::ranges::find(all, name, &T::name);
            return it == all.end() ? nullptr : &*it;
        }

        // Whether a layer's table has what an estimate looks up in it.
        std::expected<void, std::string> check_table(const Wires &wires, std::uint32_t at)
        {
            const WireLayer &wire = wires.layers[at];
            const CapacitanceTable &table = *wire.table;
            // Without a PITCH, NearbyMetal says so.
            if (const double gap = wire.pitch_um - wire.width_um, least = smallest_gap(table); wire.pitch_um > 0.0 && gap < least * (1.0 - 1e-3))
                return std::unexpected(std::format("starts at a gap of {:g} um, and wires on tracks next to each other are {:g} um apart", least, gap));
            const std::size_t count = wires.layers.size();
            for (const auto &[cover, there, which] : {std::tuple{Cover::ABOVE, at + 1 < count, "a layer above it"},
                                                      {Cover::BELOW, at >= 1, "a layer below it"},
                                                      {Cover::ABOVE_2, at + 2 < count, "a second layer above it"},
                                                      {Cover::BELOW_2, at >= 2, "a second layer below it"}})
                if (there && has(table, cover) && !varies(table, cover))
                    return std::unexpected(std::format("has rows for {} 0 alone, and the LEF has {}", name(cover), which));
            return {};
        }

        // Puts a model's R and C in place of the LEF's.
        std::expected<void, std::string> use_model(Wires &wires, const Model &model, const Options &options, Wiring wiring)
        {
            const auto name = choose_corner(model, options, {});
            if (!name)
                return std::unexpected(name.error());
            const ModelCorner *corner = find(model.corners, *name);
            std::uint32_t top = 0;
            for (std::uint32_t i = 0; i < wires.layers.size(); ++i)
                if (wires.has_wires(i))
                    top = i;
            for (std::uint32_t i = 0; i < wires.layers.size(); ++i)
            {
                WireLayer &wire = wires.layers[i];
                std::optional<ModelLayer> layer = layer_at(model, corner, wire.name);
                const bool used = wires.has_wires(i);
                if (used && !layer)
                    return std::unexpected(std::format("model {} has no layer {}, which wires go on", model.name, wire.name));
                wire.ohms = wire.ground_farads = wire.coupling_farads = wire.area_farads = 0.0;
                if (!layer)
                    continue;
                // Another process has other widths, and maybe the same names.
                if (wire.width_um > 0.0 && std::abs(layer->width_um - wire.width_um) > 1e-3 * wire.width_um)
                    return std::unexpected(std::format("model {} is for wires {:g} um wide on layer {}, and the LEF's are {:g} um", model.name,
                                                       layer->width_um, wire.name, wire.width_um));
                wire.width_um = layer->width_um;
                const RouteFactors factors = route_factors_of(model, wire.name, wiring);
                wire.ohms = layer->ohms * factors.resistance;
                wire.ground_farads = layer->ground_femtofarads * factors.ground_capacitance * kFemtofarad;
                wire.coupling_farads = layer->coupling_femtofarads * factors.coupling_capacitance * kFemtofarad;
                wire.table = std::move(layer->table);
                if (wire.table)
                {
                    wire.ground_factor = factors.ground_capacitance;
                    wire.coupling_factor = factors.coupling_capacitance;
                }
                if (used && wire.table)
                    if (const auto checked = check_table(wires, i); !checked)
                        return std::unexpected(std::format("model {}'s table for layer {} {}", model.name, wire.name, checked.error()));
            }
            for (std::uint32_t i = 0; i < wires.via_cuts.size(); ++i)
            {
                wires.via_ohms[i] = wires.via_farads[i] = 0.0;
                for (const std::string &name : wires.via_cuts[i])
                {
                    const std::optional<ModelVia> via = via_at(model, corner, name);
                    if (!via && i < top)
                        return std::unexpected(std::format("model {} has no via {}, which wires need", model.name, name));
                    if (!via)
                        continue;
                    const RouteFactors factors = route_factors_of(model, name, wiring);
                    wires.via_ohms[i] += via->ohms * factors.resistance;
                    wires.via_farads[i] += via->femtofarads * factors.ground_capacitance * kFemtofarad;
                }
            }
            return {};
        }

        std::expected<void, std::string> check_power_layers(const Wires &wires, const Options &options)
        {
            if (!options.power_layers.empty() && !NearbyMetal::matters(wires))
                return std::unexpected("power layers need a model with a table for the layers that wires go on");
            for (auto it = options.power_layers.begin(); it != options.power_layers.end(); ++it)
            {
                if (const auto layer = find_layer(wires.layers, it->layer, "power layer"); !layer)
                    return std::unexpected(layer.error());
                if (std::any_of(options.power_layers.begin(), it, [&](const PowerLayer &other) { return other.layer == it->layer; }))
                    return std::unexpected(std::format("power layer {} is given twice", it->layer));
                if (!std::isfinite(it->width_um) || !std::isfinite(it->pitch_um) || it->width_um <= 0.0 || it->pitch_um <= it->width_um)
                    return std::unexpected(std::format("power layer {} needs a width above 0 and a wider pitch, not {:g} and {:g} um", it->layer,
                                                       it->width_um, it->pitch_um));
            }
            return {};
        }

        // Checks the LEF gives a layer that wires go on what an estimate needs.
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
            if (layer.ground_farads <= 0.0 && layer.width_um > 0.0)
                add("CAPACITANCE CPERSQDIST or EDGECAPACITANCE", "-capacitance, in pF per square micron, or -edge_cap, in pF per micron");
            if (!missing.empty())
                return std::unexpected(std::format("layer {} has no {}: the LEF doesn't give it", layer.name, missing));
            return {};
        }
    }

    bool Wires::has_wires(std::uint32_t layer) const
    {
        return std::ranges::binary_search(route_layers, layer) ||
               std::ranges::any_of(pairs, [&](const LayerPair &pair) { return pair.horizontal == layer || pair.vertical == layer; });
    }

    const LayerPair &Wires::pair_for(std::int64_t length) const
    {
        const auto above = std::ranges::upper_bound(pairs, length, {}, &LayerPair::min_length);
        return above == pairs.begin() ? pairs.front() : *(above - 1);
    }

    std::expected<std::string, std::string> choose_corner(const Model &model, const Options &options, const std::string &rc_corner)
    {
        if (!options.model_corner.empty())
        {
            if (!find(model.corners, options.model_corner))
                return std::unexpected(std::format("model {} has no corner {}", model.name, options.model_corner));
            return options.model_corner;
        }
        if (model.corners.size() <= 1)
            return model.corners.empty() ? std::string{} : model.corners.front().name;
        if (find(model.corners, rc_corner))
            return rc_corner;
        std::string names;
        for (const ModelCorner &corner : model.corners)
            names += (names.empty() ? "" : ", ") + corner.name;
        return std::unexpected(std::format("model {} has several corners: name one of {}", model.name, names));
    }

    std::expected<Wires, std::string> read_wires(const le::Root &root, le::TechnologyId technology, const Options &options,
                                                 const std::optional<Model> &model, Wiring wiring, std::span<const le::LayerId> route_layers)
    {
        const le::TechnologyData *data = root.get_technology(technology);
        if (!data)
            return std::unexpected("there is no technology: read a technology LEF first");
        if (data->database_units_microns <= 0)
            return std::unexpected("the technology has no database units");
        Wires wires{.dbu_per_um = data->database_units_microns, .layers = {}, .via_ohms = {}, .via_farads = {}, .via_cuts = {}, .pairs = {}};

        double cuts = 0.0; // of the cut layers since the last routing layer
        std::vector<std::string> cut_names;
        for (const le::LayerId id : root.get_technology_layers(technology))
        {
            const le::LayerData &layer = *root.get_layer(id);
            if (layer.type == "CUT")
            {
                const double ohms = layer.resistance.value_or(0.0);
                cuts += ohms > 0.0 ? ohms : via_resistance(root, technology, layer.name);
                cut_names.push_back(layer.name);
            }
            if (layer.type != "ROUTING")
                continue;
            if (!wires.layers.empty())
            {
                wires.via_ohms.push_back(cuts);
                wires.via_cuts.push_back(cut_names);
            }
            cuts = 0.0;
            cut_names.clear();
            WireLayer wire{.id = id, .name = layer.name, .direction = layer.direction};
            wire.width_um = double(layer.width.value_or(0)) / wires.dbu_per_um;
            // PITCH x y: tracks that run across are one y from the next.
            const le::Point pitch = layer.pitch_xy.value_or(le::Point{layer.pitch.value_or(0), layer.pitch.value_or(0)});
            wire.pitch_um = double(layer.direction == le::RoutingDirection::H ? pitch.y : pitch.x) / wires.dbu_per_um;
            if (wire.width_um > 0.0)
            {
                wire.ohms = layer.resistance.value_or(0.0) / wire.width_um;
                // Both edges. A wire's two ends are left out: they meet a via
                // or another wire, and would make the total depend on how many
                // segments it's split into.
                wire.ground_farads = layer.cap_multiplier.value_or(1.0) *
                                     (layer.capacitance.value_or(0.0) * wire.width_um + 2.0 * layer.edge_cap.value_or(0.0)) * kPicofarad;
                wire.area_farads = layer.cap_multiplier.value_or(1.0) * layer.capacitance.value_or(0.0) * kPicofarad;
            }
            wires.layers.push_back(std::move(wire));
        }
        wires.via_farads.resize(wires.via_ohms.size());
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
            if (!model)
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
        for (const le::LayerId id : route_layers)
        {
            // One that isn't a routing layer here is an error for the nets whose
            // route is on it.
            const auto layer = std::ranges::find(wires.layers, id, &WireLayer::id);
            if (layer == wires.layers.end() || wires.has_wires(std::uint32_t(layer - wires.layers.begin())))
                continue;
            wires.route_layers.push_back(std::uint32_t(layer - wires.layers.begin()));
            if (!model)
                if (const auto checked = check(*layer); !checked)
                    return std::unexpected(checked.error() + ", and global routes use it");
        }
        std::ranges::sort(wires.route_layers);
        wires.route_layers.erase(std::ranges::unique(wires.route_layers).begin(), wires.route_layers.end());
        if (model)
            if (const auto used = use_model(wires, *model, options, wiring); !used)
                return std::unexpected(used.error());
        if (const auto checked = check_power_layers(wires, options); !checked)
            return std::unexpected(checked.error());
        return wires;
    }
}
