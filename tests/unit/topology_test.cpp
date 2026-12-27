// Where a net's wires go: a router's route with the pins joined to it, worked
// out by hand and checked on random ones.

#include "rcx/topology.hpp"

#include "rcx/network.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <numeric>
#include <random>
#include <set>

using namespace rcx;

namespace
{
    // Layers 1 and 2 for branches below 10 um, 3 and 4 above; pins on 0. All have
    // 2 ohm and 0.1 fF a micron, and vias 5 ohm and 0.01 fF. 1000 dbu per micron.
    Wires make_wires()
    {
        Wires wires{.dbu_per_um = 1000.0, .layers = {}, .via_ohms = std::vector<double>(5, 5.0), .via_farads = std::vector<double>(5, 1e-17), .pairs = {}};
        for (int i = 0; i < 6; ++i)
            wires.layers.push_back({.name = "M" + std::to_string(i), .width_um = 0.1, .ohms = 2.0, .ground_farads = 1e-16, .area_farads = 4e-16});
        wires.pairs = {{.horizontal = 1, .vertical = 2, .min_length = 0}, {.horizontal = 3, .vertical = 4, .min_length = 10000}};
        return wires;
    }

    NetRoute::Wire wire(std::uint32_t layer, le::Point from, le::Point to, double width_um = 0.0)
    {
        return {.layer = layer, .from = from, .to = to, .width_um = width_um};
    }

    double sum(const std::vector<double> &values) { return std::accumulate(values.begin(), values.end(), 0.0); }

    // By layer, the length of its wires in dbu.
    std::map<std::uint32_t, std::int64_t> lengths(const Topology &topology)
    {
        std::map<std::uint32_t, std::int64_t> found;
        for (const Topology::Wire &each : topology.wires)
            found[each.layer] += each.length;
        return found;
    }

    Topology make(const std::vector<Terminal> &terminals, const NetRoute &route)
    {
        auto topology = route_topology(terminals, make_wires(), route);
        EXPECT_TRUE(topology.has_value()) << topology.error();
        return topology.value_or(Topology{});
    }

    std::string error_of(const NetRoute &route, const std::vector<Terminal> &terminals = {{{0, 0}, 0}, {{9000, 0}, 0}})
    {
        const auto topology = route_topology(terminals, make_wires(), route);
        return topology ? "" : topology.error();
    }

    // The resistance between two terminals, which has one path.
    double path_ohms(const Network &network, std::size_t from, std::size_t to)
    {
        std::vector<double> reached(network.nodes.size(), -1.0);
        reached[network.terminal_nodes[from]] = 0.0;
        for (std::size_t round = 0; round < network.nodes.size(); ++round)
            for (std::size_t i = 0; i < network.ohms.size(); ++i)
                for (const auto &[a, b] : {std::pair(network.res_a[i], network.res_b[i]), std::pair(network.res_b[i], network.res_a[i])})
                    if (reached[a] >= 0.0 && reached[b] < 0.0)
                        reached[b] = reached[a] + network.ohms[i];
        return reached[network.terminal_nodes[to]];
    }

    // How many pieces a network is in.
    std::size_t pieces(const Network &network)
    {
        std::vector<std::uint32_t> group(network.nodes.size());
        std::iota(group.begin(), group.end(), 0U);
        const auto root = [&](std::uint32_t i) {
            while (group[i] != i)
                i = group[i];
            return i;
        };
        std::size_t count = group.size();
        for (std::size_t i = 0; i < network.ohms.size(); ++i)
            if (const std::uint32_t a = root(network.res_a[i]), b = root(network.res_b[i]); a != b)
            {
                group[a] = b;
                --count;
            }
        return count;
    }
}

