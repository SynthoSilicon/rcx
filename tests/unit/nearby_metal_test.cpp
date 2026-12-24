// The map of nearby metal: its grid, what fills it, and the capacitance a
// wire has by it. Then estimates and updates that use it.

#include "chip.hpp"

#include "rcx/model.hpp"
#include "rcx/nearby_metal.hpp"

#include <cmath>
#include <limits>
#include <numeric>

using namespace rcx;
using namespace rcx::test;

namespace
{
    using Pieces = std::vector<NearbyMetal::Piece>;
    constexpr double kFemto = 1e-15;

    void expect_error(const auto &result, const std::string &text)
    {
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().find(text), std::string::npos) << result.error();
    }

    // Layers 0 to 4 with 1000 dbu per micron: even ones horizontal, 0.1 um wide
    // tracks 0.2 um apart. Wires go on 1 and 2, which have 0.1 fF a micron, and
    // 1, 0.5 and 0.25 more with full metal beside, above and below them.
    Wires make_wires()
    {
        Wires wires{.dbu_per_um = 1000.0, .layers = {}, .via_ohms = {1, 1, 1, 1}, .via_farads = {0, 0, 0, 0}, .pairs = {{.horizontal = 2, .vertical = 1}}};
        for (int i = 0; i < 5; ++i)
            wires.layers.push_back({.name = "M" + std::to_string(i),
                                    .direction = i % 2 ? le::RoutingDirection::V : le::RoutingDirection::H,
                                    .width_um = 0.1,
                                    .pitch_um = 0.2,
                                    .ohms = 1.0,
                                    .table = table_of({.ground = 0.1, .beside = 1.0, .over = 0.5, .under = 0.25}, 0.1)});
        return wires;
    }
    // Without the rows for something above.
    CapacitanceTable without_above(CapacitanceTable table)
    {
        std::erase_if(table.rows, [](const CapacitanceTable::Row &row) { return row.above > 0.0; });
        return table;
    }
    // Cells of 6 um: 30 tracks.
    NearbyMetal make_metal(const Wires &wires = make_wires(), const le::Rect &die = {{0, 0}, {60000, 60000}}) { return ok(NearbyMetal::make(die, wires)); }

    // A wire's, in fF.
    double ground(const NearbyMetal &metal, const Span &span) { return metal.farads(span).ground / kFemto; }
    double coupling(const NearbyMetal &metal, const Span &span) { return metal.farads(span).coupling / kFemto; }

    // A horizontal wire on layer 2 in the grid cell at the bottom left.
    Span wire(std::int64_t length, std::int64_t y = 1000) { return {.layer = 2, .from = {0, y}, .to = {length, y}}; }

    void fill(NearbyMetal &metal, const std::vector<Span> &spans)
    {
        metal.add(metal.pieces(spans));
        metal.refresh();
    }
}

TEST(NearbyMetal, OnlyMattersIfAWireDependsOnIt)
{
    Wires wires = make_wires();
    EXPECT_TRUE(NearbyMetal::matters(wires));
    for (WireLayer &layer : wires.layers)
        layer.table.reset();
    EXPECT_FALSE(NearbyMetal::matters(wires));
    wires.layers[4].table = table_of({}, 0.1); // no wires go on it
    EXPECT_FALSE(NearbyMetal::matters(wires));
    wires.layers[1].table = table_of({}, 0.1);
    EXPECT_TRUE(NearbyMetal::matters(wires));
    // Its wires have what the table says, and the others' nothing here.
    const NearbyMetal metal = make_metal(wires);
    EXPECT_NEAR(ground(metal, {.layer = 1, .from = {0, 0}, .to = {0, 4000}}), 4.0 * 0.11, 1e-9);
    EXPECT_EQ(ground(metal, wire(4000)), 0.0);
}

TEST(NearbyMetal, Grid)
{
    EXPECT_EQ(make_metal().cell_size(), 6000);
    // The lowest layer that wires go on says how big, not the others.
    Wires wires = make_wires();
    wires.layers[0].pitch_um = wires.layers[2].pitch_um = 0.4;
    EXPECT_EQ(make_metal(wires).cell_size(), 6000);
    wires.layers[1].pitch_um = 0.4;
    EXPECT_EQ(make_metal(wires).cell_size(), 12000);
    // A huge die has bigger cells, not more of them.
    const NearbyMetal huge = make_metal(make_wires(), {{0, 0}, {60'000'000, 30'000'000}});
    EXPECT_EQ(huge.cell_size(), 30000);

    expect_error(NearbyMetal::make({}, make_wires()), "no die area");
    expect_error(NearbyMetal::make({{0, 0}, {0, 100}}, make_wires()), "no die area");
    wires.layers[2].pitch_um = 0.0;
    expect_error(NearbyMetal::make({{0, 0}, {100, 100}}, wires), "layer M2 has no PITCH");
    // The layer above and the one below don't need one.
    wires = make_wires();
    wires.layers[0].pitch_um = wires.layers[3].pitch_um = 0.0;
    EXPECT_TRUE(NearbyMetal::make({{0, 0}, {100, 100}}, wires).has_value());
}

TEST(NearbyMetal, PiecesOfANet)
{
    const NearbyMetal metal = make_metal();
    const auto lengths = [](const Pieces &pieces) {
        std::vector<int> lengths;
        for (const auto &piece : pieces)
            lengths.push_back(piece.length);
        return lengths;
    };
    EXPECT_EQ(lengths(metal.pieces(std::vector{wire(14000)})), (std::vector{6000, 6000, 2000}));
    // From either end, and in any order; those in one cell are one piece.
    const std::vector<Span> spans{{.layer = 2, .from = {1000, 1000}, .to = {8000, 1000}}, {.layer = 1, .from = {500, 0}, .to = {500, 3000}}, wire(2000)};
    const std::vector<Span> turned{wire(2000), {.layer = 1, .from = {500, 3000}, .to = {500, 0}}, {.layer = 2, .from = {8000, 1000}, .to = {1000, 1000}}};
    EXPECT_EQ(metal.pieces(spans), metal.pieces(turned));
    EXPECT_EQ(lengths(metal.pieces(spans)), (std::vector{3000, 7000, 2000}));
    // What is outside the die counts in the cell nearest to it.
    EXPECT_EQ(metal.pieces(std::vector<Span>{{.layer = 2, .from = {-5000, -9000}, .to = {-1000, -9000}}}), metal.pieces(std::vector{wire(4000)}));
    EXPECT_EQ(lengths(metal.pieces(std::vector<Span>{{.layer = 2, .from = {-5000, 0}, .to = {65000, 0}}})), (std::vector{11000, 6000, 6000, 6000, 6000, 6000, 6000, 6000, 6000, 11000}));
    // A point has no length, and layer 4 isn't near a wire.
    EXPECT_TRUE(metal.pieces(std::vector<Span>{{.layer = 2, .from = {5, 5}, .to = {5, 5}}, {.layer = 4, .from = {0, 0}, .to = {900, 0}}}).empty());
}

