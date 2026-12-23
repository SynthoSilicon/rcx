// That an update gives what estimating everything again would: after a change
// to each thing it depends on, alone, and after many random ones.

#include "chip.hpp"

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <random>

using namespace rcx;
using namespace rcx::test;

namespace
{
    // a drives b and c with `ab`; b drives d with `bd`; port `in` drives a. All
    // in a row, 10 um apart: `ab` is 19 um long and `bd` 19 um.
    struct Row : Chip
    {
        le::NetId in, ab, bd;
        le::InstanceId a, b, c, d;
        le::PhysicalPortId in_port;

        Row()
        {
            a = add("a", inv, {0, 0});
            b = add("b", inv, {10000, 0});
            c = add("c", inv, {20000, 0});
            d = add("d", inv, {30000, 0});
            in = connect("in", {"a/A"});
            ab = connect("ab", {"a/Y", "b/A", "c/A"});
            bd = connect("bd", {"b/Y", "d/A"});
            in_port = port("in", in, {500, 5000});
            ok(estimate(ctx, {}));
            EXPECT_NEAR(wire_um(in), 4.0, 1e-9);
            EXPECT_NEAR(wire_um(ab), 19.0, 1e-9);
            EXPECT_NEAR(wire_um(bd), 19.0, 1e-9);
        }

        le::ShapeId pin_shape(const le::Root &root, le::DesignId cell, const std::string &name) const
        {
            const le::TerminalId terminal = root.get_terminal_by_name(root.get_design_abstract(cell), name);
            return root.get_terminal_port_shapes(root.get_terminal_ports(terminal).front()).front();
        }

        std::vector<le::Rect> square(le::Point at) const { return {{{at.x - 100, at.y - 100}, {at.x + 100, at.y + 100}}}; }
    };
}

// The Placements.

TEST(Update, ACellMoves)
{
    Row row;
    row.move("d", {40000, 0});
    const Report report = row.update();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.nets, 1u);
    EXPECT_EQ(report.updated, 1u);
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
    EXPECT_NEAR(row.wire_um(row.ab), 19.0, 1e-9);
}

TEST(Update, ACellTurns)
{
    Row row;
    row.change("d", {.orientation = le::Orientation::FN});
    EXPECT_FALSE(row.update().full);
    EXPECT_NEAR(row.wire_um(row.bd), 20.0, 1e-9); // d/A now at (31.5, 1)
}

TEST(Update, ACellIsUnplacedAndPlaced)
{
    Row row;
    row.change("d", {.placement_status = le::PlacementStatus::UNPLACED});
    EXPECT_EQ(row.update().deleted, 1u);
    EXPECT_FALSE(row.network(row.bd));
    row.change("d", {.placement_status = le::PlacementStatus::FIXED});
    EXPECT_EQ(row.update().created, 1u);
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
}

TEST(Update, APlacementIsDeletedAndMade)
{
    Row row;
    row.unplace("d");
    EXPECT_FALSE(row.update().full);
    EXPECT_FALSE(row.network(row.bd));
    {
        le::WriteView view = row.session.write("edit");
        row.place(view, row.layout, "d", row.inv, row.d, {32000, 0});
    }
    EXPECT_FALSE(row.update().full);
    EXPECT_NEAR(row.wire_um(row.bd), 21.0, 1e-9);
}