TEST(RouteTopology, PinsAtItsEndsAreJoinedByVias)
{
    // 9 um on layer 3, where a tree would be on layer 1.
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{9000, 0}, 0}};
    const Topology topology = make(terminals, {.wires = {wire(3, {0, 0}, {9000, 0})}});
    EXPECT_EQ(lengths(topology), (std::map<std::uint32_t, std::int64_t>{{3, 9000}}));
    EXPECT_EQ(topology.length, 9000);
    EXPECT_EQ(topology.from_route, (std::vector<std::int64_t>{0, 0}));
    const Network network = build_network(topology, make_wires(), 50.0);
    EXPECT_DOUBLE_EQ(path_ohms(network, 0, 1), 15.0 + 18.0 + 15.0);
    EXPECT_NEAR(sum(network.ground_farads), 9e-16 + 6e-17, 1e-28);
}

TEST(RouteTopology, PinsAwayFromItGetTheirOwnWires)
{
    // The wire is 2 um longer, and stays level with the other pin: from the first,
    // two vias up to layer 2, 1 um down, and a via to layer 3.
    const std::vector<Terminal> terminals{{{-2000, 1000}, 0}, {{9000, 0}, 0}};
    const Topology topology = make(terminals, {.wires = {wire(3, {0, 0}, {9000, 0})}});
    EXPECT_EQ(lengths(topology), (std::map<std::uint32_t, std::int64_t>{{2, 1000}, {3, 11000}}));
    EXPECT_EQ(topology.length, 12000);
    EXPECT_EQ(topology.from_route, (std::vector<std::int64_t>{3000, 0}));
    const Network network = build_network(topology, make_wires(), 50.0);
    EXPECT_DOUBLE_EQ(path_ohms(network, 0, 1), 10.0 + 2.0 + 5.0 + 22.0 + 15.0);
}

TEST(RouteTopology, APinJoinsTheMiddleOfAWire)
{
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{9000, 0}, 0}, {{4000, 500}, 0}};
    const Topology topology = make(terminals, {.wires = {wire(3, {0, 0}, {9000, 0})}});
    EXPECT_EQ(lengths(topology), (std::map<std::uint32_t, std::int64_t>{{2, 500}, {3, 9000}}));
    const Network network = build_network(topology, make_wires(), 50.0);
    // 4 um of the wire, a via down to layer 2, 0.5 um and two vias.
    EXPECT_DOUBLE_EQ(path_ohms(network, 0, 2), 15.0 + 8.0 + 5.0 + 1.0 + 10.0);
}

TEST(RouteTopology, PinsTogetherShareTheirWires)
{
    // Three pins in a column 5 um off the end: one wire goes there, not three.
    const std::vector<Terminal> terminals{{{0, 0}, 0}, {{14000, 0}, 0}, {{14000, 1000}, 0}, {{14000, 2000}, 0}};
    const Topology topology = make(terminals, {.wires = {wire(3, {0, 0}, {9000, 0})}});
    EXPECT_EQ(lengths(topology), (std::map<std::uint32_t, std::int64_t>{{2, 2000}, {3, 14000}}));
    EXPECT_EQ(topology.from_route, (std::vector<std::int64_t>{0, 5000, 6000, 7000}));

    // And where they branch: 5 um across to the middle of the two and 1 um up and
    // down.
    const Topology branched = make({{{0, 0}, 0}, {{14000, 1000}, 0}, {{14000, -1000}, 0}}, {.wires = {wire(3, {0, 0}, {9000, 0})}});
    EXPECT_EQ(branched.length, 9000 + 5000 + 2000);
}

TEST(RouteTopology, WiresCrossingOnOneLayerAreJoined)
{
    // A cross, given as two wires, and a T.
    const std::vector<Terminal> terminals{{{0, 5000}, 3}, {{5000, 0}, 3}, {{10000, 5000}, 3}, {{5000, 10000}, 3}};
    const Topology topology = make(terminals, {.wires = {wire(3, {0, 5000}, {10000, 5000}), wire(3, {5000, 0}, {5000, 10000})}});
    EXPECT_EQ(topology.wires.size(), 4u);
    EXPECT_DOUBLE_EQ(path_ohms(build_network(topology, make_wires(), 50.0), 0, 1), 20.0);
    const Topology tee = make({{{0, 0}, 3}, {{5000, 9000}, 3}}, {.wires = {wire(3, {0, 0}, {10000, 0}), wire(3, {5000, 0}, {5000, 9000})}});
    EXPECT_DOUBLE_EQ(path_ohms(build_network(tee, make_wires(), 50.0), 0, 1), 28.0);
}

