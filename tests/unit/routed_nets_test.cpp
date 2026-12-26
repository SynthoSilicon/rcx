// A finished design's nets beside their estimates.

#include "chip.hpp"

#include "rcx/network.hpp"
#include "rcx/route_factors.hpp"
#include "rcx/routed_nets.hpp"

#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <unistd.h>

using namespace rcx;
using namespace rcx::test;

namespace
{
    void expect_error(const auto &result, const std::string &text)
    {
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().find(text), std::string::npos) << result.error();
    }

    // Three nets between cells in rows, 9, 39 and 9 um long, and a supply.
    struct Finished : Chip
    {
        std::filesystem::path directory = std::filesystem::temp_directory_path() / ("rcx_routed_" + std::to_string(getpid()));
        std::string spef = (directory / "top.spef").string();

        explicit Finished(const Model &model = dense_model("m"))
        {
            std::filesystem::create_directories(directory);
            add("a", inv, {0, 0});
            add("b", inv, {10000, 0});
            add("c", buf, {0, 4000});
            add("d", buf, {42000, 7000});
            connect("n", {"a/Y", "b/A"});
            connect("m", {"c/Y", "d/A"});
            connect("k", {"b/Y", "c/A"});
            const le::NetId supply = connect("VDD", {"a/A", "d/Y"});
            ok(session.write("edit").update_net(supply, {.use = le::SignalUse::POWER}));
            die({{0, 0}, {50000, 50000}});
            session.write("edit").set_current_schematic(schematic);
            set(model);
        }
        ~Finished()
        {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
        }

        // `nets` is the file from its first *D_NET on.
        void read(const std::string &nets, const std::string &corner = "typ")
        {
            std::ofstream(spef) << "*SPEF \"IEEE 1481-1998\"\n*DESIGN \"top\"\n*PROGRAM \"Extractor\"\n*VERSION \"2\"\n*DIVIDER /\n*DELIMITER :\n*BUS_DELIMITER [ ]\n"
                                   "*T_UNIT 1 NS\n*C_UNIT 1 FF\n*R_UNIT 1 OHM\n*L_UNIT 1 HENRY\n\n"
                                << nets;
            ok(session.write("edit").read_spef(spef, {.corner = corner}));
        }
        static std::string section(const std::string &net, const std::string &pins, const std::string &caps, const std::string &res)
        {
            return "*D_NET " + net + " 1\n*CONN\n" + pins + "*CAP\n" + caps + (res.empty() ? "" : "*RES\n" + res) + "*END\n\n";
        }

        // n alone has R. m, which was reduced, has some coupling to it.
        static std::string one_net(const std::string &farads = "1")
        {
            return section("n", "*I a:Y O\n*I b:A I\n", "1 a:Y " + farads + "\n", "1 a:Y b:A 5\n") + section("m", "*I c:Y O\n*I d:A I\n", "1 c:Y a:Y 0.25\n", "");
        }

        static const RoutedNet *find(const RoutedNets &nets, const std::string &name)
        {
            const auto at = std::ranges::find(nets.nets, name, &RoutedNet::name);
            return at == nets.nets.end() ? nullptr : &*at;
        }
    };
    constexpr const char *kPinsN = "*I a:Y O\n*I b:A I\n", *kPinsM = "*I c:Y O\n*I d:A I\n", *kPinsK = "*I b:Y O\n*I c:A I\n";
    const Options kOptions{.corner = "typ", .model = "m"};
}

