// R and C from the Technology, and which layers wires go on.

#include "chip.hpp"

#include "rcx/wires.hpp"

using namespace rcx;
using namespace rcx::test;

namespace
{
    std::expected<Wires, std::string> read(Chip &chip, const Options &options = {}) { return rcx::wires(chip.ctx, options); }

    void expect_error(Chip &chip, const std::string &text, const Options &options = {})
    {
        const auto wires = read(chip, options);
        ASSERT_FALSE(wires.has_value());
        EXPECT_NE(wires.error().find(text), std::string::npos) << wires.error();
    }
}

TEST(Wires, PerMicronFromTheLefValues)
{
    Chip chip;
    const Wires wires = ok(read(chip));
    ASSERT_EQ(wires.layers.size(), 8u);
    EXPECT_DOUBLE_EQ(wires.layers[1].ohms, 2.0);
    EXPECT_DOUBLE_EQ(wires.layers[4].ohms, 1.0);
    EXPECT_NEAR(wires.layers[1].ground_farads, 0.11e-15, 1e-24); // 1e-4 pF/um2 x 0.1 um + 2 x 5e-5 pF/um
    EXPECT_NEAR(wires.layers[6].ground_farads, 0.11e-15, 1e-24); // 1e-4 pF/um2 x 0.2 um + 2 x 4.5e-5 pF/um
    EXPECT_EQ(wires.layers[6].coupling_farads, 0.0);
    EXPECT_EQ(wires.via_ohms, std::vector<double>(7, 5.0));
}

TEST(Wires, CapMultiplierScalesBothParts)
{
    Chip chip;
    ok(chip.session.write("edit").update_layer(chip.layers["M2"], {.cap_multiplier = 2.0}));
    EXPECT_NEAR(ok(read(chip)).layers[1].ground_farads, 0.22e-15, 1e-24);
}

TEST(Wires, DefaultLayersLeaveOutTheFirstAndTheTopTwo)
{
    Chip chip;
    const Wires wires = ok(read(chip)); // M2 to M6
    ASSERT_EQ(wires.pairs.size(), 2u);
    EXPECT_EQ(wires.pairs[0], (LayerPair{.horizontal = 2, .vertical = 1, .min_length = 0}));
    EXPECT_EQ(wires.pairs[1], (LayerPair{.horizontal = 4, .vertical = 3, .min_length = 15000}));
}

TEST(Wires, LayersAndLengthsAreOptions)
{
    Chip chip;
    const Wires wires = ok(read(chip, {.min_layer = "M1", .max_layer = "M8", .pair_lengths_um = {10, 20, 30, 40, 50}}));
    ASSERT_EQ(wires.pairs.size(), 4u);
    EXPECT_EQ(wires.pair_for(0).horizontal, 0u);
    EXPECT_EQ(wires.pair_for(9999).horizontal, 0u);
    EXPECT_EQ(wires.pair_for(10000).horizontal, 2u);
    EXPECT_EQ(wires.pair_for(29999).horizontal, 4u);
    EXPECT_EQ(wires.pair_for(30000).horizontal, 6u);
    EXPECT_EQ(wires.pair_for(1'000'000'000).horizontal, 6u);
    // One pair when no length moves a branch up.
    EXPECT_EQ(ok(read(chip, {.pair_lengths_um = {}})).pairs.size(), 1u);
}

TEST(Wires, ALayerRunningTheSameWayAsTheNextIsLeftOut)
{
    Chip chip;
    ok(chip.session.write("edit").update_layer(chip.layers["M2"], {.direction = le::RoutingDirection::H}));
    const Wires wires = ok(read(chip)); // M2 and M3 are both horizontal
    EXPECT_EQ(wires.pairs[0], (LayerPair{.horizontal = 2, .vertical = 3, .min_length = 0}));
    EXPECT_EQ(wires.pairs[1], (LayerPair{.horizontal = 4, .vertical = 5, .min_length = 15000}));
}

TEST(Wires, SaysWhichLayerLacksWhat)
{
    Chip chip;
    ok(chip.session.write("edit").update_layer(chip.layers["M3"], {.clear_resistance = true}));
    expect_error(chip, "layer M3 has no RESISTANCE");
    ok(chip.session.write("edit").update_layer(chip.layers["M3"], {.resistance = 0.2, .clear_capacitance = true}));
    EXPECT_NEAR(ok(read(chip)).layers[2].ground_farads, 0.1e-15, 1e-24); // the edges alone
    ok(chip.session.write("edit").update_layer(chip.layers["M3"], {.clear_edge_cap = true}));
    expect_error(chip, "layer M3 has no CAPACITANCE");
    ok(chip.session.write("edit").update_layer(chip.layers["M3"], {.capacitance = 1e-4, .clear_width = true}));
    expect_error(chip, "layer M3 has no WIDTH");
    // A layer no wire goes on needs nothing.
    EXPECT_TRUE(read(chip, {.min_layer = "M4", .max_layer = "M5"}).has_value());
}

TEST(Wires, WrongOptions)
{
    Chip chip;
    expect_error(chip, "MX isn't a routing layer", {.min_layer = "MX"});
    expect_error(chip, "V1 isn't a routing layer", {.max_layer = "V1"});
    expect_error(chip, "no two neighbouring routing layers from M5 to M3", {.min_layer = "M5", .max_layer = "M3"});
    expect_error(chip, "above 0 and rising", {.pair_lengths_um = {20, 10}});
    expect_error(chip, "above 0 and rising", {.pair_lengths_um = {0}});
    expect_error(chip, "above 0 and rising", {.pair_lengths_um = {std::numeric_limits<double>::quiet_NaN()}});
    expect_error(chip, "longest segment", {.max_segment_um = 0.5});
}

TEST(Wires, AViaResistanceOnTheViaItself)
{
    Chip chip;
    {
        le::WriteView view = chip.session.write("edit");
        ok(view.update_layer(chip.layers["V2"], {.clear_resistance = true}));
        const le::ViaId via = ok(view.create_via({.technology = chip.technology, .name = "VIA2", .is_default = true, .resistance = 8.0}));
        for (const char *layer : {"M2", "V2", "M3"})
            ok(view.create_via_layer({.via = via, .layer_name = layer, .rects = {{{0, 0}, {100, 100}}}}));
    }
    EXPECT_DOUBLE_EQ(ok(read(chip)).via_ohms[1], 8.0);
}

TEST(Wires, NoTechnology)
{
    le::Session session;
    le::ext::ExtensionContext ctx(session.handle(), "rcx");
    const auto wires = rcx::wires(ctx, {});
    ASSERT_FALSE(wires.has_value());
    EXPECT_NE(wires.error().find("read a technology LEF first"), std::string::npos) << wires.error();
}
