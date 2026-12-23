// What an estimate writes, and what it leaves alone.

#include "chip.hpp"

using namespace rcx;
using namespace rcx::test;

namespace
{
    // The resistance between two of a network's nodes.
    double path_ohms(const le::NetParasiticsData &network, std::uint32_t from, std::uint32_t to)
    {
        std::vector<double> reached(std::size_t(network.node_count), -1.0);
        reached[from] = 0.0;
        const auto step = [&](std::uint32_t a, std::uint32_t b, double ohms) {
            if (reached[a] >= 0.0 && reached[b] < 0.0)
                reached[b] = reached[a] + ohms;
        };
        for (int round = 0; round < network.node_count; ++round)
            for (std::size_t i = 0; i < network.res_ohms.size(); ++i)
            {
                step(network.res_a[i], network.res_b[i], network.res_ohms[i]);
                step(network.res_b[i], network.res_a[i], network.res_ohms[i]);
            }
        return reached[to];
    }

    std::vector<std::string> corner_names(Chip &chip)
    {
        const le::ReadView view = chip.session.read();
        std::vector<std::string> names;
        for (const le::RcCornerId id : view.root().get_rc_corner_ids())
            names.push_back(view.root().get_rc_corner(id)->name);
        return names;
    }

    // A network of another source for a net, between two of its pins.
    le::NetParasiticsId other_network(Chip &chip, le::RcCornerId corner, le::NetId net, const std::string &source = "spef")
    {
        le::WriteView view = chip.session.write("edit");
        le::NetParasiticsData data{.rc_corner = corner, .net = {.id = net, .occurrence = {}}, .source = source, .node_count = 1};
        const std::vector<le::PinId> pins = view.root().get_net_pins(net);
        for (const le::PinId pin : pins)
            data.node_pins.push_back({.id = pin, .occurrence = {}});
        data.node_pin_index = std::vector<std::uint32_t>(pins.size(), 0);
        data.cap_node = std::vector<std::uint32_t>{0};
        data.cap_farads = std::vector<double>{7e-15};
        return ok(view.create_net_parasitics(std::move(data)));
    }
}

TEST(Estimate, AStraightNet)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    const le::NetId net = chip.connect("n", {"a/Y", "b/A"});
    const Report report = ok(estimate(chip.ctx, {}));
    EXPECT_TRUE(report.full);
    EXPECT_EQ(report.created, 1u);
    EXPECT_EQ(report.corner_name, "rcx");
    EXPECT_DOUBLE_EQ(report.wire_um, 9.0);

    const auto data = chip.network(net);
    ASSERT_TRUE(data);
    EXPECT_EQ(data->source, "rcx");
    ASSERT_EQ(data->node_pins.size(), 2u);
    // From (1.5, 1) to (10.5, 1), on M3: two vias up, 9 um, two vias down.
    EXPECT_DOUBLE_EQ(path_ohms(*data, data->node_pin_index[0], data->node_pin_index[1]), 10.0 + 18.0 + 10.0);
    EXPECT_NEAR(Chip::farads(*data), 9 * Chip::kFaradsPerUm, 1e-22);
    EXPECT_EQ(data->node_x[data->node_pin_index[0]] + data->node_x[data->node_pin_index[1]], 12000);
    EXPECT_FALSE(data->c1 || data->r || data->c2);
    EXPECT_TRUE(data->cc_node.empty());
}

TEST(Estimate, ATurnedCellsPinsTurnWithIt)
{
    Chip chip;
    chip.add("a", chip.buf, {0, 0}, le::Orientation::S); // 4 by 2 um: A from (0.3, 0.7) to (3.7, 1.3)
    chip.add("b", chip.inv, {10000, 300});               // A at (10.5, 1.3)
    EXPECT_DOUBLE_EQ(ok(estimate(chip.ctx, {})).wire_um, 0.0);
    const le::NetId net = chip.connect("n", {"a/A", "b/A"});
    ok(estimate(chip.ctx, {}));
    EXPECT_NEAR(chip.wire_um(net), 6.8, 1e-9);
}

