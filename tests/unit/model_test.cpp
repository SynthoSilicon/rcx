// Models: what they refuse, how an estimate uses one, and that an update
// follows it.

#include "chip.hpp"

#include "rcx/model.hpp"

#include <limits>

using namespace rcx;
using namespace rcx::test;

namespace
{
    // Half the LEF's resistance and twice its capacitance on every layer, of
    // which 0.1 fF is coupling, vias of 2 ohm and 0.05 fF, and three corners.
    Model make_model(const std::string &name = "m")
    {
        Model model{.name = name, .layers = {}, .vias = {}, .corners = {}};
        for (int i = 1; i <= 8; ++i)
        {
            const bool wide = i >= 6;
            model.layers.push_back({.name = "M" + std::to_string(i),
                                    .width_um = wide ? 0.2 : 0.1,
                                    .ohms = wide ? 0.125 : i >= 4 ? 0.5 : 1.0,
                                    .ground_femtofarads = 0.12,
                                    .coupling_femtofarads = 0.10});
            if (i > 1)
                model.vias.push_back({.name = "V" + std::to_string(i - 1), .ohms = 2.0, .femtofarads = 0.05});
        }
        model.corners = {{.name = "typ"}, {.name = "max", .resistance_scale = 1.5, .capacitance_scale = 1.25}, {.name = "min", .capacitance_scale = 0.75}};
        return model;
    }

    void expect_error(const auto &result, const std::string &text)
    {
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().find(text), std::string::npos) << result.error();
    }

    // Two cells 10 um apart: a net of 9 um on M3, from pins on M1.
    struct Pair : Chip
    {
        le::NetId net;

        Pair()
        {
            add("a", inv, {0, 0});
            add("b", inv, {10000, 0});
            net = connect("n", {"a/Y", "b/A"});
            set(make_model());
        }

        double ohms()
        {
            const auto data = network(net);
            double total = 0.0;
            for (const double value : data->res_ohms)
                total += value;
            return total;
        }
        // To ground, and to wires that aren't named.
        double ground() { return farads(*network(net)) * 1e15; }
        double coupling()
        {
            const auto data = network(net);
            double total = 0.0;
            for (const double value : data->cc_farads)
                total += value;
            for (const le::NetParasiticsId other : data->cc_other)
                EXPECT_FALSE(other.valid());
            return total * 1e15;
        }
    };
}

TEST(Model, RefusesWrongValues)
{
    Model model;
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    const ModelLayer good{.name = "M1", .width_um = 0.1, .ohms = 2.0, .ground_femtofarads = 0.2, .coupling_femtofarads = 0.1};
    for (const double wrong : {0.0, -1.0, inf, nan})
    {
        ModelLayer layer = good;
        layer.width_um = wrong;
        expect_error(add_layer(model, layer), "its width must be a number above 0");
        layer = good;
        layer.ohms = wrong;
        expect_error(add_layer(model, layer), "its resistance must be a number above 0");
        expect_error(add_via(model, {.name = "V1", .ohms = wrong}), "its resistance must be a number above 0");
        expect_error(add_corner(model, {.name = "c", .resistance_scale = wrong}), "its resistance scale must be a number above 0");
        expect_error(add_corner(model, {.name = "c", .capacitance_scale = wrong}), "its capacitance scale must be a number above 0");
        if (wrong == 0.0)
            continue;
        expect_error(add_via(model, {.name = "V1", .ohms = 1.0, .femtofarads = wrong}), "its capacitance must be a number of 0 or more");
        layer = good;
        layer.ground_femtofarads = wrong;
        expect_error(add_layer(model, layer), "its ground capacitance must be a number of 0 or more");
        layer = good;
        layer.coupling_femtofarads = wrong;
        expect_error(add_layer(model, layer), "its coupling capacitance must be a number of 0 or more");
    }
    // A table, or two values: not both.
    ModelLayer both = good;
    both.table = table_of({}, 0.1);
    expect_error(add_layer(model, both), "it has a table, and a capacitance apart from it");
    both.ground_femtofarads = both.coupling_femtofarads = 0.0;
    both.table->rows.pop_back();
    expect_error(add_layer(model, both), "its table has no row for gap none, above 1, below 1");
    // 0.2 pF or 0.2 aF a micron in all: the wrong unit. So is none.
    for (const auto &[ground, coupling] : {std::pair{100.0, 100.0}, {0.1, 200.0}, {0.0001, 0.0001}, {0.0, 0.0}})
        expect_error(add_layer(model, {.name = "M1", .width_um = 0.1, .ohms = 2.0, .ground_femtofarads = ground, .coupling_femtofarads = coupling}),
                     "fF per micron in all, where wires have about 0.05 to 0.5: check the unit");
    ModelLayer unnamed = good;
    unnamed.name.clear();
    expect_error(add_layer(model, unnamed), "a layer needs a name");
    EXPECT_TRUE(model.layers.empty() && model.vias.empty() && model.corners.empty());

    ok(add_layer(model, good));
    ok(add_via(model, {.name = "V1", .ohms = 1.0}));
    ok(add_corner(model, {.name = "c"}));
    expect_error(add_layer(model, good), "has layer M1 already");
    expect_error(add_via(model, {.name = "V1", .ohms = 1.0}), "has via V1 already");
    expect_error(add_corner(model, {.name = "c"}), "has corner c already");
    // Either part may be none of it.
    ok(add_layer(model, {.name = "M2", .width_um = 0.1, .ohms = 2.0, .ground_femtofarads = 0.2}));
    ok(add_layer(model, {.name = "M3", .width_um = 0.1, .ohms = 2.0, .coupling_femtofarads = 0.2}));
}