TEST(RoutedNets, TheEstimatesPartsAreWhatAnEstimateHas)
{
    // Its own estimate, by way of SPEF, is what was extracted.
    Finished chip(plain_model("m"));
    ok(estimate(chip.ctx, {.corner = "own", .model = "m"}));
    ok(chip.session.write("edit").write_spef(chip.spef));
    ok(chip.session.write("edit").read_spef(chip.spef, {.corner = "typ"}));
    const RoutedNets nets = ok(routed_nets(chip.ctx, kOptions));
    EXPECT_EQ(nets.design, "top");
    EXPECT_EQ(nets.track_um, 0.2);
    EXPECT_EQ(nets.options, "");
    EXPECT_EQ(nets.layers, (std::vector<std::string>{"M1", "M2", "M3", "M4", "M5", "M6", "M7", "M8"}));
    EXPECT_EQ(nets.vias[6], std::vector<std::string>{"V7"});
    EXPECT_EQ(nets.wire_layers, (std::vector<std::uint32_t>{1, 2, 3, 4})); // M2 to M5
    EXPECT_EQ(nets.not_extracted + nets.unplaced, 0u);
    ASSERT_EQ(nets.nets.size(), 3u);
    for (const RoutedNet &net : nets.nets)
    {
        const NetRc whole = estimated(net, {});
        EXPECT_GT(whole.ohms, 1.0);
        EXPECT_GT(whole.ground_femtofarads, 0.5);
        EXPECT_NEAR(whole.ohms, net.extracted.ohms, 1e-4 * whole.ohms) << net.name;
        EXPECT_NEAR(whole.ground_femtofarads, net.extracted.ground_femtofarads, 1e-4 * whole.ground_femtofarads) << net.name;
    }
    EXPECT_NEAR(Finished::find(nets, "n")->length_um, 9.0, 1e-12);
    // 9 um on M3, and two of V1 and V2.
    using Parts = std::vector<std::pair<std::uint32_t, NetRc>>;
    const Parts &parts = Finished::find(nets, "n")->parts;
    ASSERT_EQ(parts.size(), 3u);
    EXPECT_EQ(parts[0].first, 2u);
    EXPECT_NEAR(parts[0].second.ohms, 18.0, 1e-9);
    EXPECT_NEAR(parts[0].second.ground_femtofarads, 0.99, 1e-9);
    EXPECT_EQ(parts[1].first, 8u);
    EXPECT_NEAR(parts[1].second.ohms, 10.0, 1e-9);
    EXPECT_EQ(parts[2].first, 9u);
}

TEST(RoutedNets, FromGlobalRoutes)
{
    // Those with one alone, whose estimates by way of SPEF are what was
    // extracted.
    Finished chip(plain_model("m"));
    const le::NetId n = chip.session.read().root().get_net_by_name(chip.schematic, "n");
    chip.route(n, {.wires = {{1, {1500, 1000}, {5000, 1000}}, {4, {5000, 1000}, {5000, 5000}}, {5, {5000, 5000}, {10500, 5000}}, {4, {10500, 5000}, {10500, 1000}}},
                   .vias = {{1, 4, {5000, 1000}}, {4, 5, {5000, 5000}}, {4, 5, {10500, 5000}}}});
    ok(estimate(chip.ctx, {.corner = "own", .model = "m"}));
    ok(chip.session.write("edit").write_spef(chip.spef));
    ok(chip.session.write("edit").read_spef(chip.spef, {.corner = "typ"}));
    const RoutedNets nets = ok(routed_nets(chip.ctx, kOptions));
    EXPECT_TRUE(nets.from_routes);
    EXPECT_EQ(nets.routers, std::vector<std::string>{"router"});
    EXPECT_EQ(nets.unrouted, 2u);
    EXPECT_EQ(nets.not_extracted + nets.unplaced, 0u);
    // M1 is the route's alone. Lengths are still in tracks of M2.
    EXPECT_EQ(nets.wire_layers, (std::vector<std::uint32_t>{0, 1, 2, 3, 4}));
    EXPECT_EQ(nets.track_layer, 1u);
    ASSERT_EQ(nets.nets.size(), 1u);
    const RoutedNet &net = nets.nets.front();
    const NetRc whole = estimated(net, {});
    EXPECT_NEAR(whole.ohms, net.extracted.ohms, 1e-4 * whole.ohms);
    EXPECT_NEAR(whole.ground_femtofarads, net.extracted.ground_femtofarads, 1e-4 * whole.ground_femtofarads);
    EXPECT_NEAR(net.length_um, 3.5 + 4.0 + 5.5 + 4.0, 1e-9);
    std::stringstream file;
    write_routed_nets(nets, file);
    EXPECT_EQ(ok(read_routed_nets(file)).unrouted, 2u);

    // The factors aren't in the parts, of either kind.
    Model model = plain_model("m");
    ok(add_route_factors(model, {.name = "M5", .resistance = 3.0}, Wiring::GLOBAL_ROUTE));
    ok(add_route_factors(model, {.name = "M5", .resistance = 2.0}));
    chip.set(model);
    EXPECT_EQ(ok(routed_nets(chip.ctx, kOptions)), nets);

    // Without them, all three.
    Options trees = kOptions;
    trees.ignore_global_routes = true;
    const RoutedNets all = ok(routed_nets(chip.ctx, trees));
    EXPECT_FALSE(all.from_routes);
    EXPECT_TRUE(all.routers.empty());
    EXPECT_EQ(all.nets.size(), 3u);
    EXPECT_EQ(all.options, "");

    // One that is wrong says which net's it is.
    {
        const auto id = chip.session.read().root().get_layout_global_routes(chip.layout).front();
        ok(chip.session.write("edit").update_global_route(id, {.via_cuts = std::vector<unsigned>{1, 0, 1}}));
    }
    expect_error(routed_nets(chip.ctx, kOptions), "the global route of net n can't be used");
}