TEST(NearbyMetal, SharesOfWires)
{
    NearbyMetal metal = make_metal();
    const le::Point here{100, 100}, there{7000, 100};
    // 60 um of wire is 10 of the 30 tracks of a cell, and covers a sixth of it.
    const std::vector<Span> spans(10, wire(6000));
    fill(metal, spans);
    EXPECT_DOUBLE_EQ(metal.beside(2, here).all, 0.33);
    EXPECT_DOUBLE_EQ(metal.covered(2, here).all, 0.17);
    EXPECT_DOUBLE_EQ(metal.beside(2, there).all, 0.0);
    EXPECT_DOUBLE_EQ(metal.beside(1, here).all, 0.0);
    // On layer 2: a third of what full neighbours add. On layer 1: a sixth of
    // what a covered layer above adds. Layer 2 is below nothing.
    EXPECT_NEAR(coupling(metal, wire(4000)), 4.0 * 0.33 * 1.0, 1e-9);
    EXPECT_NEAR(coupling(metal, {.layer = 1, .from = {100, 0}, .to = {100, 4000}}), 4.0 * 0.17 * 0.5, 1e-9);
    // Half of a wire in the next cell, which is empty.
    EXPECT_NEAR(coupling(metal, wire(12000)), 6.0 * 0.33, 1e-9);
    EXPECT_EQ(coupling(metal, wire(9000)), coupling(metal, {.layer = 2, .from = {9000, 1000}, .to = {0, 1000}}));
    // Layer 1 is below layer 2.
    fill(metal, std::vector<Span>(20, {.layer = 1, .from = {100, 0}, .to = {100, 6000}}));
    EXPECT_NEAR(coupling(metal, wire(4000)), 4.0 * (0.33 * 1.0 + 0.33 * 0.25), 1e-9);
    // More than fits is full.
    fill(metal, std::vector<Span>(100, wire(6000)));
    EXPECT_DOUBLE_EQ(metal.beside(2, here).all, 1.0);
    // Taking all of it away leaves nothing.
    metal.remove(metal.pieces(spans));
    metal.remove(metal.pieces(std::vector<Span>(100, wire(6000))));
    metal.refresh();
    EXPECT_DOUBLE_EQ(metal.beside(2, here).all, 0.0);
    EXPECT_NEAR(coupling(metal, wire(4000)), 4.0 * 0.33 * 0.25, 1e-9);
    // Without a power grid, none of it is to ground.
    EXPECT_EQ(metal.beside(1, here).power, 0.0);
    EXPECT_NEAR(ground(metal, wire(4000)), 4.0 * 0.1, 1e-9);
}

TEST(NearbyMetal, CellsAtTheEdgeOfTheDie)
{
    // 62 um: the last cell is 8 um wide. 64 um: another one of 4 um.
    for (const auto &[width, last] : {std::pair{62000, 8.0}, {64000, 4.0}})
    {
        NearbyMetal metal = make_metal(make_wires(), {{0, 0}, {width, 60000}});
        fill(metal, std::vector<Span>(10, {.layer = 1, .from = {width - 100, 0}, .to = {width - 100, 6000}}));
        EXPECT_DOUBLE_EQ(metal.beside(1, {width - 100, 100}).all, std::round(100.0 * 10.0 * 0.2 / last) / 100.0) << width;
    }
    // A die smaller than a cell has one.
    NearbyMetal small = make_metal(make_wires(), {{1000, 1000}, {3000, 3000}});
    fill(small, {{.layer = 2, .from = {1000, 2000}, .to = {3000, 2000}}});
    EXPECT_DOUBLE_EQ(small.beside(2, {1500, 1500}).all, 0.1); // one of its ten tracks
}

TEST(NearbyMetal, SharesOfFixedMetal)
{
    NearbyMetal metal = make_metal();
    const le::Point here{100, 100};
    const auto set = [&](const auto &add) {
        FixedMetal fixed(metal);
        add(fixed);
        metal.set_fixed(fixed);
        metal.refresh();
    };
    // A strap 3 um wide along layer 2 covers half of a cell. A wire can be next
    // to it on either side: that's one of the 15 tracks that are left.
    set([](FixedMetal &fixed) { fixed.add(2, le::Rect{{0, 1000}, {60000, 4000}}); });
    EXPECT_DOUBLE_EQ(metal.covered(2, here).all, 0.5);
    EXPECT_DOUBLE_EQ(metal.beside(2, here).all, 0.07);
    EXPECT_DOUBLE_EQ(metal.covered(2, {100, 7000}).all, 0.0);
    // Wires share what is left: 5 more of the 15 tracks.
    fill(metal, std::vector<Span>(5, wire(6000)));
    EXPECT_DOUBLE_EQ(metal.beside(2, here).all, 0.4);
    EXPECT_DOUBLE_EQ(metal.covered(2, here).all, 0.58);
    // Fixed metal takes the place of what there was. Across the layer's
    // direction, nothing runs beside it.
    set([](FixedMetal &fixed) { fixed.add(2, le::Rect{{1000, 0}, {4000, 60000}}); });
    EXPECT_DOUBLE_EQ(metal.beside(2, here).all, 0.33);
    // No room at all: full, not without end.
    set([](FixedMetal &fixed) { fixed.add(2, le::Rect{{-99000, -99000}, {99000, 99000}}); });
    EXPECT_DOUBLE_EQ(metal.covered(2, here).all, 1.0);
    EXPECT_DOUBLE_EQ(metal.beside(2, here).all, 1.0);
    // Outside the die it's near no wire.
    set([](FixedMetal &fixed) { fixed.add(2, le::Rect{{-9000, -9000}, {99000, 0}}); });
    EXPECT_DOUBLE_EQ(metal.covered(2, here).all, 0.08);
    EXPECT_DOUBLE_EQ(metal.beside(2, here).all, 0.17);
    // Next to no room: a wire takes up a third of a tenth, not two thirds of
    // the twentieth that's left.
    NearbyMetal tight = make_metal();
    FixedMetal most(tight);
    most.add(2, le::Rect{{0, 0}, {5700, 60000}});
    tight.set_fixed(most);
    fill(tight, {wire(6000)});
    EXPECT_DOUBLE_EQ(tight.beside(2, here).all, 0.33);
}