TEST(RouteTopology, WiresCrossingOnTwoLayersAreNot)
{
    // Over and under at (5, 5), joined by a via at (10, 5) and the wire up from
    // there: 5 + 5 um more than straight on.
    const NetRoute route{.wires = {wire(3, {0, 5000}, {10000, 5000}), wire(4, {10000, 5000}, {10000, 9000}), wire(5, {10000, 9000}, {5000, 9000}),
                                   wire(4, {5000, 9000}, {5000, 0})},
                         .vias = {{.at = {10000, 5000}, .from = 3, .to = 4}, {.at = {10000, 9000}, .from = 4, .to = 5}, {.at = {5000, 9000}, .from = 4, .to = 5}}};
    const Topology topology = make({{{0, 5000}, 3}, {{5000, 0}, 4}}, route);
    EXPECT_EQ(topology.length, 28000);
    EXPECT_DOUBLE_EQ(path_ohms(build_network(topology, make_wires(), 50.0), 0, 1), 56.0 + 15.0);
}

TEST(RouteTopology, AStackJoinsTheWiresItPasses)
{
    // From layer 2 to 5 at (4, 0), through a wire on 3 and past one on 4 that
    // isn't there.
    const NetRoute route{.wires = {wire(2, {4000, 0}, {4000, 3000}), wire(3, {0, 0}, {8000, 0}), wire(5, {4000, 0}, {9000, 0})}, .vias = {{.at = {4000, 0}, .from = 2, .to = 5}}};
    const Topology topology = make({{{0, 0}, 3}, {{9000, 0}, 5}, {{4000, 3000}, 2}}, route);
    const Network network = build_network(topology, make_wires(), 50.0);
    EXPECT_DOUBLE_EQ(path_ohms(network, 0, 1), 8.0 + 10.0 + 10.0);
    EXPECT_DOUBLE_EQ(path_ohms(network, 0, 2), 8.0 + 5.0 + 6.0);
    // Three vias at 0.01 fF. No pin needs the wire on 3 beyond them.
    EXPECT_NEAR(sum(network.ground_farads), 12e-16 + 3e-17, 1e-28);
}

TEST(RouteTopology, AViaCanHaveMoreCuts)
{
    const NetRoute route{.wires = {wire(3, {0, 0}, {4000, 0}), wire(5, {4000, 0}, {9000, 0})}, .vias = {{.at = {4000, 0}, .from = 3, .to = 5, .cuts = 4}}};
    const Topology topology = make({{{0, 0}, 3}, {{9000, 0}, 5}}, route);
    const Network network = build_network(topology, make_wires(), 50.0);
    EXPECT_DOUBLE_EQ(path_ohms(network, 0, 1), 8.0 + 2 * 5.0 / 4.0 + 10.0);
    EXPECT_NEAR(sum(network.ground_farads), 9e-16 + 2 * 4e-17, 1e-28);
    // The pins' own vias have one.
    const Network down = build_network(make({{{0, 0}, 0}, {{9000, 0}, 5}}, route), make_wires(), 50.0);
    EXPECT_DOUBLE_EQ(path_ohms(down, 0, 1), 15.0 + 8.0 + 2 * 5.0 / 4.0 + 10.0);
}

TEST(RouteTopology, AWireCanBeWider)
{
    const Topology topology = make({{{0, 0}, 3}, {{9000, 0}, 3}}, {.wires = {wire(3, {0, 0}, {5000, 0}, 0.2), wire(3, {5000, 0}, {9000, 0}, 0.1)}});
    const Network network = build_network(topology, make_wires(), 50.0);
    // Twice as wide: half the R, and 0.1 um more to ground.
    EXPECT_DOUBLE_EQ(path_ohms(network, 0, 1), 5.0 + 8.0);
    EXPECT_NEAR(sum(network.ground_farads), 5 * (1e-16 + 4e-17) + 4e-16, 1e-28);
}