TEST(Model, RefusesWrongValuesOfACorner)
{
    const Model model = make_model();
    const ModelLayer layer = model.layers[2];
    const ModelVia via = model.vias[1];
    ModelCorner corner{.name = "c"};
    ModelLayer wrong = layer;
    wrong.name = "M9";
    expect_error(add_layer(model, corner, wrong), "the model has no layer M9: give it before the corner");
    wrong = layer;
    wrong.width_um = 0.2;
    expect_error(add_layer(model, corner, wrong), "its width is 0.2 um, and 0.1 um in the model");
    wrong = layer;
    wrong.ohms = 0.0;
    expect_error(add_layer(model, corner, wrong), "its resistance must be a number above 0");
    wrong = layer;
    wrong.coupling_femtofarads = 200.0;
    expect_error(add_layer(model, corner, wrong), "check the unit");
    expect_error(add_via(model, corner, {.name = "V9", .ohms = 1.0}), "the model has no via V9: give it before the corner");
    expect_error(add_via(model, corner, {.name = "V2"}), "its resistance must be a number above 0");
    EXPECT_TRUE(corner.layers.empty() && corner.vias.empty());
    ok(add_layer(model, corner, layer));
    ok(add_via(model, corner, via));
    expect_error(add_layer(model, corner, layer), "corner c has layer M3 already");
    // A table if the model has one, and only then.
    ModelCorner other{.name = "o"};
    const Model dense = dense_model();
    expect_error(add_layer(dense, other, layer), "it has a table in the model, so it needs one here too");
    expect_error(add_layer(model, other, dense.layers[2]), "it has no table in the model, so it can't have one here");
    ModelLayer wide = dense.layers[2];
    wide.table->rows[0].above = 2.0;
    expect_error(add_layer(dense, other, wide), "above is a share from 0 to 1, not 2");
    EXPECT_TRUE(other.layers.empty());
    ok(add_layer(dense, other, dense.layers[2]));
    expect_error(add_via(model, corner, via), "corner c has via V2 already");

    // The same for one that is filled in by hand.
    const auto with = [&](const auto &change) {
        Model changed = model;
        ModelCorner by_hand = corner;
        change(by_hand);
        const auto added = add_corner(changed, by_hand);
        EXPECT_EQ(changed.corners.size(), model.corners.size() + added.has_value());
        return added;
    };
    ok(with([](ModelCorner &) {}));
    expect_error(with([](ModelCorner &c) { c.layers.push_back(c.layers[0]); }), "M3 at corner c: corner c has layer M3 already");
    expect_error(with([](ModelCorner &c) { c.layers[0].ohms = -1.0; }), "M3 at corner c: its resistance must be a number above 0");
    expect_error(with([](ModelCorner &c) { c.vias[0].name = "V9"; }), "V9 at corner c: the model has no via V9");
}

TEST(Model, OnlyAWholeOneIsKept)
{
    Chip chip;
    ok(set_model(chip.ctx, make_model()));
    Model other = make_model();
    other.layers[3].ohms = -1.0;
    expect_error(set_model(chip.ctx, other), "its resistance must be");
    other = make_model();
    other.vias.clear();
    expect_error(set_model(chip.ctx, other), "it has no vias");
    other = make_model();
    other.layers.resize(1);
    expect_error(set_model(chip.ctx, other), "fewer than two layers");
    expect_error(set_model(chip.ctx, make_model("")), "a model needs a name");
    // The one before is still there.
    EXPECT_EQ(ok(get_model(chip.ctx, "m")), make_model());
    // With where it's from.
    other = make_model();
    other.notes = {"from a file"};
    ok(set_model(chip.ctx, other));
    EXPECT_EQ(ok(get_model(chip.ctx, "m")), other);
    expect_error(get_model(chip.ctx, "x"), "there is no model x: there is m");
    expect_error(get_model(chip.fresh, "x"), "there is no model x: source a model file first");
}

