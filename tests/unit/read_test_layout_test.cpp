// Models from extracted test layouts: the SPEF is written here, for a process
// whose capacitance is known, so the model and its errors are too.

#include "process.hpp"

#include "rcx/read_test_layout.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>

using namespace rcx;
using namespace rcx::test;

namespace
{
    constexpr double kNone = CapacitanceTable::kNone;

    // What an extractor finds for each wire and chain, and how it writes it.
    struct Extractor
    {
        // A wire's capacitance is in straight lines between the surroundings
        // that a table has, so that a table is right everywhere: 0.004 fF um
        // over the gap to each wire beside it; more above and below by how much
        // of the next layers is covered; and some to the layers after them, all
        // of it from a line on every second track on, which are hidden by as
        // much on the next.
        double scale = 1.0;
        static Capacitance wire(const TestWire &wire)
        {
            const auto cover = [&](Cover which) { return wire.covers[std::size_t(which)].value_or(0.0); };
            const auto beyond = [&](Cover next, Cover second) { return std::max(0.0, 1.0 - cover(next) / 0.25) * std::min(cover(second) / 0.25, 1.0); };
            return {.ground = 0.05 - 0.02 * cover(Cover::BELOW) + 0.006 * beyond(Cover::ABOVE, Cover::ABOVE_2) + 0.004 * beyond(Cover::BELOW, Cover::BELOW_2),
                    .beside = 0.004 / wire.gaps_um[0] + 0.004 / wire.gaps_um[1],
                    .over = 0.03 * cover(Cover::ABOVE),
                    .under = 0.04 * cover(Cover::BELOW)};
        }
        static double ohms(const std::string &layer) { return 1.0 + 0.1 * std::stoi(layer.substr(1)); }
        static constexpr double kEndOhms = 0.7, kEndFemtofarads = 0.5;
        static constexpr double kViaOhms = 5.0, kViaFemtofarads = 0.02;
        // Changes what is found for a wire, for some.
        std::function<void(const TestWire &, double &ohms, Capacitance &)> change = [](const TestWire &, double &, Capacitance &) {};

        // Which nets' sections have a capacitance between two.
        bool on_measured = true, on_neighbours = true;
        bool sections_of_neighbours = true;
        std::string units = "*C_UNIT 1 FF\n*R_UNIT 1 OHM\n";
        double femtofarad = 1.0, ohm = 1.0; // in those
        bool resistors = true;
        std::set<std::string> leave_out = {};

        static std::string section(const std::string &net, double total, const std::string &body)
        {
            return std::format("*D_NET {} {:.9g}\n*CONN\n*P {}_a I\n*P {}_b O\n{}*END\n\n", net, total, net, net, body);
        }

