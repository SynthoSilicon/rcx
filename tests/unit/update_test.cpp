// That an update gives what estimating everything again would: after a change
// to each thing it depends on, alone, and after many random ones.

#include "chip.hpp"

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <random>
#include <thread>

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

TEST(Update, TheDieAreaOfACellWithNoAbstractChanges)
{
    // Its box is its own Layout's, and its pins are at the middle of it.
    Row row;
    le::ShapeId die;
    {
        le::WriteView view = row.session.write("edit");
        const le::DesignId drawn = ok(view.create_design({.library = row.library, .name = "DRAWN"}));
        le::ShapeData shape{.owner = le::ShapeOwner::layout(ok(view.create_layout({.design = drawn})))};
        shape.rects = std::vector<le::Rect>{{{0, 0}, {2000, 2000}}};
        die = ok(view.create_shape(std::move(shape)));
        ok(view.update_placement(view.root().get_instance_placements(row.d).front(), {.reference_design = drawn}));
    }
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 19.5, 1e-9);
    ok(row.session.write("edit").update_shape(die, {.rects = std::vector<le::Rect>{{{0, 0}, {4000, 2000}}}}));
    row.update();
    EXPECT_NEAR(row.wire_um(row.bd), 20.5, 1e-9);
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

    // Every field: parts are what a SPEF reader joins from several files.
    {
        const auto id = bd_network();
        const le::NetParasiticsData &have = right;
        const unsigned nodes = unsigned(have.node_count), resistors = unsigned(have.res_ohms.size()), caps = unsigned(have.cap_farads.size());
        ok(row.session.write("edit").update_net_parasitics(id, {.part_instances = std::vector<le::OccurrenceOf<le::InstanceId>>{{row.a, {}}},
                                                                .part_sources = std::vector<std::string>{"spef:part"},
                                                                .part_node_start = std::vector<unsigned>{0, nodes},
                                                                .part_res_start = std::vector<unsigned>{0, resistors},
                                                                .part_cap_start = std::vector<unsigned>{0, caps},
                                                                .part_cc_start = std::vector<unsigned>{0, 0}}));
    }
    EXPECT_EQ(row.update().updated, 1u);
    EXPECT_TRUE(row.network(row.bd)->part_instances.empty());
    EXPECT_TRUE(row.network(row.bd)->part_node_start.empty());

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

namespace
{
    // A design of its own with one net, between two cells.
    le::DesignId pair_of_cells(Row &row, const std::string &name)
    {
        le::WriteView view = row.session.write("edit");
        const le::DesignId other = ok(view.create_design({.library = row.library, .name = name}));
        const le::SchematicId schematic = ok(view.create_schematic({.design = other}));
        const le::LayoutId layout = ok(view.create_layout({.design = other}));
        const le::InstanceId x = row.instance(view, schematic, "x", row.inv), y = row.instance(view, schematic, "y", row.inv);
        const le::NetId net = ok(view.create_net({.schematic = schematic, .name = "xy"}));
        ok(view.update_pin(row.pin(view.root(), x, "Y"), {.net = net}));
        ok(view.update_pin(row.pin(view.root(), y, "A"), {.net = net}));
        row.place(view, layout, "x", row.inv, x, {0, 0});
        row.place(view, layout, "y", row.inv, y, {5000, 0});
        return other;
    }
}

TEST(Update, ACornerIsPlannedAndTheNextFails)
{
    // The first one's plan isn't carried out, and nothing it depends on
    // changes before the next update.
    Row row;
    row.die({{0, 0}, {60000, 60000}});
    row.set(dense_model());
    ok(estimate(row.ctx, {.corner = "second", .model = "dense"}));
    row.move("d", {40000, 0});
    Model model = dense_model();
    model.layers.erase(model.layers.begin() + 1); // M2, which wires go on
    row.set(model);
    EXPECT_FALSE(update(row.ctx));
    row.set(dense_model());
    for (const Report &report : ok(update(row.ctx)))
        EXPECT_EQ(report.updated, 1u) << report.corner_name;
}