TEST(RoutedNets, WithNearbyMetalToo)
{
    Finished chip;
    const Report report = ok(estimate(chip.ctx, {.corner = "own", .model = "m"}));
    EXPECT_EQ(report.created, 3u);
    std::map<std::string, Rc> totals;
    {
        const le::ReadView view = chip.session.read();
        for (const le::NetParasiticsId id : view.root().get_net_parasitics_ids())
        {
            const le::NetParasiticsData &data = *view.root().get_net_parasitics(id);
            Rc &total = totals[view.root().get_net(data.net.id)->name];
            for (const double each : data.res_ohms)
                total.ohms += each;
            for (const double each : data.cap_farads)
                total.ground_farads += each;
            for (const double each : data.cc_farads)
                total.coupling_farads += each;
        }
    }
    chip.read(Finished::section("n", kPinsN, "1 a:Y 1\n2 a:Y c:Y 0.25\n", "1 a:Y b:A 5\n") + Finished::section("m", kPinsM, "1 c:Y 1\n", "1 c:Y d:A 5\n") +
              Finished::section("k", kPinsK, "1 b:Y 1\n", "1 b:Y c:A 5\n"));
    const RoutedNets nets = ok(routed_nets(chip.ctx, kOptions));
    ASSERT_EQ(nets.nets.size(), 3u);
    for (const RoutedNet &net : nets.nets)
    {
        const NetRc whole = estimated(net, {});
        EXPECT_NEAR(whole.ohms, totals[net.name].ohms, 1e-9);
        EXPECT_NEAR(whole.ground_femtofarads, totals[net.name].ground_farads * 1e15, 1e-9);
        EXPECT_NEAR(whole.coupling_femtofarads, totals[net.name].coupling_farads * 1e15, 1e-9);
    }
    // The factors that a model has aren't in the parts.
    Model model = dense_model("m");
    model.route_factors = {{.name = "M3", .resistance = 2.0, .ground_capacitance = 3.0, .coupling_capacitance = 4.0}, {.name = "V1", .resistance = 5.0}};
    chip.set(model);
    EXPECT_EQ(ok(routed_nets(chip.ctx, kOptions)), nets);
}

