// One net's network, worked out by hand.

#include "rcx/network.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <numeric>
#include <random>

using namespace rcx;

namespace
{
    // Two pairs of layers above the pins' layer 0: 1 and 2 for branches below
    // 10 um, 3 and 4 above. 1000 dbu per micron.
    Wires make_wires(double via = 5.0, double via_farads = 0.0)
    {
        Wires wires{.dbu_per_um = 1000.0,
                    .layers = {},
                    .via_ohms = std::vector<double>(4, via),
                    .via_farads = std::vector<double>(4, via_farads),
                    .pairs = {}};
        for (int i = 0; i < 5; ++i)
            wires.layers.push_back({.name = "M" + std::to_string(i), .width_um = 0.1, .ohms = i < 3 ? 2.0 : 0.5, .ground_farads = i < 3 ? 1e-16 : 2e-16});
        wires.pairs = {{.horizontal = 1, .vertical = 2, .min_length = 0}, {.horizontal = 3, .vertical = 4, .min_length = 10000}};
        return wires;
    }

    double sum(const std::vector<double> &values) { return std::accumulate(values.begin(), values.end(), 0.0); }

    // The resistance from one terminal to another, along the tree.
    double path_ohms(const Network &network, std::uint32_t from, std::uint32_t to)
    {
        std::vector<double> reached(network.nodes.size(), -1.0);
        reached[from] = 0.0;
        for (std::size_t round = 0; round < network.nodes.size(); ++round)
            for (std::size_t i = 0; i < network.ohms.size(); ++i)
                for (const auto &[a, b] : {std::pair(network.res_a[i], network.res_b[i]), std::pair(network.res_b[i], network.res_a[i])})
                    if (reached[a] >= 0.0 && reached[b] < 0.0)
                        reached[b] = reached[a] + network.ohms[i];
        return reached[to];
    }
}

TEST(Network, AStraightWire)
{
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{4000, 0}, 0}};
    const Network network = build_network(terminals, make_wires(), 50.0);
    // Each pin, a via up to layer 1, and 4 um of it.
    EXPECT_EQ(network.nodes.size(), 4u);
    EXPECT_EQ(network.length, 4000);
    EXPECT_DOUBLE_EQ(path_ohms(network, network.terminal_nodes[0], network.terminal_nodes[1]), 5.0 + 8.0 + 5.0);
    ASSERT_EQ(network.ground_farads.size(), 2u); // on the wire's two ends
    EXPECT_DOUBLE_EQ(network.ground_farads[0], 2e-16);
    EXPECT_DOUBLE_EQ(network.ground_farads[1], 2e-16);
}

TEST(Network, ABendGoesOnTwoLayers)
{
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{3000, 2000}, 0}};
    const Network network = build_network(terminals, make_wires(), 50.0);
    // Up to layer 1, 3 um across, a via to layer 2, 2 um up, and down two vias.
    EXPECT_DOUBLE_EQ(path_ohms(network, network.terminal_nodes[0], network.terminal_nodes[1]), 5.0 + 6.0 + 5.0 + 4.0 + 10.0);
    EXPECT_NEAR(sum(network.ground_farads), 5e-16, 1e-28);
    EXPECT_NE(std::ranges::find(network.nodes, le::Point{3000, 0}), network.nodes.end());
}

TEST(Network, LongBranchesGoOnTheUpperPair)
{
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{12000, 0}, 0}};
    const Network network = build_network(terminals, make_wires(), 50.0);
    EXPECT_DOUBLE_EQ(path_ohms(network, network.terminal_nodes[0], network.terminal_nodes[1]), 15.0 + 6.0 + 15.0);
    EXPECT_NEAR(sum(network.ground_farads), 24e-16, 1e-27);
}