        void write(const TestLayout &layout, const std::string &path) const
        {
            // The nets that the DEF has.
            std::stringstream def;
            layout.write_def(def);
            std::map<std::string, std::vector<std::string>> around; // each wire's own
            std::set<std::string> nets;
            for (std::string line; std::getline(def, line);)
                if (line.starts_with("- ") && line.contains(" ( PIN ") && !line.starts_with("- VSS"))
                {
                    const std::string net = line.substr(2, line.find(' ', 2) - 2);
                    nets.insert(net);
                    if (const std::size_t end = net.find('_', net.find('_') + 1); end != net.npos)
                        around[net.substr(0, end)].push_back(net);
                }
            std::ofstream file(path);
            file << "*SPEF \"IEEE 1481-1998\"\n*DESIGN \"tiles\"\n*PROGRAM \"Extractor\"\n*VERSION \"1\"\n*DIVIDER /\n*DELIMITER :\n*BUS_DELIMITER [ ]\n*T_UNIT 1 NS\n"
                 << units << "*L_UNIT 1 HENRY\n\n";
            const auto net = [&](const std::string &name, double ohms, double ground, const std::vector<std::pair<std::string, double>> &couplings) {
                std::string caps = "*CAP\n";
                std::size_t count = 0;
                const auto cap = [&](const std::string &to, double value) {
                    ++count;
                    caps += std::format("{} {}{} {:.9g}\n", count, name + (count % 2 ? "_a" : ":1"), to, value * femtofarad);
                };
                cap("", 0.25 * ground);
                cap("", 0.25 * ground);
                // To a net that has no section, and to one of another tile.
                cap(" VSS:7", 0.4 * ground);
                cap(name == "tile_0" ? " tile_2_left:1" : " tile_0_left:1", 0.1 * ground);
                double total = ground;
                for (const auto &[to, value] : couplings)
                {
                    total += value;
                    if (on_measured)
                        caps += std::format("{} {}:1 {} {:.9g}\n", ++count, name, to, value * femtofarad);
                }
                std::string res;
                if (resistors)
                    res = std::format("*RES\n1 {0}_a {0}:1 {1:.9g}\n2 {0}:1 {0}_b {2:.9g}\n3 {0}:1 {0}:2 9\n", name, 0.3 * ohms * ohm, 0.7 * ohms * ohm);
                if (!leave_out.contains(name))
                    file << section(name, total * femtofarad, caps + res);
            };
            for (const TestWire &wire : layout.wires())
            {
                double ohms = this->ohms(wire.layer) * wire.length_um * scale + kEndOhms;
                Capacitance femtofarads = this->wire(wire);
                for (const auto part : kParts)
                    femtofarads.*part *= wire.length_um * scale;
                femtofarads.ground += kEndFemtofarads;
                change(wire, ohms, femtofarads);
                // Shared out between the nets on each side of it: most to the
                // nearer, and all of it if one side has none.
                std::vector<std::pair<std::string, double>> couplings;
                double beside = femtofarads.beside;
                for (const std::string &other : around[wire.net])
                {
                    const std::string which = other.substr(wire.net.size());
                    double value = 0.0;
                    if (which == "_above" || which == "_below")
                        value = which == "_above" ? femtofarads.over : femtofarads.under;
                    else
                        value = beside * 0.3;
                    if (which.contains("left") || which.contains("right"))
                        beside -= value;
                    couplings.emplace_back(other + (which.ends_with("2") ? "_b" : ":1"), value);
                }
                for (auto &[to, value] : couplings)
                    if (to == wire.net + "_right:1" || (to == wire.net + "_left:1" && wire.gaps_um[1] == kNone))
                        value += beside;
                net(wire.net, ohms, femtofarads.ground, couplings);
                for (const auto &[to, value] : couplings)
                {
                    const std::string other = to.substr(0, to.find_last_of(":_"));
                    const std::string coupling = on_neighbours ? std::format("2 {} {}:1 {:.9g}\n", to, wire.net, value * femtofarad) : "";
                    if (sections_of_neighbours)
                        file << section(other, 1.0, std::format("*CAP\n1 {} 1\n{}*RES\n1 {}_a {}:1 3\n", to, coupling, other, other));
                }
            }
            for (const TestChain &chain : layout.chains())
            {
                const Capacitance alone = this->wire({.net = {}, .check = {}, .layer = {}});
                net(chain.net, (this->ohms(chain.lower) * chain.lower_um + this->ohms(chain.upper) * chain.upper_um) * scale + chain.vias * kViaOhms * scale + kEndOhms,
                    alone.total() * (chain.lower_um + chain.upper_um) * scale + chain.vias * kViaFemtofarads * scale + kEndFemtofarads, {});
            }
        }
    };

    struct ReadTestLayout : testing::Test
    {
        Process process;
        Extractor extractor;
        std::filesystem::path in = process.directory;
        std::string list = in / "tiles.tiles", spef = in / "tiles.spef";
        std::optional<TestLayout> layout;

        void SetUp() override { draw({.max_layer = "M3"}); }
        void draw(const TestLayoutOptions &options)
        {
            layout = ok(write_test_layout(process.ctx, "tiles", in, options));
            extractor.write(*layout, spef);
        }
        std::expected<TestLayoutModel, std::string> read(const std::vector<Extraction> &extractions) { return read_test_layout("m", list, extractions); }
        std::expected<TestLayoutModel, std::string> read()
        {
            extractor.write(*layout, spef);
            return read({{"", spef}});
        }

        static double error(const TestLayoutModel &made, const std::string &layer, const std::string &check, const std::string &corner = "")
        {
            const auto at = std::ranges::find_if(made.errors, [&](const CheckError &each) { return each.layer == layer && each.check == check && each.corner == corner; });
            EXPECT_NE(at, made.errors.end()) << layer << " " << check;
            return at == made.errors.end() ? 0.0 : at->error;
        }