TEST(RoutedNets, WhatWasExtracted)
{
    // n and m have 0.5 fF between them listed under both, 0.25 under n alone, and
    // 0.125 under m alone; n has 2 to a net that isn't in the file, which the
    // reader puts to ground, and m has 4 to the supply. k was reduced.
    Finished chip;
    chip.read(Finished::section("n", kPinsN, "1 a:Y 1\n2 n:1 1\n3 n:1 m:1 0.5\n4 a:Y m:1 0.25\n5 n:1 other:1 2\n", "1 a:Y n:1 5\n2 n:1 b:A 6\n") +
              Finished::section("m", kPinsM, "1 c:Y 3\n2 m:1 n:1 0.5\n3 c:Y n:1 0.125\n4 m:1 VDD:1 4\n", "1 c:Y m:1 7\n2 m:1 d:A 8\n") +
              Finished::section("k", kPinsK, "1 b:Y 3\n", "") + Finished::section("VDD", "*I a:A I\n", "1 VDD:1 9\n", "1 VDD:1 a:A 1\n"));
    const RoutedNets nets = ok(routed_nets(chip.ctx, kOptions));
    ASSERT_EQ(nets.nets.size(), 2u);
    EXPECT_EQ(nets.not_extracted, 1u); // k has no resistors
    const NetRc &n = Finished::find(nets, "n")->extracted, &m = Finished::find(nets, "m")->extracted;
    EXPECT_NEAR(n.ohms, 11.0, 1e-9);
    EXPECT_NEAR(n.ground_femtofarads, 4.0, 1e-9);
    EXPECT_NEAR(n.coupling_femtofarads, 0.875, 1e-9);
    EXPECT_NEAR(m.ohms, 15.0, 1e-9);
    EXPECT_NEAR(m.ground_femtofarads, 7.0, 1e-9);
    EXPECT_NEAR(m.coupling_femtofarads, 0.875, 1e-9);
    ASSERT_EQ(nets.sources.size(), 1u);
    EXPECT_EQ(nets.sources[0].path, chip.spef);
    EXPECT_EQ(nets.sources[0].sum.size(), 16u);
    EXPECT_EQ(nets.programs, std::vector<std::string>{"Extractor 2"});
}

TEST(RoutedNets, WhatItLeavesOut)
{
    Finished chip;
    const std::string n = Finished::one_net();
    chip.read(n);
    chip.unplace("d");
    RoutedNets nets = ok(routed_nets(chip.ctx, kOptions));
    EXPECT_EQ(nets.nets.size(), 1u);
    EXPECT_EQ(nets.unplaced, 1u);      // m
    EXPECT_EQ(nets.not_extracted, 1u); // k
    // An estimate at the same corner isn't an extractor's.
    ok(estimate(chip.ctx, kOptions));
    nets = ok(routed_nets(chip.ctx, kOptions));
    EXPECT_EQ(nets.nets.size(), 1u);
    EXPECT_EQ(nets.not_extracted, 1u);
}

TEST(RoutedNets, WhatItNeeds)
{
    Finished chip;
    expect_error(routed_nets(chip.ctx, kOptions), "there is no RC corner typ: read the finished design's SPEF first");
    expect_error(routed_nets(chip.ctx, {.model = "m"}), "there is no RC corner: read the finished design's SPEF first");
    ok(estimate(chip.ctx, kOptions));
    expect_error(routed_nets(chip.ctx, kOptions), "no net has an extractor's R and C at RC corner typ");
    chip.read(Finished::one_net(), "late");
    expect_error(routed_nets(chip.ctx, {.model = "m"}), "there are several RC corners");
    EXPECT_EQ(ok(routed_nets(chip.ctx, {.corner = "late", .model = "m"})).nets.size(), 1u);
    expect_error(routed_nets(chip.ctx, {.corner = "late"}), "there is no model");
    expect_error(routed_nets(chip.ctx, {.corner = "late", .model = "x"}), "there is no model x");
    expect_error(routed_nets(chip.ctx, {.corner = "late", .model = "m", .model_corner = "x"}), "x");
    // Neither net that is left has all its cells.
    const le::NetId k = chip.session.read().root().get_net_by_name(chip.schematic, "k");
    ok(chip.session.write("edit").delete_net(k));
    for (const char *cell : {"b", "d"})
        chip.unplace(cell);
    expect_error(routed_nets(chip.ctx, {.corner = "late", .model = "m"}), "no net has all its cells placed: read the netlist and the DEF, and run link");
}

