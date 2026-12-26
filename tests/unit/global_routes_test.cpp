// Estimates from the global routes that a router put in the Layout, and what an
// update does when one of the things that they depend on changes, alone.

#include "chip.hpp"

#include "rcx/topology.hpp"

#include <algorithm>
#include <string>

using namespace rcx;
using namespace rcx::test;

namespace
{
    // a drives b and c with `ab`; b drives d with `bd`. All in a row, 10 um
    // apart. The global route of `bd` goes up by 5 um and down again: 10 um on
    // M3, 2 x 5 um on M4 and 9 um on M5.
    struct Routed : Chip
    {
        le::NetId ab, bd;
        le::InstanceId b, c, d;
        le::GlobalRouteId bd_route;

        static RouteShape detour(std::int64_t up = 5000)
        {
            return {.wires = {{3, {11500, 1000}, {21500, 1000}}, {4, {21500, 1000}, {21500, 1000 + up}}, {5, {21500, 1000 + up}, {30500, 1000 + up}}, {4, {30500, 1000 + up}, {30500, 1000}}},
                    .vias = {{3, 4, {21500, 1000}}, {4, 5, {21500, 1000 + up}}, {4, 5, {30500, 1000 + up}}}};
        }
        // Straight from b to d on a layer.
        static RouteShape straight(int layer, std::optional<std::int64_t> width = std::nullopt) { return {.wires = {{layer, {11500, 1000}, {30500, 1000}, width}}, .vias = {}}; }

        // 19 um on M5, with four vias at each end.
        static constexpr double kTreeOhms = 19.0 + 40.0, kTreeUm = 19.0;
        static constexpr double kDetourOhms = 20.0 + 10.0 + 9.0 + 40.0, kDetourUm = 29.0;

        Routed()
        {
            add("a", inv, {0, 0});
            b = add("b", inv, {10000, 0});
            c = add("c", inv, {20000, 0});
            d = add("d", inv, {30000, 0});
            ab = connect("ab", {"a/Y", "b/A", "c/A"});
            bd = connect("bd", {"b/Y", "d/A"});
            bd_route = route(bd, detour());
        }
        void expect_detour()
        {
            EXPECT_NEAR(ohms(bd), kDetourOhms, 1e-9);
            EXPECT_NEAR(wire_um(bd), kDetourUm, 1e-9);
        }
        void expect_tree()
        {
            EXPECT_NEAR(ohms(bd), kTreeOhms, 1e-9);
            EXPECT_NEAR(wire_um(bd), kTreeUm, 1e-9);
        }
        void expect_error(const auto &result, const std::vector<std::string> &texts)
        {
            ASSERT_FALSE(result.has_value());
            for (const std::string &text : texts)
                EXPECT_NE(result.error().find(text), std::string::npos) << result.error();
        }
    };

    // That has been estimated.
    struct Estimated : Routed
    {
        Estimated()
        {
            ok(estimate(ctx, {}));
            expect_detour();
        }
    };
}

TEST(GlobalRoutes, GiveTheirNetsNetwork)
{
    Routed chip;
    const Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.routed, 1u);
    EXPECT_EQ(report.unrouted, 1u);
    EXPECT_EQ(report.far_pins, 0u);
    chip.expect_detour();
    EXPECT_NEAR(chip.wire_um(chip.ab), 19.0, 1e-9);
    // From the driver to the load, with nothing on the way but the wires' own
    // splits: a chain.
    const le::NetParasiticsData data = chip.network(chip.bd).value();
    EXPECT_EQ(data.res_ohms.size(), std::size_t(data.node_count) - 1);
    EXPECT_EQ(data.source, kSource);
}

TEST(GlobalRoutes, AreIgnoredIfTheOptionsSaySo)
{
    Routed chip;
    const Options options{.ignore_global_routes = true};
    const Report report = ok(estimate(chip.ctx, options));
    EXPECT_EQ(report.routed + report.unrouted, 0u);
    chip.expect_tree();
    // Whatever happens to them.
    chip.reroute(chip.bd_route, Routed::detour(7000));
    EXPECT_EQ(chip.update(options).nets, 0u);
    chip.route(chip.ab, {.wires = {{3, {1500, 1000}, {20500, 1000}}}, .vias = {}});
    EXPECT_EQ(chip.update(options).nets, 0u);
    ok(estimate(chip.ctx, {}));
    EXPECT_NEAR(chip.wire_um(chip.bd), 33.0, 1e-9);
}