TEST(NearbyMetal, SignalsAndPowerApart)
{
    NearbyMetal metal = make_metal();
    const le::Point here{100, 100};
    const auto expect = [&](double beside, double beside_power, double covered, double covered_power) {
        EXPECT_DOUBLE_EQ(metal.beside(2, here).all, beside);
        EXPECT_DOUBLE_EQ(metal.beside(2, here).power, beside_power);
        EXPECT_DOUBLE_EQ(metal.covered(2, here).all, covered);
        EXPECT_DOUBLE_EQ(metal.covered(2, here).power, covered_power);
        const double beside_wires = beside - beside_power, covering_wires = covered - covered_power;
        // On layer 2, what is beside it; on layer 1, what is above it.
        const Span low{.layer = 1, .from = {100, 0}, .to = {100, 4000}};
        EXPECT_NEAR(ground(metal, wire(4000)), 4.0 * (0.1 + beside_power), 1e-9);
        EXPECT_NEAR(coupling(metal, wire(4000)), 4.0 * beside_wires, 1e-9);
        EXPECT_NEAR(ground(metal, low), 4.0 * (0.1 + covered_power * 0.5), 1e-9);
        EXPECT_NEAR(coupling(metal, low), 4.0 * covering_wires * 0.5, 1e-9);
    };
    // Half of a cell under a strap, whose sides are one of the 15 tracks left,
    // and five wires, which are 5 of them and cover a twelfth.
    FixedMetal strap(metal);
    strap.add(2, le::Rect{{0, 1000}, {60000, 4000}});
    metal.set_fixed(strap);
    metal.refresh();
    expect(0.07, 0.07, 0.5, 0.5);
    fill(metal, std::vector<Span>(5, wire(6000)));
    expect(0.4, 0.07, 0.58, 0.5);
    // More than fits: the two keep their proportion. 100 wires are 100 tracks,
    // and cover 10 um of the 6.
    fill(metal, std::vector<Span>(95, wire(6000)));
    expect(1.0, std::round(100.0 / 101.0) / 100.0, 1.0, std::round(100.0 * 0.5 / (0.5 + 10.0 / 6.0)) / 100.0);
    metal.remove(metal.pieces(std::vector<Span>(100, wire(6000))));
    metal.refresh();
    expect(0.07, 0.07, 0.5, 0.5);
}

TEST(NearbyMetal, StrapsAllOverALayer)
{
    NearbyMetal metal = make_metal();
    FixedMetal fixed(metal);
    fixed.add(2, le::Rect{{0, 0}, {60000, 60000}}); // which the straps replace
    fixed.add(1, le::Rect{{0, 0}, {3000, 6000}});
    fixed.set_straps(2, 1.0, 4.0, 1000.0);
    metal.set_fixed(fixed);
    metal.refresh();
    for (const le::Point at : {le::Point{100, 100}, {30000, 30000}, {59000, 59000}})
    {
        EXPECT_DOUBLE_EQ(metal.covered(2, at).all, 0.25);
        // One track of 20 every 4 um, and 5 of those are under the strap.
        EXPECT_DOUBLE_EQ(metal.beside(2, at).all, 0.07);
    }
    EXPECT_DOUBLE_EQ(metal.covered(1, {100, 100}).all, 0.5);
}

TEST(NearbyMetal, PolygonsCountAsTheRectanglesTheyAreMadeOf)
{
    // An L over several cells, drawn either way round, and a slanted square.
    const std::vector<le::Point> l{{1000, 2000}, {20000, 2000}, {20000, 5000}, {7000, 5000}, {7000, 31000}, {1000, 31000}};
    for (const bool backwards : {false, true})
    {
        NearbyMetal a = make_metal(), b = make_metal();
        FixedMetal polygon(a), rectangles(b);
        polygon.add(2, backwards ? std::vector(l.rbegin(), l.rend()) : l);
        rectangles.add(2, le::Rect{{1000, 5000}, {7000, 31000}});
        rectangles.add(2, le::Rect{{1000, 2000}, {20000, 5000}});
        a.set_fixed(polygon);
        b.set_fixed(rectangles);
        a.refresh();
        b.refresh();
        for (int x = 0; x < 10; ++x)
            for (int y = 0; y < 10; ++y)
                EXPECT_DOUBLE_EQ(a.covered(2, {x * 6000 + 100, y * 6000 + 100}).all, b.covered(2, {x * 6000 + 100, y * 6000 + 100}).all) << x << " " << y;
    }
    NearbyMetal metal = make_metal();
    FixedMetal slanted(metal);
    slanted.add(2, std::vector<le::Point>{{0, 0}, {6000, 0}, {0, 6000}});
    metal.set_fixed(slanted);
    metal.refresh();
    EXPECT_DOUBLE_EQ(metal.covered(2, {100, 100}).all, 0.5);
}

TEST(NearbyMetal, ASlantedStrapIsWhereItRuns)
{
    // 1 um wide from corner to corner of the die, drawn either way round, and
    // on to outside it: 22% of each cell on the diagonal, and next to nothing
    // of the others.
    const std::vector<le::Point> strap{{-12354, -11646}, {-11646, -12354}, {72354, 71646}, {71646, 72354}};
    for (const bool backwards : {false, true})
        for (const bool mirrored : {false, true})
        {
            std::vector<le::Point> outline = backwards ? std::vector(strap.rbegin(), strap.rend()) : strap;
            if (mirrored)
                for (le::Point &point : outline)
                    point.x = 60000 - point.x;
            NearbyMetal metal = make_metal();
            FixedMetal fixed(metal);
            fixed.add(2, outline);
            metal.set_fixed(fixed);
            metal.refresh();
            for (int x = 0; x < 10; ++x)
                for (int y = 0; y < 10; ++y)
                    EXPECT_NEAR(metal.covered(2, {x * 6000 + 100, y * 6000 + 100}).all, (mirrored ? 9 - x : x) == y ? 0.22 : 0.0, 0.0201)
                        << x << " " << y << (backwards ? " backwards" : "") << (mirrored ? " mirrored" : "");
        }
}

TEST(NearbyMetal, TellsWhichNetsAChangeReaches)
{
    Wires wires = make_wires();
    const Span low{.layer = 1, .from = {100, 0}, .to = {100, 5000}};
    for (const bool depends : {true, false})
    {
        if (!depends)
            wires.layers[1].table = without_above(*wires.layers[1].table);
        NearbyMetal metal = make_metal(wires);
        fill(metal, {wire(5000), low, {.layer = 2, .from = {50000, 0}, .to = {52000, 0}}});
        const Pieces beside = metal.pieces(std::vector{wire(1000)}), above = metal.pieces(std::vector{low}),
                     far = metal.pieces(std::vector<Span>{{.layer = 2, .from = {7000, 0}, .to = {9000, 0}}});
        EXPECT_FALSE(metal.changed(beside)); // the first time, all are new
        fill(metal, {wire(6000), wire(6000)});
        EXPECT_TRUE(metal.changed(beside));
        EXPECT_EQ(metal.changed(above), depends);
        EXPECT_FALSE(metal.changed(far));
        // Too little to see, and so nothing changes.
        fill(metal, {wire(20)});
        EXPECT_FALSE(metal.changed(beside));
        EXPECT_FALSE(metal.changed(above));
        // Little by little it does.
        bool changed = false;
        for (int i = 0; i < 20; ++i)
        {
            fill(metal, {wire(200)});
            changed |= metal.changed(beside);
        }
        EXPECT_TRUE(changed);
    }
}