TEST(Estimate, NoNetworkWithoutEveryCellPlaced)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    {
        le::WriteView view = chip.session.write("edit");
        chip.instance(view, chip.schematic, "c", chip.inv); // no Placement
    }
    const le::NetId ab = chip.connect("ab", {"a/Y", "b/A"}), bc = chip.connect("bc", {"b/Y", "c/A"}), ac = chip.connect("ac", {"a/A", "c/Y"});
    chip.change("b", {.placement_status = le::PlacementStatus::UNPLACED});
    const Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.unplaced, 3u);
    EXPECT_EQ(report.created, 0u);
    for (const le::NetId net : {ab, bc, ac})
        EXPECT_FALSE(chip.network(net));
}

// As read_def leaves them, until `link` finds their Instances.
TEST(Estimate, PlacementsWithNoInstanceAreCounted)
{
    Chip chip;
    const le::InstanceId a = chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    chip.add("filler", chip.inv, {20000, 0});
    const le::NetId net = chip.connect("n", {"a/Y", "b/A"});
    chip.change("a", {.instance = le::InstanceId{}});
    chip.change("filler", {.instance = le::InstanceId{}, .physical_only = true});
    Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.unplaced, 1u);
    EXPECT_EQ(report.unlinked, 1u);
    EXPECT_FALSE(chip.network(net));

    chip.change("a", {.instance = a});
    report = chip.update();
    EXPECT_EQ(report.created, 1u);
    EXPECT_EQ(report.unlinked, 0u);
    EXPECT_NEAR(chip.wire_um(net), 9.0, 1e-9);
}

TEST(Estimate, PinsWithNoShapesAreAtTheMiddleOfTheCell)
{
    Chip chip;
    {
        le::WriteView view = chip.session.write("edit");
        const le::DesignId odd = chip.cell(view, "ODD", {6000, 2000}, {});
        ok(view.create_terminal({.abstract = view.root().get_design_abstract(odd), .name = "A", .direction = le::SignalDirection::INPUT}));
        chip.place(view, chip.layout, "o", odd, chip.instance(view, chip.schematic, "o", odd), {20000, 0});
    }
    chip.add("a", chip.inv, {0, 0});
    const le::NetId net = chip.connect("n", {"a/Y", "o/A"});
    const Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.shapeless_pins, 1u);
    EXPECT_NEAR(chip.wire_um(net), 21.5, 1e-9); // (1.5, 1) to (23, 1)
}

TEST(Estimate, TopPorts)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    const le::NetId in = chip.connect("in", {"a/A"}), out = chip.connect("out", {"b/Y"});
    chip.port("in", in, {500, 9000});
    {
        le::WriteView view = chip.session.write("edit"); // no place
        ok(view.create_port({.schematic = chip.schematic, .name = "out", .direction = le::SignalDirection::OUTPUT, .net = out}));
    }
    const Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.created, 2u);
    EXPECT_EQ(report.unplaced_ports, 1u);
    EXPECT_NEAR(chip.wire_um(in), 8.0, 1e-9);
    EXPECT_EQ(chip.network(in)->node_ports.size(), 1u);
    EXPECT_DOUBLE_EQ(chip.wire_um(out), 0.0); // the port is on the pin
    EXPECT_EQ(chip.network(out)->node_ports.size(), 1u);
}

TEST(Estimate, LeavesOutSuppliesAndNetsWithOnePin)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    const le::NetId supply = chip.connect("VDD", {"a/A", "b/A"}), one = chip.connect("one", {"a/Y"});
    ok(chip.session.write("edit").update_net(supply, {.use = le::SignalUse::POWER}));
    const Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.created + report.unplaced + report.kept, 0u);
    EXPECT_FALSE(chip.network(supply));
    EXPECT_FALSE(chip.network(one));
}

