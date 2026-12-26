// The fit of route factors to finished designs that need known ones.

#include "finished.hpp"

#include <algorithm>
#include <cmath>

using namespace rcx;
using namespace rcx::test;

namespace
{
    void expect_error(const auto &result, const std::string &text)
    {
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().find(text), std::string::npos) << result.error();
    }

    PartFactors fitted(const RoutedNets &nets)
    {
        const std::array designs{&nets};
        return ok(fit_route_factors(designs));
    }

    // Of made_up()'s layers and vias.
    PartFactors known(const RoutedNets &nets)
    {
        PartFactors factors = ones(nets);
        factors[1] = {.resistance = 1.3, .ground_capacitance = 0.8, .coupling_capacitance = 1.2};
        factors[2] = {.resistance = 0.9, .ground_capacitance = 1.25, .coupling_capacitance = 0.7};
        factors[3] = {.resistance = 1.1, .ground_capacitance = 1.0, .coupling_capacitance = 1.5};
        factors[8] = {.resistance = 1.6, .ground_capacitance = 1.2};
        factors[9] = {.resistance = 0.7, .ground_capacitance = 0.6};
        return factors;
    }
}

TEST(RouteFactors, FindsThoseThatTheNetsNeed)
{
    RoutedNets nets = made_up(1, 3000, plain_model(), "a");
    const PartFactors right = known(nets);
    extract_with(nets, right);
    const PartFactors found = fitted(nets);
    ASSERT_EQ(found.size(), 15u);
    // The pull towards 1 leaves each a little short, but the nets hardly.
    for (std::size_t part = 0; part < found.size(); ++part)
    {
        EXPECT_NEAR(found[part].resistance, right[part].resistance, 0.1) << part;
        EXPECT_NEAR(found[part].ground_capacitance, right[part].ground_capacitance, 0.1) << part;
        EXPECT_NEAR(found[part].coupling_capacitance, right[part].coupling_capacitance, 0.1) << part;
    }
    double ohms = 0.0, femtofarads = 0.0;
    for (const RoutedNet &net : nets.nets)
    {
        const NetRc now = estimated(net, found);
        ohms += std::abs(now.ohms / net.extracted.ohms - 1.0) / double(nets.nets.size());
        femtofarads += std::abs(now.femtofarads() / net.extracted.femtofarads() - 1.0) / double(nets.nets.size());
    }
    EXPECT_LT(ohms, 0.01);
    EXPECT_LT(femtofarads, 0.01);
    EXPECT_EQ(found[1].name, "M2");
    EXPECT_EQ(found[8].name, "V1");
    // Those that no net uses.
    for (const std::size_t part : {0, 4, 7, 11, 14})
    {
        const RouteFactors &unused = found[part];
        EXPECT_EQ(unused, (RouteFactors{.name = unused.name}));
    }
}

TEST(RouteFactors, NothingToCorrect)
{
    RoutedNets nets = made_up(2, 500, plain_model(), "a");
    extract_with(nets, ones(nets));
    for (const RouteFactors &factors : fitted(nets))
        EXPECT_EQ(factors, (RouteFactors{.name = factors.name}));
}