TEST(NearbyMetal, TwoLayersAway)
{
    // Wires on layer 1 have 0.2 fF more if all of layer 3 is covered and layer
    // 2 isn't. That's to ground, whoever's metal it is.
    Wires wires = make_wires();
    CapacitanceTable table;
    for (CapacitanceTable::Row row : wires.layers[1].table->rows)
        if (row.above == 1.0)
            table.rows.push_back(row);
        else
            for (const double beyond : {0.0, 1.0})
            {
                row.above_2 = beyond;
                row.femtofarads.ground = 0.1 + 0.2 * beyond;
                table.rows.push_back(row);
            }
    wires.layers[1].table = ok(checked(table));

    NearbyMetal metal = make_metal(wires);
    const Span low{.layer = 1, .from = {100, 0}, .to = {100, 4000}}, third{.layer = 3, .from = {100, 0}, .to = {100, 6000}};
    const Pieces on_1 = metal.pieces(std::vector{low}), on_2 = metal.pieces(std::vector{wire(1000)});
    metal.refresh();
    EXPECT_NEAR(ground(metal, low), 4.0 * 0.1, 1e-9);
    // Half of layer 3: signals' wires. Those on layer 2 see them as well.
    fill(metal, std::vector<Span>(30, third));
    EXPECT_NEAR(ground(metal, low), 4.0 * (0.1 + 0.5 * 0.2), 1e-9);
    EXPECT_EQ(coupling(metal, low), 0.0);
    EXPECT_TRUE(metal.changed(on_1));
    EXPECT_TRUE(metal.changed(on_2));
    // The same of power, which only the wires on layer 2 tell apart.
    metal.remove(metal.pieces(std::vector<Span>(30, third)));
    FixedMetal strap(metal);
    strap.add(3, le::Rect{{0, 0}, {3000, 60000}});
    metal.set_fixed(strap);
    metal.refresh();
    EXPECT_NEAR(ground(metal, low), 4.0 * (0.1 + 0.5 * 0.2), 1e-9);
    EXPECT_FALSE(metal.changed(on_1));
    EXPECT_TRUE(metal.changed(on_2));
    // Half hidden by layer 2, then all.
    fill(metal, std::vector<Span>(30, wire(6000)));
    EXPECT_NEAR(ground(metal, low), 4.0 * (0.1 + 0.5 * 0.5 * 0.2), 1e-9);
    fill(metal, std::vector<Span>(30, wire(6000)));
    EXPECT_NEAR(ground(metal, low), 4.0 * 0.1, 1e-9);

    // Without that column, layer 3 is nothing to layer 1.
    NearbyMetal near = make_metal();
    near.refresh();
    fill(near, std::vector<Span>(30, third));
    EXPECT_NEAR(ground(near, low), 4.0 * 0.1, 1e-9);
    EXPECT_FALSE(near.changed(on_1));
    // The second layer above the highest that wires go on, for layer 2.
    wires = make_wires();
    wires.layers[2].table = ok(checked(table));
    NearbyMetal up = make_metal(wires);
    up.refresh();
    fill(up, std::vector<Span>(30, {.layer = 4, .from = {0, 1000}, .to = {6000, 1000}}));
    EXPECT_NEAR(ground(up, wire(4000)), 4.0 * (0.1 + 0.5 * 0.2), 1e-9);
    EXPECT_TRUE(up.changed(up.pieces(std::vector{wire(1000)})));
    // And the one below the lowest, two down from layer 2.
    wires = make_wires();
    wires.pairs = {{.horizontal = 2, .vertical = 3}};
    for (CapacitanceTable::Row &row : table.rows)
    {
        std::swap(row.above, row.below);
        std::swap(row.above_2, row.below_2);
        std::swap(row.femtofarads.over, row.femtofarads.under);
    }
    wires.layers[2].table = ok(checked(table));
    NearbyMetal down = make_metal(wires);
    down.refresh();
    const std::vector<Span> lowest(30, {.layer = 0, .from = {0, 1000}, .to = {6000, 1000}});
    fill(down, lowest);
    EXPECT_NEAR(ground(down, wire(4000)), 4.0 * (0.1 + 0.5 * 0.2), 1e-9);
    EXPECT_TRUE(down.changed(down.pieces(std::vector{wire(1000)})));
}

TEST(NearbyMetal, WiresInPlaceOfPowerAreAChange)
{
    // Strips of 0.1 um in a cell, and then wires that come to the same share:
    // ten of each cover as much, and 12 strips are beside as many wires as 15
    // wires, as they also leave fewer tracks.
    const Span low{.layer = 1, .from = {100, 0}, .to = {100, 5000}};
    for (const bool beside : {false, true})
    {
        NearbyMetal metal = make_metal();
        const auto share = [&] { return beside ? metal.beside(2, {100, 100}) : metal.covered(2, {100, 100}); };
        FixedMetal strips(metal);
        for (int i = 0; i < (beside ? 12 : 10); ++i)
            strips.add(2, le::Rect{{0, 500 * i + 200}, {6000, 500 * i + 300}});
        metal.set_fixed(strips);
        metal.refresh();
        const NearbyMetal::Share power = share();
        EXPECT_DOUBLE_EQ(power.all, beside ? 0.5 : 0.17);
        EXPECT_DOUBLE_EQ(power.power, power.all);
        metal.set_fixed(FixedMetal(metal));
        fill(metal, std::vector<Span>(beside ? 15 : 10, wire(6000)));
        EXPECT_DOUBLE_EQ(share().all, power.all);
        EXPECT_DOUBLE_EQ(share().power, 0.0);
        EXPECT_TRUE(metal.changed(metal.pieces(std::vector{beside ? wire(5000) : low})));
    }
}

// --- Estimates ---

namespace
{
    // Two cells 10 um apart on a die of 60 by 60 um: a net of 9 um on M3, the
    // horizontal layer of the lowest pair. Metal is counted in cells of 6 um.
    struct Row : Chip
    {
        Options options{.model = "dense"};
        le::NetId net;
        le::ShapeId outline;

        Row()
        {
            outline = die({{0, 0}, {60000, 60000}});
            add("a", inv, {0, 0});
            add("b", inv, {10000, 0});
            net = connect("n", {"a/Y", "b/A"});
            set(dense_model());
        }
        // To ground, as coupling, and both.
        double ground() { return farads(network(net).value()) / kFemto; }
        double coupling()
        {
            const auto data = network(net).value();
            return std::accumulate(data.cc_farads.begin(), data.cc_farads.end(), 0.0) / kFemto;
        }
        double femtofarads() { return ground() + coupling(); }
        Report updated() { return update(options); }
    };
    // Over the whole net, on M4: above it.
    const le::Rect kOver{{0, 0}, {12000, 6000}};
}