TEST(GlobalRoutes, OfAnyLayer)
{
    // M7 and M1 are in no pair of the options'.
    Routed chip;
    chip.reroute(chip.bd_route, Routed::straight(7));
    ok(estimate(chip.ctx, {}));
    EXPECT_NEAR(chip.ohms(chip.bd), 19.0 * 0.25 + 60.0, 1e-9);
    chip.reroute(chip.bd_route, Routed::straight(1));
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.bd), 19.0 * 2.0, 1e-9);
}

TEST(GlobalRoutes, OnALayerWithoutValues)
{
    Routed chip;
    chip.reroute(chip.bd_route, Routed::straight(7));
    ok(chip.session.write("edit").update_layer(chip.layers["M7"], {.clear_resistance = true}));
    chip.expect_error(estimate(chip.ctx, {}), {"M7", "global routes use it"});
    // The step was undone: there is no corner.
    EXPECT_TRUE(chip.session.read().root().get_rc_corner_ids().empty());

    Model model = plain_model();
    model.layers.erase(model.layers.begin() + 6);
    chip.set(model);
    chip.expect_error(estimate(chip.ctx, {.model = "plain"}), {"model plain has no layer M7"});
}

TEST(GlobalRoutes, NeedNoValuesForALayerWithoutTheirWires)
{
    // A via goes up to M7, where nothing is.
    Routed chip;
    RouteShape shape = Routed::straight(5);
    shape.vias.push_back({5, 7, {30500, 1000}});
    chip.reroute(chip.bd_route, shape);
    ok(chip.session.write("edit").update_layer(chip.layers["M7"], {.clear_resistance = true}));
    ok(estimate(chip.ctx, {}));
    chip.expect_tree(); // which is as straight
}

TEST(GlobalRoutes, UseALayerNoMore)
{
    // Both are on M7, then one, then none, and one again.
    Routed chip;
    chip.reroute(chip.bd_route, Routed::straight(7));
    const RouteShape high{.wires = {{7, {1500, 1000}, {20500, 1000}}}, .vias = {}};
    const le::GlobalRouteId ab_route = chip.route(chip.ab, high);
    ok(estimate(chip.ctx, {}));
    chip.reroute(chip.bd_route, Routed::straight(5));
    EXPECT_FALSE(chip.update().full);
    chip.reroute(chip.bd_route, Routed::straight(7));
    chip.reroute(ab_route, {.wires = {{4, {1500, 1000}, {20500, 1000}}}, .vias = {}});
    EXPECT_FALSE(chip.update().full);
    ok(chip.session.write("edit").delete_global_route(chip.bd_route));
    EXPECT_TRUE(chip.update().full);
    ok(chip.session.write("edit").update_layer(chip.layers["M7"], {.clear_resistance = true}));
    EXPECT_EQ(chip.update().updated, 0u);
    chip.reroute(ab_route, high);
    chip.expect_error(update(chip.ctx), {"M7", "global routes use it"});
}

TEST(GlobalRoutes, WithWidthsAndCutsOfTheirOwn)
{
    // Twice as wide: half the resistance, and 0.1 um more of area at 0.1 fF per
    // square micron.
    Routed chip;
    chip.reroute(chip.bd_route, Routed::straight(5, 200));
    ok(estimate(chip.ctx, {}));
    EXPECT_NEAR(chip.ohms(chip.bd), 19.0 / 2.0 + 40.0, 1e-9);
    EXPECT_NEAR(Chip::farads(chip.network(chip.bd).value()), 19.0 * 0.12e-15, 1e-22);

    RouteShape shape = Routed::detour();
    shape.vias[0].cuts = 2;
    chip.reroute(chip.bd_route, shape);
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 2.5, 1e-9);
}

