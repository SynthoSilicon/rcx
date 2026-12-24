// The table of a wire's capacitance: reading and writing it, what it refuses,
// and its averages, worked out by hand.

#include "chip.hpp"

#include "rcx/capacitance_table.hpp"

#include <algorithm>
#include <functional>
#include <limits>

using namespace rcx;
using namespace rcx::test;

namespace
{
    using Row = CapacitanceTable::Row;
    constexpr double kNone = CapacitanceTable::kNone;
    constexpr const char *kHeader = "gap above below ground beside over under\n";

    void expect_error(const auto &result, const std::string &text)
    {
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().find(text), std::string::npos) << result.error();
    }

    // With the capacitance of each row from its surroundings.
    CapacitanceTable make_table(const std::vector<double> &gaps, const std::vector<double> &above, const std::vector<double> &below,
                                const std::function<Capacitance(const Row &)> &value, const std::vector<double> &above_2 = {})
    {
        CapacitanceTable table;
        for (const double gap : gaps)
            for (const double a : above)
                for (const double b : below)
                {
                    Row row{.gap_um = gap, .above = a, .below = b};
                    if (above_2.empty() || a == 1.0)
                    {
                        row.femtofarads = value(row);
                        table.rows.push_back(row);
                        continue;
                    }
                    for (const double a2 : above_2)
                    {
                        row.above_2 = a2;
                        row.femtofarads = value(row);
                        table.rows.push_back(row);
                    }
                }
        return ok(checked(table));
    }

    void expect_near(const Capacitance &value, const Capacitance &expected, double error = 1e-12)
    {
        EXPECT_NEAR(value.ground, expected.ground, error);
        EXPECT_NEAR(value.beside, expected.beside, error);
        EXPECT_NEAR(value.over, expected.over, error);
        EXPECT_NEAR(value.under, expected.under, error);
    }
}

TEST(CapacitanceTable, ReadsText)
{
    // In any order of columns and rows, with empty lines, tabs and Windows' line
    // ends; and in other units.
    const char *text = "\n  under over beside ground below above gap\r\n"
                       "\t0 0 0 40 0 0 none\r\n\n"
                       "  0 0 100 30 0 0 70\r\n"
                       "  0 20 0 20 0 1 none  \n"
                       "  0 10 90 10 0 1 7e1";
    const CapacitanceTable table = ok(checked(ok(parse_table(text, 1e-3, 1e-3))));
    ASSERT_EQ(table.rows.size(), 4u);
    EXPECT_EQ(table.rows[0], (Row{.gap_um = 0.07, .femtofarads = {.ground = 0.03, .beside = 0.1}}));
    EXPECT_EQ(table.rows[1], (Row{.gap_um = 0.07, .above = 1.0, .femtofarads = {.ground = 0.01, .beside = 0.09, .over = 0.01}}));
    EXPECT_EQ(table.rows[2], (Row{.gap_um = kNone, .femtofarads = {.ground = 0.04}}));
    EXPECT_EQ(table.rows[3], (Row{.gap_um = kNone, .above = 1.0, .femtofarads = {.ground = 0.02, .over = 0.02}}));
    EXPECT_DOUBLE_EQ(smallest_gap(table), 0.07);
    EXPECT_TRUE(varies(table, Cover::ABOVE) && has(table, Cover::BELOW));
    EXPECT_FALSE(varies(table, Cover::BELOW) || has(table, Cover::ABOVE_2) || varies(table, Cover::ABOVE_2));
}