TEST(NearbyMetal, EstimatesUseIt)
{
    // Without it, 9 um of 0.11 fF.
    Row row;
    row.set(plain_model());
    ok(estimate(row.ctx, {.model = "plain"}));
    EXPECT_NEAR(row.femtofarads(), 9.0 * 0.11, 1e-9);
    // The net itself is the only wire: 9 um of the 360 um of track in two
    // cells, rounded.
    ok(estimate(row.ctx, row.options));
    const double alone = row.femtofarads();
    EXPECT_NEAR(alone, 9.0 * (0.11 + 0.025 * 0.2), 9.0 * 0.005 * 0.2 + 1e-9);
    EXPECT_NEAR(row.ground(), 9.0 * 0.11, 1e-9);
    // Straps above and below: a quarter of M4 and half of M2.
    row.options.power_layers = {{.layer = "M4", .width_um = 1.0, .pitch_um = 4.0}, {.layer = "M2", .width_um = 2.0, .pitch_um = 4.0}};
    ok(estimate(row.ctx, row.options));
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * (0.25 * 0.1 + 0.5 * 0.05), 1e-9);
    EXPECT_NEAR(row.ground(), 9.0 * (0.11 + 0.25 * 0.1 + 0.5 * 0.05), 1e-9);
    // A wire split into short pieces has the same capacitance.
    const double whole = row.femtofarads();
    row.options.max_segment_um = 1.0;
    ok(estimate(row.ctx, row.options));
    EXPECT_EQ(row.network(row.net)->cap_farads.size(), 10u);
    EXPECT_NEAR(row.femtofarads(), whole, 1e-9);
}

TEST(NearbyMetal, OfTheLayout)
{
    Row row;
    ok(estimate(row.ctx, row.options));
    const double alone = row.femtofarads();
    row.strap(row.layout, "M4", kOver);
    EXPECT_FALSE(row.updated().full);
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.1, 1e-9);
    // Straps given for a layer take the place of the layout's there.
    row.options.power_layers = {{.layer = "M4", .width_um = 1.0, .pitch_um = 4.0}};
    ok(estimate(row.ctx, row.options));
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.25 * 0.1, 1e-9);
    row.options.power_layers = {{.layer = "M5", .width_um = 1.0, .pitch_um = 4.0}};
    ok(estimate(row.ctx, row.options));
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.1, 1e-9);
}

TEST(NearbyMetal, SpecialWiringOfEveryShape)
{
    // The same strap as a rectangle, a polygon, and a path along its middle
    // with a corner; then a slanted path, whose area is its length by its width.
    Row row;
    const le::ShapeId strap = row.strap(row.layout, "M4", kOver);
    ok(estimate(row.ctx, row.options));
    const double covered = row.femtofarads();
    const auto draw = [&](std::vector<le::Rect> rects, std::vector<le::Path> paths, std::vector<le::Polygon> polygons) {
        le::ShapeChanges changes;
        changes.rects = std::move(rects);
        changes.paths = std::move(paths);
        changes.polygons = std::move(polygons);
        ok(row.session.write("edit").update_shape(strap, changes));
        row.updated();
        return row.femtofarads();
    };
    const double alone = draw({}, {}, {});
    EXPECT_NEAR(covered, alone + 9.0 * 0.1, 1e-9);
    EXPECT_NEAR(draw({}, {}, {{.points = {{0, 0}, {0, 6000}, {12000, 6000}, {12000, 0}}}}), covered, 1e-9);
    EXPECT_NEAR(draw({}, {{.width = 6000, .polygon = {.points = {{0, 3000}, {12000, 3000}, {12000, 40000}}}}}, {}), covered, 1e-9);
    // 1 um wide from corner to corner of a cell of 6 um: 22% of it. The net has
    // 4.5 um there.
    const double slanted = draw({}, {{.width = 1000, .polygon = {.points = {{0, 0}, {6000, 6000}}}}}, {});
    EXPECT_NEAR(slanted, alone + 4.5 * 0.22 * 0.1, 4.5 * 0.0201 * 0.1);
}

// What the saved map depends on: each is changed by itself after an estimate,
// and the net, which nothing else touches, follows.
TEST(NearbyMetal, AnUpdateFollowsThePowerGrid)
{
    Row row;
    const le::ShapeId far = row.strap(row.layout, "M4", {{30000, 30000}, {36000, 36000}});
    ok(estimate(row.ctx, row.options));
    const double alone = row.femtofarads();

    const le::ShapeId strap = row.strap(row.layout, "M4", kOver);
    Report report = row.updated();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.1, 1e-9);
    ok(row.session.write("edit").update_shape(strap, {.rects = std::vector<le::Rect>{{{0, 0}, {12000, 3000}}}}));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.05, 1e-9);
    ok(row.session.write("edit").update_shape(strap, {.layer = row.layers.at("M2")}));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.5 * 0.05, 1e-9);
    ok(row.session.write("edit").update_shape(strap, {.is_special = false}));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone, 1e-9);
    ok(row.session.write("edit").update_shape(strap, {.is_special = true}));
    EXPECT_EQ(row.updated().updated, 1u);
    ok(row.session.write("edit").delete_shape(strap));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone, 1e-9);
    // Not near it: nothing to do.
    ok(row.session.write("edit").delete_shape(far));
    report = row.updated();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.nets, 0u);

    // The Route with everything on it.
    const le::ShapeId again = row.strap(row.layout, "M4", kOver);
    EXPECT_EQ(row.updated().updated, 1u);
    const le::RouteId route = row.session.read().root().get_shape(again)->route();
    ok(row.session.write("edit").delete_route(route));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone, 1e-9);
    ok(row.session.write().undo()); // the update
    ok(row.session.write().undo()); // the Route
    row.updated();
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.1, 1e-9);
}