TEST(Model, TakesThePlaceOfTheLefsValues)
{
    Pair pair;
    const Wires wires = ok(rcx::wires(pair.ctx, {.model = "m", .model_corner = "typ"}));
    EXPECT_DOUBLE_EQ(wires.layers[2].ohms, 1.0);
    EXPECT_DOUBLE_EQ(wires.layers[2].ground_farads, 0.12e-15);
    EXPECT_DOUBLE_EQ(wires.layers[2].coupling_farads, 0.10e-15);
    EXPECT_EQ(wires.via_ohms, std::vector<double>(7, 2.0));
    EXPECT_DOUBLE_EQ(wires.via_farads[6], 0.05e-15);

    const Report report = ok(estimate(pair.ctx, {.model = "m", .model_corner = "max"}));
    EXPECT_EQ(report.model, "m");
    EXPECT_EQ(report.model_corner, "max");
    // Two vias at each end, and 9 um of M3.
    EXPECT_NEAR(pair.ohms(), 1.5 * (4 * 2.0 + 9 * 1.0), 1e-9);
    EXPECT_NEAR(pair.ground(), 1.25 * (4 * 0.05 + 9 * 0.12), 1e-9);
    EXPECT_NEAR(pair.coupling(), 1.25 * 9 * 0.10, 1e-9);
    EXPECT_NEAR(report.wire_um, 9.0, 1e-9);

    // And without one, the LEF's again.
    ok(estimate(pair.ctx, {}));
    EXPECT_NEAR(pair.ohms(), 4 * 5.0 + 9 * 2.0, 1e-9);
    EXPECT_NEAR(pair.ground(), 9 * 0.11, 1e-9);
    EXPECT_EQ(pair.coupling(), 0.0);
}

TEST(Model, ACornersOwnValues)
{
    Pair pair;
    Model model = make_model();
    // M3 and V2 as they are given, and V1 by the factors.
    model.corners[1].layers = {{.name = "M3", .width_um = 0.1, .ohms = 3.0, .ground_femtofarads = 0.2, .coupling_femtofarads = 0.3}};
    model.corners[1].vias = {{.name = "V2", .ohms = 7.0, .femtofarads = 0.01}};
    pair.set(model);
    ok(estimate(pair.ctx, {.model = "m", .model_corner = "max"}));
    EXPECT_NEAR(pair.ohms(), 2 * (1.5 * 2.0 + 7.0) + 9 * 3.0, 1e-9);
    EXPECT_NEAR(pair.ground(), 2 * (1.25 * 0.05 + 0.01) + 9 * 0.2, 1e-9);
    EXPECT_NEAR(pair.coupling(), 9 * 0.3, 1e-9);
    const Wires wires = ok(rcx::wires(pair.ctx, {.model = "m", .model_corner = "max"}));
    EXPECT_DOUBLE_EQ(wires.layers[1].ohms, 1.5);
    EXPECT_DOUBLE_EQ(wires.layers[1].coupling_farads, 1.25 * 0.1e-15);
    // The other corners are as they were.
    ok(estimate(pair.ctx, {.model = "m", .model_corner = "typ"}));
    EXPECT_NEAR(pair.ohms(), 17.0, 1e-9);
    EXPECT_NEAR(pair.ground(), 4 * 0.05 + 9 * 0.12, 1e-9);
    EXPECT_NEAR(pair.coupling(), 9 * 0.10, 1e-9);
}

TEST(Model, CouplingAlone)
{
    // No capacitance to ground on any node.
    Pair pair;
    Model model = make_model();
    for (ModelLayer &layer : model.layers)
        layer.ground_femtofarads = 0.0;
    for (ModelVia &via : model.vias)
        via.femtofarads = 0.0;
    pair.set(model);
    ok(estimate(pair.ctx, {.model = "m", .model_corner = "typ"}));
    EXPECT_TRUE(pair.network(pair.net)->cap_farads.empty());
    EXPECT_NEAR(pair.coupling(), 9 * 0.10, 1e-9);
}

TEST(Model, NeedsNoValuesInTheLef)
{
    Pair pair;
    {
        le::WriteView view = pair.session.write("edit");
        for (const auto &[name, layer] : pair.layers)
            ok(view.update_layer(layer, {.clear_width = true, .clear_resistance = true, .clear_capacitance = true, .clear_edge_cap = true}));
    }
    ok(estimate(pair.ctx, {.model = "m", .model_corner = "typ"}));
    EXPECT_NEAR(pair.ohms(), 4 * 2.0 + 9 * 1.0, 1e-9);
    EXPECT_DOUBLE_EQ(ok(rcx::wires(pair.ctx, {.model = "m", .model_corner = "typ"})).layers[2].width_um, 0.1);
}