        // Every value of a model against the process's own.
        static void expect_right(const Model &model, double scale = 1.0, const ModelCorner *corner = nullptr)
        {
            ASSERT_EQ(model.layers.size(), 3u);
            for (const ModelLayer &each : model.layers)
            {
                SCOPED_TRACE(each.name);
                const ModelLayer layer = *layer_at(model, corner, each.name);
                EXPECT_DOUBLE_EQ(layer.width_um, 0.1);
                EXPECT_NEAR(layer.ohms, Extractor::ohms(each.name) * scale, 1e-6);
                ASSERT_TRUE(layer.table.has_value());
                EXPECT_EQ(has(*layer.table, Cover::BELOW_2), each.name == "M3");
                for (const CapacitanceTable::Row &row : layer.table->rows)
                {
                    const Capacitance right =
                        Extractor::wire({.net = {}, .check = {}, .layer = {}, .gaps_um = {row.gap_um, row.gap_um}, .covers = {row.above, row.below, row.above_2, row.below_2}});
                    for (const auto part : kParts)
                        EXPECT_NEAR(row.femtofarads.*part, right.*part * scale, 1e-6) << row.gap_um << " " << row.above << " " << row.below;
                }
            }
            ASSERT_EQ(model.vias.size(), 2u);
            for (const ModelVia &each : model.vias)
            {
                const ModelVia via = *via_at(model, corner, each.name);
                EXPECT_NEAR(via.ohms, Extractor::kViaOhms * scale, 1e-5);
                EXPECT_NEAR(via.femtofarads, Extractor::kViaFemtofarads * scale, 1e-5);
            }
        }
    };
}

TEST(TestList, ReadsWhatIsWritten)
{
    Process process;
    process.rule("wide", "M4", 200, 300);
    const TestLayout layout = ok(process.make({.rules = {"wide"}}));
    std::stringstream text;
    layout.write_list(text);
    const TestList list = ok(read_list(text));
    ASSERT_EQ(list.wires.size(), layout.wires().size());
    for (std::size_t i = 0; i < list.wires.size(); ++i)
    {
        const TestWire &a = list.wires[i], &b = layout.wires()[i];
        EXPECT_EQ(std::tie(a.net, a.check, a.layer, a.width_um, a.length_um, a.gaps_um, a.next_gap_um, a.beside_width_um, a.covers, a.dense),
                  std::tie(b.net, b.check, b.layer, b.width_um, b.length_um, b.gaps_um, b.next_gap_um, b.beside_width_um, b.covers, b.dense));
    }
    ASSERT_EQ(list.chains.size(), layout.chains().size());
    for (std::size_t i = 0; i < list.chains.size(); ++i)
    {
        const TestChain &a = list.chains[i], &b = layout.chains()[i];
        EXPECT_EQ(std::tie(a.net, a.lower, a.cut, a.upper, a.via, a.vias, a.lower_um, a.upper_um),
                  std::tie(b.net, b.lower, b.cut, b.upper, b.via, b.vias, b.lower_um, b.upper_um));
    }
}

TEST(TestList, SaysWhatIsWrong)
{
    const auto read = [](const std::string &text) {
        std::istringstream in(text);
        return read_list(in);
    };
    const std::string names = "# A comment\nwire check layer width length gap other_gap next_gap beside_width above below above_2 below_2 density\n";
    const TestList list = ok(read(names + "a - M1 0.1 50 none none none 0 0 - - - - # one\n\n"));
    ASSERT_EQ(list.wires.size(), 1u);
    EXPECT_EQ(list.wires[0].gaps_um[0], kNone);
    EXPECT_EQ(list.wires[0].covers, (std::array<std::optional<double>, kCovers>{0.0, std::nullopt, std::nullopt, std::nullopt}));
    expect_error(read(""), "it has no wires");
    expect_error(read(names), "it has no wires");
    expect_error(read("a b\n"), "line 1: the names of the columns come first");
    expect_error(read(names + "a - M1 0.1\n"), "line 3: 4 words for 14 columns");
    expect_error(read(names + "a - M1 0.1 x none none none 0 0 0 0 0 -\n"), "line 3: length is x, which isn't a number of 0 or more");
    expect_error(read(names + "a - M1 0.1 none none none none 0 0 0 0 0 -\n"), "line 3: length is none");
    expect_error(read(names + "a - M1 0.1 50 -1 none none 0 0 0 0 0 -\n"), "line 3: gap is -1");
    expect_error(read(names + "a - M1 0.1 50um none none none 0 0 0 0 0 -\n"), "line 3: length is 50um");
    expect_error(read("wire check layer width\na - M1 0.1\n"), "line 2: there is no column density");
    expect_error(read(names + "chain lower cut upper via vias lower_length\nc M1 V1 M2 VIA1 2 25\n"), "line 4: there is no column upper_length");
}