TEST(RoutedNets, ExtractedWithoutCoupling)
{
    Finished chip;
    chip.read(Finished::section("n", kPinsN, "1 a:Y 1\n", "1 a:Y b:A 5\n"));
    expect_error(routed_nets(chip.ctx, kOptions), "no net has any coupling to another at RC corner typ: extract the design with the coupling between nets kept");
    // Which is no matter if the model has none either.
    Model model = plain_model("none");
    for (ModelLayer &layer : model.layers)
        layer.coupling_femtofarads = 0.0;
    chip.set(model);
    EXPECT_EQ(ok(routed_nets(chip.ctx, {.corner = "typ", .model = "none"})).nets.size(), 1u);
}

TEST(RoutedNets, ItsSpefIsGone)
{
    // The model couldn't say what it was made from.
    Finished chip;
    chip.read(Finished::one_net(), "late");
    std::filesystem::remove(chip.spef);
    expect_error(routed_nets(chip.ctx, {.corner = "late", .model = "m"}), chip.spef);
}

TEST(RoutedNets, TheOnlyCornerAndItsOptions)
{
    Finished chip;
    chip.read(Finished::one_net());
    const RoutedNets nets = ok(routed_nets(chip.ctx, {.min_layer = "M3", .max_layer = "M6", .pair_lengths_um = {10.0, 20.5}, .model = "m"}));
    EXPECT_EQ(nets.options, "-min_layer M3 -max_layer M6 -pair_lengths {10 20.5}");
    EXPECT_EQ(nets.wire_layers, (std::vector<std::uint32_t>{2, 3, 4, 5}));
}

TEST(RoutedNets, ChangesNothing)
{
    Finished chip;
    chip.read(Finished::one_net());
    const std::uint64_t version = chip.session.read().root().mutation_version();
    ok(routed_nets(chip.ctx, kOptions));
    EXPECT_EQ(chip.session.read().root().mutation_version(), version);
}

namespace
{
    RoutedNets some_nets()
    {
        return {.design = "a design",
                .model_sum = "0123456789abcdef",
                .options = "-min_layer M3 -pair_lengths {10 20.5}",
                .track_um = 0.19,
                .track_layer = 1,
                .layers = {"M 1", "M2", "M3"},
                .vias = {{"V1"}, {"V2", "V2%B"}},
                .wire_layers = {1, 2},
                .sources = {{.path = "a dir/top.spef", .changed = "2026-12-24 14:05", .sum = "0123"}, {.path = "other"}},
                .programs = {"An extractor 1.2"},
                .nets = {{.name = "u1/n[3] x", .length_um = 12.5, .extracted = {12.5, 3.25, 0.0}, .parts = {{1, {1.5, 0.25, 0.125}}, {4, {2.0, 0.0, 0.0}}}},
                         {.name = "%", .length_um = 0.0, .extracted = {}, .parts = {}}},
                .unplaced = 3,
                .not_extracted = 7};
    }
    std::string text_of(const RoutedNets &nets)
    {
        std::ostringstream out;
        write_routed_nets(nets, out);
        return out.str();
    }
    std::expected<RoutedNets, std::string> read_text(const std::string &text)
    {
        std::istringstream in(text);
        return read_routed_nets(in);
    }
}

TEST(RoutedNets, AFileMakesThemAgain)
{
    EXPECT_EQ(ok(read_text(text_of(some_nets()))), some_nets());
    // Those of a real design are cut to six digits, and then stay as they are.
    Finished chip;
    chip.read(Finished::one_net("1.23456789"));
    const RoutedNets nets = ok(routed_nets(chip.ctx, kOptions)), read = ok(read_text(text_of(nets)));
    EXPECT_NEAR(read.nets[0].extracted.ground_femtofarads, 1.23457, 1e-12);
    EXPECT_EQ(ok(read_text(text_of(read))), read);
}