TEST(Network, EachBranchByItsOwnLength)
{
    // A long branch to a group of three pins, joined by short ones.
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{30000, 0}, 0}, {{31000, 0}, 0}, {{32000, 0}, 0}};
    const Network network = build_network(terminals, make_wires(), 100.0);
    EXPECT_DOUBLE_EQ(path_ohms(network, network.terminal_nodes[0], network.terminal_nodes[3]), 15.0 + 15.0 + 10.0 + 4.0 + 5.0);
    EXPECT_NEAR(sum(network.ground_farads), 60e-16 + 2e-16, 1e-27);
}

TEST(Network, SplittingAWireKeepsItsTotals)
{
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{100000, 0}, 0}};
    const Network whole = build_network(terminals, make_wires(), 1000.0), split = build_network(terminals, make_wires(), 30.0);
    EXPECT_EQ(whole.nodes.size() + 3, split.nodes.size());
    EXPECT_NEAR(sum(whole.ground_farads), sum(split.ground_farads), 1e-26);
    EXPECT_NEAR(sum(whole.ohms), sum(split.ohms), 1e-9);
    EXPECT_NE(std::ranges::find(split.nodes, le::Point{25000, 0}), split.nodes.end());
}

TEST(Network, PinsOnDifferentLayersAtOnePoint)
{
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{0, 0}, 2}, {{0, 0}, 0}};
    const Network network = build_network(terminals, make_wires(), 50.0);
    EXPECT_EQ(network.nodes.size(), 2u);
    EXPECT_EQ(network.terminal_nodes[0], network.terminal_nodes[2]);
    EXPECT_DOUBLE_EQ(sum(network.ohms), 10.0);
    EXPECT_TRUE(network.ground_farads.empty());
}

TEST(Network, ViasWithNoResistanceAddNoNodes)
{
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{3000, 2000}, 0}};
    const Network network = build_network(terminals, make_wires(0.0), 50.0);
    EXPECT_EQ(network.nodes.size(), 3u);
    EXPECT_DOUBLE_EQ(sum(network.ohms), 10.0);
}

TEST(Network, AViasCapacitanceIsOnItsTwoEnds)
{
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{12000, 0}, 0}};
    const Network network = build_network(terminals, make_wires(5.0, 1e-17), 50.0);
    // 12 um on layer 3, with three vias down to each pin.
    std::map<std::uint32_t, double> farads;
    for (std::size_t i = 0; i < network.ground_farads.size(); ++i)
        farads[network.ground_nodes[i]] += network.ground_farads[i];
    ASSERT_EQ(farads.size(), network.nodes.size());
    EXPECT_NEAR(farads[network.terminal_nodes[0]], 1.5e-17, 1e-30);
    EXPECT_NEAR(farads[network.terminal_nodes[1]], 1.5e-17, 1e-30);
    EXPECT_NEAR(sum(network.ground_farads), 24e-16 + 6e-17, 1e-28);

    // With no resistance there's one node for the pin and its vias.
    const Network merged = build_network(terminals, make_wires(0.0, 1e-17), 50.0);
    EXPECT_EQ(merged.nodes.size(), 2u);
    EXPECT_NEAR(sum(merged.ground_farads), 24e-16 + 6e-17, 1e-28);
}

TEST(Network, CouplingIsSpreadAlongTheWiresOnly)
{
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{12000, 0}, 0}};
    Wires wires = make_wires(5.0, 1e-17);
    for (WireLayer &layer : wires.layers)
        layer.coupling_farads = 3e-16;
    const Network network = build_network(terminals, wires, 4.0);
    // 12 um on layer 3 in three pieces, and nothing on the vias down.
    EXPECT_TRUE(std::ranges::is_sorted(network.coupling_nodes));
    std::vector<double> farads = network.coupling_farads;
    std::ranges::sort(farads);
    ASSERT_EQ(farads.size(), 4u);
    EXPECT_NEAR(farads[0], 6e-16, 1e-28);
    EXPECT_NEAR(farads[1], 6e-16, 1e-28);
    EXPECT_NEAR(farads[2], 12e-16, 1e-28);
    EXPECT_NEAR(farads[3], 12e-16, 1e-28);
    EXPECT_NEAR(sum(network.ground_farads), 24e-16 + 6e-17, 1e-28);
}