TEST(Model, WhichCorner)
{
    Pair pair;
    expect_error(estimate(pair.ctx, {.model = "m"}), "model m has several corners: name one of typ, max, min");
    expect_error(estimate(pair.ctx, {.model = "m", .model_corner = "x"}), "model m has no corner x");
    expect_error(estimate(pair.ctx, {.model_corner = "typ"}), "a model's corner needs a model");
    expect_error(estimate(pair.ctx, {.model = "x"}), "there is no model x");
    expect_error(rcx::wires(pair.ctx, {.model = "m"}), "several corners");
    expect_error(rcx::wires(pair.ctx, {.model = "x"}), "there is no model x");
    EXPECT_TRUE(pair.session.read().root().get_rc_corner_ids().empty());

    // The RC corner's name, unless another is given.
    EXPECT_EQ(ok(estimate(pair.ctx, {.corner = "max", .model = "m"})).model_corner, "max");
    EXPECT_NEAR(pair.ohms(), 1.5 * 17.0, 1e-9);
    EXPECT_EQ(ok(estimate(pair.ctx, {.corner = "max", .model = "m", .model_corner = "min"})).model_corner, "min");
    EXPECT_NEAR(pair.ohms(), 17.0, 1e-9);

    // The only one, or none.
    Model model = make_model();
    model.corners.resize(1);
    pair.set(model);
    EXPECT_EQ(ok(estimate(pair.ctx, {.corner = "max", .model = "m"})).model_corner, "typ");
    model.corners.clear();
    pair.set(model);
    EXPECT_EQ(ok(estimate(pair.ctx, {.corner = "max", .model = "m"})).model_corner, "");
    EXPECT_NEAR(pair.ground(), 4 * 0.05 + 9 * 0.12, 1e-9);
}

TEST(Model, SaysWhatItLacksForTheLayers)
{
    Pair pair;
    const Options options{.model = "m", .model_corner = "typ"}; // M2 to M6
    const auto without = [&](const auto &change) {
        Model model = make_model();
        change(model);
        pair.set(model);
        return rcx::wires(pair.ctx, options);
    };
    expect_error(without([](Model &model) { std::erase_if(model.layers, [](const ModelLayer &layer) { return layer.name == "M4"; }); }),
                 "model m has no layer M4");
    expect_error(without([](Model &model) { std::erase_if(model.vias, [](const ModelVia &via) { return via.name == "V1"; }); }), "model m has no via V1");
    expect_error(without([](Model &model) { std::erase_if(model.vias, [](const ModelVia &via) { return via.name == "V4"; }); }), "model m has no via V4");
    expect_error(without([](Model &model) { model.layers[7].width_um = 0.4; }), "0.4 um wide on layer M8, and the LEF's are 0.2 um");
    // What no wire goes on may be missing: the default layers end at M5.
    const auto wires = without([](Model &model) {
        std::erase_if(model.layers, [](const ModelLayer &layer) { return layer.name == "M1" || layer.name > "M5"; });
        std::erase_if(model.vias, [](const ModelVia &via) { return via.name > "V4"; });
    });
    EXPECT_EQ(ok(wires).layers[0].ohms, 0.0);
    EXPECT_EQ(ok(wires).via_ohms[4], 0.0);
}

TEST(Model, APinAboveTheWires)
{
    // Its vias are in the model or left out.
    Pair pair;
    const auto die_pin = [&](const std::string &layer) {
        le::WriteView view = pair.session.write("edit");
        const le::TerminalId terminal = view.root().get_terminal_by_name(view.root().get_design_abstract(pair.inv), "A");
        const le::ShapeId shape = view.root().get_terminal_port_shapes(view.root().get_terminal_ports(terminal).front()).front();
        ok(view.update_shape(shape, {.layer = pair.layers.at(layer)}));
    };
    die_pin("M7");
    const Options options{.model = "m", .model_corner = "typ"};
    ok(estimate(pair.ctx, options));
    EXPECT_NEAR(pair.ohms(), 2 * 2.0 + 9 * 1.0 + 4 * 2.0, 1e-9); // M1 up to M3, along it, and up to M7
    Model model = make_model();
    std::erase_if(model.vias, [](const ModelVia &via) { return via.name > "V4"; });
    pair.set(model);
    pair.update(options);
    EXPECT_NEAR(pair.ohms(), 2 * 2.0 + 9 * 1.0 + 2 * 2.0, 1e-9);
}

TEST(Model, TwoCutLayersBetweenTwoRoutingLayers)
{
    Pair pair;
    {
        // At the end of the stack: V8 and V8B, then M9.
        le::WriteView view = pair.session.write("edit");
        for (const char *cut : {"V8", "V8B"})
            ok(view.create_layer({.technology = pair.technology, .name = cut, .type = "CUT"}));
        ok(view.create_layer({.technology = pair.technology, .name = "M9", .type = "ROUTING", .direction = le::RoutingDirection::H, .width = 200}));
    }
    Model model = make_model();
    model.layers.push_back({.name = "M9", .width_um = 0.2, .ohms = 0.1, .ground_femtofarads = 0.2});
    model.vias.push_back({.name = "V8", .ohms = 1.0, .femtofarads = 0.02});
    const Options options{.min_layer = "M8", .max_layer = "M9", .model = "m", .model_corner = "typ"};
    pair.set(model);
    expect_error(rcx::wires(pair.ctx, options), "model m has no via V8B");
    model.vias.push_back({.name = "V8B", .ohms = 3.0, .femtofarads = 0.03});
    pair.set(model);
    const Wires wires = ok(rcx::wires(pair.ctx, options));
    EXPECT_DOUBLE_EQ(wires.via_ohms[7], 4.0);
    EXPECT_NEAR(wires.via_farads[7], 0.05e-15, 1e-28);
}

// What an estimate saves of it: `wires`.