TEST(RouteTopology, WiresOnTopOfEachOtherCountOnce)
{
    const std::vector<Terminal> terminals{{{0, 0}, 3}, {{9000, 0}, 3}};
    const Topology whole = make(terminals, {.wires = {wire(3, {0, 0}, {9000, 0})}});
    const Topology cut = make(terminals, {.wires = {wire(3, {9000, 0}, {4000, 0}), wire(3, {0, 0}, {6000, 0}), wire(3, {2000, 0}, {3000, 0}), wire(3, {0, 0}, {6000, 0})}});
    EXPECT_EQ(whole.points, cut.points);
    EXPECT_EQ(whole.wires.size(), 1u);
    EXPECT_EQ(cut.wires.size(), 1u);
    EXPECT_EQ(cut.length, 9000);
    // As wide as the widest.
    const Topology wide = make(terminals, {.wires = {wire(3, {0, 0}, {9000, 0}), wire(3, {2000, 0}, {3000, 0}, 0.3)}});
    ASSERT_EQ(wide.wires.size(), 3u);
    EXPECT_EQ(wide.wires[1].width_um, 0.3);
    EXPECT_EQ(wide.wires[1].length, 1000);
    EXPECT_EQ(wide.wires[2].width_um, 0.0);
}

TEST(RouteTopology, PinsInOnePlaceAndOnTheRoute)
{
    // Two pins on layers 0 and 5 at one end of a wire on 3, and the route's own
    // via there too.
    const Topology topology = make({{{0, 0}, 0}, {{0, 0}, 5}, {{9000, 0}, 3}}, {.wires = {wire(3, {0, 0}, {9000, 0})}, .vias = {{.at = {0, 0}, .from = 3, .to = 4, .cuts = 2}}});
    const Network network = build_network(topology, make_wires(), 50.0);
    EXPECT_EQ(pieces(network), 1u);
    EXPECT_DOUBLE_EQ(path_ohms(network, 0, 1), 15.0 + 2.5 + 5.0);
}

TEST(RouteTopology, ARouteCanBeAStackAlone)
{
    const Topology topology = make({{{0, 0}, 0}, {{0, 2000}, 0}}, {.wires = {}, .vias = {{.at = {0, 1000}, .from = 1, .to = 3}}});
    const Network network = build_network(topology, make_wires(), 50.0);
    EXPECT_EQ(pieces(network), 1u);
    EXPECT_EQ(topology.length, 2000);
    // A wire with no length is the same as a via that goes nowhere.
    EXPECT_EQ(make({{{0, 0}, 0}, {{0, 2000}, 0}}, {.wires = {wire(1, {0, 1000}, {0, 1000})}}).length, 2000);
}

TEST(RouteTopology, WiresMoveToTheirPins)
{
    // Between the middles of two cells, with a pin to the side of each: the wires
    // meet where the lines through the pins do.
    const NetRoute route{.wires = {wire(3, {0, 0}, {9000, 0}), wire(4, {9000, 0}, {9000, 5000})}, .vias = {{.at = {9000, 0}, .from = 3, .to = 4}}};
    const Topology topology = make({{{200, -300}, 0}, {{9400, 5200}, 0}}, route);
    EXPECT_EQ(lengths(topology), (std::map<std::uint32_t, std::int64_t>{{3, 9200}, {4, 5500}}));
    EXPECT_DOUBLE_EQ(path_ohms(build_network(topology, make_wires(), 50.0), 0, 1), 15.0 + 18.4 + 5.0 + 11.0 + 20.0);
    // How far the pins are is told from where the router put the wires.
    EXPECT_EQ(topology.from_route, (std::vector<std::int64_t>{300, 600}));
    // Inside of them too, which makes the wires shorter.
    EXPECT_EQ(lengths(make({{{200, 300}, 0}, {{8600, 4800}, 0}}, route)), (std::map<std::uint32_t, std::int64_t>{{3, 8400}, {4, 4500}}));
}