TEST(GlobalRoutes, ThatCantBeUsed)
{
    Routed chip;
    // The router's check says what is wrong, and rcx which net it is.
    std::vector<std::int64_t> x(4, 21500);
    ok(chip.session.write("edit").update_global_route(chip.bd_route, {.wire_x2 = x}));
    chip.expect_error(estimate(chip.ctx, {}), {"the global route of net bd can't be used", "wire 2"});
    EXPECT_TRUE(ok(estimate(chip.ctx, {.ignore_global_routes = true})).created > 0);
    // The same for an update, which is right again when the route is.
    chip.reroute(chip.bd_route, Routed::detour());
    ok(estimate(chip.ctx, {}));
    ok(chip.session.write("edit").update_global_route(chip.bd_route, {.wire_x2 = x}));
    chip.expect_error(update(chip.ctx), {"net bd"});
    chip.expect_detour();
    chip.reroute(chip.bd_route, Routed::detour(6000));
    chip.update();
    EXPECT_NEAR(chip.wire_um(chip.bd), 31.0, 1e-9);
}

TEST(GlobalRoutes, TwoForOneNet)
{
    Estimated chip;
    const le::GlobalRouteId second = chip.route(chip.bd, Routed::straight(5));
    chip.expect_error(update(chip.ctx), {"net bd has two global routes"});
    chip.expect_error(estimate(chip.fresh, {}), {"net bd has two global routes"});
    ok(chip.session.write("edit").delete_global_route(chip.bd_route));
    chip.update();
    chip.expect_tree(); // which is as straight
    ok(chip.session.write("edit").delete_global_route(second));
    chip.update();
}

TEST(GlobalRoutes, OfNetsWithNoNetwork)
{
    // Of a power net, one with a single pin, and one that keeps its SPEF's.
    Estimated chip;
    ok(chip.session.write("edit").update_net(chip.bd, {.use = le::SignalUse::GROUND}));
    EXPECT_EQ(chip.update().routed, 0u);
    EXPECT_FALSE(chip.network(chip.bd));
    ok(chip.session.write("edit").update_net(chip.bd, {.use = le::SignalUse::SIGNAL}));
    EXPECT_EQ(chip.update().routed, 1u);
    {
        const auto pin = chip.pin(chip.session.read().root(), chip.d, "A");
        ok(chip.session.write("edit").update_pin(pin, {.net = le::NetId{}}));
    }
    EXPECT_EQ(chip.update().routed, 0u);
    EXPECT_FALSE(chip.network(chip.bd));
    {
        const auto pin = chip.pin(chip.session.read().root(), chip.d, "A");
        ok(chip.session.write("edit").update_pin(pin, {.net = chip.bd}));
    }
    EXPECT_EQ(chip.update().routed, 1u);
    {
        const auto id = [&] {
            const le::ReadView view = chip.session.read();
            const auto all = view.root().get_net_parasitics_ids();
            return *std::ranges::find_if(all, [&](le::NetParasiticsId each) { return view.root().get_net_parasitics(each)->net.id == chip.bd; });
        }();
        ok(chip.session.write("edit").update_net_parasitics(id, {.source = "spef"}));
    }
    chip.reroute(chip.bd_route, Routed::detour(7000));
    const Report report = chip.update();
    EXPECT_EQ(report.kept, 1u);
    EXPECT_EQ(report.routed, 0u);
    EXPECT_NEAR(chip.wire_um(chip.bd), Routed::kDetourUm, 1e-9);
}

TEST(GlobalRoutes, PinsFarFromTheirs)
{
    // The lowest layer that the options use is M2, with tracks 0.2 um apart.
    Estimated chip;
    chip.move("d", {30000, 19000});
    Report report = chip.update();
    EXPECT_EQ(report.far_pins, 0u); // 14 um from M5
    // Up from there, and no more down to where d was.
    EXPECT_NEAR(chip.wire_um(chip.bd), 29.0 - 5.0 + 14.0, 1e-9);
    chip.move("d", {30000, 25001});
    report = chip.update();
    EXPECT_EQ(report.far_pins, 1u);
    EXPECT_EQ(report.routed, 1u);
}