TEST(NearbyMetal, AnUpdateFollowsSpecialWires)
{
    // Wires, as read_def makes them: over the whole net on M4, 6 um wide, or
    // two of the layer's own 0.1 um.
    Row row;
    ok(estimate(row.ctx, row.options));
    const double alone = row.femtofarads();
    le::RouteId route = ok(row.session.write("edit").create_route({.layout = row.layout, .name = "VDD"}));
    const auto draw = [&](std::vector<le::WireSegment> segments, bool special) {
        le::WireData data{.route = route, .layer = row.layers.at("M4"), .is_special = special};
        data.segments = segments;
        data.widths = std::vector<std::int64_t>{6000};
        return ok(row.session.write("edit").create_wire(std::move(data)));
    };
    const le::WireId wide = draw({{.x = 0, .y = 3000, .length = 12000, .vertical = false, .width_index = 1}}, true);
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.1, 1e-9);
    ok(row.session.write("edit").update_wire(wide, {.layer = row.layers.at("M2")}));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.05, 1e-9);
    ok(row.session.write("edit").delete_wire(wide));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone, 1e-9);

    // Two of the 60 that would cover a cell. A net's own routing isn't fixed.
    const le::WireId thin = draw({{.x = 0, .y = 2000, .length = 12000, .vertical = false}, {.x = 0, .y = 3000, .length = 12000, .vertical = false}}, true);
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.03 * 0.1, 1e-9);
    ok(row.session.write("edit").update_wire(thin, {.is_special = false}));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone, 1e-9);
    draw({{.x = 0, .y = 3000, .length = 12000, .vertical = false, .width_index = 1}}, false);
    EXPECT_EQ(row.updated().nets, 0u);
    // All of a layer's at once, by deleting the Route they are on.
    draw({{.x = 0, .y = 3000, .length = 12000, .vertical = false, .width_index = 1}}, true);
    EXPECT_EQ(row.updated().updated, 1u);
    ok(row.session.write("edit").delete_route(route));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.femtofarads(), alone, 1e-9);
}

TEST(NearbyMetal, AnUpdateFollowsOtherNets)
{
    // 20 more nets of 9 um in the same place, then away from it.
    Row row;
    ok(estimate(row.ctx, row.options));
    const double alone = row.femtofarads();
    std::vector<le::NetId> others;
    for (int i = 0; i < 20; ++i)
    {
        const std::string a = "a" + std::to_string(i), b = "b" + std::to_string(i);
        row.add(a, row.inv, {0, 2000});
        row.add(b, row.inv, {10000, 2000});
        others.push_back(row.connect("n" + std::to_string(i), {a + "/Y", b + "/A"}));
    }
    Report report = row.updated();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.updated, 1u); // the first one, which no edit was to
    // 21 nets in 60 tracks' length of two cells: 21 * 9 / 360.
    const double beside = row.femtofarads();
    EXPECT_NEAR(beside, 9.0 * (0.11 + 0.525 * 0.2), 9.0 * 0.005 * 0.2 + 1e-9);
    EXPECT_NEAR(row.ground(), 9.0 * 0.11, 1e-9);

    // One less, in each way that a net can go.
    const auto expect_less = [&](const auto &change, const auto &back) {
        ASSERT_NEAR(row.femtofarads(), beside, 1e-9);
        change();
        row.updated();
        EXPECT_LT(row.femtofarads(), beside);
        back();
        row.updated();
        EXPECT_NEAR(row.femtofarads(), beside, 1e-9);
    };
    const auto undo = [&] {
        ok(row.session.write().undo()); // the update
        ok(row.session.write().undo());
    };
    expect_less([&] { row.move("b0", {10000, 30000}); }, undo);
    expect_less([&] { row.unplace("b0"); }, undo);
    expect_less([&] { ok(row.session.write("edit").delete_net(others[0])); }, undo);
    expect_less([&] { ok(row.session.write("edit").update_net(others[0], {.use = le::SignalUse::POWER})); }, undo);
    expect_less(
        [&] {
            le::WriteView view = row.session.write("edit");
            const le::InstanceId b0 = view.root().get_instance_by_name(row.schematic, "b0");
            ok(view.update_pin(row.pin(view.root(), b0, "A"), {.net = le::NetId{}}));
        },
        undo);

    // A net whose network came from something else still has wires.
    le::NetParasiticsId id;
    {
        const le::ReadView view = row.session.read();
        for (const le::NetParasiticsId each : view.root().get_net_parasitics_ids())
            if (view.root().get_net_parasitics(each)->net.id == others[0])
                id = each;
    }
    ok(row.session.write("edit").update_net_parasitics(id, {.source = "spef"}));
    row.updated();
    EXPECT_NEAR(row.femtofarads(), beside, 1e-9);
    for (int i = 0; i < 20; ++i)
        row.move("b" + std::to_string(i), {0, 2000});
    row.updated();
    EXPECT_LT(row.femtofarads(), alone + 9.0 * 0.06 * 0.2);
}

TEST(NearbyMetal, AnUpdateFollowsTheDieAndTheLayers)
{
    Row row;
    row.strap(row.layout, "M4", {{0, 0}, {12000, 3000}});
    ok(estimate(row.ctx, row.options));
    const double before = row.femtofarads();
    // Cells of 6 um from y = -3 um: half as much of the strap's is in the net's.
    ok(row.session.write("edit").update_shape(row.outline, {.rects = std::vector<le::Rect>{{{0, -4000}, {60000, 56000}}}}));
    EXPECT_TRUE(row.updated().full);
    EXPECT_LT(row.femtofarads(), before);
    // Without one there is nothing to measure over.
    ok(row.session.write("edit").delete_shape(row.outline));
    expect_error(rcx::update(row.ctx), "no die area");
    ok(row.session.write().undo());
    ok(row.session.write("edit").update_shape(row.outline, {.rects = std::vector<le::Rect>{{{0, 0}, {60000, 60000}}}}));
    row.updated();
    EXPECT_NEAR(row.femtofarads(), before, 1e-9);
    // A shape that isn't the die area nor wiring changes nothing.
    le::ShapeData drawn{.owner = le::ShapeOwner::in_layout(row.layout), .layer = row.layers.at("M4")};
    drawn.rects = std::vector<le::Rect>{kOver};
    ok(row.session.write("edit").create_shape(std::move(drawn)));
    const Report report = row.updated();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.nets, 0u);

    // Half as many tracks on M3, too far apart for their wires to couple.
    ok(row.session.write("edit").update_layer(row.layers.at("M3"), {.pitch = 400}));
    row.updated();
    EXPECT_NEAR(row.coupling(), 0.0, 1e-9);
    ok(row.session.write("edit").update_layer(row.layers.at("M3"), {.pitch_xy = le::Point{999, 200}, .clear_pitch = true}));
    row.updated();
    EXPECT_NEAR(row.femtofarads(), before, 1e-9);
    ok(row.session.write("edit").update_layer(row.layers.at("M3"), {.clear_pitch_xy = true}));
    expect_error(rcx::update(row.ctx), "layer M3 has no PITCH");
}

TEST(NearbyMetal, AnUpdateAfterOneThatFailedMissesNothing)
{
    Row row;
    ok(estimate(row.ctx, row.options));
    // Moved while there is nothing to measure over.
    ok(row.session.write("edit").delete_shape(row.outline));
    expect_error(rcx::update(row.ctx), "no die area");
    row.move("b", {20000, 0});
    expect_error(rcx::update(row.ctx), "no die area");
    row.die({{0, 0}, {60000, 60000}});
    EXPECT_TRUE(row.updated().full);
    EXPECT_NEAR(row.ground(), 19.0 * 0.11, 1e-9);
}