TEST(Estimate, KeepsOtherSourcesUnlessToldTo)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    const le::NetId net = chip.connect("n", {"a/Y", "b/A"}), other = chip.connect("m", {"b/Y", "a/A"});
    const le::RcCornerId corner = ok(chip.session.write("edit").create_rc_corner({.name = "cmax"}));
    const le::NetParasiticsId spef = other_network(chip, corner, net);

    Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.corner_name, "cmax"); // the only one
    EXPECT_EQ(report.kept, 1u);
    EXPECT_EQ(report.created, 1u);
    EXPECT_EQ(chip.network(net)->source, "spef");
    EXPECT_EQ(chip.network(other)->source, "rcx");

    report = ok(estimate(chip.ctx, {.replace = true}));
    EXPECT_EQ(report.replaced, 1u);
    EXPECT_EQ(report.unchanged, 1u);
    EXPECT_EQ(chip.network(net)->source, "rcx");
    EXPECT_FALSE(chip.session.read().root().get_net_parasitics(spef)); // a new object: others' coupling names its nodes
}

TEST(Estimate, ReplacingLeavesNetsItCanNotEstimate)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    const le::NetId net = chip.connect("n", {"a/Y", "b/A"});
    const le::RcCornerId corner = ok(chip.session.write("edit").create_rc_corner({.name = "c"}));
    other_network(chip, corner, net);
    chip.change("b", {.placement_status = le::PlacementStatus::UNPLACED});
    EXPECT_EQ(ok(estimate(chip.ctx, {.replace = true})).kept, 1u);
    EXPECT_EQ(chip.network(net)->source, "spef");
}

TEST(Estimate, WhichCorner)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    chip.connect("n", {"a/Y", "b/A"});
    EXPECT_EQ(ok(estimate(chip.ctx, {.corner = "cmin"})).corner_name, "cmin");
    EXPECT_EQ(ok(estimate(chip.ctx, {.corner = "cmax"})).created, 1u);
    EXPECT_EQ(corner_names(chip), (std::vector<std::string>{"cmin", "cmax"}));
    const auto several = estimate(chip.ctx, {});
    ASSERT_FALSE(several);
    EXPECT_NE(several.error().find("several RC corners"), std::string::npos) << several.error();
    EXPECT_EQ(ok(update(chip.ctx)).size(), 2u);
}

TEST(Estimate, AnErrorChangesNothing)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    chip.connect("n", {"a/Y", "b/A"});
    ok(chip.session.write("edit").update_layer(chip.layers["M3"], {.clear_resistance = true}));
    const std::uint64_t before = chip.session.read().root().mutation_version();
    EXPECT_FALSE(estimate(chip.ctx, {}));
    EXPECT_FALSE(estimate(chip.ctx, {.corner = "bad name!"}));
    EXPECT_TRUE(corner_names(chip).empty());
    EXPECT_EQ(chip.session.read().root().mutation_version(), before);
    EXPECT_FALSE(update(chip.ctx)); // nothing was estimated
}

TEST(Estimate, NeedsALayout)
{
    Chip chip;
    const auto no_layout = estimate(chip.ctx, {}, chip.inv);
    ASSERT_FALSE(no_layout);
    EXPECT_NE(no_layout.error().find("no layout"), std::string::npos) << no_layout.error();

    le::Session session;
    le::ext::ExtensionContext ctx(session.handle(), "rcx");
    const auto empty = estimate(ctx, {});
    ASSERT_FALSE(empty);
    EXPECT_NE(empty.error().find("there is no layout"), std::string::npos) << empty.error();

    // The only one needn't be the current one; of two, one must.
    {
        le::WriteView view = session.write();
        const le::LibraryId library = ok(view.create_library({.name = "lib"}));
        for (const char *name : {"a", "b"})
            ok(view.create_layout({.design = ok(view.create_design({.library = library, .name = name}))}));
    }
    const auto two = estimate(ctx, {});
    ASSERT_FALSE(two);
    EXPECT_NE(two.error().find("several layouts"), std::string::npos) << two.error();
}

TEST(Estimate, AgainWithTheSameOptionsEditsNothing)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    chip.connect("n", {"a/Y", "b/A"});
    ok(estimate(chip.ctx, {}));
    const std::uint64_t before = chip.session.read().root().mutation_version();
    const Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.unchanged, 1u);
    EXPECT_EQ(report.created + report.updated + report.deleted, 0u);
    EXPECT_EQ(ok(update(chip.ctx)).front().nets, 0u);
    EXPECT_EQ(chip.session.read().root().mutation_version(), before);
}