TEST(CapacitanceTable, SaysWhatTheTextHasWrong)
{
    const auto refused = [](const std::string &text, const std::string &error) { expect_error(parse_table(text, 1.0, 1.0), error); };
    refused("", "the table is empty");
    refused(" \n\t\n", "the table is empty");
    refused("0.1 0 0 0.1 0.1 0 0", "the table starts with the names of its columns, and 0.1 isn't one");
    refused("gap above below ground beside over under sideways", "and sideways isn't one");
    refused("gap above below ground beside over", "the table has no column under");
    refused("gap above gap below ground beside over under", "the table has two columns gap");
    refused(std::string(kHeader) + "0.1 0 0 0.1 0.1 0 0\n0.1 0 1 0.1 0.1 0", "row 2 of the table has 6 values for 7 columns");
    refused(std::string(kHeader) + "0.1", "row 1 of the table has 1 value for 7 columns");
    refused(std::string(kHeader) + "wide 0 0 0.1 0.1 0 0", "row 1 of the table: gap is a number or none, not wide");
    refused(std::string(kHeader) + "0.1um 0 0 0.1 0.1 0 0", "gap is a number or none, not 0.1um");
    refused(std::string(kHeader) + "- 0 0 0.1 0.1 0 0", "gap is a number or none, not -");
    refused(std::string(kHeader) + "0.1 none 0 0.1 0.1 0 0", "above is a number, not none");
    refused(std::string(kHeader) + "0.1 - 0 0.1 0.1 0 0", "above is a number, not -");
    refused("gap above above_2 below ground beside over under\n0.1 0 none 0 0.1 0.1 0 0", "above_2 is a number or -, not none");
    for (const char *wrong : {"nan", "inf", "1e999", "0x1", "1,5", "$x", "+"})
        refused(std::string(kHeader) + "0.1 0 0 " + wrong + " 0.1 0 0", std::string("ground is a number, not ") + wrong);
}

TEST(CapacitanceTable, RefusesValuesThatCantBe)
{
    const CapacitanceTable good = table_of({}, 0.1);
    ok(checked(good));
    // The first row is a wire on the next track, and nothing above or below.
    const auto refused = [&](const std::function<void(Row &)> &change, const std::string &error, std::size_t row = 0) {
        CapacitanceTable table = good;
        change(table.rows[row]);
        expect_error(checked(table), error);
    };
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (const double gap : {0.0, -0.1, -kNone, nan})
        refused([&](Row &row) { row.gap_um = gap; }, "a gap must be above 0 or none");
    for (const double share : {-0.1, 1.1, kNone, nan})
    {
        refused([&](Row &row) { row.above = share; }, "above is a share from 0 to 1");
        refused([&](Row &row) { row.below = share; }, "below is a share from 0 to 1");
        refused([&](Row &row) { row.above_2 = share; }, "above_2 is a share from 0 to 1");
        refused([&](Row &row) { row.below_2 = share; }, "below_2 is a share from 0 to 1");
    }
    for (const double value : {-0.1, kNone, nan})
    {
        refused([&](Row &row) { row.femtofarads.ground = value; }, "ground must be a number of 0 or more");
        refused([&](Row &row) { row.femtofarads.beside = value; }, "beside must be a number of 0 or more");
        refused([&](Row &row) { row.femtofarads.over = value; }, "over must be a number of 0 or more");
        refused([&](Row &row) { row.femtofarads.under = value; }, "under must be a number of 0 or more");
    }
    refused([](Row &row) { row.femtofarads.over = 0.1; }, "in its table's row for gap 0.1 um, above 0, below 0: over must be 0 where above is 0");
    refused([](Row &row) { row.femtofarads.under = 0.1; }, "under must be 0 where below is 0");
    refused([](Row &row) { row.femtofarads.beside = 0.1; }, "in its table's row for gap none, above 0, below 0: beside must be 0 where the gap is none", 8);
    refused([](Row &row) { row.femtofarads.ground = 100.0; }, "the capacitance is 100.2 fF per micron in all");
    refused([](Row &row) { row.femtofarads = {}; }, "check the unit");
}

TEST(CapacitanceTable, NeedsEveryCombination)
{
    const CapacitanceTable good = table_of({}, 0.1);
    expect_error(checked({}), "its table has no rows");
    for (std::size_t i = 0; i < good.rows.size(); ++i)
    {
        CapacitanceTable table = good;
        table.rows.erase(table.rows.begin() + std::ptrdiff_t(i));
        expect_error(checked(table), "its table has no row for gap");
        table = good;
        table.rows.push_back(good.rows[i]);
        table.rows.back().femtofarads.ground *= 2.0;
        expect_error(checked(table), "its table has two rows for gap");
    }
    const auto without = [&](const auto &which) {
        CapacitanceTable table = good;
        std::erase_if(table.rows, which);
        return checked(table);
    };
    expect_error(without([](const Row &row) { return row.gap_um == kNone; }), "no rows for a gap of none");
    expect_error(without([](const Row &row) { return row.gap_um != kNone; }), "only for a gap of none");
    expect_error(without([](const Row &row) { return row.above == 0.0; }), "its table has rows for above 1, but none for 0");
    // Without a layer below: 0 alone.
    ok(without([](const Row &row) { return row.below == 1.0; }));
    CapacitanceTable half = good;
    for (Row &row : half.rows)
        if (row.below == 1.0)
            row.below = 0.5;
    expect_error(checked(half), "its table has rows for below 0, but none for 1");
}