TEST(RouteFactors, IsTheLeastOfItsSquares)
{
    // With errors that no factors can take away, any other factor is worse, by
    // the sum that the fit is for with the sizes that it ends with.
    RoutedNets nets = made_up(3, 400, plain_model(), "a");
    extract_with(nets, known(nets));
    std::mt19937 random(3);
    std::uniform_real_distribution<double> any(0.6, 1.6);
    for (RoutedNet &net : nets.nets)
        net.extracted = {net.extracted.ohms * any(random), net.extracted.ground_femtofarads * any(random), net.extracted.coupling_femtofarads * any(random)};
    const PartFactors found = fitted(nets);
    const auto sum = [&](const PartFactors &factors, double NetRc::*value, double RouteFactors::*factor) {
        double total = 0.0, count = 0.0;
        for (const RoutedNet &net : nets.nets)
        {
            if (!counts(nets, net))
                continue;
            count += 1.0;
            const NetRc now = estimated(net, found);
            const double size = value == &NetRc::ohms ? std::max(now.ohms, 0.3 * net.extracted.ohms) : std::max(now.femtofarads(), 0.3 * net.extracted.femtofarads());
            const double off = (estimated(net, factors).*value - net.extracted.*value) / size;
            total += std::min(net.length_um / 30.0, 1.0) * off * off;
        }
        for (const RouteFactors &each : factors)
            total += 0.001 * count * (each.*factor - 1.0) * (each.*factor - 1.0);
        return total;
    };
    for (const auto &[value, factor] : {std::pair{&NetRc::ohms, &RouteFactors::resistance}, {&NetRc::ground_femtofarads, &RouteFactors::ground_capacitance},
                                        {&NetRc::coupling_femtofarads, &RouteFactors::coupling_capacitance}})
    {
        const double least = sum(found, value, factor);
        for (const std::size_t part : {1, 2, 3, 8, 9, 10})
        {
            if (part >= 8 && value == &NetRc::coupling_femtofarads)
                continue; // a via has none
            for (const double by : {-0.01, 0.01})
            {
                PartFactors other = found;
                other[part].*factor += by;
                EXPECT_GT(sum(other, value, factor), least) << part;
            }
        }
    }
}

TEST(RouteFactors, NoneIsBelowItsLeast)
{
    RoutedNets nets = made_up(4, 500, plain_model(), "a");
    PartFactors right = ones(nets);
    right[1].coupling_capacitance = -0.5; // the best without a limit
    right[2].resistance = -0.3;
    extract_with(nets, right);
    const PartFactors found = fitted(nets);
    EXPECT_EQ(found[1].coupling_capacitance, 0.0);
    EXPECT_EQ(found[2].resistance, 0.1);
    EXPECT_GE(std::ranges::min(found, {}, &RouteFactors::coupling_capacitance).coupling_capacitance, 0.0);
}

TEST(RouteFactors, WhichNetsCount)
{
    RoutedNets nets = made_up(5, 200, plain_model(), "a");
    extract_with(nets, known(nets));
    const PartFactors before = fitted(nets);
    RoutedNet wrong = nets.nets.front();
    wrong.extracted = {1e6, 1e6, 1e6};
    const auto expect_left_out = [&](auto change) {
        RoutedNets more = nets;
        more.nets.push_back(wrong);
        change(more.nets.back());
        EXPECT_FALSE(counts(more, more.nets.back()));
        EXPECT_EQ(fitted(more), before);
    };
    expect_left_out([](RoutedNet &net) { net.length_um = 1.99; }); // 10 tracks are 2 um
    expect_left_out([](RoutedNet &net) { net.extracted.ohms = 0.0; });
    expect_left_out([](RoutedNet &net) { net.extracted.ground_femtofarads = net.extracted.coupling_femtofarads = 0.0; });
    expect_left_out([](RoutedNet &net) { net.parts.clear(); });
    // A longer one counts, for less than one of 150 tracks, and no more after that.
    const auto shift = [&](double um) {
        RoutedNets more = nets;
        more.nets.push_back(wrong);
        more.nets.back().length_um = um;
        EXPECT_TRUE(counts(more, more.nets.back()));
        return fitted(more)[1].resistance - before[1].resistance;
    };
    EXPECT_GT(std::abs(shift(2.0)), 0.0);
    EXPECT_GT(std::abs(shift(30.0)), 2.0 * std::abs(shift(2.0)));
    EXPECT_EQ(shift(30.0), shift(300.0));

    RoutedNets none = nets;
    for (RoutedNet &net : none.nets)
        net.length_um = 1.0;
    const std::array designs{&std::as_const(none)};
    expect_error(fit_route_factors(designs), "no net to fit to is 10 tracks long or more");
}