TEST(RoutedNets, AFileOfGlobalRoutes)
{
    RoutedNets nets = some_nets();
    const std::string without = text_of(nets);
    EXPECT_FALSE(without.contains("router") || without.contains("track_layer") || without.contains("without_global_route"));
    nets.from_routes = true; // and none left out
    EXPECT_EQ(ok(read_text(text_of(nets))), nets);
    nets.unrouted = 7;
    nets.routers = {"a router", "b"};
    nets.wire_layers = {0, 1};
    nets.track_layer = 1;
    EXPECT_EQ(ok(read_text(text_of(nets))), nets);
}

TEST(RoutedNets, AFileThatIsWrong)
{
    const std::string text = text_of(some_nets());
    const auto with = [&](const std::string &what, const std::string &instead) {
        std::string changed = text;
        const std::size_t at = changed.find(what);
        EXPECT_NE(at, std::string::npos) << what;
        return changed.replace(at, what.size(), instead);
    };
    expect_error(read_text(""), "line 1: isn't rcx_routed_nets 1");
    expect_error(read_text(with("rcx_routed_nets 1", "rcx_routed_nets 2")), "line 1: isn't rcx_routed_nets 1");
    expect_error(read_text(with("end\n", "")), "the file was cut short");
    expect_error(read_text(text.substr(0, text.find("\nnets") + 1)), "the file ends before its nets");
    expect_error(read_text(with("track 0.19", "track 0")), "the track isn't a number above 0");
    expect_error(read_text(with("model_sum 0123456789abcdef\n", "")), "the start of the file isn't whole");
    expect_error(read_text(with("via V1\n", "")), "the start of the file isn't whole");
    expect_error(read_text(with("wires_on M2", "wires_on M9")), "there is no layer M9");
    expect_error(read_text(with("unplaced 3", "unplaced x")), "unplaced isn't a number");
    expect_error(read_text(with("unplaced", "left_out")), "left_out isn't known");
    expect_error(read_text(with(" 12.5 3.25 0", " 12.5 -3.25 0")), "a net has its name, its length and three values");
    expect_error(read_text(with(" 12.5 3.25 0", " 12.5 nan 0")), "a net has its name, its length and three values");
    expect_error(read_text(with(" 4 2 0 0", " 5 2 0 0")), "a layer has its number and three values");
    expect_error(read_text(with(" 4 2 0 0", " 4 2 0")), "a layer has its number and three values");
}

TEST(RoutedNets, InsideABlock)
{
    // Its name has the instances that it's in.
    Finished chip;
    {
        le::WriteView view = chip.session.write("edit");
        const le::DesignId block = ok(view.create_design({.library = chip.library, .name = "block"}));
        const le::SchematicId inside = ok(view.create_schematic({.design = block}));
        const le::InstanceId x = chip.instance(view, inside, "x", chip.inv), y = chip.instance(view, inside, "y", chip.inv);
        const le::NetId net = ok(view.create_net({.schematic = inside, .name = "w"}));
        ok(view.update_pin(chip.pin(view.root(), x, "Y"), {.net = net}));
        ok(view.update_pin(chip.pin(view.root(), y, "A"), {.net = net}));
        const le::InstanceId instance = ok(view.create_instance({.schematic = chip.schematic, .name = "u", .reference_design = block}));
        const le::LayoutId layout = ok(view.create_layout({.design = block}));
        chip.place(view, layout, "x", chip.inv, x, {0, 0});
        chip.place(view, layout, "y", chip.inv, y, {10000, 0});
        chip.place(view, chip.layout, "u", block, instance, {0, 20000});
    }
    chip.read(Finished::section("u/w", "*I u/x:Y O\n*I u/y:A I\n", "1 u/x:Y 1\n2 u/x:Y a:Y 1\n", "1 u/x:Y u/y:A 5\n") + Finished::section("n", kPinsN, "1 a:Y 1\n", ""));
    const RoutedNets nets = ok(routed_nets(chip.ctx, kOptions));
    ASSERT_EQ(nets.nets.size(), 1u);
    EXPECT_EQ(nets.nets[0].name, "u/w");
}