TEST(CapacitanceTable, PutsRowsInOrder)
{
    const CapacitanceTable good = table_of({}, 0.1);
    CapacitanceTable turned = good;
    std::ranges::reverse(turned.rows);
    EXPECT_NE(turned, good);
    EXPECT_EQ(ok(checked(turned)), good);
}

TEST(CapacitanceTable, TheSecondLayersAway)
{
    const auto value = [](const Row &row) { return Capacitance{.ground = 0.1 + 0.02 * row.above_2.value_or(0.0), .over = 0.1 * row.above}; };
    const CapacitanceTable good = make_table({0.1, kNone}, {0.0, 0.5, 1.0}, {0.0}, value, {0.0, 1.0});
    EXPECT_EQ(good.rows.size(), 2u * (2u * 2u + 1u));
    EXPECT_TRUE(has(good, Cover::ABOVE_2) && varies(good, Cover::ABOVE_2));
    EXPECT_FALSE(has(good, Cover::BELOW_2));
    const auto refused = [&](std::size_t row, std::optional<double> share, const std::string &error) {
        CapacitanceTable table = good;
        table.rows[row].above_2 = share;
        expect_error(checked(table), error);
    };
    refused(0, std::nullopt, "above_2 needs a number, as above isn't 1");
    refused(4, 0.0, "above_2 must be - where above is 1, as solid metal hides what is beyond it");
    CapacitanceTable table = good;
    table.rows.erase(table.rows.begin() + 3);
    expect_error(checked(table), "no row for gap 0.1 um, above 0.5, below 0, above_2 1");
    // Read back from what it writes, "-" and all.
    const std::string text = to_text(good, "");
    EXPECT_NE(text.find("gap   above  below  above_2  ground"), std::string::npos) << text;
    EXPECT_NE(text.find("none  1      0      -        0.1"), std::string::npos) << text;
    EXPECT_EQ(ok(parse_table(text, 1.0, 1.0)), good);
}

TEST(CapacitanceTable, WritesWhatItReadsAgain)
{
    CapacitanceTable table = table_of({.ground = 1.0 / 3.0, .beside = 0.1 + 0.2, .over = 1e-7, .under = 0.123456789012345678}, 0.07);
    table.rows[0].gap_um = table.rows[1].gap_um = table.rows[2].gap_um = table.rows[3].gap_um = 0.1 / 3.0;
    const std::string text = to_text(table, "    ");
    EXPECT_EQ(ok(parse_table(text, 1.0, 1.0)), table);
    EXPECT_EQ(text.substr(0, 8), "    gap ");
    EXPECT_EQ(text.back(), '\n');
}

TEST(AveragedTable, OfAWorkedExample)
{
    // Wires of 0.07 um every 0.14, so gaps of 0.07, 0.21, 0.35 and 0.49. The
    // rows for half covered layers; what the others have doesn't count.
    const std::vector<double> gaps{0.07, 0.21, 0.35, 0.49, kNone};
    const std::vector<Capacitance> half{{0.020, 0.110, 0.028, 0.032}, {0.026, 0.046, 0.038, 0.043}, {0.030, 0.027, 0.043, 0.048}, {0.032, 0.018, 0.045, 0.051}, {0.036, 0.0, 0.049, 0.056}};
    const CapacitanceTable table = make_table(gaps, {0.0, 0.5, 1.0}, {0.0, 0.5, 1.0}, [&](const Row &row) {
        return row.above == 0.5 && row.below == 0.5 ? half[std::size_t(std::ranges::find(gaps, row.gap_um) - gaps.begin())] : Capacitance{.ground = 5.0};
    });
    const AveragedTable averaged(table, 0.07, 0.14);
    expect_near(averaged.at({.beside = 37, .covers = {50, 50}}), {0.0265, 0.0571, 0.0374, 0.0425}, 0.00005);
    // All of the tracks in use, or none.
    expect_near(averaged.at({.beside = 100, .covers = {50, 50}}), half[0]);
    expect_near(averaged.at({.beside = 0, .covers = {50, 50}}), half[4]);
}