TEST(Network, ItsPartsAddUpToIt)
{
    std::mt19937 random(7);
    Wires wires = make_wires(5.0, 1e-17);
    for (std::size_t i = 0; i < wires.layers.size(); ++i)
        wires.layers[i].coupling_farads = 1e-17 * double(i + 1);
    for (int round = 0; round < 50; ++round)
    {
        std::vector<Terminal> terminals;
        for (std::size_t i = 0; i < 2 + random() % 8; ++i)
            terminals.push_back({{std::int64_t(random() % 30) * 1000, std::int64_t(random() % 30) * 1000}, std::uint32_t(random() % 5)});
        const Network network = build_network(terminals, wires, 7.0);
        std::int64_t length = -1;
        const std::vector<Rc> parts = network_parts(terminals, wires, 7.0, nullptr, length);
        ASSERT_EQ(parts.size(), 9u); // five layers and the vias between them
        EXPECT_EQ(length, network.length);
        Rc total;
        double um = 0.0;
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            total += parts[i];
            if (i >= 5)
                EXPECT_EQ(parts[i].coupling_farads, 0.0);
            else
                um += parts[i].ohms / wires.layers[i].ohms;
        }
        EXPECT_NEAR(um, double(length) / 1000.0, 1e-9);
        EXPECT_NEAR(total.ohms, sum(network.ohms), 1e-9);
        EXPECT_NEAR(total.ground_farads, sum(network.ground_farads), 1e-26);
        EXPECT_NEAR(total.coupling_farads, sum(network.coupling_farads), 1e-26);
    }
}

TEST(Network, TheOrderOfThePinsDoesNotMatter)
{
    std::vector<Terminal> terminals;
    for (int i = 0; i < 30; ++i)
        terminals.push_back({{(i * 7919) % 20011, (i * 104729) % 20021}, std::uint32_t(i % 2)});
    const Network network = build_network(terminals, make_wires(), 5.0);
    std::vector<Terminal> reversed(terminals.rbegin(), terminals.rend());
    const Network again = build_network(reversed, make_wires(), 5.0);
    EXPECT_EQ(network.nodes, again.nodes);
    EXPECT_EQ(network.res_a, again.res_a);
    EXPECT_EQ(network.ohms, again.ohms);
    EXPECT_EQ(network.ground_farads, again.ground_farads);
    for (std::size_t i = 0; i < terminals.size(); ++i)
        EXPECT_EQ(network.terminal_nodes[i], again.terminal_nodes[terminals.size() - 1 - i]);
}

TEST(Network, EveryPinIsReached)
{
    std::mt19937 random(3);
    for (int net = 0; net < 2000; ++net)
    {
        std::vector<Terminal> terminals;
        for (std::size_t i = 2 + random() % 50; i > 0; --i)
            terminals.push_back({{std::int64_t(random() % 12) * 1000, std::int64_t(random() % 12) * 1000}, std::uint32_t(random() % 5)});
        const Network network = build_network(terminals, make_wires(net % 3 ? 5.0 : 0.0), 2.0);
        // A tree: one resistor fewer than nodes, and none left out.
        ASSERT_EQ(network.ohms.size() + 1, network.nodes.size());
        std::vector<std::uint32_t> group(network.nodes.size());
        std::iota(group.begin(), group.end(), 0);
        const auto root = [&](std::uint32_t i) {
            while (group[i] != i)
                i = group[i];
            return i;
        };
        for (std::size_t i = 0; i < network.ohms.size(); ++i)
        {
            ASSERT_GT(network.ohms[i], 0.0);
            ASSERT_NE(root(network.res_a[i]), root(network.res_b[i]));
            group[root(network.res_a[i])] = root(network.res_b[i]);
        }
    }
}