TEST(RouteTopology, AWireWithManyPinsGoesToTheMiddleOne)
{
    const NetRoute route{.wires = {wire(3, {0, 0}, {9000, 0})}, .vias = {}};
    const Topology three = make({{{0, 100}, 0}, {{5000, -200}, 0}, {{9000, 300}, 0}}, route);
    EXPECT_EQ(lengths(three), (std::map<std::uint32_t, std::int64_t>{{2, 300 + 200}, {3, 9000}}));
    // Of two it's as short on either: the nearer to where it was.
    const Topology two = make({{{0, 400}, 0}, {{9000, 300}, 0}}, route);
    EXPECT_EQ(lengths(two), (std::map<std::uint32_t, std::int64_t>{{2, 100}, {3, 9000}}));
    EXPECT_TRUE(std::ranges::contains(two.points, le::Point{0, 300}));
    // And with a wire up from its middle it isn't pulled that way.
    const Topology up = make({{{0, -100}, 0}, {{9000, -100}, 0}, {{5000, 7000}, 0}},
                             {.wires = {wire(3, {0, 0}, {9000, 0}), wire(4, {5000, 0}, {5000, 7000})}, .vias = {{.at = {5000, 0}, .from = 3, .to = 4}}});
    EXPECT_EQ(lengths(up), (std::map<std::uint32_t, std::int64_t>{{3, 9000}, {4, 7100}}));
}

TEST(RouteTopology, AWireGoesNoFurtherThanItsPins)
{
    // Two wires leave the one with the pin, both to the right. One would do if it
    // moved there, but that is the router's to say.
    const NetRoute route{.wires = {wire(4, {0, 0}, {0, 5000}), wire(3, {0, 0}, {9000, 0}), wire(3, {0, 5000}, {9000, 5000})},
                         .vias = {{.at = {0, 0}, .from = 3, .to = 4}, {.at = {0, 5000}, .from = 3, .to = 4}}};
    const std::vector<Terminal> terminals{{{300, 2000}, 0}, {{9000, 0}, 0}, {{9000, 5000}, 0}};
    EXPECT_EQ(lengths(make(terminals, route)), (std::map<std::uint32_t, std::int64_t>{{3, 2 * 8700}, {4, 5000}}));
}

TEST(RouteTopology, ADetourStays)
{
    // Up by 5 um, across, and down again: the wire across has no pins, so only
    // the two on its sides move.
    const NetRoute route{.wires = {wire(4, {0, 0}, {0, 5000}), wire(5, {0, 5000}, {9000, 5000}), wire(4, {9000, 5000}, {9000, 0})},
                         .vias = {{.at = {0, 5000}, .from = 4, .to = 5}, {.at = {9000, 5000}, .from = 4, .to = 5}}};
    const Topology topology = make({{{-100, 200}, 0}, {{9100, -200}, 0}}, route);
    EXPECT_EQ(lengths(topology), (std::map<std::uint32_t, std::int64_t>{{4, 4800 + 5200}, {5, 9200}}));
}

TEST(RouteTopology, LooseEndsAreLeftOut)
{
    // A wire past the last pin, with a branch at its end, and a stack where no pin
    // goes up.
    const NetRoute route{.wires = {wire(3, {0, 0}, {9000, 0}), wire(4, {9000, 0}, {9000, 5000}), wire(3, {4000, 0}, {4000, -3000})},
                         .vias = {{.at = {9000, 0}, .from = 3, .to = 4}, {.at = {0, 0}, .from = 3, .to = 5}}};
    const Topology topology = make({{{0, 0}, 0}, {{6000, 0}, 0}}, route);
    EXPECT_EQ(lengths(topology), (std::map<std::uint32_t, std::int64_t>{{3, 6000}}));
    const Network network = build_network(topology, make_wires(), 50.0);
    EXPECT_NEAR(sum(network.ohms), 15.0 + 12.0 + 15.0, 1e-9);
    // Both pins at one end: nothing of the route is left, and they have a tree.
    const Topology none = make({{{0, 100}, 0}, {{-1000, 100}, 0}}, {.wires = {wire(5, {0, 0}, {9000, 0})}, .vias = {}});
    EXPECT_EQ(none.length, 1000);
    EXPECT_EQ(pieces(build_network(none, make_wires(), 50.0)), 1u);
    // A loop has no ends.
    const NetRoute loop{.wires = {wire(3, {0, 0}, {9000, 0}), wire(3, {9000, 0}, {9000, 5000}), wire(3, {9000, 5000}, {0, 5000}), wire(3, {0, 5000}, {0, 0})}, .vias = {}};
    EXPECT_EQ(make({{{0, 0}, 0}, {{9000, 0}, 0}}, loop).length, 28000);
}

