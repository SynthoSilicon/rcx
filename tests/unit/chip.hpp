#pragma once
// A small placed design for the tests, made in the database: two cells, eight
// routing layers and round numbers, so results can be worked out by hand.

#include "rcx/estimate.hpp"
#include "rcx/model.hpp"

#include <le/global_route.hpp>
#include <le/parasitics.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace rcx::test
{
    // Unwraps, failing the test with the error.
    template <class T>
    T ok(std::expected<T, std::string> value)
    {
        if (!value)
        {
            ADD_FAILURE() << value.error();
            throw std::runtime_error(value.error());
        }
        if constexpr (!std::is_void_v<T>)
            return std::move(*value);
    }

    // What a micron of wire has in fF: `ground` always, and more if all the
    // tracks beside it are in use and the layers above and below are covered.
    struct Near
    {
        double ground = 0.11, beside = 0.2, over = 0.1, under = 0.05;
    };
    // That, in proportion to each share, on tracks two widths apart: only a
    // wire on the next track counts, at `gap`, and not the one at 3 x `gap`.
    inline CapacitanceTable table_of(const Near &near, double gap)
    {
        CapacitanceTable table;
        for (const double at : {gap, 2.0 * gap, CapacitanceTable::kNone})
            for (const double above : {0.0, 1.0})
                for (const double below : {0.0, 1.0})
                    table.rows.push_back(
                        {.gap_um = at,
                         .above = above,
                         .below = below,
                         .femtofarads = {.ground = near.ground, .beside = at == gap ? near.beside : 0.0, .over = above * near.over, .under = below * near.under}});
        return table;
    }

    // The parts of a table's capacitance, and one of them times `by`.
    inline constexpr std::array kParts{&Capacitance::ground, &Capacitance::beside, &Capacitance::over, &Capacitance::under};
    inline void scale(CapacitanceTable &table, double Capacitance::*part, double by)
    {
        for (CapacitanceTable::Row &row : table.rows)
            row.femtofarads.*part *= by;
    }

    // The Chip's LEF values, and as much again and more from nearby metal.
    inline Model dense_model(const std::string &name = "dense", const Near &near = {})
    {
        Model model{.name = name, .layers = {}, .vias = {}, .corners = {}};
        for (int i = 1; i <= 8; ++i)
        {
            const bool wide = i >= 6;
            model.layers.push_back({.name = "M" + std::to_string(i),
                                    .width_um = wide ? 0.2 : 0.1,
                                    .ohms = wide ? 0.25 : i >= 4 ? 1.0 : 2.0,
                                    .table = table_of(near, wide ? 0.2 : 0.1)});
            if (i > 1)
                model.vias.push_back({.name = "V" + std::to_string(i - 1), .ohms = 5.0});
        }
        return model;
    }

    // And tables that say what the second layers add to ground, 0.06 fF above
    // and 0.03 below, where the next ones don't hide them.
    inline Model far_model(const std::string &name = "dense")
    {
        Model model = dense_model(name);
        for (ModelLayer &layer : model.layers)
        {
            CapacitanceTable table;
            for (const CapacitanceTable::Row &near : layer.table->rows)
                for (const double above : near.above < 1.0 ? std::vector{0.0, 1.0} : std::vector{0.0})
                    for (const double below : near.below < 1.0 ? std::vector{0.0, 1.0} : std::vector{0.0})
                    {
                        CapacitanceTable::Row row = near;
                        if (near.above < 1.0)
                            row.above_2 = above;
                        if (near.below < 1.0)
                            row.below_2 = below;
                        row.femtofarads.ground += 0.06 * above + 0.03 * below;
                        table.rows.push_back(row);
                    }
            layer.table = std::move(table);
        }
        return model;
    }

    // The same with no tables: the LEF's values alone.
    inline Model plain_model(const std::string &name = "plain")
    {
        Model model = dense_model(name);
        for (ModelLayer &layer : model.layers)
        {
            layer.table.reset();
            layer.ground_femtofarads = 0.11;
        }
        return model;
    }

    // A global route's wires and vias, by the layers' numbers and in dbu.
    struct RouteWire
    {
        int layer;
        le::Point from, to;
        std::optional<std::int64_t> width = std::nullopt;
    };
    struct RouteVia
    {
        int lower, upper;
        le::Point at;
        unsigned cuts = 1;
    };
    struct RouteShape
    {
        std::vector<RouteWire> wires;
        std::vector<RouteVia> vias;
    };

    // Any global route in one piece, on M1 to M7 and a grid of 1 um: with
    // branches, crossings, loops, and wires the wrong way for their layer.
    inline RouteShape random_shape(std::mt19937 &random, std::int64_t side_um)
    {
        const auto below = [&](std::int64_t n) { return std::int64_t(random() % std::uint64_t(n)); };
        RouteShape shape;
        std::vector<std::pair<int, le::Point>> ends{{int(1 + below(7)), {below(side_um) * 1000, below(side_um) * 1000}}};
        while (shape.wires.empty() || below(6) > 0)
        {
            const auto [layer, at] = ends[std::size_t(below(std::int64_t(ends.size())))];
            if (below(3) == 0)
            {
                const int other = int(1 + below(7));
                if (other == layer)
                    continue;
                shape.vias.push_back({.lower = std::min(layer, other), .upper = std::max(layer, other), .at = at, .cuts = unsigned(1 + below(3))});
                ends.emplace_back(other, at);
                continue;
            }
            le::Point to = at;
            (below(2) ? to.x : to.y) = below(side_um) * 1000;
            if (to == at)
                continue;
            shape.wires.push_back({.layer = layer, .from = at, .to = to});
            ends.emplace_back(layer, to);
        }
        if (below(4) == 0)
            for (RouteWire &wire : shape.wires)
                wire.width = 100 * (1 + below(3));
        return shape;
    }

    // 1000 dbu per micron. Routing layers M1 to M8: odd ones horizontal, even
    // ones vertical. Per micron: M1 to M3 2 ohm, M4 and M5 1 ohm, M6 to M8
    // 0.25 ohm, all 0.11 fF. Every via 5 ohm. Tracks are two widths apart.
    struct Chip
    {
        static constexpr double kFaradsPerUm = 0.11e-15;

        le::Session session;
        le::ext::ExtensionContext ctx{session.handle(), "rcx"};
        // Another extension's, so with its own saved state.
        le::ext::ExtensionContext fresh{session.handle(), "rcx_fresh"};
        le::TechnologyId technology;
        std::map<std::string, le::LayerId> layers;
        le::LibraryId library;
        le::DesignId top, inv, buf;
        le::SchematicId schematic;
        le::LayoutId layout;

        Chip()
        {
            le::WriteView view = session.write("edit");
            technology = ok(view.create_technology({.database_units_microns = 1000}));
            for (int i = 1; i <= 8; ++i)
            {
                const std::string name = "M" + std::to_string(i);
                if (i > 1)
                {
                    const std::string cut = "V" + std::to_string(i - 1);
                    layers[cut] = ok(view.create_layer({.technology = technology, .name = cut, .type = "CUT", .resistance = 5.0}));
                }
                const bool wide = i >= 6;
                layers[name] = ok(view.create_layer({.technology = technology,
                                                     .name = name,
                                                     .type = "ROUTING",
                                                     .direction = i % 2 ? le::RoutingDirection::H : le::RoutingDirection::V,
                                                     .width = wide ? 200 : 100,
                                                     .pitch = wide ? 400 : 200,
                                                     .resistance = wide ? 0.05 : i >= 4 ? 0.1 : 0.2,
                                                     .capacitance = 1e-4,
                                                     .edge_cap = wide ? 4.5e-5 : 5e-5}));
            }
            library = ok(view.create_library({.name = "lib"}));
            inv = cell(view, "INV", {2000, 2000}, {{"A", {500, 1000}}, {"Y", {1500, 1000}}});
            buf = cell(view, "BUF", {4000, 2000}, {{"A", {300, 700}}, {"Y", {3500, 1200}}});
            top = ok(view.create_design({.library = library, .name = "top"}));
            schematic = ok(view.create_schematic({.design = top}));
            layout = ok(view.create_layout({.design = top}));
            ok(view.open_layout(top));
        }

        // A cell with 0.2 um square M1 pins centred on the points given.
        le::DesignId cell(le::WriteView &view, const std::string &name, le::Point size, const std::vector<std::pair<std::string, le::Point>> &pins)
        {
            const le::DesignId design = ok(view.create_design({.library = library, .name = name}));
            const le::AbstractId abstract = ok(view.create_abstract({.design = design, .size = size}));
            for (const auto &[pin, at] : pins)
            {
                const le::TerminalId terminal = ok(view.create_terminal(
                    {.abstract = abstract, .name = pin, .direction = pin == "Y" ? le::SignalDirection::OUTPUT : le::SignalDirection::INPUT}));
                shape(view, le::ShapeOwner::terminal_port(ok(view.create_terminal_port({.terminal = terminal}))), "M1", at);
            }
            return design;
        }

        le::ShapeId shape(le::WriteView &view, le::ShapeOwner owner, const std::string &layer, le::Point at)
        {
            le::ShapeData data{.owner = owner, .layer = layers.at(layer)};
            data.rects = std::vector<le::Rect>{{{at.x - 100, at.y - 100}, {at.x + 100, at.y + 100}}};
            return ok(view.create_shape(std::move(data)));
        }

        // An Instance in `in` with a pin for each of its cell's terminals.
        le::InstanceId instance(le::WriteView &view, le::SchematicId in, const std::string &name, le::DesignId design)
        {
            const le::InstanceId id = ok(view.create_instance({.schematic = in, .name = name, .reference_design = design}));
            const std::vector<le::TerminalId> terminals = view.root().get_abstract_terminals(view.root().get_design_abstract(design));
            for (const le::TerminalId terminal : terminals)
            {
                const le::TerminalData data = *view.root().get_terminal(terminal);
                ok(view.create_pin({.instance = id, .name = data.name, .direction = data.direction}));
            }
            return id;
        }

        le::PlacementId place(le::WriteView &view, le::LayoutId in, const std::string &name, le::DesignId design, le::InstanceId instance, le::Point at,
                              le::Orientation orientation = le::Orientation::N)
        {
            return ok(view.create_placement({.layout = in,
                                             .name = name,
                                             .reference_design = design,
                                             .instance = instance,
                                             .placement_status = le::PlacementStatus::PLACED,
                                             .location = at,
                                             .orientation = orientation}));
        }

        // An instance of the top, placed.
        le::InstanceId add(const std::string &name, le::DesignId design, le::Point at, le::Orientation orientation = le::Orientation::N)
        {
            le::WriteView view = session.write("edit");
            const le::InstanceId id = instance(view, schematic, name, design);
            place(view, layout, name, design, id, at, orientation);
            return id;
        }

        le::PinId pin(const le::Root &root, le::InstanceId instance, const std::string &name) const
        {
            for (const le::PinId id : root.get_instance_pins(instance))
                if (root.get_pin(id)->name == name)
                    return id;
            return {};
        }

        // Joins pins, each "instance/pin", with a new net of the top.
        le::NetId connect(const std::string &name, const std::vector<std::string> &pins)
        {
            le::WriteView view = session.write("edit");
            const le::NetId net = ok(view.create_net({.schematic = schematic, .name = name}));
            for (const std::string &path : pins)
            {
                const std::size_t slash = path.find('/');
                const le::InstanceId instance = view.root().get_instance_by_name(schematic, path.substr(0, slash));
                ok(view.update_pin(pin(view.root(), instance, path.substr(slash + 1)), {.net = net}));
            }
            return net;
        }

        // A top port on `net` with an M3 shape centred on `at`.
        le::PhysicalPortId port(const std::string &name, le::NetId net, le::Point at)
        {
            le::WriteView view = session.write("edit");
            ok(view.create_port({.schematic = schematic, .name = name, .direction = le::SignalDirection::INPUT, .net = net}));
            const le::PhysicalPortId id = ok(view.create_physical_port(
                {.layout = layout, .name = name, .net = net, .placement_status = le::PlacementStatus::PLACED, .location = at}));
            shape(view, le::ShapeOwner::physical_port_segment(ok(view.create_physical_port_segment({.physical_port = id}))), "M3", at);
            return id;
        }

        le::PlacementId placement(const std::string &name)
        {
            const le::ReadView view = session.read();
            for (const le::PlacementId id : view.root().get_layout_placements(layout))
                if (view.root().get_placement(id)->name == name)
                    return id;
            return {};
        }

        void change(const std::string &placement_name, const le::PlacementChanges &changes)
        {
            const le::PlacementId id = placement(placement_name);
            ok(session.write("edit").update_placement(id, changes));
        }
        void move(const std::string &name, le::Point to) { change(name, {.location = to}); }
        void unplace(const std::string &name)
        {
            const le::PlacementId id = placement(name);
            ok(session.write("edit").delete_placement(id));
        }

        // A model, in both contexts: the second one's estimates are what
        // updates are compared with.
        void set(const Model &model)
        {
            ok(set_model(ctx, model));
            ok(set_model(fresh, model));
        }

        // The top Layout's die area, which nearby metal is measured over.
        le::ShapeId die(const le::Rect &box)
        {
            le::ShapeData data{.owner = le::ShapeOwner::layout(layout)};
            data.rects = std::vector<le::Rect>{box};
            return ok(session.write("edit").create_shape(std::move(data)));
        }

        // Special wiring in a Layout: a rectangle on a routing layer.
        le::ShapeId strap(le::LayoutId in, const std::string &layer, const le::Rect &box, bool special = true)
        {
            le::WriteView view = session.write("edit");
            le::RouteId route = view.root().get_route_by_name(in, "VDD");
            if (!view.root().get_route(route))
                route = ok(view.create_route({.layout = in, .name = "VDD"}));
            le::ShapeData data{.owner = le::ShapeOwner::route(route), .layer = layers.at(layer), .is_special = special};
            data.rects = std::vector<le::Rect>{box};
            return ok(view.create_shape(std::move(data)));
        }

        // A net's global route, as a router would make it.
        le::GlobalRouteData route_data(const le::Root &root, const le::OccurrenceOf<le::NetId> &net, const RouteShape &shape, le::LayoutId in = {})
        {
            le::ext::GlobalRouteBuilder route;
            const auto layer = [&](int number) { return layers.at("M" + std::to_string(number)); };
            for (const RouteWire &wire : shape.wires)
                route.add_wire(layer(wire.layer), wire.from, wire.to, wire.width);
            for (const RouteVia &via : shape.vias)
                route.add_via(layer(via.lower), layer(via.upper), via.at, via.cuts);
            return ok(route.data(root, in.valid() ? in : layout, net, "router"));
        }
        le::GlobalRouteId route(const le::OccurrenceOf<le::NetId> &net, const RouteShape &shape, le::LayoutId in = {})
        {
            le::WriteView view = session.write("edit");
            return ok(view.create_global_route(route_data(view.root(), net, shape, in)));
        }
        le::GlobalRouteId route(le::NetId net, const RouteShape &shape) { return route(le::OccurrenceOf<le::NetId>{net, {}}, shape); }
        // Gives it other wires and vias.
        static le::GlobalRouteChanges changes_to(const le::GlobalRouteData &data)
        {
            return {.layers = data.layers,
                    .wire_layer = data.wire_layer,
                    .wire_x1 = data.wire_x1,
                    .wire_y1 = data.wire_y1,
                    .wire_x2 = data.wire_x2,
                    .wire_y2 = data.wire_y2,
                    .wire_width = data.wire_width,
                    .via_x = data.via_x,
                    .via_y = data.via_y,
                    .via_from = data.via_from,
                    .via_to = data.via_to,
                    .via_cuts = data.via_cuts};
        }
        void reroute(le::GlobalRouteId id, const RouteShape &shape)
        {
            le::WriteView view = session.write("edit");
            ok(view.update_global_route(id, changes_to(route_data(view.root(), view.root().get_global_route(id)->net, shape))));
        }

        // A rule that gives some layers a width, in dbu.
        le::NonDefaultRuleId rule(const std::string &name, const std::vector<std::pair<int, std::int64_t>> &widths)
        {
            le::WriteView view = session.write("edit");
            const le::NonDefaultRuleId id = ok(view.create_non_default_rule({.technology = technology, .name = name}));
            for (const auto &[layer, width] : widths)
                ok(view.create_non_default_rule_layer({.non_default_rule = id, .layer_name = "M" + std::to_string(layer), .width = width}));
            return id;
        }

        // rcx's network of a net of the top, at the only corner.
        std::optional<le::NetParasiticsData> network(le::NetId net, const le::Occurrence &occurrence = {})
        {
            const le::ReadView view = session.read();
            std::optional<le::NetParasiticsData> found;
            for (const le::RcCornerId corner : view.root().get_rc_corner_ids())
                for (const le::NetParasiticsId id : view.root().get_rc_corner_net_parasitics(corner))
                {
                    const le::NetParasiticsData &data = *view.root().get_net_parasitics(id);
                    if (data.net != le::OccurrenceOf<le::NetId>{net, occurrence})
                        continue;
                    EXPECT_FALSE(found) << "two networks for one net";
                    EXPECT_EQ(le::edit::check_net_parasitics(view.root(), data), std::nullopt);
                    found = data;
                }
            return found;
        }

        static double farads(const le::NetParasiticsData &network)
        {
            double total = 0.0;
            for (const double value : network.cap_farads)
                total += value;
            return total;
        }

        double ohms(le::NetId net)
        {
            const auto data = network(net);
            double total = 0.0;
            for (const double value : data ? std::vector<double>(data->res_ohms.begin(), data->res_ohms.end()) : std::vector<double>{-1.0})
                total += value;
            return total;
        }

        // The length of its wires, from its capacitance.
        double wire_um(le::NetId net)
        {
            const auto data = network(net);
            return data ? farads(*data) / kFaradsPerUm : -1.0;
        }

        // Updates, then estimates again from a context that has nothing saved,
        // which must find nothing to change.
        Report update(const Options &options = {})
        {
            const std::vector<Report> reports = ok(rcx::update(ctx));
            EXPECT_EQ(reports.size(), 1u);
            expect_right(options);
            return reports.front();
        }

        void expect_right(const Options &options = {})
        {
            const Report again = ok(rcx::estimate(fresh, options));
            EXPECT_TRUE(again.full);
            EXPECT_EQ(again.created + again.updated + again.replaced + again.deleted, 0u)
                << again.created << " made, " << again.updated << " changed, " << again.replaced << " replaced, " << again.deleted << " deleted";
        }
    };
}