TEST(NearbyMetal, AnUpdateFollowsTheWidthOfALayerOfPowerAlone)
{
    // Two wires of M4's own width over the net, which no net goes on and the
    // model doesn't have.
    Row row;
    Model model = dense_model();
    std::erase_if(model.layers, [](const ModelLayer &layer) { return layer.name != "M2" && layer.name != "M3"; });
    row.set(model);
    row.options.min_layer = "M2";
    row.options.max_layer = "M3";
    {
        le::WriteView view = row.session.write("edit");
        le::WireData wire{.route = ok(view.create_route({.layout = row.layout, .name = "VDD"})), .layer = row.layers.at("M4"), .is_special = true};
        wire.segments = std::vector<le::WireSegment>{{.x = 0, .y = 2000, .length = 12000, .vertical = false}, {.x = 0, .y = 4000, .length = 12000, .vertical = false}};
        ok(view.create_wire(std::move(wire)));
    }
    ok(estimate(row.ctx, row.options));
    const double thin = row.femtofarads();
    ok(row.session.write("edit").update_layer(row.layers.at("M4"), {.width = 1500}));
    row.updated();
    EXPECT_NEAR(row.femtofarads(), thin + 9.0 * (0.5 - 0.03) * 0.1, 1e-9);
}

TEST(NearbyMetal, AnUpdateFollowsTheModel)
{
    Row row;
    row.strap(row.layout, "M4", kOver);
    row.strap(row.layout, "M2", kOver);
    ok(estimate(row.ctx, row.options));
    const double coupling = row.coupling(), typical = row.femtofarads();
    Model model;
    for (const auto part : kParts)
    {
        model = dense_model();
        scale(*model.layers[2].table, part, 2.0);
        row.set(model);
        EXPECT_TRUE(row.updated().full);
        EXPECT_GT(row.femtofarads(), typical);
        row.set(dense_model());
        row.updated();
        EXPECT_NEAR(row.femtofarads(), typical, 1e-9);
    }
    // Its gaps: wires on the next track but one now count, by a little.
    model = dense_model();
    for (CapacitanceTable::Row &gap : model.layers[2].table->rows)
        if (gap.gap_um == 0.2)
            gap.gap_um = 0.4;
    row.set(model);
    row.updated();
    EXPECT_GT(row.coupling(), coupling * 1.01);
    // A share between nothing and all, which doesn't count here, and more rows
    // for the second layer above, which does: it's empty, and hidden by M4.
    model = dense_model();
    CapacitanceTable &table = *model.layers[2].table;
    for (const CapacitanceTable::Row &above : std::vector(table.rows))
        if (above.above == 0.0)
        {
            table.rows.push_back(above);
            table.rows.back().above = 0.5;
        }
    row.set(model);
    row.updated();
    EXPECT_NEAR(row.femtofarads(), typical, 1e-9);
    // To one without tables, and back.
    row.set(plain_model("dense"));
    row.updated();
    EXPECT_NEAR(row.femtofarads(), 9.0 * 0.11, 1e-9);
    row.set(dense_model());
    row.updated();
    EXPECT_NEAR(row.femtofarads(), typical, 1e-9);
    // A corner scales all of it.
    model = dense_model();
    model.corners = {{.name = "max", .capacitance_scale = 1.5}};
    row.set(model);
    row.updated();
    EXPECT_NEAR(row.femtofarads(), typical * 1.5, 1e-9);
    // Unless it has values of its own, each of which an update follows.
    model.corners[0].layers = {*layer_at(model, &model.corners[0], "M3")};
    row.set(model);
    EXPECT_EQ(row.updated().nets, 0u);
    CapacitanceTable &own = *model.corners[0].layers[0].table;
    const Capacitance full = {.ground = 0.11, .beside = coupling / 9.0, .over = 0.1, .under = 0.05};
    for (const auto part : kParts)
    {
        const double before = row.femtofarads();
        scale(own, part, 3.0);
        row.set(model);
        EXPECT_TRUE(row.updated().full);
        EXPECT_NEAR(row.femtofarads(), before + 9.0 * 2.0 * 1.5 * full.*part, 1e-9);
    }
}

TEST(NearbyMetal, LayersWithATableAndWithout)
{
    // The net's own layer without one: the strap over it doesn't matter, and
    // M2, whose table there is no wire on, keeps the map in use.
    Row row;
    Model model = dense_model();
    model.layers[2] = plain_model().layers[2];
    model.layers[2].coupling_femtofarads = 0.07;
    row.set(model);
    const le::ShapeId strap = row.strap(row.layout, "M4", kOver);
    ok(estimate(row.ctx, row.options));
    EXPECT_NEAR(row.ground(), 9.0 * 0.11, 1e-9);
    EXPECT_NEAR(row.coupling(), 9.0 * 0.07, 1e-9);
    // And with one, where its neighbours have none.
    model = dense_model();
    for (const std::size_t i : {0, 1, 3, 4, 5, 6, 7})
        model.layers[i] = plain_model().layers[i];
    row.set(model);
    row.updated();
    EXPECT_NEAR(row.ground(), 9.0 * (0.11 + 0.1), 1e-9);
    ok(row.session.write("edit").delete_shape(strap));
    EXPECT_EQ(row.updated().updated, 1u);
    EXPECT_NEAR(row.ground(), 9.0 * 0.11, 1e-9);
}

TEST(NearbyMetal, TablesThatDontFitTheLayers)
{
    Row row;
    const auto refused = [&](const auto &change, const std::string &text) {
        Model model = dense_model();
        change(*model.layers[2].table);
        row.set(model);
        expect_error(estimate(row.ctx, row.options), "model dense's table for layer M3 " + text);
    };
    refused([](CapacitanceTable &table) { table = table_of({}, 0.11); }, "starts at a gap of 0.11 um, and wires on tracks next to each other are 0.1 um apart");
    refused([](CapacitanceTable &table) { table = without_above(table); }, "has rows for above 0 alone, and the LEF has a layer above it");
    refused([](CapacitanceTable &table) { std::erase_if(table.rows, [](const auto &row) { return row.below > 0.0; }); },
            "has rows for below 0 alone, and the LEF has a layer below it");
    const auto beyond = [](bool above) {
        return [above](CapacitanceTable &table) {
            for (CapacitanceTable::Row &row : table.rows)
                if ((above ? row.above : row.below) == 0.0)
                    (above ? row.above_2 : row.below_2) = 0.0;
        };
    };
    refused(beyond(true), "has rows for above_2 0 alone, and the LEF has a second layer above it");
    refused(beyond(false), "has rows for below_2 0 alone, and the LEF has a second layer below it");

    // On M2 there is no second layer below, and on M8 none above. A layer
    // that no wires go on can have any table.
    Model model = dense_model();
    beyond(false)(*model.layers[1].table);
    model.layers[7].table = without_above(*model.layers[7].table);
    model.layers[0].table = table_of({}, 5.0);
    row.set(model);
    row.options.max_layer = "M8";
    ok(estimate(row.ctx, row.options));
    // An update says so too, and the next one is right again.
    Model wrong = model;
    wrong.layers[2].table = table_of({}, 0.11);
    row.set(wrong);
    expect_error(rcx::update(row.ctx), "starts at a gap of");
    row.set(model);
    row.updated();
}