TEST(Model, AnUpdateFollowsEachValue)
{
    Pair pair;
    const Options options{.model = "m", .model_corner = "max"};
    ok(estimate(pair.ctx, options));
    EXPECT_EQ(pair.update(options).nets, 0u);
    Model model = make_model();
    // What M3, V1 and V2 give the net: two of each via and 9 um.
    const auto expect_change = [&](double ohms, double ground, double coupling) {
        pair.set(model);
        const Report report = pair.update(options);
        EXPECT_TRUE(report.full);
        EXPECT_EQ(report.updated, 1u);
        EXPECT_NEAR(pair.ohms(), ohms, 1e-9);
        EXPECT_NEAR(pair.ground(), ground, 1e-9);
        EXPECT_NEAR(pair.coupling(), coupling, 1e-9);
    };
    model.layers[2].ohms = 2.0;
    expect_change(1.5 * (8.0 + 18.0), 1.25 * (0.2 + 9 * 0.12), 1.25 * 0.9);
    model.layers[2].ground_femtofarads = 0.3;
    expect_change(1.5 * (8.0 + 18.0), 1.25 * (0.2 + 2.7), 1.25 * 0.9);
    model.layers[2].coupling_femtofarads = 0.2;
    expect_change(1.5 * (8.0 + 18.0), 1.25 * (0.2 + 2.7), 1.25 * 1.8);
    model.vias[1].ohms = 3.0;
    expect_change(1.5 * (10.0 + 18.0), 1.25 * (0.2 + 2.7), 1.25 * 1.8);
    model.vias[1].femtofarads = 0.1;
    expect_change(1.5 * (10.0 + 18.0), 1.25 * (0.3 + 2.7), 1.25 * 1.8);
    model.corners[1].resistance_scale = 2.0;
    expect_change(2.0 * (10.0 + 18.0), 1.25 * (0.3 + 2.7), 1.25 * 1.8);
    model.corners[1].capacitance_scale = 1.0;
    expect_change(2.0 * (10.0 + 18.0), 0.3 + 2.7, 1.8);
    // The corner's own, first the same as they were, and each in turn.
    model.corners[1].layers = {{.name = "M3", .width_um = 0.1, .ohms = 4.0, .ground_femtofarads = 0.3, .coupling_femtofarads = 0.2}};
    model.corners[1].vias = {{.name = "V2", .ohms = 6.0, .femtofarads = 0.1}};
    pair.set(model);
    EXPECT_EQ(pair.update(options).nets, 0u);
    ModelLayer &own = model.corners[1].layers[0];
    own.ohms = 3.0;
    expect_change(2.0 * 10.0 + 27.0, 0.3 + 2.7, 1.8);
    own.ground_femtofarads = 0.4;
    expect_change(2.0 * 10.0 + 27.0, 0.3 + 3.6, 1.8);
    own.coupling_femtofarads = 0.1;
    expect_change(2.0 * 10.0 + 27.0, 0.3 + 3.6, 0.9);
    model.corners[1].vias[0].ohms = 5.0;
    expect_change(2.0 * 4.0 + 10.0 + 27.0, 0.3 + 3.6, 0.9);
    model.corners[1].vias[0].femtofarads = 0.2;
    expect_change(2.0 * 4.0 + 10.0 + 27.0, 0.5 + 3.6, 0.9);
    model.corners[1].layers.clear();
    expect_change(2.0 * 4.0 + 10.0 + 2.0 * 18.0, 0.5 + 2.7, 1.8);
    // Another corner's value, or the same model again, changes nothing.
    model.corners[2].capacitance_scale = 0.5;
    model.corners[2].layers = {model.layers[2]};
    pair.set(model);
    EXPECT_EQ(pair.update(options).nets, 0u);
}

// And its route factors, which are in `wires` too.

TEST(Model, AnUpdateFollowsEachRouteFactor)
{
    Pair pair;
    const Options options{.model = "m", .model_corner = "max"};
    ok(estimate(pair.ctx, options));
    Model model = make_model();
    model.route_factors = {{.name = "M3"}, {.name = "V2"}};
    pair.set(model);
    EXPECT_EQ(pair.update(options).nets, 0u); // all of them 1
    // M3 has 9 um, and there are two of V1 and V2.
    const auto expect_change = [&](double ohms, double ground, double coupling) {
        pair.set(model);
        const Report report = pair.update(options);
        EXPECT_TRUE(report.full);
        EXPECT_EQ(report.updated, 1u);
        EXPECT_NEAR(pair.ohms(), 1.5 * ohms, 1e-9);
        EXPECT_NEAR(pair.ground(), 1.25 * ground, 1e-9);
        EXPECT_NEAR(pair.coupling(), 1.25 * coupling, 1e-9);
    };
    model.route_factors[0].resistance = 2.0;
    expect_change(8.0 + 18.0, 0.2 + 1.08, 0.9);
    model.route_factors[0].ground_capacitance = 0.5;
    expect_change(8.0 + 18.0, 0.2 + 0.54, 0.9);
    model.route_factors[0].coupling_capacitance = 3.0;
    expect_change(8.0 + 18.0, 0.2 + 0.54, 2.7);
    model.route_factors[1].resistance = 3.0;
    expect_change(4.0 + 12.0 + 18.0, 0.2 + 0.54, 2.7);
    model.route_factors[1].ground_capacitance = 0.0;
    expect_change(4.0 + 12.0 + 18.0, 0.1 + 0.54, 2.7);
    // Those of a layer that the net isn't on change nothing in it.
    model.route_factors.push_back({.name = "M5", .resistance = 2.0});
    pair.set(model);
    EXPECT_EQ(pair.update(options).updated, 0u);
    model.route_factors.clear();
    expect_change(8.0 + 9.0, 0.2 + 1.08, 0.9);
}