TEST(RouteFactors, OfFilesOfDesigns)
{
    FinishedFiles files;
    Model model = plain_model("m");
    model.notes = {"Layers and vias, from the test layout t.tiles:", "  t.spef  ...", "Extractor, as these files name it: E"};
    RoutedNets a = made_up(1, 800, model, "a"), b = made_up(2, 800, model, "longer"), c = made_up(3, 300, model, "c");
    for (RoutedNets *each : {&a, &b, &c})
        extract_with(*each, known(*each));
    // The one kept out needs others, which mustn't matter.
    PartFactors others = known(c);
    others[1].resistance = 3.0;
    extract_with(c, others);
    a.programs = b.programs = {"E 2"};
    const std::string at = files.write(a), bt = files.write(b), ct = files.write(c);
    const RouteFit fit = ok(fit_route_factors(model, {at, bt}, {ct}));
    ASSERT_EQ(fit.designs.size(), 3u);
    EXPECT_TRUE(fit.designs[0].fitted && fit.designs[1].fitted && !fit.designs[2].fitted);
    EXPECT_EQ(fit.designs[2].path, ct);
    EXPECT_EQ(fit.factors, ok(fit_route_factors(std::array{&std::as_const(fit.designs[0].nets), &std::as_const(fit.designs[1].nets)})));
    // Only what a net has used is in the model.
    std::vector<std::string> names;
    for (const RouteFactors &factors : fit.model.route_factors)
        names.push_back(factors.name);
    EXPECT_EQ(names, (std::vector<std::string>{"M2", "M3", "M4", "V1", "V2", "V3"}));
    EXPECT_EQ(route_factors_of(fit.model, "M3"), fit.factors[2]);
    EXPECT_EQ(route_factors_of(fit.model, "V2"), fit.factors[9]);
    const std::vector<std::string> notes{"Layers and vias, from the test layout t.tiles:",
                                         "  t.spef  ...",
                                         "Extractor, as these files name it: E",
                                         "Route factors, from finished designs:",
                                         "  a       a.spef       2026-12-24 14:05  sha256 0123456789abcdef",
                                         "  longer  longer.spef  2026-12-24 14:05  sha256 0123456789abcdef",
                                         "  Extractor, as these files name it: E 2",
                                         "Kept out of the fits, for checking:",
                                         "  c       c.spef       2026-12-24 14:05  sha256 0123456789abcdef"};
    EXPECT_EQ(fit.model.notes, notes);
    EXPECT_EQ(fit.model.layers, model.layers);

    // Another fit takes the place of the first, in the notes too.
    const RouteFit again = ok(fit_route_factors(fit.model, {bt}, {}));
    EXPECT_EQ(again.model.notes, (std::vector<std::string>{notes[0], notes[1], notes[2], notes[3], "  longer  longer.spef  2026-12-24 14:05  sha256 0123456789abcdef", notes[6]}));
    EXPECT_EQ(again.factors, ok(fit_route_factors(std::array{&std::as_const(again.designs[0].nets)})));
    EXPECT_EQ(again.model.route_factors.size(), 6u);
}

TEST(RouteFactors, ForGlobalRoutesAreAnotherFit)
{
    FinishedFiles files;
    const Model model = plain_model("m");
    RoutedNets tree = made_up(1, 300, model, "a"), routed = made_up_from_routes(2, 300, model, "b"), check = made_up_from_routes(3, 100, model, "c");
    check.routers = {""}; // whose router didn't give its name
    extract_with(tree, known(tree));
    PartFactors others = ones(routed);
    others[2].resistance = 1.5;
    extract_with(routed, others);
    extract_with(check, others);
    const std::string at = files.write(tree), bt = files.write(routed), ct = files.write(check);
    const RouteFit first = ok(fit_route_factors(model, {at}, {}));
    EXPECT_EQ(first.wiring, Wiring::TREE);
    const RouteFit second = ok(fit_route_factors(first.model, {bt}, {ct}));
    EXPECT_EQ(second.wiring, Wiring::GLOBAL_ROUTE);
    // Each leaves the other's factors and notes.
    EXPECT_EQ(second.model.route_factors, first.model.route_factors);
    EXPECT_EQ(second.factors, ok(fit_route_factors(std::array{&std::as_const(second.designs[0].nets)})));
    EXPECT_GT(route_factors_of(second.model, "M3", Wiring::GLOBAL_ROUTE).resistance, 1.3);
    const std::vector<std::string> notes{"Route factors, from finished designs:",
                                         "  a  a.spef  2026-12-24 14:05  sha256 0123456789abcdef",
                                         "Route factors for global routes, from finished designs:",
                                         "  b  b.spef  2026-12-24 14:05  sha256 0123456789abcdef",
                                         "  Global routes made by router",
                                         "Kept out of the fits for global routes, for checking:",
                                         "  c  c.spef  2026-12-24 14:05  sha256 0123456789abcdef"};
    EXPECT_EQ(second.model.notes, notes);
    const RouteFit third = ok(fit_route_factors(second.model, {at}, {}));
    EXPECT_EQ(third.model.global_route_factors, second.model.global_route_factors);
    EXPECT_EQ(third.model.notes.size(), notes.size());
    EXPECT_EQ(ok(fit_route_factors(third.model, {bt}, {})).model.notes.size(), notes.size() - 2);

    expect_error(fit_route_factors(model, {at, bt}, {}), "b.nets was written with global routes, and ");
    expect_error(fit_route_factors(model, {bt}, {at}), "b.nets was written with global routes, and ");
}

