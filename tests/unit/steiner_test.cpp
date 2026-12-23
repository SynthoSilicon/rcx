// The wire trees: known short ones, and what must hold for any.

#include "rcx/steiner.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <numeric>
#include <random>
#include <set>

using rcx::Tree;

namespace
{
    std::vector<le::Point> random_points(std::size_t count, std::int64_t size, unsigned seed)
    {
        std::mt19937 random(seed);
        std::uniform_int_distribution<std::int64_t> at(0, size);
        std::set<std::pair<std::int64_t, std::int64_t>> points;
        while (points.size() < count)
            points.emplace(at(random), at(random));
        std::vector<le::Point> out;
        for (const auto &[x, y] : points)
            out.push_back({x, y});
        std::ranges::shuffle(out, random);
        return out;
    }

    // One tree over every point, starting with those given.
    void expect_tree(const Tree &tree, const std::vector<le::Point> &points)
    {
        ASSERT_GE(tree.points.size(), points.size());
        EXPECT_TRUE(std::equal(points.begin(), points.end(), tree.points.begin()));
        ASSERT_EQ(tree.edges.size() + 1, tree.points.size());
        std::vector<std::uint32_t> group(tree.points.size());
        std::iota(group.begin(), group.end(), 0);
        const auto root = [&](std::uint32_t i) {
            while (group[i] != i)
                i = group[i];
            return i;
        };
        for (const auto &[a, b] : tree.edges)
        {
            EXPECT_NE(root(a), root(b)) << "a loop";
            group[root(a)] = root(b);
        }
    }

    std::int64_t half_perimeter(const std::vector<le::Point> &points)
    {
        const auto [x0, x1] = std::ranges::minmax(points, {}, &le::Point::x);
        const auto [y0, y1] = std::ranges::minmax(points, {}, &le::Point::y);
        return x1.x - x0.x + y1.y - y0.y;
    }

    std::int64_t length_of(const std::vector<le::Point> &points, const rcx::detail::Edges &edges)
    {
        return rcx::tree_length({.points = points, .edges = edges});
    }
}

TEST(Steiner, OneOrTwoPoints)
{
    EXPECT_TRUE(rcx::steiner_tree(std::vector<le::Point>{{3, 4}}).edges.empty());
    const Tree two = rcx::steiner_tree(std::vector<le::Point>{{0, 0}, {30, 40}});
    EXPECT_EQ(two.points.size(), 2u);
    EXPECT_EQ(rcx::tree_length(two), 70);
}

TEST(Steiner, ThreePointsMeetAtTheirMedian)
{
    const std::vector<le::Point> points{{0, 0}, {100, 10}, {50, 80}};
    const Tree tree = rcx::steiner_tree(points);
    expect_tree(tree, points);
    ASSERT_EQ(tree.points.size(), 4u);
    EXPECT_EQ(tree.points[3], (le::Point{50, 10}));
    EXPECT_EQ(rcx::tree_length(tree), 180);
}

TEST(Steiner, ACrossMeetsInTheMiddle)
{
    const std::vector<le::Point> points{{0, 50}, {100, 50}, {50, 0}, {50, 100}};
    const Tree tree = rcx::steiner_tree(points);
    expect_tree(tree, points);
    EXPECT_EQ(rcx::tree_length(tree), 200);
}

TEST(Steiner, PointsInALineNeedNoBranch)
{
    const std::vector<le::Point> points{{40, 0}, {0, 0}, {10, 0}, {25, 0}};
    const Tree tree = rcx::steiner_tree(points);
    expect_tree(tree, points);
    EXPECT_EQ(tree.points.size(), 4u);
    EXPECT_EQ(rcx::tree_length(tree), 40);
}

TEST(Steiner, RandomNetsAreShortTrees)
{
    double spanning = 0.0, steiner = 0.0;
    for (unsigned seed = 0; seed < 300; ++seed)
    {
        const std::vector<le::Point> points = random_points(3 + seed % 40, 1000, seed);
        const Tree tree = rcx::steiner_tree(points);
        expect_tree(tree, points);
        const std::int64_t length = rcx::tree_length(tree), spans = length_of(points, rcx::detail::spanning_tree_small(points));
        EXPECT_LE(length, spans);
        EXPECT_GE(length, half_perimeter(points));
        spanning += double(spans);
        steiner += double(length);
    }
    // The best trees are about 11% shorter than spanning ones.
    EXPECT_LT(steiner, 0.92 * spanning);
}

TEST(Steiner, NoTwoEndsOfAWireAreAtOnePlace)
{
    // Crowded points put branch points on top of others.
    for (unsigned seed = 0; seed < 2000; ++seed)
    {
        const std::vector<le::Point> points = random_points(4 + seed % 60, 8 + seed % 12, seed);
        const Tree tree = rcx::steiner_tree(points);
        expect_tree(tree, points);
        for (const auto &[a, b] : tree.edges)
            ASSERT_NE(tree.points[a], tree.points[b]) << "seed " << seed;
    }
}

TEST(Steiner, BothSpanningTreesAreAsShort)
{
    for (unsigned seed = 0; seed < 200; ++seed)
    {
        // Small areas give many equal distances and shared coordinates.
        const std::vector<le::Point> points = random_points(2 + seed, seed % 2 ? 30 : 100000, seed);
        const auto small = rcx::detail::spanning_tree_small(points), large = rcx::detail::spanning_tree_large(points);
        EXPECT_EQ(large.size() + 1, points.size());
        EXPECT_EQ(length_of(points, small), length_of(points, large)) << "seed " << seed;
    }
}

TEST(Steiner, ALargeNet)
{
    const std::vector<le::Point> points = random_points(20000, 10'000'000, 1);
    const Tree tree = rcx::steiner_tree(points);
    expect_tree(tree, points);
    EXPECT_LT(double(rcx::tree_length(tree)), 0.92 * double(length_of(points, rcx::detail::spanning_tree_large(points))));
}

TEST(Steiner, TheSamePointsGiveTheSameTree)
{
    for (const std::size_t count : {20u, 500u})
    {
        const std::vector<le::Point> points = random_points(count, 200, 7);
        const Tree a = rcx::steiner_tree(points), b = rcx::steiner_tree(points);
        EXPECT_EQ(a.points, b.points);
        EXPECT_EQ(a.edges, b.edges);
    }
}