TEST(Estimate, OneUndoStepWithItsCorner)
{
    Chip chip;
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    const le::NetId net = chip.connect("n", {"a/Y", "b/A"}), other = chip.connect("m", {"b/Y", "a/A"});
    ok(estimate(chip.ctx, {}));
    EXPECT_TRUE(ok(chip.session.write().undo()));
    EXPECT_TRUE(corner_names(chip).empty());
    EXPECT_FALSE(chip.network(net));
    EXPECT_FALSE(chip.network(other));
    EXPECT_TRUE(ok(chip.session.write().redo()));
    EXPECT_EQ(corner_names(chip), std::vector<std::string>{"rcx"});
    EXPECT_TRUE(chip.network(net) && chip.network(other));
    chip.expect_right();
}

TEST(Estimate, NetsAcrossHierarchy)
{
    // Two of a block of two inverters in a row, one after the other. The top
    // Layout places every leaf, named by its path.
    Chip chip;
    le::NetId mid, joined;
    le::InstanceId first, second;
    {
        le::WriteView view = chip.session.write("edit");
        const le::DesignId block = ok(view.create_design({.library = chip.library, .name = "block"}));
        const le::SchematicId inside = ok(view.create_schematic({.design = block}));
        const le::InstanceId i1 = chip.instance(view, inside, "i1", chip.inv), i2 = chip.instance(view, inside, "i2", chip.inv);
        const le::NetId in = ok(view.create_net({.schematic = inside, .name = "in"})), out = ok(view.create_net({.schematic = inside, .name = "out"}));
        mid = ok(view.create_net({.schematic = inside, .name = "mid"}));
        ok(view.create_port({.schematic = inside, .name = "in", .direction = le::SignalDirection::INPUT, .net = in}));
        ok(view.create_port({.schematic = inside, .name = "out", .direction = le::SignalDirection::OUTPUT, .net = out}));
        ok(view.update_pin(chip.pin(view.root(), i1, "A"), {.net = in}));
        ok(view.update_pin(chip.pin(view.root(), i1, "Y"), {.net = mid}));
        ok(view.update_pin(chip.pin(view.root(), i2, "A"), {.net = mid}));
        ok(view.update_pin(chip.pin(view.root(), i2, "Y"), {.net = out}));
        joined = ok(view.create_net({.schematic = chip.schematic, .name = "joined"}));
        first = ok(view.create_instance({.schematic = chip.schematic, .name = "u1", .reference_design = block}));
        second = ok(view.create_instance({.schematic = chip.schematic, .name = "u2", .reference_design = block}));
        ok(view.create_pin({.instance = first, .name = "out", .net = joined}));
        ok(view.create_pin({.instance = second, .name = "in", .net = joined}));
        chip.place(view, chip.layout, "u1/i1", chip.inv, i1, {0, 0});
        chip.place(view, chip.layout, "u1/i2", chip.inv, i2, {5000, 0});
        chip.place(view, chip.layout, "u2/i1", chip.inv, i1, {20000, 0});
        // As DEF may spell it.
        chip.place(view, chip.layout, "u2/i\\2", chip.inv, i2, {32000, 0});
    }
    const Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.created, 3u);
    EXPECT_EQ(report.unplaced, 0u);
    const auto length = [&](le::InstanceId in) { return Chip::farads(chip.network(mid, {.path = {in}}).value()) / Chip::kFaradsPerUm; };
    EXPECT_NEAR(length(first), 4.0, 1e-9);
    EXPECT_NEAR(length(second), 11.0, 1e-9);
    EXPECT_NEAR(chip.wire_um(joined), 14.0, 1e-9); // u1/i2 to u2/i1

    // Each occurrence follows its own Placement.
    chip.move("u2/i\\2", {30000, 0});
    const Report updated = chip.update();
    EXPECT_FALSE(updated.full);
    EXPECT_EQ(updated.updated, 1u);
    EXPECT_NEAR(length(first), 4.0, 1e-9);
    EXPECT_NEAR(length(second), 9.0, 1e-9);

    // The block's name is part of its cells' names.
    ok(chip.session.write("edit").update_instance(second, {.name = "u3"}));
    chip.update();
    EXPECT_FALSE(chip.network(mid, {.path = {second}}));
    ok(chip.session.write("edit").update_instance(second, {.name = "u2"}));
    chip.update();
    EXPECT_NEAR(length(second), 9.0, 1e-9);
}