TEST(RouteFactors, DesignsWhoseRoutersUsedOtherLayers)
{
    // One has wires on M1 and M6 too: the report numbers the layers the same for
    // both.
    FinishedFiles files;
    const Model model = plain_model("m");
    RoutedNets a = made_up_from_routes(1, 100, model, "a"), b = made_up_from_routes(2, 100, model, "b");
    b.wire_layers = {0, 1, 2, 3, 5};
    b.nets[0].parts.emplace_back(0, NetRc{.ohms = 1.0, .ground_femtofarads = 1.0});
    for (RoutedNets *each : {&a, &b})
        extract_with(*each, ones(*each));
    const std::string at = files.write(a), bt = files.write(b);
    const RouteFit fit = ok(fit_route_factors(model, {at, bt}, {}));
    for (const FinishedDesign &design : fit.designs)
        EXPECT_EQ(design.nets.wire_layers, (std::vector<std::uint32_t>{0, 1, 2, 3, 5}));
    EXPECT_TRUE(std::ranges::contains(fit.model.global_route_factors, "M1", &RouteFactors::name));
    // Lengths are told in tracks of the options' lowest layer.
    b.track_layer = 2;
    expect_error(fit_route_factors(model, {at, files.write(b)}, {}), "for different technologies");
}

// Another extension may write a design's R and C.
TEST(RouteFactors, RcThatIsNotFromAFile)
{
    FinishedFiles files;
    RoutedNets nets = made_up(1, 50, plain_model(), "a");
    extract_with(nets, ones(nets));
    nets.sources = {{.path = "extractor"}};
    const RouteFit fit = ok(fit_route_factors(plain_model(), {files.write(nets)}, {}));
    EXPECT_EQ(fit.designs.front().nets.sources, nets.sources);
    EXPECT_EQ(fit.model.notes, (std::vector<std::string>{"Route factors, from finished designs:", "  a  extractor"}));
}

TEST(RouteFactors, FilesThatDoNotGoTogether)
{
    FinishedFiles files;
    const Model model = plain_model("m");
    RoutedNets a = made_up(1, 50, model, "a"), b = made_up(2, 50, model, "b");
    extract_with(a, ones(a));
    extract_with(b, ones(b));
    const std::string at = files.write(a);
    const auto with_b = [&](auto change) {
        RoutedNets changed = b;
        change(changed);
        return fit_route_factors(model, {at}, {files.write(changed)});
    };
    ok(with_b([](RoutedNets &) {}));
    expect_error(with_b([](RoutedNets &nets) { nets.options = "-min_layer M3"; }), "with no options, and ");
    expect_error(with_b([](RoutedNets &nets) { nets.layers[2] = "x"; }), "for different technologies");
    expect_error(with_b([](RoutedNets &nets) { nets.vias[2] = {"x"}; }), "for different technologies");
    expect_error(with_b([](RoutedNets &nets) { nets.wire_layers = {1, 2}; }), "for different technologies");
    expect_error(with_b([](RoutedNets &nets) { nets.track_um = 0.3; }), "for different technologies");
    expect_error(with_b([](RoutedNets &nets) { nets.model_sum = "0"; }), "was written with other values than model m has now");
    expect_error(fit_route_factors(model, {at}, {at}), "is given twice");
    expect_error(fit_route_factors(model, {}, {at}), "needs one finished design or more");
    expect_error(fit_route_factors(model, {(files.directory / "none").string()}, {}), "can't read ");
    std::ofstream(files.directory / "wrong") << "x\n";
    expect_error(fit_route_factors(model, {(files.directory / "wrong").string()}, {}), "wrong: line 1: isn't ");

    // Another corner's values will do, as the factors are for all of them, but
    // not once they have changed.
    Model corners = model;
    corners.corners = {{.name = "typ"}, {.name = "max", .resistance_scale = 1.5}};
    b.model_sum = checksum(corners, "max");
    const std::string bt = files.write(b);
    ok(fit_route_factors(corners, {at, bt}, {}));
    corners.corners[1].resistance_scale = 1.6;
    expect_error(fit_route_factors(corners, {at, bt}, {}), "b.nets was written with other values");
}