TEST(GlobalRoutes, InABlocksLayoutAreNotUsed)
{
    Estimated chip;
    le::LayoutId inside;
    {
        le::WriteView view = chip.session.write("edit");
        const le::DesignId block = ok(view.create_design({.library = chip.library, .name = "block"}));
        const le::SchematicId schematic = ok(view.create_schematic({.design = block}));
        inside = ok(view.create_layout({.design = block}));
        le::ShapeData die{.owner = le::ShapeOwner::layout(inside)};
        die.rects = std::vector<le::Rect>{{{0, 0}, {50000, 10000}}};
        ok(view.create_shape(std::move(die)));
        const le::NetId net = ok(view.create_net({.schematic = schematic, .name = "n"}));
        const le::InstanceId x = chip.instance(view, schematic, "x", chip.inv), y = chip.instance(view, schematic, "y", chip.inv);
        ok(view.update_pin(chip.pin(view.root(), x, "Y"), {.net = net}));
        ok(view.update_pin(chip.pin(view.root(), y, "A"), {.net = net}));
        chip.place(view, inside, "x", chip.inv, x, {0, 0});
        chip.place(view, inside, "y", chip.inv, y, {10000, 0});
        // Placed twice, and counted once.
        std::vector<le::InstanceId> blocks;
        for (const std::string name : {"u1", "u2"})
        {
            blocks.push_back(ok(view.create_instance({.schematic = chip.schematic, .name = name, .reference_design = block})));
            chip.place(view, chip.layout, name, block, blocks.back(), {0, name == "u1" ? 50000 : 70000});
        }
        ok(view.create_global_route(chip.route_data(view.root(), {net, {}}, {.wires = {{5, {0, 0}, {40000, 0}}}, .vias = {}}, inside)));
        // The top's own, of the net in one of them.
        ok(view.create_global_route(chip.route_data(view.root(), {net, le::Occurrence{{blocks[0]}}}, {.wires = {{5, {1500, 55000}, {10500, 55000}}}, .vias = {}})));
    }
    const Report report = ok(estimate(chip.ctx, {}));
    EXPECT_EQ(report.block_routes, 1u);
    EXPECT_EQ(report.routed, 2u);
    EXPECT_EQ(report.unrouted, 2u); // `ab`, and the block's in u2
    chip.expect_right();
}

// What a model has for them.

TEST(GlobalRoutes, HaveRouteFactorsOfTheirOwn)
{
    Routed chip;
    Model model = plain_model();
    ok(add_route_factors(model, {.name = "M3", .resistance = 2.0}));
    chip.set(model);
    const Options options{.model = "plain"};
    Report report = ok(estimate(chip.ctx, options));
    EXPECT_TRUE(report.no_global_route_factors);
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms, 1e-9);
    EXPECT_NEAR(chip.ohms(chip.ab), 2.0 * 38.0 + 30.0, 1e-9);

    ok(add_route_factors(model, {.name = "M5", .resistance = 3.0, .ground_capacitance = 1.5}, Wiring::GLOBAL_ROUTE));
    ok(add_route_factors(model, {.name = "V3", .resistance = 4.0}, Wiring::GLOBAL_ROUTE));
    chip.set(model);
    report = chip.update(options);
    EXPECT_FALSE(report.no_global_route_factors);
    EXPECT_EQ(report.updated, 1u);
    // V3 is in the route once, and once more where it goes down to d.
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms + 2.0 * 9.0 + 2.0 * 15.0, 1e-9);
    EXPECT_NEAR(chip.wire_um(chip.bd), Routed::kDetourUm + 0.5 * 9.0, 1e-9);
    EXPECT_NEAR(chip.ohms(chip.ab), 2.0 * 38.0 + 30.0, 1e-9);

    // Without a global route, a change to their factors is no change.
    ok(chip.session.write("edit").delete_global_route(chip.bd_route));
    chip.update(options);
    model.global_route_factors.front().resistance = 5.0;
    chip.set(model);
    report = chip.update(options);
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.updated, 0u);
}