TEST_F(ReadTestLayout, GivesTheProcess)
{
    const TestLayoutModel made = ok(read());
    expect_right(made.model);
    EXPECT_TRUE(made.model.corners.empty());
    EXPECT_EQ(made.wires, layout->wires().size());
    EXPECT_EQ(made.chains, 4u);
    EXPECT_EQ(made.unused_wires, 0u);
    // A table is right for this process's checks too.
    std::map<std::string, std::set<std::string>> checks;
    for (const CheckError &each : made.errors)
    {
        EXPECT_NEAR(each.error, 0.0, 1e-5) << each.layer << " " << each.check;
        EXPECT_TRUE(checks[each.layer].insert(each.check).second) << each.layer << " " << each.check;
    }
    const std::set<std::string> all{"next_gap",     "beside_width x3", "beside_width x10", "other_gap none", "other_gap 3 tracks", "gap",       "share",
                                    "share, alone", "share_2",         "share_2, solid",   "hidden",         "density",            "length",    "resistance"};
    EXPECT_EQ(checks, (std::map<std::string, std::set<std::string>>{{"M1", all}, {"M2", all}, {"M3", all}}));
    // And it can be used.
    ok(set_model(process.ctx, made.model));
}

// However the file is written.
TEST_F(ReadTestLayout, CouplingOnEitherNet)
{
    extractor.on_neighbours = false;
    expect_right(ok(read()).model);
    extractor.on_neighbours = true;
    extractor.on_measured = false;
    expect_right(ok(read()).model);
}

TEST_F(ReadTestLayout, InOtherUnits)
{
    extractor.units = "*C_UNIT 1 PF\n*R_UNIT 1 KOHM\n";
    extractor.femtofarad = extractor.ohm = 1e-3;
    expect_right(ok(read()).model);
}

// The first corner's values are the model's, and the others have their own.
TEST_F(ReadTestLayout, Corners)
{
    const std::string slow = in / "slow.spef";
    extractor.scale = 1.25;
    extractor.change = [](const TestWire &wire, double &, Capacitance &femtofarads) {
        if (wire.check == "next_gap" && wire.layer == "M2")
            femtofarads.ground += 0.01 * wire.length_um;
    };
    extractor.write(*layout, slow);
    const TestLayoutModel made = ok(read({{"typ", spef}, {"slow", slow}}));
    ASSERT_EQ(made.model.corners.size(), 2u);
    EXPECT_EQ(made.model.corners[0], (ModelCorner{.name = "typ"}));
    EXPECT_EQ(made.model.corners[1].name, "slow");
    EXPECT_EQ(made.model.corners[1].layers.size(), 3u);
    EXPECT_EQ(made.model.corners[1].vias.size(), 2u);
    expect_right(made.model);
    expect_right(made.model, 1.0, &made.model.corners[0]);
    expect_right(made.model, 1.25, &made.model.corners[1]);
    EXPECT_NEAR(error(made, "M2", "next_gap", "typ"), 0.0, 1e-5);
    EXPECT_LT(error(made, "M2", "next_gap", "slow"), -0.02);
    ok(set_model(process.ctx, made.model));

    // One by itself may have a name.
    const TestLayoutModel one = ok(read({{"typ", spef}}));
    ASSERT_EQ(one.model.corners.size(), 1u);
    EXPECT_EQ(one.model.corners[0], (ModelCorner{.name = "typ"}));
}

