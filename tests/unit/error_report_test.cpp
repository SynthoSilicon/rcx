// The error figures, and that nothing else is in the texts to take away.

#include "finished.hpp"

#include "rcx/error_report.hpp"

#include <sstream>

using namespace rcx;
using namespace rcx::test;

namespace
{
    // The line that starts with a label, in the `from`-th place that has one.
    std::string line_of(const std::string &text, const std::string &label, std::size_t from = 0)
    {
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);)
            if (line.starts_with(label + " ") && from-- == 0)
                return line;
        return "no line " + label;
    }
    std::vector<std::string> words(const std::string &text)
    {
        std::istringstream in(text);
        std::vector<std::string> found;
        for (std::string word; in >> word;)
            found.push_back(word);
        return found;
    }
    // The figures after a line's label.
    std::vector<std::string> figures(const std::string &text, const std::string &label, std::size_t from = 0)
    {
        return words(line_of(text, "  " + label, from).substr(24));
    }

    // Nets on tracks of 0.2 um: two long ones, 40 um on M3, and a short one on
    // M2. Without factors they are 10% over, 30% under and exact in C, of which
    // ground and coupling are half each.
    RouteFit three_nets()
    {
        const Model model = plain_model("SecretModel");
        RoutedNets nets = made_up(1, 0, model, "SecretDesign");
        const auto net = [&](const std::string &name, double um, std::uint32_t layer, NetRc estimate, NetRc extracted) {
            nets.nets.push_back({.name = name, .length_um = um, .extracted = extracted, .parts = {{layer, estimate}}});
        };
        net("SecretOne", 40.0, 2, {110.0, 5.5, 5.5}, {100.0, 5.0, 5.0});
        net("SecretTwo", 40.0, 2, {90.0, 3.5, 3.5}, {100.0, 4.0, 6.0});
        net("SecretThree", 4.0, 1, {50.0, 1.0, 1.0}, {50.0, 1.0, 1.0});
        net("SecretFour", 1.0, 1, {50.0, 1.0, 1.0}, {5.0, 9.0, 1.0}); // too short
        nets.unplaced = 1;
        nets.not_extracted = 15;
        RouteFit fit{.model = model, .factors = ones(nets), .designs = {{.path = "SecretPath", .nets = nets, .fitted = true}}};
        fit.factors[2] = {.name = "M3", .resistance = 1.0, .ground_capacitance = 1.0, .coupling_capacitance = 2.0};
        return fit;
    }
}

TEST(ErrorReport, TheFigures)
{
    const std::string text = error_report(three_nets());
    EXPECT_TRUE(text.contains("\nDesign 1, which the route factors are fitted to: under 100 nets, 75.0% of them without RC from the extractor and 5.0% with a cell that isn't placed\n")) << text;
    using Figures = std::vector<std::string>;
    // Each of C, ground, coupling and R: +10 and -30, +5 and -5, +5 and -25, +10
    // and -10.
    EXPECT_EQ(figures(text, "150 tracks or more"), (Figures{"66.7", "20.0", "-10.0", "30.0", "5.0", "+0.0", "5.0", "15.0", "-10.0", "25.0", "10.0", "+0.0", "10.0", "few", "nets"})) << text;
    EXPECT_EQ(figures(text, "10 to 150"), (Figures{"33.3", "0.0", "+0.0", "0.0", "0.0", "+0.0", "0.0", "0.0", "+0.0", "0.0", "0.0", "+0.0", "0.0", "few", "nets"}));
    EXPECT_EQ(figures(text, "150 to 500"), figures(text, "150 tracks or more"));
    EXPECT_EQ(figures(text, "500 to 1500"), Figures{"-"});
    EXPECT_EQ(figures(text, "1500 or more"), Figures{"-"});
    // The layers are those that wires go on, from M2.
    EXPECT_EQ(figures(text, "150 or more, layer 1"), Figures{"-"});
    EXPECT_EQ(figures(text, "150 or more, layer 2"), figures(text, "150 tracks or more"));
    EXPECT_EQ(line_of(text, "  150 or more, layer 4"), "no line   150 or more, layer 4");
    // With twice the coupling: +65 and +5, +5 and -5, +60 and +10.
    EXPECT_EQ(figures(text, "150 tracks or more", 1), (Figures{"66.7", "35.0", "+35.0", "65.0", "5.0", "+0.0", "5.0", "35.0", "+35.0", "60.0", "10.0", "+0.0", "10.0", "few", "nets"})) << text;
}