TEST(RouteFactors, AViaThatTheModelLacks)
{
    // Above the wires' layers, where an estimate leaves it out.
    FinishedFiles files;
    Model model = plain_model("m");
    model.vias.pop_back();
    RoutedNets nets = made_up(1, 50, model, "a");
    nets.vias.push_back({"V7"});
    nets.nets[0].parts.emplace_back(14, NetRc{.ohms = 1.0});
    nets.model_sum = checksum(model, {});
    extract_with(nets, ones(nets));
    const RouteFit fit = ok(fit_route_factors(model, {files.write(nets)}, {}));
    EXPECT_FALSE(std::ranges::contains(fit.model.route_factors, "V7", &RouteFactors::name));
}

TEST(RouteFactors, BringAnEstimateToWhatWasExtracted)
{
    // From a placed design to factors and back: with them, a new estimate has
    // what the SPEF says, which is 1.4 times the R and 0.8 times the C.
    FinishedFiles files;
    Chip chip;
    chip.set(plain_model("m"));
    chip.add("a", chip.inv, {0, 0});
    chip.add("b", chip.inv, {10000, 0});
    const le::NetId net = chip.connect("n", {"a/Y", "b/A"});
    ok(estimate(chip.ctx, {.corner = "own", .model = "m"}));
    const le::NetParasiticsData before = *chip.network(net);
    const double ohms = std::accumulate(before.res_ohms.begin(), before.res_ohms.end(), 0.0), farads = Chip::farads(before);
    const std::string spef = (files.directory / "n.spef").string();
    std::ofstream(spef) << "*SPEF \"IEEE 1481-1998\"\n*DESIGN \"top\"\n*DIVIDER /\n*DELIMITER :\n*BUS_DELIMITER [ ]\n*T_UNIT 1 NS\n*C_UNIT 1 FF\n*R_UNIT 1 OHM\n"
                           "*L_UNIT 1 HENRY\n\n*D_NET n 1\n*CONN\n*I a:Y O\n*I b:A I\n*CAP\n"
                        << std::format("1 a:Y {}\n*RES\n1 a:Y b:A {}\n*END\n", 0.8 * farads * 1e15, 1.4 * ohms);
    chip.session.write("edit").set_current_schematic(chip.schematic);
    ok(chip.session.write("edit").read_spef(spef, {.corner = "typ"}));
    const RouteFit fit = ok(fit_route_factors(ok(get_model(chip.ctx, "m")), {files.write(ok(routed_nets(chip.ctx, {.corner = "typ", .model = "m"})))}, {}));
    chip.set(fit.model);
    const Report report = chip.update({.corner = "own", .model = "m"});
    EXPECT_EQ(report.updated, 1u);
    le::NetParasiticsData after;
    {
        const le::ReadView view = chip.session.read();
        for (const le::NetParasiticsId id : view.root().get_rc_corner_net_parasitics(view.root().get_rc_corner_by_name("own")))
            after = *view.root().get_net_parasitics(id);
    }
    // But for the pull towards 1, which tells a little with a single net.
    EXPECT_NEAR(std::accumulate(after.res_ohms.begin(), after.res_ohms.end(), 0.0), 1.4 * ohms, 0.01 * ohms);
    EXPECT_NEAR(Chip::farads(after), 0.8 * farads, 0.01 * farads);
}