TEST(Model, AnUpdateFollowsEachRouteFactorOfATable)
{
    Pair pair;
    pair.add("c", pair.inv, {0, 200});
    pair.add("d", pair.inv, {10000, 200});
    pair.connect("beside", {"c/Y", "d/A"});
    pair.die({{0, 0}, {20000, 20000}});
    Model model = dense_model("m");
    pair.set(model);
    const Options options{.model = "m"};
    ok(estimate(pair.ctx, options));
    const double ground = pair.ground(), coupling = pair.coupling();
    EXPECT_GT(coupling, 0.01);
    model.route_factors = {{.name = "M3", .ground_capacitance = 0.5}};
    pair.set(model);
    EXPECT_EQ(pair.update(options).updated, 2u);
    EXPECT_NEAR(pair.ground(), 0.5 * ground, 1e-9);
    EXPECT_NEAR(pair.coupling(), coupling, 1e-9);
    model.route_factors[0].coupling_capacitance = 1.5;
    pair.set(model);
    EXPECT_EQ(pair.update(options).updated, 2u);
    EXPECT_NEAR(pair.ground(), 0.5 * ground, 1e-9);
    EXPECT_NEAR(pair.coupling(), 1.5 * coupling, 1e-9);
}

TEST(Model, RefusesWrongRouteFactors)
{
    Model model = make_model();
    expect_error(add_route_factors(model, {.name = "M9"}), "the model has no layer or via M9");
    expect_error(add_route_factors(model, {.name = "M1", .resistance = 0.0}), "its resistance factor must be");
    expect_error(add_route_factors(model, {.name = "M1", .ground_capacitance = -0.1}), "its ground capacitance factor must be");
    expect_error(add_route_factors(model, {.name = "M1", .coupling_capacitance = std::numeric_limits<double>::infinity()}), "its coupling capacitance factor must be");
    expect_error(add_route_factors(model, {.name = "V1", .coupling_capacitance = 1.1}), "a via has no coupling capacitance");
    EXPECT_TRUE(model.route_factors.empty());
    ok(add_route_factors(model, {.name = "M1", .ground_capacitance = 0.0, .coupling_capacitance = 0.0}));
    expect_error(add_route_factors(model, {.name = "M1"}), "has route factors for M1 already");
    ok(add_route_factors(model, {.name = "V1", .resistance = 2.0}));
    EXPECT_EQ(route_factors_of(model, "V1").resistance, 2.0);
    EXPECT_EQ(route_factors_of(model, "V2"), (RouteFactors{.name = "V2"}));
    // Those for global routes are apart.
    EXPECT_EQ(route_factors_of(model, "V1", Wiring::GLOBAL_ROUTE), (RouteFactors{.name = "V1"}));
    ok(add_route_factors(model, {.name = "V1", .resistance = 3.0}, Wiring::GLOBAL_ROUTE));
    expect_error(add_route_factors(model, {.name = "V1"}, Wiring::GLOBAL_ROUTE), "has route factors for V1, for global routes, already");
    EXPECT_EQ(route_factors_of(model, "V1").resistance, 2.0);
    EXPECT_EQ(route_factors_of(model, "V1", Wiring::GLOBAL_ROUTE).resistance, 3.0);
    // A model with a wrong one isn't kept.
    Chip chip;
    ok(set_model(chip.ctx, model));
    EXPECT_EQ(ok(get_model(chip.ctx, "m")), model);
    Model other = model;
    model.route_factors.push_back({.name = "M2", .resistance = -1.0});
    expect_error(set_model(chip.ctx, model), "its resistance factor must be");
    other.global_route_factors.push_back({.name = "M2", .ground_capacitance = -1.0});
    expect_error(set_model(chip.ctx, other), "its ground capacitance factor must be");
}