TEST(RouteTopology, Errors)
{
    EXPECT_EQ(error_of({}), "it has no wires");
    EXPECT_EQ(error_of({.wires = {wire(6, {0, 0}, {9000, 0})}}), "a wire is on a layer that isn't there");
    EXPECT_EQ(error_of({.wires = {wire(3, {0, 0}, {9000, 500})}}), "the wire on M3 from (0, 0) isn't straight");
    EXPECT_EQ(error_of({.wires = {wire(3, {0, 0}, {9000, 0}, -0.1)}}), "the wire on M3 from (0, 0) has no width");
    for (const NetRoute::Via &via : {NetRoute::Via{{1500, 0}, 3, 2, 1}, NetRoute::Via{{1500, 0}, 3, 6, 1}, NetRoute::Via{{1500, 0}, 3, 4, 0}})
        EXPECT_EQ(error_of({.wires = {wire(3, {0, 0}, {9000, 0})}, .vias = {via}}), "the via at (1.5, 0) isn't from one layer up to another");
    // Two wires apart, two that cross on layers of their own, and a via beside
    // its wire.
    const std::string apart = "it is in more than one piece: nothing joins its metal at ";
    EXPECT_EQ(error_of({.wires = {wire(3, {0, 0}, {4000, 0}), wire(3, {5000, 0}, {9000, 0})}}), apart + "(0, 0) on M3 to that at (5, 0) on M3");
    EXPECT_EQ(error_of({.wires = {wire(3, {0, 0}, {9000, 0}), wire(4, {4000, -1000}, {4000, 1000})}}), apart + "(0, 0) on M3 to that at (4, -1) on M4");
    EXPECT_EQ(error_of({.wires = {wire(3, {0, 0}, {9000, 0})}, .vias = {{.at = {4000, 100}, .from = 3, .to = 4}}}), apart + "(0, 0) on M3 to that at (4, 0.1) on M3");
}

namespace
{
    // A random walk of wires and vias, which is one piece.
    NetRoute random_route(std::mt19937 &random, std::size_t count, std::int64_t step)
    {
        NetRoute route;
        std::vector<std::pair<le::Point, std::uint32_t>> ends{{{0, 0}, 1 + std::uint32_t(random() % 5)}};
        for (std::size_t i = 0; i < count; ++i)
        {
            auto [at, layer] = ends[random() % ends.size()];
            if (random() % 3 == 0)
            {
                const std::uint32_t to = 1 + std::uint32_t(random() % 5);
                if (to == layer)
                    continue;
                route.vias.push_back({.at = at, .from = std::min(layer, to), .to = std::max(layer, to), .cuts = 1 + std::uint32_t(random() % 2)});
                layer = to;
            }
            else
            {
                const std::int64_t by = (1 + std::int64_t(random() % 6)) * step * (random() % 2 ? 1 : -1);
                const le::Point to = random() % 2 ? le::Point{at.x + by, at.y} : le::Point{at.x, at.y + by};
                route.wires.push_back(wire(layer, at, to, random() % 4 ? 0.0 : 0.2));
                at = to;
            }
            ends.emplace_back(at, layer);
        }
        if (route.wires.empty())
            route.wires.push_back(wire(ends.front().second, {0, 0}, {step, 0}));
        return route;
    }

    std::vector<le::Point> random_places(std::mt19937 &random, std::size_t count, std::int64_t step)
    {
        std::vector<le::Point> places;
        for (std::size_t i = 0; i < count; ++i)
            places.push_back({(std::int64_t(random() % 60) - 30) * step / 2, (std::int64_t(random() % 60) - 30) * step / 2});
        return places;
    }
}