TEST(ErrorReport, NinetyFiveOfAHundred)
{
    RouteFit fit = three_nets();
    RoutedNets &nets = fit.designs[0].nets;
    nets.nets.clear();
    for (int i = 1; i <= 100; ++i)
        nets.nets.push_back({.name = "n", .length_um = 40.0, .extracted = {100.0, 100.0, 0.0}, .parts = {{2, {100.0, 100.0 + i, 0.0}}}});
    const std::vector<std::string> line = figures(error_report(fit), "150 tracks or more");
    ASSERT_EQ(line.size(), 13u); // not a few
    EXPECT_EQ(line[1], "50.5");
    EXPECT_EQ(line[2], "+50.5");
    EXPECT_EQ(line[3], "95.0");
}

TEST(ErrorReport, FactorsThatAreFarOff)
{
    RouteFit fit = three_nets();
    EXPECT_TRUE(error_report(fit).contains("Every route factor is from 0.5 to 2.\n"));
    fit.factors[2].coupling_capacitance = 2.4321;
    fit.factors[0].resistance = 0.4321;
    fit.factors[9].ground_capacitance = 0.0; // V2, between M2 and M3
    const std::string text = error_report(fit);
    EXPECT_TRUE(text.contains("Route factors that aren't from 0.5 to 2, so that wires may be on the wrong layers:\n"
                              "  layer 0's resistance: below 0.5\n"
                              "  layer 2's coupling capacitance: above 2\n"
                              "  via 1's ground capacitance: below 0.5\n"))
        << text;
    EXPECT_FALSE(text.contains("4321"));
}

TEST(ErrorReport, HasNothingElseInIt)
{
    // Another process and other names, with the same errors, give the same text.
    RouteFit fit = three_nets();
    const std::string text = error_report(fit);
    EXPECT_FALSE(text.contains("Secret"));
    EXPECT_FALSE(text.contains("M3"));
    RoutedNets &nets = fit.designs[0].nets;
    nets.design = "x";
    nets.options = "-min_layer x";
    nets.sources.clear();
    nets.programs = {"x"};
    nets.track_um *= 0.1;
    for (std::string &layer : nets.layers)
        layer += "x";
    for (auto &cuts : nets.vias)
        cuts = {"x"};
    for (RoutedNet &net : nets.nets)
    {
        net.name += "x";
        net.length_um *= 0.1;
        for (NetRc *rc : {&net.extracted, &net.parts[0].second})
            *rc = {4.0 * rc->ohms, 0.25 * rc->ground_femtofarads, 0.25 * rc->coupling_femtofarads};
    }
    fit.designs[0].path = "x";
    fit.model.name = "x";
    fit.model.notes = {"x"};
    for (ModelLayer &layer : fit.model.layers)
        layer.ohms = 7.0;
    for (RouteFactors &factors : fit.factors)
        factors.name = "x";
    EXPECT_EQ(error_report(fit), text);
}

TEST(ErrorReport, OfGlobalRoutes)
{
    // The router's name isn't in it, and how many nets it left out is a share.
    RouteFit fit = three_nets();
    EXPECT_TRUE(error_report(fit).starts_with("rcx error report: estimates before routing\n"));
    EXPECT_TRUE(error_report(fit).contains("\nLayer 1 is the lowest that signals use. Lengths are in tracks of it. ")) << error_report(fit);
    RoutedNets &nets = fit.designs[0].nets;
    fit.wiring = Wiring::GLOBAL_ROUTE;
    nets.from_routes = true;
    nets.routers = {"SecretRouter"};
    nets.unrouted = 20;
    nets.wire_layers = {0, 1, 2, 3};
    const std::string text = error_report(fit);
    EXPECT_TRUE(text.starts_with("rcx error report: estimates from global routes\n")) << text;
    EXPECT_TRUE(text.contains(" Lengths are in tracks of layer 2. ")) << text;
    EXPECT_TRUE(text.contains(": under 100 nets, 37.5% of them without RC from the extractor, 50.0% without a global route and 2.5% with a cell that isn't placed\n")) << text;
    EXPECT_FALSE(text.contains("Secret"));
}