// Each check says how far a table is from the wire that it's for, as a share of
// what was extracted.
TEST_F(ReadTestLayout, ErrorsOfEachCheck)
{
    for (const auto &[check, name] : std::map<std::string, std::string>{{"next_gap", "next_gap"},
                                                                        {"beside_width", "beside_width x3"},
                                                                        {"other_gap", "other_gap 3 tracks"},
                                                                        {"gap", "gap"},
                                                                        {"share", "share"},
                                                                        {"share_2", "share_2"},
                                                                        {"hidden", "hidden"},
                                                                        {"density", "density"}})
    {
        SCOPED_TRACE(check);
        extractor.change = [&](const TestWire &wire, double &, Capacitance &femtofarads) {
            if (wire.check == check && wire.layer == "M3")
                for (const auto part : kParts)
                    femtofarads.*part *= 1.25;
        };
        const TestLayoutModel made = ok(read());
        // The ends too, but they cancel.
        EXPECT_NEAR(error(made, "M3", name), 1.0 / 1.25 - 1.0, 1e-5);
        for (const CheckError &each : made.errors)
        {
            const bool changed = each.layer == "M3" && each.check.starts_with(check);
            EXPECT_TRUE(changed || std::abs(each.error) < 1e-5) << each.layer << " " << each.check << " " << each.error;
        }
        expect_right(made.model);
    }
    // Four times the shorter length is still on the line through the others, or
    // it isn't.
    extractor.change = [&](const TestWire &wire, double &, Capacitance &femtofarads) {
        if (wire.check == "length" && wire.layer == "M1")
            for (const auto part : kParts)
                femtofarads.*part *= 0.8;
    };
    const TestLayoutModel made = ok(read());
    EXPECT_NEAR(error(made, "M1", "length"), 0.25, 1e-5);
    EXPECT_NEAR(error(made, "M2", "length"), 0.0, 1e-5);
}

// One resistance for a layer is the average, and how far the furthest is from it
// is an error too.
TEST_F(ReadTestLayout, ResistanceByWhatIsBeside)
{
    extractor.change = [](const TestWire &wire, double &ohms, Capacitance &) {
        if (wire.layer == "M2" && wire.check.empty() && wire.gaps_um[0] == kNone)
            ohms += 0.12 * wire.length_um;
    };
    const TestLayoutModel made = ok(read());
    // One of five gaps has 1.32 ohm a micron and the others 1.2.
    EXPECT_NEAR(made.model.layers[1].ohms, 1.224, 1e-6);
    EXPECT_NEAR(error(made, "M2", "resistance"), 1.224 / 1.32 - 1.0, 1e-5);
    EXPECT_NEAR(error(made, "M1", "resistance"), 0.0, 1e-5);
}

// A rule's wires have widths that a model has no place for yet, but the gaps of
// its spacing are the table's too where its width is the layer's.
TEST_F(ReadTestLayout, WiresOfRules)
{
    process.rule("wide", "M2", 200, 300);
    process.rule("spaced", "M1", std::nullopt, 150);
    draw({.max_layer = "M3", .rules = {"wide", "spaced"}});
    const TestLayoutModel made = ok(read());
    expect_right(made.model);
    EXPECT_EQ(made.unused_wires, std::size_t(std::ranges::count(layout->wires(), 0.2, &TestWire::width_um)));
    EXPECT_GT(made.unused_wires, 0u);
    const auto gaps = [&](const ModelLayer &layer) {
        std::set<double> all;
        for (const CapacitanceTable::Row &row : layer.table->rows)
            all.insert(row.gap_um);
        return all;
    };
    EXPECT_EQ(gaps(made.model.layers[0]), (std::set{0.1, 0.15, 0.3, 0.5, 0.7, kNone}));
    EXPECT_EQ(gaps(made.model.layers[1]), (std::set{0.1, 0.3, 0.5, 0.7, kNone}));
}

// A layer that isn't measured has no R to take off its wires in a chain, which
// are as long in both but for rounding.
TEST_F(ReadTestLayout, ViasBelowTheMeasuredLayers)
{
    draw({.min_layer = "M3", .max_layer = "M3"});
    const TestLayoutModel made = ok(read());
    ASSERT_EQ(made.model.layers.size(), 1u);
    ASSERT_EQ(made.model.vias.size(), 2u);
    for (const ModelVia &via : made.model.vias)
        EXPECT_NEAR(via.ohms, Extractor::kViaOhms, 0.02);
}