TEST(RouteTopology, TheNearestPointIsTheSameByBothWays)
{
    std::mt19937 random(11);
    for (int round = 0; round < 500; ++round)
    {
        const std::int64_t step = round % 3 ? 1000 : 1; // cells of 1 dbu too
        const NetRoute route = random_route(random, 1 + random() % 80, step);
        std::vector<le::Point> places = random_places(random, 40, step);
        places.push_back({1000 * step, -700 * step}); // far outside
        const auto small = detail::nearest_small(route.wires, places), large = detail::nearest_large(route.wires, places);
        ASSERT_EQ(small.size(), places.size());
        for (std::size_t i = 0; i < places.size(); ++i)
            ASSERT_TRUE(small[i] == large[i]) << round << ": " << places[i].x << " " << places[i].y;
    }
}

TEST(RouteTopology, RandomRoutesReachEveryPin)
{
    std::mt19937 random(5);
    const Wires wires = make_wires();
    for (int round = 0; round < 2000; ++round)
    {
        NetRoute route = random_route(random, 1 + random() % 25, 1000);
        std::vector<Terminal> terminals;
        for (const le::Point at : random_places(random, 1 + random() % 12, 1000))
            terminals.push_back({at, std::uint32_t(random() % 6)});
        const Topology topology = make(terminals, route);
        const Network network = build_network(topology, wires, 3.0);
        ASSERT_EQ(pieces(network), 1u) << round;
        ASSERT_EQ(network.terminal_nodes.size(), terminals.size());
        for (std::size_t i = 0; i < terminals.size(); ++i)
            ASSERT_EQ(network.nodes[network.terminal_nodes[i]], terminals[i].at);
        for (const double ohms : network.ohms)
            ASSERT_GT(ohms, 0.0);

        // What the wires to the pins add is no more than each pin's own would.
        std::int64_t most = make({}, route).length;
        for (const std::int64_t distance : topology.from_route)
            most += distance;
        ASSERT_LE(topology.length, most);
        // Every wire goes on to a pin at both ends.
        std::vector<std::size_t> uses(topology.points.size());
        for (const Topology::Wire &each : topology.wires)
            ++uses[each.from], ++uses[each.to];
        for (const Topology::Junction &terminal : topology.terminals)
            uses[terminal.point] += 2;
        ASSERT_FALSE(std::ranges::contains(uses, 1U)) << round;

        // The parts add up to the whole.
        Rc total;
        for (const Rc &part : network_parts(topology, wires, 3.0, nullptr))
            total += part;
        ASSERT_NEAR(total.ohms, sum(network.ohms), 1e-9 * total.ohms);
        ASSERT_NEAR(total.ground_farads, sum(network.ground_farads), 1e-9 * total.ground_farads);

        // The same with everything in another order, wires turned round and cut
        // in two.
        NetRoute other;
        for (const NetRoute::Wire &each : route.wires)
        {
            const le::Point middle{(each.from.x + each.to.x) / 2, (each.from.y + each.to.y) / 2};
            other.wires.push_back(wire(each.layer, each.to, middle, each.width_um));
            other.wires.push_back(wire(each.layer, middle, each.from, each.width_um));
        }
        other.vias = route.vias;
        std::ranges::shuffle(other.wires, random);
        std::ranges::shuffle(other.vias, random);
        std::vector<Terminal> reversed(terminals.rbegin(), terminals.rend());
        const Network again = build_network(make(reversed, other), wires, 3.0);
        ASSERT_EQ(network.nodes, again.nodes);
        ASSERT_EQ(network.res_a, again.res_a);
        ASSERT_EQ(network.res_b, again.res_b);
        ASSERT_EQ(network.ohms, again.ohms);
        ASSERT_EQ(network.ground_farads, again.ground_farads);
        for (std::size_t i = 0; i < terminals.size(); ++i)
            ASSERT_EQ(network.terminal_nodes[i], again.terminal_nodes[terminals.size() - 1 - i]);
    }
}

TEST(RouteTopology, NoPinsIsTheRouteAlone)
{
    const Topology topology = make({}, {.wires = {wire(3, {0, 0}, {9000, 0})}});
    EXPECT_EQ(topology.length, 9000);
    EXPECT_EQ(wire_spans(topology).size(), 1u);
}