TEST(AveragedTable, AStraightLineAgainstOneOverTheGap)
{
    // Ground is 0.1 + 0.01 / gap, on tracks that aren't at the table's gaps,
    // and none counts as 1 / gap = 0: so the table gives it exactly.
    const auto line = [](double gap) { return 0.1 + 0.01 / gap; };
    const CapacitanceTable table = make_table({0.1, 0.25, kNone}, {0.0}, {0.0}, [&](const Row &row) { return Capacitance{.ground = line(row.gap_um)}; });
    const AveragedTable averaged(table, 0.1, 0.22);
    EXPECT_NEAR(averaged.at({.beside = 100}).ground, line(0.12), 1e-12);
    EXPECT_NEAR(averaged.at({.beside = 0}).ground, 0.1, 1e-12);
    const double half = 0.5 * line(0.12) + 0.25 * line(0.34) + 0.125 * line(0.56) + 0.0625 * line(0.78) + 0.0625 * 0.1;
    EXPECT_NEAR(averaged.at({.beside = 50}).ground, half, 1e-12);
}

TEST(AveragedTable, AStraightLineBetweenShares)
{
    // Not a straight line overall: each side of the share in the middle has
    // its own, for each layer by itself.
    const auto bent = [](double share) { return share <= 0.4 ? share : 0.4 + 0.1 * (share - 0.4); };
    const CapacitanceTable table = make_table({0.1, kNone}, {0.0, 0.4, 1.0}, {0.0, 1.0}, [&](const Row &row) {
        return Capacitance{.ground = 0.5 - 0.2 * bent(row.above) - 0.1 * row.below - 0.1 * bent(row.above) * row.below, .over = bent(row.above), .under = 0.3 * row.below};
    });
    const AveragedTable averaged(table, 0.1, 0.2);
    for (const int above : {0, 1, 20, 40, 41, 70, 99, 100})
        for (const int below : {0, 25, 100})
        {
            const double a = bent(above / 100.0), b = below / 100.0;
            expect_near(averaged.at({.beside = 30, .covers = {above, below, 77, 88}}), {0.5 - 0.2 * a - 0.1 * b - 0.1 * a * b, 0.0, a, 0.3 * b});
        }
    EXPECT_TRUE(averaged.varies(Cover::ABOVE) && averaged.varies(Cover::BELOW));
    EXPECT_FALSE(averaged.varies(Cover::ABOVE_2) || averaged.varies(Cover::BELOW_2));
}

TEST(AveragedTable, TheSecondLayerCountsForLessTheMoreIsBeforeIt)
{
    // 0.1 fF from the second layer above if nothing is above, half if half
    // is, and none if all of it is.
    const CapacitanceTable table = make_table({0.1, kNone}, {0.0, 0.5, 1.0}, {0.0},
                                              [](const Row &row) { return Capacitance{.ground = 0.2 + 0.1 * (1.0 - row.above) * row.above_2.value_or(0.0)}; }, {0.0, 1.0});
    const AveragedTable averaged(table, 0.1, 0.2);
    for (const int above : {0, 25, 50, 80, 100})
        for (const int beyond : {0, 30, 100})
            EXPECT_NEAR(averaged.at({.beside = 60, .covers = {above, 0, beyond, 0}}).ground, 0.2 + 0.1 * (1.0 - above / 100.0) * beyond / 100.0, 1e-12) << above << " " << beyond;
    EXPECT_TRUE(averaged.varies(Cover::ABOVE_2));
}

TEST(AveragedTable, TracksALittleNearerThanTheSmallestGap)
{
    // Rounding, or a gap that the LEF writes to fewer digits.
    const CapacitanceTable table = table_of({}, 0.1);
    expect_near(AveragedTable(table, 0.1, 0.1999).at({.beside = 100}), {.ground = 0.11, .beside = 0.2});
}
