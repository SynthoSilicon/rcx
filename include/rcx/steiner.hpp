#pragma once
// Rectilinear trees: the shortest wiring this extension assumes for a net.

#include <le/extension.hpp>

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace rcx
{
    struct Tree
    {
        /// @brief The points given, in the order given, then the branch
        /// points added.
        std::vector<le::Point> points;
        /// @brief Pairs of points joined by a wire: straight, or with one
        /// corner. One fewer than `points`.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
    };

    /// @brief A short rectilinear tree over `points`, which must be distinct:
    /// a minimum spanning tree with the wire its edges share merged at branch
    /// points. Depends only on the points and their order. O(n log n).
    Tree steiner_tree(std::span<const le::Point> points);

    /// @brief Merges the wire that a tree's edges share at branch points, as
    /// steiner_tree() does with its own, or that of several trees that have no
    /// point in common.
    void share_wire(Tree &tree);

    /// @brief The total length of a tree's edges.
    std::int64_t tree_length(const Tree &tree);

    namespace detail
    {
        using Edges = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
        // Minimum spanning trees of the same length: Prim's in O(n^2), quicker
        // for a few points, and Kruskal's on each point's nearest in every
        // octant, O(n log n).
        Edges spanning_tree_small(std::span<const le::Point> points);
        Edges spanning_tree_large(std::span<const le::Point> points);
        /// @brief Up to this many points, the first is used.
        inline constexpr std::size_t kSmallNet = 64;
        Edges spanning_tree(std::span<const le::Point> points);
    }
}