TEST(ErrorReport, ADesignWithNoNets)
{
    RouteFit fit = three_nets();
    fit.designs.push_back({.path = "p", .nets = fit.designs[0].nets, .fitted = false});
    RoutedNets &nets = fit.designs[1].nets;
    nets.nets.clear();
    nets.unplaced = nets.not_extracted = 0;
    const std::string text = error_report(fit);
    EXPECT_TRUE(text.contains("\nDesign 2, kept out of the fit: under 100 nets, 0.0% of them without")) << text;
    EXPECT_FALSE(text.contains("nan"));
}

TEST(ErrorReport, OnlyRoughlyHowManyNets)
{
    RouteFit fit = three_nets();
    const auto expect_count = [&](std::size_t count, const std::string &shown) {
        fit.designs[0].nets.unplaced = 0;
        fit.designs[0].nets.not_extracted = count - 4; // it has four
        EXPECT_TRUE(error_report(fit).contains(" fitted to: " + shown + ", ")) << count;
    };
    expect_count(99, "under 100 nets");
    expect_count(100, "100 to 1,000 nets");
    expect_count(999, "100 to 1,000 nets");
    expect_count(1000, "1,000 to 10,000 nets");
    expect_count(1234567, "1,000,000 to 10,000,000 nets");
}

namespace
{
    TestLayoutModel checks()
    {
        TestLayoutModel made{.model = plain_model("SecretModel")};
        made.model.layers.resize(2);
        made.model.layers[1].name = "SecretLayer";
        made.model.corners = {{.name = "SecretTyp"}, {.name = "SecretMax"}};
        made.errors = {{.corner = "SecretTyp", .layer = "M1", .check = "gap", .error = 0.0123},       {.corner = "SecretTyp", .layer = "SecretLayer", .check = "gap", .error = -0.03},
                       {.corner = "SecretTyp", .layer = "SecretLayer", .check = "share", .error = -0.0001}, {.corner = "SecretMax", .layer = "M1", .check = "gap", .error = -0.02},
                       {.corner = "SecretMax", .layer = "SecretLayer", .check = "gap", .error = 0.01}, {.corner = "SecretMax", .layer = "SecretLayer", .check = "share", .error = 0.25}};
        return made;
    }
}

TEST(ErrorReport, OfATestLayout)
{
    EXPECT_EQ(error_report(checks(), 0.02), R"(rcx error report: a test layout's checks

How far the model is from what the extractor found, in %. Layer 1 is the lowest that was measured.

Corner 1
                      layer 1   layer 2 
gap                      +1.2      -3.0*
share                       -      +0.0 

Corner 2
                      layer 1   layer 2 
gap                      -2.0      +1.0 
share                       -     +25.0*
* are more than 2% off: TEST_LAYOUTS.md says what each one checks
)");
    EXPECT_EQ(check_table(checks(), 0.05), R"(How far the model is from what was extracted, in %, at the worst corner:
                           M1   SecretLayer 
gap                      -2.0          -3.0 
share                       -         +25.0*
* is more than 5% off: TEST_LAYOUTS.md says what each one checks
)");
    TestLayoutModel made = checks();
    made.below_zero = {.count = 1, .most = 0.012};
    EXPECT_TRUE(error_report(made, 1.0).ends_with("+25.0 \n1 of the tables' capacitances came out below 0, by up to 1.2% of their wire's, and is 0 in the model\n")) << error_report(made, 1.0);
    made.below_zero = {.count = 12, .most = 0.049};
    EXPECT_TRUE(check_table(made, 0.05).ends_with("each one checks\n12 of the tables' capacitances came out below 0, by up to 4.9% of their wire's, and are 0 in the model\n"))
        << check_table(made, 0.05);
    // One corner, with a name or without.
    made.below_zero = {};
    made.model.corners.clear();
    std::erase_if(made.errors, [](const CheckError &error) { return error.corner == "SecretMax"; });
    for (CheckError &error : made.errors)
        error.corner.clear();
    EXPECT_TRUE(error_report(made, 0.05).ends_with("\nCorner 1\n                      layer 1   layer 2 \ngap                      +1.2      -3.0 \nshare                       -      +0.0 \n"))
        << error_report(made, 0.05);
}