TEST(GlobalRoutes, AnUpdateFollowsEachOfTheirFactors)
{
    Estimated chip;
    Model model = dense_model("m");
    chip.die({{0, 0}, {60000, 60000}});
    model.global_route_factors = {{.name = "M5"}, {.name = "V4"}};
    model.vias[3].femtofarads = 0.5;
    chip.set(model);
    const Options options{.model = "m"};
    ok(estimate(chip.ctx, options));
    const auto values = [&] {
        const le::NetParasiticsData data = chip.network(chip.bd).value();
        double coupling = 0.0;
        for (const double each : data.cc_farads)
            coupling += each;
        return std::array{chip.ohms(chip.bd), Chip::farads(data), coupling};
    };
    std::array before = values();
    EXPECT_GT(before[2], 0.0);
    // Each alone changes the one value.
    const auto expect_change = [&](std::size_t which) {
        chip.set(model);
        EXPECT_EQ(chip.update(options).updated, 1u);
        const std::array now = values();
        for (std::size_t i = 0; i < now.size(); ++i)
            EXPECT_EQ(now[i] > before[i] * 1.001, i == which) << which << " " << i;
        before = now;
    };
    model.global_route_factors[0].resistance = 2.0;
    expect_change(0);
    model.global_route_factors[0].ground_capacitance = 2.0;
    expect_change(1);
    model.global_route_factors[0].coupling_capacitance = 2.0;
    expect_change(2);
    model.global_route_factors[1].resistance = 2.0;
    expect_change(0);
    model.global_route_factors[1].ground_capacitance = 2.0;
    expect_change(1);
}

// What else an estimate from one depends on.

TEST(GlobalRoutes, OneIsMadeChangedAndDeleted)
{
    Estimated chip;
    chip.reroute(chip.bd_route, Routed::detour(6000));
    Report report = chip.update();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.nets, 1u);
    EXPECT_NEAR(chip.wire_um(chip.bd), 31.0, 1e-9);

    // M2 is a tree's layer too, so that a route is on it now changes no other net.
    const le::GlobalRouteId low = chip.route(chip.ab, {.wires = {{2, {1500, 1000}, {20500, 1000}}}, .vias = {}});
    EXPECT_FALSE(chip.update().full);
    ok(chip.session.write("edit").delete_global_route(low));
    chip.update();
    chip.route(chip.ab, {.wires = {{3, {1500, 1000}, {20500, 1000}}}, .vias = {}});
    report = chip.update();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.nets, 1u);
    EXPECT_NEAR(chip.ohms(chip.ab), 38.0 + 30.0, 1e-9);

    ok(chip.session.write("edit").delete_global_route(chip.bd_route));
    report = chip.update();
    EXPECT_EQ(report.updated, 1u);
    chip.expect_tree();
    EXPECT_TRUE(ok(chip.session.write().undo())); // the update
    EXPECT_TRUE(ok(chip.session.write().undo())); // the deletion
    chip.update();
    EXPECT_NEAR(chip.wire_um(chip.bd), 31.0, 1e-9);
}

TEST(GlobalRoutes, EachPartOfOneChanges)
{
    Estimated chip;
    const auto change = [&](const le::GlobalRouteChanges &changes) {
        ok(chip.session.write("edit").update_global_route(chip.bd_route, changes));
        EXPECT_FALSE(chip.update().full);
    };
    // The wires' widths, their layers and the vias' cuts, each alone.
    change({.wire_width = std::vector<std::int64_t>{200, 100, 100, 100}});
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 10.0, 1e-9);
    change({.via_cuts = std::vector<unsigned>{1, 5, 1}});
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 10.0 - 4.0, 1e-9);
    {
        std::vector<le::LayerId> layers;
        for (const char *layer : {"M4", "M5", "M6"})
            layers.push_back(chip.layers[layer]);
        ok(chip.session.write("edit").update_global_route(chip.bd_route, {.layers = layers}));
    }
    chip.update();
    // 10 um on M4 twice as wide, 10 on M5 and 9 on M6, which is 0.2 um wide.
    EXPECT_NEAR(chip.ohms(chip.bd), 5.0 + 10.0 + 9.0 * 0.5 + 5.0 + 1.0 + 5.0 + 3 * 5.0 + 4 * 5.0, 1e-9);
}