// A network of any shape: here a bridge, whose five resistors of 1 ohm are 1
// ohm from end to end, and one that is 0.
TEST_F(ReadTestLayout, ResistanceThroughAMesh)
{
    const std::string net = layout->chains()[1].net;
    extractor.leave_out = {net};
    extractor.write(*layout, spef);
    const auto with = [&](const std::string &resistors) {
        extractor.write(*layout, spef);
        std::ofstream(spef, std::ios::app) << Extractor::section(net, 1.0, "*CAP\n1 " + net + "_a 1\n*RES\n" + resistors);
        std::ifstream file(list);
        return read_extracted(ok(read_list(file)), spef).transform([](const ExtractedLayout &extracted) { return extracted.chains[1].ohms; });
    };
    const std::string bridge = std::format("1 {0}_a {0}:1 1\n2 {0}_a {0}:2 1\n3 {0}:1 {0}:2 1\n4 {0}:1 {0}:3 1\n5 {0}:2 {0}:3 1\n", net);
    EXPECT_NEAR(ok(with(bridge + std::format("6 {0}:3 {0}_b 0\n7 {0}:3 {0}:4 5\n8 {0}:4 {0}:5 5\n", net))), 1.0, 1e-5);
    // Every node to every other: 2 / n ohms.
    std::string all;
    const auto node = [&](int i) { return net + (i == 0 ? "_a" : i == 1 ? "_b" : ":" + std::to_string(i)); };
    for (int a = 0, count = 0; a < 8; ++a)
        for (int b = a + 1; b < 8; ++b)
            all += std::format("{} {} {} 1\n", ++count, node(a), node(b));
    EXPECT_NEAR(ok(with(all)), 0.25, 1e-9);
    expect_error(with(bridge), "chain_1 has no resistance from one pin to the other");
}

TEST_F(ReadTestLayout, SaysWhatIsWrongWithTheSpef)
{
    expect_error(read({}), "needs the SPEF of one corner or more");
    expect_error(read({{"a", spef}, {"", spef}}), spef + " needs the name of its corner, as there are several");
    expect_error(read({{"a", spef}, {"b", spef}, {"a", spef}}), "corner a is given twice");
    expect_error(read({{"", in / "none.spef"}}), "can't read " + (in / "none.spef").string() + ": No such file");
    expect_error(read_test_layout("m", in / "none", {{"", spef}}), "can't read " + (in / "none").string());
    expect_error(read_test_layout("m", spef, {{"", spef}}), spef + ": line 1: the names of the columns come first");

    extractor.leave_out = {"tile_3", "tile_9"};
    expect_error(read(), std::format("{} has no RC for 2 of the test layout's {} measured nets, such as tile_3", spef, layout->wires().size() + 4));
    extractor.leave_out = {};
    extractor.resistors = false;
    expect_error(read(), "in " + spef + ", tile_0 has no resistance from one pin to the other");
    extractor.resistors = true;

    // Without coupling, or in the wrong unit.
    extractor.change = [](const TestWire &, double &, Capacitance &femtofarads) {
        femtofarads.ground += femtofarads.beside;
        femtofarads.beside = 0.0;
    };
    expect_error(read(), "in " + spef + ", no wire has any coupling to those beside it: extract every net, with the coupling between nets kept");
    extractor.change = [](const TestWire &, double &, Capacitance &) {};
    extractor.sections_of_neighbours = false;
    expect_error(read(), "no wire has any coupling");
    extractor.sections_of_neighbours = true;
    extractor.femtofarad = 1000.0;
    expect_error(read(), "layer M1: in its table's row for gap 0.1 um");
    extractor.femtofarad = 1.0;

    // Values that can't be a wire's.
    extractor.change = [](const TestWire &wire, double &ohms, Capacitance &) { ohms = wire.layer == "M2" ? 7.0 : ohms; };
    expect_error(read(), "has no more resistance than tile_");
    extractor.change = [](const TestWire &wire, double &, Capacitance &femtofarads) { femtofarads.ground = wire.layer == "M2" ? 200.0 / wire.length_um : femtofarads.ground; };
    expect_error(read(), "has less capacitance to ground than tile_");

    // A check is a share of what was extracted, so there has to be some.
    for (const auto &[check, error] : std::map<std::string, std::string>{{"density", "has no more capacitance than tile_"}, {"length", "has no capacitance"}})
    {
        extractor.change = [&](const TestWire &wire, double &, Capacitance &femtofarads) { femtofarads = wire.check == check ? Capacitance{} : femtofarads; };
        expect_error(read(), error);
    }

    // Reduced.
    extractor.change = [](const TestWire &, double &, Capacitance &) {};
    extractor.leave_out = {"tile_5"};
    extractor.write(*layout, spef);
    std::ofstream(spef, std::ios::app) << "*R_NET tile_5 3\n*DRIVER tile_5_a\n*CELL x\n*C2_R1_C1 1 10 2\n*END\n";
    expect_error(read({{"", spef}}), "in " + spef + ", tile_5 is reduced to a pi model: extract it without reduction");
    std::ofstream(spef) << "*SPEF\n*D_NET\n";
    expect_error(read({{"", spef}}), spef + ":");
}