TEST(Model, ItsChecksumIsOfItsValuesAtACorner)
{
    const Model model = make_model();
    const std::string sum = checksum(model, "typ");
    Model other = model;
    other.name = "x";
    other.notes = {"from a file"};
    other.route_factors = other.global_route_factors = {{.name = "M1", .resistance = 2.0}};
    other.corners[1].resistance_scale = 3.0;
    EXPECT_EQ(checksum(other, "typ"), sum);
    EXPECT_NE(checksum(other, "max"), checksum(model, "max"));
    const auto expect_another = [&](auto change) {
        Model changed = model;
        change(changed);
        EXPECT_NE(checksum(changed, "typ"), sum);
    };
    expect_another([](Model &m) { m.layers[4].width_um = 0.11; });
    expect_another([](Model &m) { m.layers[4].ohms *= 1.0 + 1e-15; });
    expect_another([](Model &m) { m.layers[4].ground_femtofarads = 0.13; });
    expect_another([](Model &m) { m.layers[4].coupling_femtofarads = 0.13; });
    expect_another([](Model &m) { m.layers[4].table = table_of({}, 0.1); });
    expect_another([](Model &m) { m.vias[2].ohms = 0.13; });
    expect_another([](Model &m) { m.vias[2].femtofarads = 0.13; });
    expect_another([](Model &m) { m.corners[0].resistance_scale = 1.1; });
    expect_another([](Model &m) { m.corners[0].vias = {m.vias[0]}, m.corners[0].vias[0].ohms = 9.0; });
    Model table = model;
    table.layers[4].table = table_of({}, 0.1);
    const std::string with_table = checksum(table, "typ");
    scale(*table.layers[4].table, &Capacitance::over, 1.01);
    EXPECT_NE(checksum(table, "typ"), with_table);
}

TEST(Model, AnUpdateKeepsItsCornerWhenTheRcCornerIsRenamed)
{
    Pair pair;
    ok(estimate(pair.ctx, {.corner = "max", .model = "m"}));
    {
        const le::RcCornerId corner = pair.session.read().root().get_rc_corner_ids().front();
        ok(pair.session.write("edit").update_rc_corner(corner, {.name = "min"}));
    }
    EXPECT_EQ(ok(update(pair.ctx)).front().model_corner, "max");
    EXPECT_NEAR(pair.ohms(), 1.5 * 17.0, 1e-9);
}

TEST(Model, AnUpdateUsesTheCornerOfAModelThatHadNone)
{
    Pair pair;
    Model model = make_model();
    model.corners.clear();
    pair.set(model);
    ok(estimate(pair.ctx, {.model = "m"}));
    EXPECT_NEAR(pair.ohms(), 17.0, 1e-9);
    model.corners = {{.name = "slow", .resistance_scale = 2.0}};
    pair.set(model);
    EXPECT_EQ(pair.update({.model = "m"}).model_corner, "slow");
    EXPECT_NEAR(pair.ohms(), 34.0, 1e-9);
    // And keeps it when there are more.
    model.corners.push_back({.name = "fast"});
    pair.set(model);
    EXPECT_EQ(pair.update({.model = "m", .model_corner = "slow"}).model_corner, "slow");
}

TEST(Model, AnUpdateWhoseModelNoLongerFitsChangesNothing)
{
    Pair pair;
    const Options options{.model = "m", .model_corner = "max"};
    ok(estimate(pair.ctx, options));
    const auto before = pair.network(pair.net);
    pair.move("b", {20000, 0});
    Model model = make_model();
    model.corners.pop_back();
    model.corners.pop_back();
    pair.set(model);
    expect_error(update(pair.ctx), "model m has no corner max");
    model = make_model();
    model.layers[4].width_um = 0.3;
    pair.set(model);
    expect_error(update(pair.ctx), "0.3 um wide on layer M5");
    model.layers[4] = {.name = "MX", .width_um = 0.1, .ohms = 1.0, .ground_femtofarads = 0.1};
    pair.set(model);
    expect_error(update(pair.ctx), "model m has no layer M5");
    model = make_model();
    model.vias[3].name = "VX";
    pair.set(model);
    expect_error(update(pair.ctx), "model m has no via V4");
    EXPECT_EQ(pair.network(pair.net)->res_ohms, before->res_ohms);
    // Right again, and the move isn't lost.
    pair.set(make_model());
    EXPECT_EQ(pair.update(options).updated, 1u);
    EXPECT_NEAR(pair.ohms(), 1.5 * (8.0 + 19.0 * 0.5 + 8.0), 1e-9);
}

TEST(Model, ALefWidthThatChangesIsNoticed)
{
    Pair pair;
    const Options options{.model = "m", .model_corner = "typ"};
    ok(estimate(pair.ctx, options));
    ok(pair.session.write("edit").update_layer(pair.layers.at("M3"), {.width = 150}));
    expect_error(update(pair.ctx), "0.1 um wide on layer M3, and the LEF's are 0.15 um");
    ok(pair.session.write().undo());
    pair.update(options);
    // Its R and C in the LEF don't matter.
    ok(pair.session.write("edit").update_layer(pair.layers.at("M3"), {.resistance = 7.0, .capacitance = 1.0}));
    EXPECT_EQ(pair.update(options).updated, 0u);
}