TEST(Estimate, ABlockPlacedWithItsOwnLayout)
{
    Chip chip;
    le::NetId mid, net;
    le::InstanceId u;
    le::LayoutId inside_layout;
    {
        le::WriteView view = chip.session.write("edit");
        const le::DesignId block = ok(view.create_design({.library = chip.library, .name = "block"}));
        const le::SchematicId inside = ok(view.create_schematic({.design = block}));
        inside_layout = ok(view.create_layout({.design = block}));
        // Its die area is 20 by 10 um, from (-1, -1).
        le::ShapeData die{.owner = le::ShapeOwner::layout(inside_layout)};
        die.rects = std::vector<le::Rect>{{{-1000, -1000}, {19000, 9000}}};
        ok(view.create_shape(std::move(die)));
        const le::InstanceId i1 = chip.instance(view, inside, "i1", chip.inv), i2 = chip.instance(view, inside, "i2", chip.inv);
        const le::NetId out = ok(view.create_net({.schematic = inside, .name = "out"}));
        mid = ok(view.create_net({.schematic = inside, .name = "mid"}));
        ok(view.create_port({.schematic = inside, .name = "out", .direction = le::SignalDirection::OUTPUT, .net = out}));
        ok(view.update_pin(chip.pin(view.root(), i1, "Y"), {.net = mid}));
        ok(view.update_pin(chip.pin(view.root(), i2, "A"), {.net = mid}));
        ok(view.update_pin(chip.pin(view.root(), i2, "Y"), {.net = out}));
        chip.place(view, inside_layout, "i1", chip.inv, i1, {0, 0});
        chip.place(view, inside_layout, "i2", chip.inv, i2, {10000, 0});
        u = ok(view.create_instance({.schematic = chip.schematic, .name = "u", .reference_design = block}));
        net = ok(view.create_net({.schematic = chip.schematic, .name = "net"}));
        ok(view.create_pin({.instance = u, .name = "out", .net = net}));
        // Turned by 180 degrees: i2's Y, 12.5 by 2 um from the die's corner,
        // is at (100 + 20 - 12.5, 50 + 10 - 2).
        chip.place(view, chip.layout, "u", block, u, {100000, 50000}, le::Orientation::S);
    }
    chip.add("a", chip.inv, {120000, 57000}); // A at (120.5, 58)
    {
        le::WriteView view = chip.session.write("edit");
        ok(view.update_pin(chip.pin(view.root(), view.root().get_instance_by_name(chip.schematic, "a"), "A"), {.net = net}));
    }
    EXPECT_EQ(ok(estimate(chip.ctx, {})).created, 2u);
    EXPECT_NEAR(chip.wire_um(net), 13.0, 1e-9);
    EXPECT_NEAR(Chip::farads(chip.network(mid, {.path = {u}}).value()) / Chip::kFaradsPerUm, 9.0, 1e-9);

    // Inside the block, the block itself, and its die area.
    {
        const auto id = chip.session.read().root().get_layout_placements(inside_layout)[1];
        ok(chip.session.write("edit").update_placement(id, {.location = {{11000, 0}}}));
    }
    chip.update();
    EXPECT_NEAR(chip.wire_um(net), 14.0, 1e-9);
    chip.move("u", {99000, 50000});
    chip.update();
    EXPECT_NEAR(chip.wire_um(net), 15.0, 1e-9);
    {
        le::WriteView view = chip.session.write("edit");
        ok(view.update_shape(view.root().get_layout_diearea(inside_layout), {.rects = std::vector<le::Rect>{{{-1000, -1000}, {18000, 9000}}}}));
    }
    chip.update();
    EXPECT_NEAR(chip.wire_um(net), 16.0, 1e-9);
    chip.change("u", {.placement_status = le::PlacementStatus::UNPLACED});
    chip.update();
    EXPECT_FALSE(chip.network(net));
    chip.change("u", {.placement_status = le::PlacementStatus::PLACED});
    chip.update();
    EXPECT_NEAR(chip.wire_um(net), 16.0, 1e-9);

    // Its own Placement is the one with its name, even with no place: another
    // is only used once that's gone.
    chip.change("u", {.placement_status = le::PlacementStatus::UNPLACED});
    {
        le::WriteView view = chip.session.write("edit");
        chip.place(view, chip.layout, "other", view.root().get_instance(u)->reference_design, u, {99000, 50000}, le::Orientation::S);
    }
    chip.update();
    EXPECT_FALSE(chip.network(net));
    chip.unplace("u");
    chip.update();
    EXPECT_NEAR(chip.wire_um(net), 16.0, 1e-9);
}