TEST(Update, EditsFromAnotherThread)
{
    // Pairs of cells, each moved once while updates run: none is lost when an
    // edit comes between an update's plan and its writing.
    constexpr int kPairs = 400;
    Chip chip;
    std::vector<le::PlacementId> places;
    for (int i = 0; i < kPairs; ++i)
    {
        const std::string name = std::to_string(i);
        chip.add("a" + name, chip.inv, {0, i * 2000});
        chip.add("b" + name, chip.inv, {10000, i * 2000});
        chip.connect("n" + name, {"a" + name + "/Y", "b" + name + "/A"});
        places.push_back(chip.placement("b" + name));
    }
    ok(estimate(chip.ctx, {}));
    std::atomic<bool> done = false;
    std::thread editor([&] {
        for (int i = 0; i < kPairs; ++i)
            ok(chip.session.write("edit").update_placement(places[std::size_t(i)], {.location = le::Point{20000, i * 2000}}));
        done = true;
    });
    while (!done)
        ok(update(chip.ctx));
    editor.join();
    ok(update(chip.ctx));
    chip.expect_right();
}

TEST(Update, ADesignIsDeletedWhileTwoShareItsCorner)
{
    // Its networks are left behind: each of the others finds them.
    Row row;
    const le::DesignId other = pair_of_cells(row, "other"), gone = pair_of_cells(row, "gone");
    ok(estimate(row.ctx, {}, gone));
    ok(estimate(row.ctx, {}, other));
    const auto networks = [&] {
        const le::ReadView view = row.session.read();
        return view.root().get_rc_corner_net_parasitics(view.root().get_rc_corner_ids().front()).size();
    };
    EXPECT_EQ(networks(), 5u);
    ok(row.session.write("edit").delete_design(gone));
    ok(row.session.write("edit").update_layer(row.layers["M3"], {.resistance = 0.7}));
    for (const Report &report : ok(update(row.ctx)))
        EXPECT_TRUE(report.full);
    EXPECT_EQ(networks(), 4u);
}