TEST(Model, AfterUndo)
{
    // Undo takes the networks back, not the model.
    Pair pair;
    const Options options{.model = "m", .model_corner = "typ"};
    ok(estimate(pair.ctx, options));
    Model model = make_model();
    model.layers[2].ohms = 2.0;
    pair.set(model);
    pair.update(options);
    EXPECT_NEAR(pair.ohms(), 26.0, 1e-9);
    ok(pair.session.write().undo());
    EXPECT_NEAR(pair.ohms(), 17.0, 1e-9);
    EXPECT_EQ(pair.update(options).updated, 1u);
    EXPECT_NEAR(pair.ohms(), 26.0, 1e-9);
}

TEST(Model, WritesWhatMakesItAgain)
{
    Model model{.name = "odd name$[x]", .layers = {}, .vias = {}, .corners = {}};
    ok(add_layer(model, {.name = "M{1", .width_um = 0.1 + 0.2, .ohms = 1.0 / 3.0, .ground_femtofarads = 0.123456789012345678, .coupling_femtofarads = 0.1}));
    ok(add_via(model, {.name = "V;1", .ohms = 1e-9, .femtofarads = 0.0}));
    ok(add_corner(model, {.name = "a b"}));
    ok(add_corner(model, {.name = "own", .resistance_scale = 1.1, .layers = model.layers, .vias = model.vias}));
    model.corners[1].layers[0].ohms = 0.5;
    ok(add_route_factors(model, {.name = "M{1", .resistance = 1.0 / 3.0, .ground_capacitance = 0.0, .coupling_capacitance = 1.25}));
    ok(add_route_factors(model, {.name = "V;1", .resistance = 1.5}));
    ok(add_route_factors(model, {.name = "V;1", .resistance = 1.25}, Wiring::GLOBAL_ROUTE));
    EXPECT_EQ(to_tcl(model), R"(rcx_model odd\ name\$\[x\] {
    rcx_units -length um -resistance ohm -capacitance fF
    rcx_layer M\{1 -width 0.30000000000000004 -resistance 0.3333333333333333 -ground_capacitance 0.12345678901234568 -coupling_capacitance 0.1
    rcx_via V\;1 -resistance 1e-09 -capacitance 0
    rcx_route_factors M\{1 -resistance 0.3333333333333333 -ground_capacitance 0 -coupling_capacitance 1.25
    rcx_route_factors V\;1 -resistance 1.5 -ground_capacitance 1
    rcx_route_factors V\;1 -global_routes -resistance 1.25 -ground_capacitance 1
    rcx_corner a\ b -resistance_scale 1 -capacitance_scale 1
    rcx_corner own -resistance_scale 1.1 -capacitance_scale 1 {
        rcx_layer M\{1 -width 0.30000000000000004 -resistance 0.5 -ground_capacitance 0.12345678901234568 -coupling_capacitance 0.1
        rcx_via V\;1 -resistance 1e-09 -capacitance 0
    }
}
)");
}

TEST(Model, StartsWithWhereItIsFrom)
{
    Model model{.name = "m", .layers = {}, .vias = {}, .corners = {}, .notes = {"From a file", "", "exit\nexit\rexit\x1a", "a\\"}};
    const std::string text = to_tcl(model);
    // Each stays a comment, whatever is in it.
    EXPECT_TRUE(text.starts_with("# From a file\n# \n# exit exit exit \n# a\\ \n\nrcx_model m {\n")) << text;
    model.notes.clear();
    EXPECT_TRUE(to_tcl(model).starts_with("rcx_model m {\n"));
}

TEST(Model, WritesATableThatMakesItAgain)
{
    // The text is read again in tests/tcl/rcx_test.tcl.
    Model model{.name = "m", .layers = {}, .vias = {}, .corners = {}};
    CapacitanceTable table;
    for (const double gap : {CapacitanceTable::kNone, 0.1})
        for (const double above : {1.0, 0.0})
            table.rows.push_back({.gap_um = gap, .above = above, .femtofarads = {.ground = 0.1, .beside = gap == 0.1 ? 0.05 : 0.0, .over = above / 8.0}});
    ok(add_layer(model, {.name = "M1", .width_um = 0.1, .ohms = 2.0, .table = table}));
    ok(add_corner(model, {.name = "own", .layers = model.layers}));
    scale(*model.corners[0].layers[0].table, &Capacitance::ground, 2.0);
    EXPECT_EQ(to_tcl(model), R"(rcx_model m {
    rcx_units -length um -resistance ohm -capacitance fF
    rcx_layer M1 -width 0.1 -resistance 2 -table {
        gap   above  below  ground  beside  over   under
        0.1   0      0      0.1     0.05    0      0
        0.1   1      0      0.1     0.05    0.125  0
        none  0      0      0.1     0       0      0
        none  1      0      0.1     0       0.125  0
    }
    rcx_corner own -resistance_scale 1 -capacitance_scale 1 {
        rcx_layer M1 -width 0.1 -resistance 2 -table {
            gap   above  below  ground  beside  over   under
            0.1   0      0      0.2     0.05    0      0
            0.1   1      0      0.2     0.05    0.125  0
            none  0      0      0.2     0       0      0
            none  1      0      0.2     0       0.125  0
        }
    }
}
)");
}