TEST(Estimate, ABlockWithItsOwnLayoutPlacedTwice)
{
    // One Placement in the block's Layout is of a leaf in each place it has.
    Chip chip;
    le::NetId mid;
    le::InstanceId first, second;
    le::LayoutId inside_layout;
    {
        le::WriteView view = chip.session.write("edit");
        const le::DesignId block = ok(view.create_design({.library = chip.library, .name = "block"}));
        const le::SchematicId inside = ok(view.create_schematic({.design = block}));
        inside_layout = ok(view.create_layout({.design = block}));
        const le::InstanceId i1 = chip.instance(view, inside, "i1", chip.inv), i2 = chip.instance(view, inside, "i2", chip.inv);
        mid = ok(view.create_net({.schematic = inside, .name = "mid"}));
        ok(view.update_pin(chip.pin(view.root(), i1, "Y"), {.net = mid}));
        ok(view.update_pin(chip.pin(view.root(), i2, "A"), {.net = mid}));
        chip.place(view, inside_layout, "i1", chip.inv, i1, {0, 0});
        chip.place(view, inside_layout, "i2", chip.inv, i2, {10000, 0});
        first = ok(view.create_instance({.schematic = chip.schematic, .name = "u1", .reference_design = block}));
        second = ok(view.create_instance({.schematic = chip.schematic, .name = "u2", .reference_design = block}));
        chip.place(view, chip.layout, "u1", block, first, {0, 0});
        chip.place(view, chip.layout, "u2", block, second, {50000, 0}, le::Orientation::W);
    }
    const auto lengths = [&] {
        std::vector<double> out;
        for (const le::InstanceId in : {first, second})
        {
            const auto network = chip.network(mid, {.path = {in}});
            out.push_back(network ? Chip::farads(*network) / Chip::kFaradsPerUm : -1.0);
        }
        return out;
    };
    const auto expect_lengths = [&](double length) {
        for (const double value : lengths())
            EXPECT_NEAR(value, length, 1e-9);
    };
    EXPECT_EQ(ok(estimate(chip.ctx, {})).created, 2u);
    expect_lengths(9.0);
    const le::PlacementId i2 = chip.session.read().root().get_placement_by_name(inside_layout, "i2");
    ok(chip.session.write("edit").update_placement(i2, {.location = {{12000, 0}}}));
    EXPECT_FALSE(chip.update().full);
    expect_lengths(11.0);
    ok(chip.session.write("edit").delete_placement(i2));
    EXPECT_EQ(chip.update().deleted, 2u);
    expect_lengths(-1.0);
}

TEST(Estimate, AFlatDesignsPlacementsNeedNoNameInCommon)
{
    // One Placement of an Instance that occurs once is its, whatever it's
    // called: a DEF may name components differently.
    Chip chip;
    chip.add("b", chip.inv, {10000, 0});
    {
        le::WriteView view = chip.session.write("edit");
        chip.place(view, chip.layout, "another", chip.inv, chip.instance(view, chip.schematic, "a", chip.inv), {0, 0});
    }
    const le::NetId net = chip.connect("n", {"a/Y", "b/A"});
    ok(estimate(chip.ctx, {}));
    EXPECT_NEAR(chip.wire_um(net), 9.0, 1e-9);
}