TEST(Update, TwoDesignsAtOneCorner)
{
    Row row;
    const le::DesignId other = pair_of_cells(row, "other");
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

TEST(Update, MoreNetworksChangeThanTheLogHolds)
{
    // A chain of cells at three corners, whose nets together are more than the
    // log holds, and at one corner another design with one net. Writing them all
    // mustn't make the next update, of one cell's two nets, start again.
    constexpr int kCells = int(le::ChangeLog::kCapacity) * 2 / 5;
    Chip chip;
    std::vector<le::PlacementId> places;
    const auto chain = [&](le::SchematicId schematic, le::LayoutId layout, int cells) {
        le::WriteView view = chip.session.write();
        le::Root &root = view.unrecorded_root();
        le::NetId in = root.create_net({.schematic = schematic, .name = "n"});
        for (int i = 0; i < cells; ++i)
        {
            const std::string name = std::to_string(i);
            const le::InstanceId cell = root.create_instance({.schematic = schematic, .name = "u" + name, .reference_design = chip.inv});
            const le::NetId out = root.create_net({.schematic = schematic, .name = "n" + name});
            root.create_pin({.instance = cell, .name = "A", .net = in});
            root.create_pin({.instance = cell, .name = "Y", .net = out});
            in = out;
            places.push_back(root.create_placement({.layout = layout,
                                                    .name = "u" + name,
                                                    .reference_design = chip.inv,
                                                    .instance = cell,
                                                    .placement_status = le::PlacementStatus::PLACED,
                                                    .location = le::Point{(i % 256) * 2000, (i / 256) * 2000}}));
        }
    };
    chain(chip.schematic, chip.layout, kCells);
    le::DesignId other;
    le::SchematicId schematic;
    le::LayoutId layout;
    {
        le::WriteView view = chip.session.write("edit");
        other = ok(view.create_design({.library = chip.library, .name = "other"}));
        schematic = ok(view.create_schematic({.design = other}));
        layout = ok(view.create_layout({.design = other}));
    }
    chain(schematic, layout, 2);

    constexpr std::size_t kNets = kCells - 1;
    const auto updated = [&](std::size_t Report::*what) {
        std::size_t sum = 0;
        for (const Report &report : ok(update(chip.ctx)))
            sum += report.*what;
        return sum;
    };
    const auto move_one = [&](int cell) {
        ok(chip.session.write("move").update_placement(places[std::size_t(cell)], {.location = le::Point{1000, 1000}}));
        const std::vector<Report> reports = ok(update(chip.ctx));
        ASSERT_EQ(reports.size(), 4u);
        for (const Report &report : reports)
            EXPECT_FALSE(report.full) << report.corner_name;
    };
    Model model = plain_model("m");
    chip.set(model);
    ok(estimate(chip.ctx, {.corner = "a", .model = "m"}, other));
    for (const std::string corner : {"a", "b", "c"})
        EXPECT_EQ(ok(estimate(chip.ctx, {.corner = corner, .model = "m"}, chip.top)).created, kNets);
    move_one(1000);
    for (ModelLayer &layer : model.layers)
        layer.ground_femtofarads *= 2.0;
    chip.set(model);
    EXPECT_EQ(updated(&Report::updated), 3 * kNets + 1);
    move_one(2000);
    // One corner estimated again, and not the others.
    EXPECT_EQ(ok(estimate(chip.ctx, {.corner = "b", .model = "m"}, chip.top)).unchanged, kNets);
    move_one(3000);
    // And deleting them.
    for (const auto status : {le::PlacementStatus::UNPLACED, le::PlacementStatus::PLACED})
    {
        {
            le::WriteView view = chip.session.write("edit");
            for (const le::PlacementId id : places)
                ok(view.update_placement(id, {.placement_status = status}));
        }
        EXPECT_EQ(updated(status == le::PlacementStatus::PLACED ? &Report::created : &Report::deleted), 3 * kNets + 1);
        for (const Report &report : ok(update(chip.ctx)))
            EXPECT_FALSE(report.full) << report.corner_name;
    }
    move_one(4000);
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

// `metal`: with a model whose capacitance depends on nearby metal, on a die
// small enough for the nets to be near each other, and straps. `routes`: with
// global routes, which come and go, and a rule for the widths of their wires.
static void random_edits(bool metal, bool routes)
{
    const Options options{.model = metal ? "dense" : ""};
    const std::int64_t side = metal ? 60 : 300;
    for (unsigned seed = 0; seed < 40; ++seed)
    {
        SCOPED_TRACE("seed " + std::to_string(seed));
        std::mt19937 random(seed);
        const auto below = [&](std::size_t n) { return std::size_t(random() % n); };
        Chip chip;
        std::vector<le::InstanceId> cells;
        std::vector<le::NetId> nets;
        int names = 0;
        if (metal)
        {
            chip.die({{0, 0}, {side * 1000, side * 1000}});
            chip.set(seed % 2 ? far_model() : dense_model());
        }
        std::vector<le::ShapeId> straps;
        const auto place = [&] { return le::Point{std::int64_t(below(std::size_t(side))) * 1000, std::int64_t(below(std::size_t(side))) * 1000}; };
        const auto strap = [&] {
            const le::Point at = place();
            return le::Rect{at, {at.x + std::int64_t(1 + below(20)) * 1000, at.y + std::int64_t(1 + below(20)) * 1000}};
        };
        const auto add_cell = [&] { cells.push_back(chip.add("c" + std::to_string(names++), below(2) ? chip.inv : chip.buf, place())); };
        const auto add_net = [&] { nets.push_back(ok(chip.session.write("edit").create_net({.schematic = chip.schematic, .name = "n" + std::to_string(names++)}))); };
        const auto reconnect = [&] {
            const std::vector<le::PinId> pins = chip.session.read().root().get_instance_pins(cells[below(cells.size())]);
            ok(chip.session.write("edit").update_pin(pins[below(pins.size())], {.net = nets[below(nets.size())]}));
        };
        const le::NonDefaultRuleId rule = chip.rule("wide", {{3, 200}, {5, 300}});
        const auto edit_routes = [&] {
            le::WriteView view = chip.session.write("edit");
            const le::Root &root = view.root();
            const std::vector<le::GlobalRouteId> all = root.get_layout_global_routes(chip.layout);
            const le::NetId net = nets[below(nets.size())];
            const bool free = std::ranges::none_of(all, [&](le::GlobalRouteId id) { return root.get_global_route(id)->net.id == net; });
            const auto made = [&](le::NetId of) { return chip.route_data(root, {of, {}}, random_shape(random, side)); };
            switch (below(8))
            {
            case 0:
            case 1:
            case 2:
                if (free)
                    ok(view.create_global_route(made(net)));
                break;
            case 3:
                if (free)
                    ok(view.create_global_route_batch({made(net)}));
                break;
            case 4:
                if (!all.empty())
                    ok(view.update_global_route(all[below(all.size())], Chip::changes_to(made(net))));
                break;
            case 5:
                if (!all.empty() && free)
                    ok(view.update_global_route(all[below(all.size())], {.net = le::OccurrenceOf<le::NetId>{net, {}}}));
                break;
            case 6:
                if (!all.empty())
                    ok(view.delete_global_route(all[below(all.size())]));
                break;
            case 7:
                if (below(4) == 0)
                    ok(view.update_non_default_rule_layer(root.get_non_default_rule_layers(rule).front(), {.width = 100 * std::int64_t(1 + below(3))}));
                else
                    ok(view.update_net(net, {.non_default_rule = below(2) ? rule : le::NonDefaultRuleId{}}));
            }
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
        ok(estimate(chip.ctx, options));

        std::size_t partial = 0;
        for (int round = 0; round < 60; ++round)
        {
            for (std::size_t edits = 1 + below(4); edits > 0; --edits)
            {
                if (routes && below(2))
                {
                    edit_routes();
                    continue;
                }
                const std::size_t cell = below(cells.size());
                switch (below(metal ? 14 : 12))
                {
                case 12:
                    straps.push_back(chip.strap(chip.layout, "M" + std::to_string(1 + below(6)), strap(), below(4) > 0));
                    break;
                case 13:
                    straps = {};
                    {
                        // One view: in C++23 one made in the loop's head
                        // stays open for all of the loop.
                        const le::ReadView view = chip.session.read();
                        for (const le::ShapeId id : view.root().get_shape_ids())
                            if (view.root().get_shape(id)->route().valid())
                                straps.push_back(id);
                    }
                    if (straps.empty())
                        break;
                    if (const le::ShapeId id = straps[below(straps.size())]; below(2))
                        ok(chip.session.write("edit").delete_shape(id));
                    else
                        ok(chip.session.write("edit").update_shape(id, {.rects = std::vector<le::Rect>{strap()}}));
                    break;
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
            chip.expect_right(options);
            if (testing::Test::HasFailure())
                return;
        }
        EXPECT_GT(partial, routes ? 20u : 30u);
    }
}

TEST(Update, RandomEditsEqualEstimatingAgain) { random_edits(false, false); }
TEST(Update, RandomEditsNearMetalEqualEstimatingAgain) { random_edits(true, false); }
TEST(Update, RandomEditsWithGlobalRoutesEqualEstimatingAgain) { random_edits(false, true); }
TEST(Update, RandomEditsWithGlobalRoutesNearMetalEqualEstimatingAgain) { random_edits(true, true); }

static void random_edits_of_every_kind(bool metal, bool routes)
{
    const Options options{.model = metal ? "dense" : ""};
    // On a design with a block that occurs twice in the top's Layout, one
    // with a Layout of its own that's placed twice, and cells whose box comes
    // from their Abstract's SIZE, its boundary or their Layout. An edit that's
    // refused changes nothing.
    std::size_t partial = 0, errors = 0;
    for (unsigned seed = 0; seed < 60; ++seed)
    {
        SCOPED_TRACE("seed " + std::to_string(seed));
        std::mt19937 random(seed);
        const auto below = [&](std::size_t n) { return std::size_t(random() % n); };
        const auto any = [&](const auto &ids) { return ids[below(ids.size())]; };
        const auto point = [&](std::int64_t um) { return le::Point{std::int64_t(below(std::size_t(um))) * 1000, std::int64_t(below(std::size_t(um))) * 1000}; };
        const auto box = [&] { return std::vector<le::Rect>{{{0, 0}, {std::int64_t(1 + below(5)) * 1000, std::int64_t(1 + below(5)) * 1000}}}; };

        Chip chip;
        if (metal)
        {
            chip.die({{0, 0}, {200000, 200000}});
            chip.set(seed % 2 ? far_model() : dense_model());
        }
        std::vector<le::DesignId> cells{chip.inv, chip.buf}, designs;
        std::vector<le::LayoutId> layouts{chip.layout};
        {
            le::WriteView view = chip.session.write("edit");
            const le::DesignId outlined = chip.cell(view, "OUTLINED", {2000, 2000}, {{"A", {500, 1000}}, {"Y", {1500, 1000}}});
            const le::AbstractId abstract = view.root().get_design_abstract(outlined);
            ok(view.update_abstract(abstract, {.clear_size = true}));
            le::ShapeData outline{.owner = le::ShapeOwner::abstract(abstract)};
            outline.rects = box();
            ok(view.create_shape(std::move(outline)));
            const le::DesignId drawn = ok(view.create_design({.library = chip.library, .name = "DRAWN"}));
            le::ShapeData die{.owner = le::ShapeOwner::layout(ok(view.create_layout({.design = drawn})))};
            die.rects = box();
            ok(view.create_shape(std::move(die)));
            cells.insert(cells.end(), {outlined, drawn});

            const auto block = [&](const std::string &name) {
                const le::DesignId design = ok(view.create_design({.library = chip.library, .name = name}));
                const le::SchematicId inside = ok(view.create_schematic({.design = design}));
                const le::InstanceId i1 = chip.instance(view, inside, "i1", chip.inv), i2 = chip.instance(view, inside, "i2", chip.buf);
                for (const char *port : {"in", "mid", "out"})
                {
                    const le::NetId net = ok(view.create_net({.schematic = inside, .name = port}));
                    if (port != std::string("mid"))
                        ok(view.create_port({.schematic = inside, .name = port, .direction = le::SignalDirection::INOUT, .net = net}));
                }
                const auto join = [&](le::InstanceId instance, const char *pin, const char *net) {
                    ok(view.update_pin(chip.pin(view.root(), instance, pin), {.net = view.root().get_net_by_name(inside, net)}));
                };
                join(i1, "A", "in");
                join(i1, "Y", "mid");
                join(i2, "A", "mid");
                join(i2, "Y", "out");
                return design;
            };
            const le::DesignId soft = block("soft"), hard = block("hard");
            const le::LayoutId inside = ok(view.create_layout({.design = hard}));
            layouts.push_back(inside);
            designs = cells;
            designs.insert(designs.end(), {soft, hard});
            le::ShapeData hard_die{.owner = le::ShapeOwner::layout(inside)};
            hard_die.rects = std::vector<le::Rect>{{{0, 0}, {20000, 20000}}};
            ok(view.create_shape(std::move(hard_die)));
            const auto place_inside = [&](le::DesignId design, le::LayoutId in, const std::string &prefix) {
                for (const le::InstanceId id : view.root().get_schematic_instances(view.root().get_design_schematic(design)))
                {
                    const le::InstanceData data = *view.root().get_instance(id);
                    chip.place(view, in, prefix + data.name, data.reference_design, id, point(20));
                }
            };
            place_inside(hard, inside, "");
            for (const auto &[name, design] : {std::pair{"s1", soft}, {"s2", soft}, {"h1", hard}, {"h2", hard}})
            {
                const le::InstanceId id = ok(view.create_instance({.schematic = chip.schematic, .name = name, .reference_design = design}));
                for (const char *pin : {"in", "out"})
                    ok(view.create_pin({.instance = id, .name = pin}));
                if (design == hard)
                    chip.place(view, chip.layout, name, hard, id, point(200), le::Orientation(below(8)));
                else
                    place_inside(soft, chip.layout, std::string(name) + "/");
            }
        }
        for (int i = 0; i < 6; ++i)
            chip.add("c" + std::to_string(i), any(cells), point(200));
        for (int i = 0; i < 6; ++i)
            ok(chip.session.write("edit").create_net({.schematic = chip.schematic, .name = "n" + std::to_string(i)}));
        const std::vector<le::NetId> top_nets = chip.session.read().root().get_schematic_nets(chip.schematic);
        for (int i = 0; i < 2; ++i)
            chip.port("p" + std::to_string(i), any(top_nets), point(200));
        {
            le::WriteView view = chip.session.write("edit");
            for (const le::InstanceId id : view.root().get_schematic_instances(chip.schematic))
                for (const le::PinId pin : view.root().get_instance_pins(id))
                    ok(view.update_pin(pin, {.net = any(top_nets)}));
        }
        int made = 0;
        // One in the block's Layout, which is placed twice, and one in the top.
        if (metal)
            for (const le::LayoutId in : layouts)
                chip.strap(in, "M4", {{0, 0}, {15000, 5000}});

        // Of any net, by one of its names in the top: two may be for one net.
        const auto edit_routes = [&] {
            le::WriteView view = chip.session.write("edit");
            const le::Root &root = view.root();
            const std::vector<le::GlobalRouteId> all = root.get_layout_global_routes(chip.layout);
            le::OccurrenceOf<le::NetId> net{any(root.get_net_ids()), {}};
            if (root.get_net(net.id)->schematic != chip.schematic)
            {
                std::vector<le::InstanceId> blocks;
                for (const le::InstanceId id : root.get_schematic_instances(chip.schematic))
                    if (root.get_design_schematic(root.get_instance(id)->reference_design) == root.get_net(net.id)->schematic)
                        blocks.push_back(id);
                if (blocks.empty())
                    return;
                net.occurrence = {{any(blocks)}};
            }
            if (all.empty() || below(3) == 0)
                ok(view.create_global_route(chip.route_data(root, net, random_shape(random, 200))));
            else if (below(3) == 0)
                ok(view.update_global_route(any(all), {.net = net}));
            else if (below(3) == 0)
                ok(view.delete_global_route(any(all)));
            else
                ok(view.update_global_route(any(all), Chip::changes_to(chip.route_data(root, net, random_shape(random, 200)))));
        };

        const auto edit = [&] {
            le::WriteView view = chip.session.write("edit");
            const le::Root &root = view.root();
            const std::vector<le::InstanceId> instances = root.get_instance_ids();
            const std::vector<le::PlacementId> placements = root.get_placement_ids();
            const std::vector<le::PinId> pins = root.get_pin_ids();
            const std::vector<le::ShapeId> shapes = root.get_shape_ids();
            const std::vector<le::TerminalId> terminals = root.get_terminal_ids();
            const std::vector<le::NetId> nets = root.get_net_ids();
            const std::vector<le::PhysicalPortId> ports = root.get_physical_port_ids();
            const std::vector<le::PhysicalPortSegmentId> segments = root.get_physical_port_segment_ids();
            const std::vector<le::NetParasiticsId> networks = root.get_net_parasitics_ids();
            const std::string name = std::string(1, "csih"[below(4)]) + std::to_string(below(6));
            const std::string pin_name = below(2) ? "A" : below(2) ? "Y" : "Z";
            const auto net_beside = [&](le::PinId pin) {
                return any(root.get_schematic_nets(root.get_instance(root.get_pin(pin)->instance)->schematic));
            };
            switch (below(27))
            {
            case 0:
            case 1:
            case 2:
                if (!placements.empty())
                    (void)view.update_placement(any(placements), {.location = point(200)});
                break;
            case 3:
                if (!placements.empty())
                    (void)view.update_placement(any(placements), {.orientation = le::Orientation(below(8))});
                break;
            case 4:
                if (!placements.empty())
                    (void)view.update_placement(any(placements), {.placement_status = below(3) ? le::PlacementStatus::PLACED : le::PlacementStatus::UNPLACED});
                break;
            case 5:
                if (!placements.empty())
                    (void)view.update_placement(any(placements), {.name = below(2) ? name : name + "/i" + std::to_string(1 + below(2))});
                break;
            case 6:
                if (!placements.empty())
                    (void)view.update_placement(any(placements), {.reference_design = any(cells)});
                break;
            case 7:
                if (!placements.empty())
                    (void)view.update_placement(any(placements), {.instance = any(instances)});
                break;
            case 8:
                if (!placements.empty())
                    (void)view.delete_placement(any(placements));
                break;
            case 9:
            {
                const le::InstanceId id = any(instances);
                (void)view.create_placement({.layout = any(layouts),
                                             .name = below(2) ? root.get_instance(id)->name : "s1/" + root.get_instance(id)->name,
                                             .reference_design = root.get_instance(id)->reference_design,
                                             .instance = id,
                                             .placement_status = le::PlacementStatus::PLACED,
                                             .location = point(200)});
                break;
            }
            case 10: (void)view.update_instance(any(instances), {.name = name}); break;
            case 11: (void)view.update_instance(any(instances), {.reference_design = any(designs)}); break;
            case 12:
                if (below(3) == 0)
                {
                    (void)view.delete_instance(any(instances));
                    break;
                }
                [[fallthrough]];
            case 26:
            {
                const std::string added = "a" + std::to_string(made++);
                const le::DesignId cell = any(cells);
                const le::InstanceId id = chip.instance(view, chip.schematic, added, cell);
                for (const le::PinId pin : root.get_instance_pins(id))
                    ok(view.update_pin(pin, {.net = net_beside(pin)}));
                chip.place(view, chip.layout, added, cell, id, point(200));
                break;
            }
            case 13:
            case 14:
            case 15:
            {
                const le::PinId pin = any(pins);
                (void)view.update_pin(pin, {.net = net_beside(pin)});
                break;
            }
            case 16: (void)view.update_pin(any(pins), {.name = pin_name}); break;
            case 17: (void)view.update_net(any(nets), {.use = below(4) ? le::SignalUse::SIGNAL : le::SignalUse::POWER}); break;
            case 18: (void)view.update_shape(any(shapes), {.rects = box()}); break;
            case 19: (void)view.update_terminal(any(terminals), {.name = pin_name}); break;
            case 20: (void)view.update_abstract(root.get_design_abstract(any(cells)), {.size = below(3) ? le::Point{3000, 2000} : le::Point{2000, 4000}}); break;
            case 21: (void)view.update_abstract(root.get_design_abstract(any(cells)), {.origin = {{100, 0}}}); break;
            case 22: (void)view.update_physical_port(any(ports), {.net = any(root.get_schematic_nets(chip.schematic))}); break;
            case 23: (void)view.update_physical_port_segment(any(segments), {.placement_status = le::PlacementStatus::UNPLACED}); break;
            case 24: (void)view.update_layer(chip.layers.at("M" + std::to_string(2 + below(4))), {.resistance = 0.1 * double(1 + below(3))}); break;
            case 25:
                if (!networks.empty())
                {
                    if (below(2))
                        (void)view.delete_net_parasitics(any(networks));
                    else
                        (void)view.update_net_parasitics(any(networks), {.source = below(2) ? "spef" : "rcx"});
                }
                break;
            }
        };

        ok(estimate(chip.ctx, options));
        for (int round = 0; round < 60; ++round)
        {
            for (std::size_t edits = 1 + below(3); edits > 0; --edits)
                if (routes && below(3) == 0)
                    edit_routes();
                else if (below(8))
                    edit();
                else
                {
                    ok(chip.session.write().undo());
                    if (chip.session.read().root().get_rc_corner_ids().empty() || below(3) == 0)
                        ok(chip.session.write().redo());
                }
            // Two for one net are an error, however one looks.
            auto reports = update(chip.ctx);
            while (!reports && routes)
            {
                ++errors;
                EXPECT_FALSE(estimate(chip.fresh, options)) << reports.error();
                {
                    le::WriteView view = chip.session.write("edit");
                    const std::vector<le::GlobalRouteId> all = view.root().get_layout_global_routes(chip.layout);
                    ASSERT_FALSE(all.empty()) << reports.error();
                    ok(view.delete_global_route(any(all)));
                }
                reports = update(chip.ctx);
            }
            partial += !ok(reports).front().full;
            chip.expect_right(options);
            if (testing::Test::HasFailure())
                return;
        }
    }
    EXPECT_GT(partial, 1000u);
    EXPECT_EQ(errors > 0, routes);
}

TEST(Update, RandomEditsOfEveryKind) { random_edits_of_every_kind(false, false); }
TEST(Update, RandomEditsOfEveryKindNearMetal) { random_edits_of_every_kind(true, false); }
TEST(Update, RandomEditsOfEveryKindWithGlobalRoutes) { random_edits_of_every_kind(false, true); }
TEST(Update, RandomEditsOfEveryKindWithGlobalRoutesNearMetal) { random_edits_of_every_kind(true, true); }