TEST(GlobalRoutes, OnesNetChanges)
{
    Estimated chip;
    const le::GlobalRouteId ab_route = chip.route(chip.ab, {.wires = {{3, {1500, 1000}, {20500, 1000}}}, .vias = {}});
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.ab), 38.0 + 30.0, 1e-9);
    // Each has the other's, in one step and with the first edit's result never
    // seen: then no net has two.
    {
        le::WriteView view = chip.session.write("edit");
        ok(view.update_global_route(chip.bd_route, {.net = le::OccurrenceOf<le::NetId>{chip.ab, {}}}));
        ok(view.update_global_route(ab_route, {.net = le::OccurrenceOf<le::NetId>{chip.bd, {}}}));
    }
    const Report report = chip.update();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.routed, 2u);
    // The M3 wire from b at (11.5, 1) to its end at (20.5, 1), and one like it to
    // d at (30.5, 1).
    EXPECT_NEAR(chip.wire_um(chip.bd), 19.0, 1e-9);
    EXPECT_NEAR(chip.ohms(chip.bd), 38.0 + 20.0, 1e-9);
    // One's goes, so the net has a tree.
    ok(chip.session.write("edit").delete_global_route(ab_route));
    chip.update();
    chip.expect_tree();
    ok(chip.session.write("edit").update_global_route(chip.bd_route, {.net = le::OccurrenceOf<le::NetId>{chip.bd, {}}}));
    chip.update();
    chip.expect_detour();
    EXPECT_NEAR(chip.wire_um(chip.ab), 19.0, 1e-9);
}

TEST(GlobalRoutes, ManyAreMadeOrDeletedAtOnce)
{
    Estimated chip;
    {
        le::WriteView view = chip.session.write("edit");
        ok(view.create_global_route_batch({chip.route_data(view.root(), {chip.ab, {}}, {.wires = {{3, {1500, 1000}, {20500, 1000}}}, .vias = {}})}));
    }
    EXPECT_EQ(chip.update().routed, 2u);
    EXPECT_NEAR(chip.ohms(chip.ab), 38.0 + 30.0, 1e-9);
    {
        le::WriteView view = chip.session.write("edit");
        ok(view.delete_global_route_batch(view.root().get_layout_global_routes(chip.layout)));
    }
    EXPECT_EQ(chip.update().routed, 0u);
    chip.expect_tree();
}

TEST(GlobalRoutes, ACellMoves)
{
    Estimated chip;
    chip.move("d", {30000, 5000}); // d/A on the route's M5
    Report report = chip.update();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.nets, 1u);
    // The M4 wire down to where it was isn't needed. There are four vias to d/A,
    // as there were with that wire.
    EXPECT_NEAR(chip.wire_um(chip.bd), Routed::kDetourUm - 5.0, 1e-9);
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 5.0, 1e-9);
}

TEST(GlobalRoutes, APinJoinsTheNet)
{
    Estimated chip;
    {
        const auto id = chip.pin(chip.session.read().root(), chip.c, "A");
        ok(chip.session.write("edit").update_pin(id, {.net = chip.bd}));
    }
    EXPECT_FALSE(chip.update().full);
    // c/A is at (20.5, 1), under the M3 wire.
    EXPECT_NEAR(chip.wire_um(chip.bd), Routed::kDetourUm, 1e-9);
    EXPECT_EQ(chip.network(chip.bd)->node_pins.size(), 3u);
}

TEST(GlobalRoutes, TheNetIsDeletedAndComesBack)
{
    Estimated chip;
    ok(chip.session.write("edit").delete_net(chip.bd));
    chip.update();
    EXPECT_TRUE(ok(chip.session.write().undo())); // the update
    EXPECT_TRUE(ok(chip.session.write().undo())); // the deletion
    chip.update();
    chip.expect_detour();
}