TEST(NearbyMetal, AnUpdateFollowsMetalTwoLayersAway)
{
    Row row;
    row.set(far_model());
    ok(estimate(row.ctx, row.options));
    const double alone = row.femtofarads();
    // Up from M3 and down, on the second layer, then on the one that hides it.
    const auto follows = [&](const std::string &second, double by, const std::string &next, double by_next) {
        SCOPED_TRACE(second);
        const le::ShapeId strap = row.strap(row.layout, second, kOver);
        EXPECT_EQ(row.updated().updated, 1u);
        EXPECT_NEAR(row.femtofarads(), alone + 9.0 * by, 1e-9);
        const le::ShapeId between = row.strap(row.layout, next, kOver);
        EXPECT_EQ(row.updated().updated, 1u);
        EXPECT_NEAR(row.femtofarads(), alone + 9.0 * by_next, 1e-9);
        ok(row.session.write("edit").delete_shape(between));
        row.updated();
        ok(row.session.write("edit").delete_shape(strap));
        EXPECT_EQ(row.updated().updated, 1u);
        EXPECT_NEAR(row.femtofarads(), alone, 1e-9);
    };
    follows("M5", 0.06, "M4", 0.1);
    follows("M1", 0.03, "M2", 0.05);
}

TEST(NearbyMetal, AnUpdateFollowsWiresThatTakePowersPlace)
{
    // 5 square microns of M4 over the net's left end: a strap, then ten nets'
    // wires. The net's capacitance is the same, and becomes coupling.
    Row row;
    ok(estimate(row.ctx, row.options));
    const double ground = row.ground(), coupling = row.coupling(), above = 4.5 * 0.14 * 0.1;
    const le::ShapeId strap = row.strap(row.layout, "M4", {{0, 0}, {1000, 5000}});
    row.updated();
    EXPECT_NEAR(row.ground(), ground + above, 1e-9);
    EXPECT_NEAR(row.coupling(), coupling, 1e-9);
    ok(row.session.write("edit").delete_shape(strap));
    for (int i = 0; i < 10; ++i)
    {
        const std::string a = "a" + std::to_string(i), b = "b" + std::to_string(i);
        row.add(a, row.inv, {2000, 0});
        row.add(b, row.inv, {3000, 20000}); // straight above
        row.connect("n" + std::to_string(i), {a + "/Y", b + "/A"});
    }
    const Report report = row.updated();
    EXPECT_FALSE(report.full);
    EXPECT_EQ(report.updated, 1u);
    EXPECT_NEAR(row.ground(), ground, 1e-9);
    EXPECT_NEAR(row.coupling(), coupling + above, 1e-9);
}

TEST(NearbyMetal, OfABlock)
{
    // A block with a strap across its own Layout, turned so that the strap
    // lies along the net, over it. Then the block goes elsewhere.
    Row row;
    le::LayoutId inside;
    {
        le::WriteView view = row.session.write("edit");
        const le::DesignId block = ok(view.create_design({.library = row.library, .name = "block"}));
        const le::SchematicId schematic = ok(view.create_schematic({.design = block}));
        row.instance(view, schematic, "i", row.inv);
        inside = ok(view.create_layout({.design = block}));
        le::ShapeData die{.owner = le::ShapeOwner::layout(inside)};
        die.rects = std::vector<le::Rect>{{{0, 0}, {6000, 12000}}};
        ok(view.create_shape(std::move(die)));
        const le::InstanceId id = ok(view.create_instance({.schematic = row.schematic, .name = "u", .reference_design = block}));
        row.place(view, row.layout, "u", block, id, {0, 0}, le::Orientation::W);
    }
    ok(estimate(row.ctx, row.options));
    const double alone = row.femtofarads();
    const le::ShapeId strap = row.strap(inside, "M4", {{0, 0}, {6000, 12000}});
    EXPECT_FALSE(row.updated().full);
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.1, 1e-9);
    ok(row.session.write("edit").update_shape(strap, {.rects = std::vector<le::Rect>{{{0, 0}, {3000, 12000}}}}));
    row.updated();
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.05, 1e-9);
    // The same as a polygon, then as a wire.
    ok(row.session.write("edit").update_shape(strap, {.polygons = std::vector<le::Polygon>{{.points = {{0, 0}, {3000, 0}, {3000, 12000}, {0, 12000}}}},
                                                      .rects = std::vector<le::Rect>{}}));
    row.updated();
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.05, 1e-9);
    {
        le::WriteView view = row.session.write("edit");
        le::WireData wire{.route = view.root().get_shape(strap)->route(), .layer = row.layers.at("M4"), .is_special = true};
        wire.segments = std::vector<le::WireSegment>{{.x = 1500, .y = 0, .length = 12000, .vertical = true, .width_index = 1}};
        wire.widths = std::vector<std::int64_t>{3000};
        ok(view.create_wire(std::move(wire)));
        ok(view.delete_shape(strap));
    }
    row.updated();
    EXPECT_NEAR(row.femtofarads(), alone + 9.0 * 0.05, 1e-9);
    row.move("u", {30000, 30000});
    row.updated();
    EXPECT_NEAR(row.femtofarads(), alone, 1e-9);
}

TEST(NearbyMetal, PowerLayersThatCantBe)
{
    Row row;
    const auto refused = [&](const std::vector<PowerLayer> &layers, const std::string &text, const std::string &model = "dense") {
        expect_error(estimate(row.ctx, {.model = model, .power_layers = layers}), text);
        EXPECT_TRUE(row.session.read().root().get_rc_corner_ids().empty());
    };
    refused({{.layer = "M9", .width_um = 1.0, .pitch_um = 4.0}}, "power layer M9 isn't a routing layer");
    refused({{.layer = "M4", .width_um = 1.0, .pitch_um = 4.0}, {.layer = "M4", .width_um = 1.0, .pitch_um = 5.0}}, "power layer M4 is given twice");
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    for (const auto &[width, pitch] : {std::pair{0.0, 4.0}, {-1.0, 4.0}, {4.0, 4.0}, {5.0, 4.0}, {1.0, inf}, {1.0, nan}, {nan, 4.0}})
        refused({{.layer = "M4", .width_um = width, .pitch_um = pitch}}, "needs a width above 0 and a wider pitch");
    refused({{.layer = "M4", .width_um = 1.0, .pitch_um = 4.0}}, "power layers need a model", "");
}