TEST(Update, APlacementsInstanceChanges)
{
    Row row;
    const le::PlacementId placement = row.placement("d");
    ok(row.session.write("edit").update_placement(placement, {.instance = le::InstanceId{}}));
    row.update();
    EXPECT_FALSE(row.network(row.bd));
    ok(row.session.write("edit").update_placement(placement, {.instance = row.d}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
}

TEST(Update, AnInstanceHasTwoPlacements)
{
    // The one with its name is its own, else the oldest.
    Row row;
    row.change("d", {.name = "x"});
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
    {
        le::WriteView view = row.session.write("edit");
        row.place(view, row.layout, "y", row.inv, row.d, {40000, 0});
    }
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
    row.change("y", {.name = "d"});
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
    row.unplace("x");
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
    ok(row.session.write().undo());
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
    ok(row.session.write("edit").update_instance(row.d, {.name = "x"}));
    EXPECT_FALSE(row.update().full);
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
    ok(row.session.write().undo());
    row.unplace("d");
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
}

TEST(Update, ManyPlacementsAreMadeAtOnce)
{
    // The change log has one entry for all of them, which names none.
    Row row;
    row.unplace("d");
    row.update();
    EXPECT_FALSE(row.network(row.bd));
    ok(row.session.write("edit").create_placement_batch({{.layout = row.layout,
                                                          .name = "d",
                                                          .reference_design = row.inv,
                                                          .instance = row.d,
                                                          .placement_status = le::PlacementStatus::PLACED,
                                                          .location = le::Point{40000, 0}}}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
}

// The netlist.

TEST(Update, ACellIsSwapped)
{
    Row row;
    {
        le::WriteView view = row.session.write("edit");
        ok(view.update_instance(row.d, {.reference_design = row.buf}));
        ok(view.update_placement(view.root().get_instance_placements(row.d).front(), {.reference_design = row.buf}));
    }
    const Report report = row.update();
    EXPECT_FALSE(report.full);
    EXPECT_NEAR(row.wire_um(row.bd), 19.1, 1e-9); // (11.5, 1) to (30.3, 0.7)
}

TEST(Update, APinIsReconnected)
{
    Row row;
    const le::PinId pin = row.pin(row.session.read().root(), row.d, "A");
    ok(row.session.write("edit").update_pin(pin, {.net = row.ab}));
    const Report report = row.update();
    EXPECT_FALSE(report.full);
    EXPECT_FALSE(row.network(row.bd)); // one pin
    EXPECT_NEAR(row.wire_um(row.ab), 29.0, 1e-9);
    EXPECT_EQ(row.network(row.ab)->node_pins.size(), 4u);
}

TEST(Update, ACellIsAddedAndRemoved)
{
    Row row;
    const le::InstanceId e = row.add("e", row.inv, {50000, 0});
    {
        const auto id = row.pin(row.session.read().root(), e, "A");
        ok(row.session.write("edit").update_pin(id, {.net = row.bd}));
    }
    EXPECT_FALSE(row.update().full);
    EXPECT_NEAR(row.wire_um(row.bd), 39.0, 1e-9);
    ok(row.session.write("edit").delete_instance(e));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
}

TEST(Update, ANetIsAddedAndRemoved)
{
    Row row;
    const le::NetId net = row.connect("cd", {"c/Y", "d/Y"});
    EXPECT_EQ(row.update().created, 1u);
    EXPECT_NEAR(row.wire_um(net), 10.0, 1e-9);
    ok(row.session.write("edit").delete_net(net));
    row.update();
    const le::ReadView view = row.session.read();
    EXPECT_EQ(view.root().get_rc_corner_net_parasitics(view.root().get_rc_corner_ids().front()).size(), 3u);
}

TEST(Update, ANetBecomesASupply)
{
    Row row;
    ok(row.session.write("edit").update_net(row.bd, {.use = le::SignalUse::GROUND}));
    EXPECT_FALSE(row.update().full);
    EXPECT_FALSE(row.network(row.bd));
    ok(row.session.write("edit").update_net(row.bd, {.use = le::SignalUse::SIGNAL}));
    row.update();
    EXPECT_TRUE(row.network(row.bd));
}

TEST(Update, APinIsRenamed)
{
    // The name finds its shape: Y's is at (1.5, 1), and Z has none, so it's at
    // the middle of the cell, (1, 1).
    Row row;
    const le::PinId pin = row.pin(row.session.read().root(), row.b, "Y");
    ok(row.session.write("edit").update_pin(pin, {.name = "Z"}));
    EXPECT_FALSE(row.update().full);
    EXPECT_NEAR(row.wire_um(row.bd), 19.5, 1e-9);
}

// The cells.

TEST(Update, ACellsPinShapeMoves)
{
    Row row;
    const le::ShapeId shape = row.pin_shape(row.session.read().root(), row.inv, "A");
    ok(row.session.write("edit").update_shape(shape, {.rects = row.square({700, 1000})}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.2, 1e-9);
    ok(row.session.write("edit").update_shape(shape, {.layer = row.layers["M2"]}));
    row.update();
    ok(row.session.write("edit").delete_shape(shape));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.5, 1e-9); // the middle of d
}

TEST(Update, ManyShapesAreMadeAtOnce)
{
    Row row;
    {
        le::WriteView view = row.session.write("edit");
        const le::TerminalPortId port = view.root().get_terminal_ports(view.root().get_terminal_by_name(view.root().get_design_abstract(row.inv), "A")).front();
        // Another square, so that the middle of them is at 0.6.
        ok(view.create_shape_batch({{.owner = le::ShapeOwner::terminal_port(port), .layer = row.layers["M1"], .rects = row.square({700, 1000})}}));
    }
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.1, 1e-9);
}

TEST(Update, ACellsBoundaryChanges)
{
    // The box of a cell with no SIZE, mirrored to see where it ends.
    Row row;
    le::ShapeId boundary;
    {
        le::WriteView view = row.session.write("edit");
        const le::AbstractId abstract = view.root().get_design_abstract(row.inv);
        ok(view.update_abstract(abstract, {.clear_size = true}));
        le::ShapeData shape{.owner = le::ShapeOwner::abstract(abstract)};
        shape.rects = std::vector<le::Rect>{{{0, 0}, {2000, 2000}}};
        boundary = ok(view.create_shape(std::move(shape)));
        ok(view.update_placement(view.root().get_instance_placements(row.d).front(), {.orientation = le::Orientation::FN}));
    }
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 20.0, 1e-9);
    ok(row.session.write("edit").update_shape(boundary, {.rects = std::vector<le::Rect>{{{0, 0}, {3000, 2000}}}}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 21.0, 1e-9);
}

TEST(Update, ACellIsDeletedWhereItIsPlaced)
{
    // With and without an Abstract: its Placements are left with no cell.
    for (const bool abstract : {true, false})
    {
        Row row;
        le::DesignId bare;
        {
            le::WriteView view = row.session.write("edit");
            bare = ok(view.create_design({.library = row.library, .name = "BARE"}));
            if (abstract)
                ok(view.create_abstract({.design = bare, .size = le::Point{2000, 2000}}));
            const auto placement = view.root().get_instance_placements(row.d).front();
            ok(view.update_placement(placement, {.reference_design = bare}));
        }
        row.update();
        const auto deleted = row.session.write("edit").delete_design(bare);
        if (deleted)
            row.update();
    }
}

TEST(Update, ACellsTerminalOrPortChanges)
{
    Row row;
    const le::AbstractId abstract = row.session.read().root().get_design_abstract(row.inv);
    const le::TerminalId terminal = row.session.read().root().get_terminal_by_name(abstract, "A");
    ok(row.session.write("edit").update_terminal(terminal, {.name = "B"}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.5, 1e-9);
    ok(row.session.write("edit").update_terminal(terminal, {.name = "A"}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
    {
        const auto id = row.session.read().root().get_terminal_ports(terminal).front();
        ok(row.session.write("edit").delete_terminal_port(id));
    }
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.5, 1e-9);
}

TEST(Update, ACellsSizeOrOriginChanges)
{
    Row row;
    row.change("d", {.orientation = le::Orientation::FN});
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 20.0, 1e-9);
    const le::AbstractId abstract = row.session.read().root().get_design_abstract(row.inv);
    ok(row.session.write("edit").update_abstract(abstract, {.size = {{3000, 2000}}}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 21.0, 1e-9);
    ok(row.session.write("edit").update_abstract(abstract, {.origin = {{100, 0}}}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 20.8, 1e-9); // b's pin right by 0.1, d's left by 0.1
}

// The top ports.

TEST(Update, APortMoves)
{
    Row row;
    const auto segment = [&] { return row.session.read().root().get_physical_port_segments(row.in_port).front(); };
    const le::PhysicalPortSegmentId first = segment();
    const le::ShapeId shape = row.session.read().root().get_physical_port_segment_shapes(first).front();
    ok(row.session.write("edit").update_shape(shape, {.rects = row.square({500, 8000})}));
    EXPECT_FALSE(row.update().full);
    EXPECT_NEAR(row.wire_um(row.in), 7.0, 1e-9);
    ok(row.session.write("edit").update_physical_port(row.in_port, {.placement_status = le::PlacementStatus::UNPLACED}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.in), 0.0, 1e-9); // on the pin
    {
        const auto id = segment();
        ok(row.session.write("edit").update_physical_port_segment(id, {.placement_status = le::PlacementStatus::PLACED, .location = {{500, 8000}}}));
    }
    row.update();
    EXPECT_NEAR(row.wire_um(row.in), 7.0, 1e-9);
    ok(row.session.write("edit").delete_physical_port(row.in_port));
    row.update();
    EXPECT_NEAR(row.wire_um(row.in), 0.0, 1e-9);
}

TEST(Update, APortIsRenamedOrReconnected)
{
    Row row;
    const le::PortId port = row.session.read().root().get_schematic_ports(row.schematic).front();
    // Still found, by its net.
    ok(row.session.write("edit").update_port(port, {.name = "other"}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.in), 4.0, 1e-9);
    ok(row.session.write("edit").update_physical_port(row.in_port, {.net = le::NetId{}}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.in), 0.0, 1e-9);
    ok(row.session.write("edit").update_port(port, {.name = "in"}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.in), 4.0, 1e-9);
    ok(row.session.write("edit").update_port(port, {.net = row.bd}));
    row.update();
    EXPECT_FALSE(row.network(row.in));
    EXPECT_EQ(row.network(row.bd)->node_ports.size(), 1u);
}

// The Technology, and the options.

TEST(Update, ALayersValuesChange)
{
    Row row;
    const auto ohms = [&] {
        const auto data = row.network(row.bd).value();
        double total = 0.0;
        for (const double value : data.res_ohms)
            total += value;
        return total;
    };
    // 19 um on M5, 1 ohm a micron, and four vias up and four down.
    EXPECT_NEAR(ohms(), 19.0 + 40.0, 1e-9);
    ok(row.session.write("edit").update_layer(row.layers["M5"], {.resistance = 0.2}));
    row.update();
    EXPECT_NEAR(ohms(), 38.0 + 40.0, 1e-9);
    ok(row.session.write("edit").update_layer(row.layers["M5"], {.width = 200}));
    row.update();
    EXPECT_NEAR(ohms(), 19.0 + 40.0, 1e-9);
    ok(row.session.write("edit").update_layer(row.layers["V1"], {.resistance = 6.0}));
    row.update();
    EXPECT_NEAR(ohms(), 19.0 + 42.0, 1e-9);
    EXPECT_NEAR(Chip::farads(row.network(row.bd).value()), 19 * 0.12e-15, 1e-22);
    ok(row.session.write("edit").update_layer(row.layers["M5"], {.edge_cap = 1e-4}));
    row.update();
    EXPECT_NEAR(Chip::farads(row.network(row.bd).value()), 19 * 0.22e-15, 1e-22);
    ok(row.session.write("edit").update_layer(row.layers["M5"], {.capacitance = 0.0}));
    row.update();
    EXPECT_NEAR(Chip::farads(row.network(row.bd).value()), 19 * 0.2e-15, 1e-22);
    ok(row.session.write("edit").update_layer(row.layers["M5"], {.cap_multiplier = 0.5}));
    row.update();
    EXPECT_NEAR(Chip::farads(row.network(row.bd).value()), 19 * 0.1e-15, 1e-22);
    // A direction: M5 pairs with M6 no more, and M3 with M4 is below it.
    ok(row.session.write("edit").update_layer(row.layers["M4"], {.direction = le::RoutingDirection::H}));
    row.update();
}

TEST(Update, UsesTheOptionsTheEstimateWasMadeWith)
{
    Row row;
    const Options options{.min_layer = "M1", .max_layer = "M2"};
    ok(estimate(row.ctx, options));
    row.move("d", {40000, 0});
    EXPECT_EQ(row.update(options).updated, 1u);
}

TEST(Update, AnErrorLeavesTheOldValuesAndAnEstimateToUpdate)
{
    Row row;
    ok(row.session.write("edit").update_layer(row.layers["M5"], {.clear_resistance = true}));
    row.move("d", {40000, 0});
    EXPECT_FALSE(update(row.ctx));
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
    ok(row.session.write("edit").update_layer(row.layers["M5"], {.resistance = 0.1}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
}

// The networks.

TEST(Update, PutsBackANetworkSomethingElseChanged)
{
    Row row;
    const auto bd_network = [&] {
        const le::ReadView view = row.session.read();
        for (const le::NetParasiticsId id : view.root().get_rc_corner_net_parasitics(view.root().get_rc_corner_ids().front()))
            if (view.root().get_net_parasitics(id)->net.id == row.bd)
                return id;
        return le::NetParasiticsId{};
    };
    const le::NetParasiticsData right = row.network(row.bd).value();
    {
        const auto id = bd_network();
        ok(row.session.write("edit").delete_net_parasitics(id));
    }
    EXPECT_EQ(row.update().created, 1u);
    EXPECT_EQ(row.network(row.bd)->res_ohms, right.res_ohms);

    std::vector<double> farads(right.cap_farads.begin(), right.cap_farads.end());
    farads[0] *= 2.0;
    {
        const auto id = bd_network();
        ok(row.session.write("edit").update_net_parasitics(id, {.cap_farads = farads}));
    }
    EXPECT_EQ(row.update().updated, 1u);
    EXPECT_EQ(row.network(row.bd)->cap_farads, right.cap_farads);

    // Now another source's: kept, whatever moves.
    {
        const auto id = bd_network();
        ok(row.session.write("edit").update_net_parasitics(id, {.source = "spef", .cap_farads = farads}));
    }
    row.move("d", {40000, 0});
    const Report report = row.update();
    EXPECT_EQ(report.kept, 1u);
    EXPECT_EQ(row.network(row.bd)->cap_farads, farads);
    {
        const auto id = bd_network();
        ok(row.session.write("edit").delete_net_parasitics(id));
    }
    EXPECT_EQ(row.update().created, 1u);
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
}

TEST(Update, AnotherSourceTakesOverANetItEstimated)
{
    // A second network for the net, as a reader that doesn't look would make:
    // rcx's goes.
    Row row;
    {
        le::WriteView view = row.session.write("edit");
        le::NetParasiticsData data = *view.root().get_net_parasitics(view.root().get_rc_corner_net_parasitics(view.root().get_rc_corner_ids().front()).back());
        ASSERT_EQ(data.net.id, row.bd);
        data.source = "spef";
        ok(view.create_net_parasitics(std::move(data)));
    }
    ok(update(row.ctx));
    row.expect_right();
    EXPECT_EQ(row.network(row.bd)->source, "spef");
}

TEST(Update, ManyNetworksAreMadeAtOnce)
{
    Row row;
    {
        le::WriteView view = row.session.write("edit");
        std::vector<le::NetParasiticsData> all;
        for (const le::NetParasiticsId id : view.root().get_rc_corner_net_parasitics(view.root().get_rc_corner_ids().front()))
        {
            all.push_back(*view.root().get_net_parasitics(id));
            all.back().source = "spef";
        }
        ok(view.create_net_parasitics_batch(std::move(all)));
    }
    const Report report = row.update();
    EXPECT_EQ(report.kept, 3u);
    EXPECT_EQ(report.deleted, 3u);
}

TEST(Update, ManyNetworksAreDeletedAtOnce)
{
    Row row;
    {
        le::WriteView view = row.session.write("edit");
        ok(view.delete_net_parasitics_batch(view.root().get_rc_corner_net_parasitics(view.root().get_rc_corner_ids().front())));
    }
    EXPECT_EQ(row.update().created, 3u);
}

TEST(Update, AnotherSourcesNetworkComesBeforeRcxsGoes)
{
    Row row;
    {
        le::WriteView view = row.session.write("edit");
        const le::NetParasiticsId have = view.root().get_rc_corner_net_parasitics(view.root().get_rc_corner_ids().front()).back();
        le::NetParasiticsData data = *view.root().get_net_parasitics(have);
        ASSERT_EQ(data.net.id, row.bd);
        data.source = "spef";
        ok(view.create_net_parasitics(std::move(data)));
        ok(view.delete_net_parasitics(have));
    }
    EXPECT_EQ(row.update().kept, 1u);
    EXPECT_EQ(row.network(row.bd)->source, "spef");
}

TEST(Update, ItsCornerIsDeletedAndComesBack)
{
    Row row;
    const le::RcCornerId corner = row.session.read().root().get_rc_corner_ids().front();
    ok(row.session.write("edit").delete_rc_corner(corner));
    EXPECT_FALSE(update(row.ctx));
    EXPECT_TRUE(ok(row.session.write().undo()));
    row.move("d", {40000, 0});
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
}

TEST(Update, ANewLayoutOfTheDesign)
{
    Row row;
    {
        le::WriteView view = row.session.write("edit");
        ok(view.delete_layout(row.layout));
        row.layout = ok(view.create_layout({.design = row.top}));
        ok(view.open_layout(row.top));
    }
    // Nothing is placed.
    const Report report = row.update();
    EXPECT_EQ(report.unplaced, 3u);
    EXPECT_EQ(report.deleted, 3u);
}

// Several estimates.

TEST(Update, EveryCornerInOneUndoStep)
{
    Row row;
    ok(estimate(row.ctx, {.corner = "low", .min_layer = "M1", .max_layer = "M2"}));
    row.move("d", {40000, 0});
    const std::vector<Report> reports = ok(update(row.ctx));
    ASSERT_EQ(reports.size(), 2u);
    for (const Report &report : reports)
        EXPECT_EQ(report.updated, 1u) << report.corner_name;
    EXPECT_TRUE(ok(row.session.write().undo())); // both
    EXPECT_TRUE(ok(row.session.write().undo())); // the move
    for (const Report &report : ok(update(row.ctx)))
        EXPECT_EQ(report.updated + report.created + report.deleted, 0u) << report.corner_name;
}

TEST(Update, AFailedCornerRollsBackTheOthers)
{
    Row row;
    ok(estimate(row.ctx, {.corner = "top", .min_layer = "M7", .max_layer = "M8"}));
    row.move("d", {40000, 0});
    ok(row.session.write("edit").update_layer(row.layers["M8"], {.clear_resistance = true}));
    EXPECT_FALSE(update(row.ctx));
    ok(row.session.write("edit").update_layer(row.layers["M8"], {.resistance = 0.05}));
    for (const Report &report : ok(update(row.ctx)))
        EXPECT_EQ(report.updated, 1u) << report.corner_name;
    row.expect_right({.corner = "rcx"});
    row.expect_right({.corner = "top", .min_layer = "M7", .max_layer = "M8"});
}

TEST(Update, TwoDesignsAtOneCorner)
{
    Row row;
    le::DesignId other;
    {
        le::WriteView view = row.session.write("edit");
        other = ok(view.create_design({.library = row.library, .name = "other"}));
        const le::SchematicId schematic = ok(view.create_schematic({.design = other}));
        const le::LayoutId layout = ok(view.create_layout({.design = other}));
        const le::InstanceId x = row.instance(view, schematic, "x", row.inv), y = row.instance(view, schematic, "y", row.inv);
        const le::NetId net = ok(view.create_net({.schematic = schematic, .name = "xy"}));
        ok(view.update_pin(row.pin(view.root(), x, "Y"), {.net = net}));
        ok(view.update_pin(row.pin(view.root(), y, "A"), {.net = net}));
        row.place(view, layout, "x", row.inv, x, {0, 0});
        row.place(view, layout, "y", row.inv, y, {5000, 0});
    }
    EXPECT_EQ(ok(estimate(row.ctx, {}, other)).created, 1u);
    EXPECT_EQ(ok(estimate(row.ctx, {})).deleted, 0u); // not the other's
    row.move("d", {40000, 0});
    std::size_t updated = 0;
    for (const Report &report : ok(update(row.ctx)))
        updated += report.updated;
    EXPECT_EQ(updated, 1u);
    // One is deleted: the other goes on.
    ok(row.session.write("edit").delete_design(other));
    row.move("d", {30000, 0});
    EXPECT_EQ(ok(update(row.ctx)).size(), 1u);
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
}

// Undo, and other ways the database moves on.

TEST(Update, AfterUndoAndRedo)
{
    Row row;
    row.move("d", {40000, 0});
    EXPECT_TRUE(ok(row.session.write().undo()));
    EXPECT_EQ(row.update().updated, 0u);
    EXPECT_TRUE(ok(row.session.write().redo()));
    EXPECT_EQ(row.update().updated, 1u);
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
    EXPECT_TRUE(ok(row.session.write().undo())); // the update: the RC is 19 um's, the cell at 40
    EXPECT_NEAR(row.wire_um(row.bd), 19.0, 1e-9);
    EXPECT_EQ(row.update().updated, 1u);
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
}

TEST(Update, AnUpdateWithNothingToDoIsNoUndoStep)
{
    Row row;
    row.move("d", {40000, 0});
    row.move("d", {30000, 0});
    EXPECT_EQ(row.update().updated, 0u);
    EXPECT_TRUE(ok(row.session.write().undo()));
    const le::PlacementId d = row.placement("d");
    EXPECT_EQ(row.session.read().root().get_placement(d)->location, (le::Point{40000, 0}));
}

TEST(Update, AfterTheEstimateIsUndone)
{
    // Its RcCorner is gone too, until redo.
    Row row;
    EXPECT_TRUE(ok(row.session.write().undo()));
    EXPECT_FALSE(update(row.ctx));
    EXPECT_TRUE(ok(row.session.write().redo()));
    row.move("d", {40000, 0});
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
}

TEST(Update, MoreChangesThanTheLogHolds)
{
    Row row;
    row.move("d", {40000, 0});
    // A few at a time, which the connectivity keeps up with.
    for (int i = 0; i < 70; ++i)
    {
        le::WriteView view = row.session.write("many");
        for (int j = 0; j < 1000; ++j)
            ok(view.update_design(row.inv, {.name = j % 2 ? "INV" : "INVX"}));
    }
    const Report report = row.update();
    EXPECT_TRUE(report.full);
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
}

TEST(Update, MoreNetlistChangesThanTheConnectivityKeeps)
{
    // Fewer changes than the change log holds, each to several nets and pins.
    Row row;
    const auto [d, y] = [&] {
        const le::ReadView view = row.session.read();
        return std::pair(row.pin(view.root(), row.d, "A"), row.pin(view.root(), row.d, "Y"));
    }();
    ok(row.session.write("edit").update_pin(d, {.net = row.ab}));
    const std::uint64_t before = row.session.read().root().change_log().end_sequence();
    for (int i = 0; i < 300; ++i)
        for (int j = 0; j < 100; ++j)
            ok(row.session.write("many").update_pin(y, {.net = j % 2 ? row.bd : le::NetId{}}));
    EXPECT_TRUE(row.session.read().root().change_log().covers(before));
    ok(row.session.write("edit").update_pin(y, {.net = le::NetId{}}));
    row.update();
    EXPECT_FALSE(row.network(row.bd));
    EXPECT_NEAR(row.wire_um(row.ab), 29.0, 1e-9);
}

TEST(Update, TheConnectivityIsRebuilt)
{
    // Layout Engine keeps four designs' connectivity. One made again starts
    // its versions again and numbers its nets afresh.
    Row row;
    ok(row.session.write("edit").delete_net(row.in)); // leaves a hole in the numbers
    for (int i = 0; i < 5; ++i)
    {
        le::WriteView view = row.session.write("edit");
        const le::DesignId design = ok(view.create_design({.library = row.library, .name = "other" + std::to_string(i)}));
        ok(view.create_schematic({.design = design}));
        ok(view.connectivity(design));
    }
    row.move("d", {40000, 0});
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 29.0, 1e-9);
    EXPECT_NEAR(row.wire_um(row.ab), 19.0, 1e-9);
}

TEST(Update, AnotherDatabaseReadInItsPlace)
{
    // read_db takes only an empty database, and makes new objects with the ids
    // others had. Parasitics and their corners aren't saved in one.
    Row row;
    const std::string path = testing::TempDir() + "rcx_update_" + std::to_string(::getpid()) + ".led";
    ok(row.session.write().write_db(path));
    {
        le::WriteView view = row.session.write("edit");
        ok(view.delete_schematic(row.schematic));
        ok(view.delete_layout(row.layout));
        for (const le::DesignId cell : {row.inv, row.buf})
            ok(view.delete_abstract(view.root().get_design_abstract(cell)));
        ok(view.delete_library(row.library));
        ok(view.delete_technology(row.technology));
        ok(view.delete_rc_corner(view.root().get_rc_corner_ids().front()));
        ok(view.read_db(path));
    }
    std::remove(path.c_str());
    EXPECT_FALSE(update(row.ctx));
    // A corner that has the id of the one it estimated at isn't it.
    ok(row.session.write("edit").create_rc_corner({.name = "signoff"}));
    EXPECT_FALSE(update(row.ctx));

    ok(row.session.write().open_layout(row.top));
    EXPECT_EQ(ok(estimate(row.ctx, {})).created, 3u);
    row.move("d", {40000, 0});
    const Report report = row.update();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.updated, 1u);
}

TEST(Update, ItsCornerIsRenamed)
{
    Row row;
    {
        const auto id = row.session.read().root().get_rc_corner_ids().front();
        ok(row.session.write("edit").update_rc_corner(id, {.name = "typical"}));
    }
    row.move("d", {40000, 0});
    const Report report = row.update();
    EXPECT_EQ(report.corner_name, "typical");
    EXPECT_EQ(report.updated, 1u);
}

// Everything at once.

TEST(Update, RandomEditsEqualEstimatingAgain)
{
    for (unsigned seed = 0; seed < 40; ++seed)
    {
        SCOPED_TRACE("seed " + std::to_string(seed));
        std::mt19937 random(seed);
        const auto below = [&](std::size_t n) { return std::size_t(random() % n); };
        Chip chip;
        std::vector<le::InstanceId> cells;
        std::vector<le::NetId> nets;
        int names = 0;
        const auto place = [&] { return le::Point{std::int64_t(below(300)) * 1000, std::int64_t(below(300)) * 1000}; };
        const auto add_cell = [&] { cells.push_back(chip.add("c" + std::to_string(names++), below(2) ? chip.inv : chip.buf, place())); };
        const auto add_net = [&] { nets.push_back(ok(chip.session.write("edit").create_net({.schematic = chip.schematic, .name = "n" + std::to_string(names++)}))); };
        const auto reconnect = [&] {
            const std::vector<le::PinId> pins = chip.session.read().root().get_instance_pins(cells[below(cells.size())]);
            ok(chip.session.write("edit").update_pin(pins[below(pins.size())], {.net = nets[below(nets.size())]}));
        };
        const auto placement_of = [&](le::InstanceId cell) {
            const auto placements = chip.session.read().root().get_instance_placements(cell);
            return placements.empty() ? le::PlacementId{} : placements.front();
        };
        for (int i = 0; i < 30; ++i)
            add_cell();
        for (int i = 0; i < 15; ++i)
            add_net();
        for (int i = 0; i < 60; ++i)
            reconnect();
        for (int i = 0; i < 3; ++i)
            chip.port("p" + std::to_string(i), nets[below(nets.size())], place());
        ok(estimate(chip.ctx, {}));

        std::size_t partial = 0;
        for (int round = 0; round < 60; ++round)
        {
            for (std::size_t edits = 1 + below(4); edits > 0; --edits)
            {
                const std::size_t cell = below(cells.size());
                switch (below(12))
                {
                case 0: add_cell(); break;
                case 1: add_net(); break;
                case 2:
                    if (cells.size() > 5)
                    {
                        ok(chip.session.write("edit").delete_instance(cells[cell]));
                        cells.erase(cells.begin() + std::ptrdiff_t(cell));
                    }
                    break;
                case 3:
                    if (nets.size() > 5)
                    {
                        const std::size_t net = below(nets.size());
                        ok(chip.session.write("edit").delete_net(nets[net]));
                        nets.erase(nets.begin() + std::ptrdiff_t(net));
                    }
                    break;
                case 4:
                    for (std::size_t undone = 1 + below(3); undone > 0; --undone)
                    {
                        EXPECT_TRUE(ok(chip.session.write().undo()));
                        if (chip.session.read().root().get_rc_corner_ids().empty()) // the estimate
                        {
                            EXPECT_TRUE(ok(chip.session.write().redo()));
                            break;
                        }
                    }
                    if (below(3) == 0)
                        ok(chip.session.write().redo());
                    // What's alive may have changed.
                    cells = chip.session.read().root().get_schematic_instances(chip.schematic);
                    nets = chip.session.read().root().get_schematic_nets(chip.schematic);
                    break;
                case 5:
                    if (const le::PlacementId id = placement_of(cells[cell]); id.valid())
                        ok(chip.session.write("edit").update_placement(
                            id, {.placement_status = below(2) ? le::PlacementStatus::PLACED : le::PlacementStatus::UNPLACED}));
                    break;
                case 6:
                    if (const le::PlacementId id = placement_of(cells[cell]); id.valid())
                        ok(chip.session.write("edit").update_placement(id, {.orientation = le::Orientation(below(8))}));
                    break;
                case 7:
                case 8: reconnect(); break;
                default:
                    if (const le::PlacementId id = placement_of(cells[cell]); id.valid())
                        ok(chip.session.write("edit").update_placement(id, {.location = place()}));
                }
            }
            partial += !ok(update(chip.ctx)).front().full;
            chip.expect_right();
            if (testing::Test::HasFailure())
                return;
        }
        EXPECT_GT(partial, 30u);
    }
}