TEST(GlobalRoutes, TheNetsRuleChanges)
{
    Estimated chip;
    // M5 twice as wide, and nothing said of M3 and M4.
    const le::NonDefaultRuleId wide = chip.rule("wide", {{5, 200}, {6, 400}});
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms, 1e-9);
    ok(chip.session.write("edit").update_net(chip.bd, {.non_default_rule = wide}));
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 4.5, 1e-9);
    // Its own widths come first.
    ok(chip.session.write("edit").update_global_route(chip.bd_route, {.wire_width = std::vector<std::int64_t>(4, 100)}));
    chip.update();
    chip.expect_detour();
    EXPECT_TRUE(ok(chip.session.write().undo()));
    EXPECT_TRUE(ok(chip.session.write().undo()));
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 4.5, 1e-9);

    const auto layer = chip.session.read().root().get_non_default_rule_layers(wide).front();
    ok(chip.session.write("edit").update_non_default_rule_layer(layer, {.width = 300}));
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 6.0, 1e-9);
    ok(chip.session.write("edit").update_non_default_rule_layer(layer, {.layer_name = "M3"}));
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 20.0 * 2.0 / 3.0, 1e-9);
    ok(chip.session.write("edit").create_non_default_rule_layer({.non_default_rule = wide, .layer_name = "M4", .width = 200}));
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 20.0 * 2.0 / 3.0 - 5.0, 1e-9);
    ok(chip.session.write("edit").delete_non_default_rule_layer(layer));
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.bd), Routed::kDetourOhms - 5.0, 1e-9);
    ok(chip.session.write("edit").delete_non_default_rule(wide));
    chip.update();
    chip.expect_detour();
}

TEST(GlobalRoutes, ALayersValuesChange)
{
    // M7, which only the route uses.
    Estimated chip;
    chip.reroute(chip.bd_route, Routed::straight(7));
    chip.update();
    ok(chip.session.write("edit").update_layer(chip.layers["M7"], {.resistance = 0.1}));
    chip.update();
    EXPECT_NEAR(chip.ohms(chip.bd), 19.0 * 0.5 + 60.0, 1e-9);
    ok(chip.session.write("edit").update_layer(chip.layers["M7"], {.clear_resistance = true}));
    chip.expect_error(update(chip.ctx), {"M7"});
    // No route is on it any more, so nothing needs its values.
    chip.reroute(chip.bd_route, Routed::straight(5));
    chip.update();
    chip.expect_tree();
}

TEST(GlobalRoutes, ALayerIsDeleted)
{
    Estimated chip;
    chip.reroute(chip.bd_route, Routed::straight(8));
    chip.update();
    ok(chip.session.write("edit").delete_layer(chip.layers["M8"]));
    chip.expect_error(update(chip.ctx), {"net bd", "isn't a layer"});
    chip.reroute(chip.bd_route, Routed::straight(5));
    ok(update(chip.ctx));
}

TEST(GlobalRoutes, AreMetalNearOtherNets)
{
    // Two nets of cells beside each other, 0.4 um apart, whose capacitance
    // depends on what is near: when one's route goes elsewhere, the other's
    // falls. Each has the other in the same grid cells.
    Chip chip;
    chip.die({{0, 0}, {60000, 60000}});
    chip.set(dense_model());
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    chip.add("c", chip.inv, {0, 3000});
    chip.add("d", chip.inv, {10000, 3000});
    const le::NetId ab = chip.connect("ab", {"a/Y", "b/A"}), cd = chip.connect("cd", {"c/Y", "d/A"});
    const le::GlobalRouteId route = chip.route(ab, {.wires = {{3, {1500, 1000}, {10500, 1000}}}, .vias = {}});
    chip.route(cd, {.wires = {{3, {1500, 4000}, {10500, 4000}}}, .vias = {}});
    const Options options{.model = "dense"};
    ok(estimate(chip.ctx, options));
    const auto farads = [&](le::NetId net) {
        const le::NetParasiticsData data = chip.network(net).value();
        double total = Chip::farads(data);
        for (const double value : data.cc_farads)
            total += value;
        return total;
    };
    const double near = farads(cd);
    chip.reroute(route, {.wires = {{7, {1500, 1000}, {10500, 1000}}}, .vias = {}});
    chip.update(options);
    const double far = farads(cd);
    EXPECT_LT(far, near);
    chip.reroute(route, {.wires = {{3, {1500, 1000}, {10500, 1000}}}, .vias = {}});
    chip.update(options);
    EXPECT_EQ(farads(cd), near);
    // Deleted, its net has a tree, on M2 and M3 by its length.
    ok(chip.session.write("edit").delete_global_route(route));
    EXPECT_FALSE(chip.update(options).full);
}