// Rounding can leave a part with a little less than nothing.
TEST_F(ReadTestLayout, RoundingIsNoError)
{
    extractor.change = [](const TestWire &wire, double &, Capacitance &femtofarads) {
        if (wire.covers[0] == 0.0625)
            femtofarads.over = 0.3 - 1e-6 * wire.length_um;
    };
    const TestLayoutModel made = ok(read());
    for (const CapacitanceTable::Row &row : made.model.layers[0].table->rows)
        EXPECT_TRUE(row.above != 0.0625 || row.femtofarads.over == 0.0) << row.femtofarads.over;
    EXPECT_EQ(made.below_zero.count, 0u);
}

// An extractor's own error can too: that is said, up to a point.
TEST_F(ReadTestLayout, ALittleBelowZero)
{
    double share = 0.03;
    // On the wires of M1's table with a few lines above them: 0.05 fF a micron,
    // of which less than none is to those lines.
    extractor.change = [&](const TestWire &wire, double &, Capacitance &femtofarads) {
        if (wire.layer == "M1" && wire.check.empty() && wire.covers[0] == 0.0625)
            femtofarads = {.ground = 0.05 * (1.0 + share) * wire.length_um, .over = 10.0 - share * 0.05 * wire.length_um};
    };
    const TestLayoutModel made = ok(read());
    EXPECT_GT(made.below_zero.count, 0u);
    EXPECT_NEAR(made.below_zero.most, 0.03, 1e-4);
    for (const CapacitanceTable::Row &row : made.model.layers[0].table->rows)
        if (row.above == 0.0625)
        {
            EXPECT_EQ(row.femtofarads.over, 0.0);
            EXPECT_NEAR(row.femtofarads.total(), 0.05, 1e-6);
        }
    // Each corner has its own.
    const TestLayoutModel both = ok(read({{"a", spef}, {"b", spef}}));
    EXPECT_EQ(both.below_zero.count, 2 * made.below_zero.count);
    EXPECT_NEAR(both.below_zero.most, 0.03, 1e-4);
    share = 0.06;
    expect_error(read(), "has less capacitance to the lines above it than tile_");
}

TEST_F(ReadTestLayout, SaysWhereItIsFrom)
{
    const std::string slow = in / "slower.spef";
    std::filesystem::copy_file(spef, slow);
    const TestLayoutModel made = ok(read({{"typ", spef}, {"slow", slow}}));
    const std::string text = to_tcl(made.model);
    std::istringstream lines(text);
    std::vector<std::string> head(5);
    for (std::string &line : head)
        std::getline(lines, line);
    EXPECT_EQ(head[0], "# Layers and vias, from the test layout " + list + ":");
    EXPECT_TRUE(head[1].starts_with("#   typ   " + spef + "   20")) << head[1];
    EXPECT_TRUE(head[2].starts_with("#   slow  " + slow + "  20")) << head[2];
    EXPECT_EQ(head[1].size(), head[2].size());
    EXPECT_NE(head[1].find("  sha256 "), std::string::npos);
    EXPECT_EQ(head[3], "# Extractor, as these files name it: Extractor 1");
    EXPECT_EQ(head[4], "");
    EXPECT_TRUE(text.contains("\n\nrcx_model m {\n"));
    // One corner may have no name.
    EXPECT_TRUE(to_tcl(ok(read()).model).contains(":\n#   " + spef + "  20"));
}
