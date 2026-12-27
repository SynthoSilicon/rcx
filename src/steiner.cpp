#include "rcx/steiner.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <tuple>

namespace rcx
{
    namespace
    {
        std::int64_t distance(le::Point a, le::Point b) { return std::abs(a.x - b.x) + std::abs(a.y - b.y); }

        std::int64_t middle(std::int64_t a, std::int64_t b, std::int64_t c) { return std::max(std::min(a, b), std::min(std::max(a, b), c)); }

        // Merges the wire a tree's neighbouring edges share. At a point with
        // neighbours a and b, the paths to them can run together as far as the
        // median of the three; moving the branch there saves that length.
        class Merger
        {
        public:
            explicit Merger(Tree &tree) : tree_(tree), neighbours_(tree.points.size()), versions_(tree.points.size(), 0)
            {
                for (const auto &[a, b] : tree.edges)
                {
                    neighbours_[a].push_back(b);
                    neighbours_[b].push_back(a);
                }
            }

            void run()
            {
                for (std::uint32_t point = 0; point < neighbours_.size(); ++point)
                    queue(point);
                while (!queue_.empty())
                {
                    const Saving best = queue_.top();
                    queue_.pop();
                    if (best.version == versions_[best.point])
                        merge(best);
                }
                tree_.edges.clear();
                for (std::uint32_t point = 0; point < neighbours_.size(); ++point)
                    for (const std::uint32_t other : neighbours_[point])
                        if (point < other)
                            tree_.edges.emplace_back(point, other);
                std::ranges::sort(tree_.edges);
            }

        private:
            struct Saving
            {
                std::int64_t length = 0;
                std::uint32_t point = 0, a = 0, b = 0;
                std::uint32_t version = 0;
                // The longest first, then by point, so the order doesn't
                // depend on the queue.
                bool operator<(const Saving &other) const
                {
                    return length != other.length ? length < other.length : std::tie(point, a, b) > std::tie(other.point, other.a, other.b);
                }
            };

            le::Point median(std::uint32_t p, std::uint32_t a, std::uint32_t b) const
            {
                const std::vector<le::Point> &points = tree_.points;
                return {middle(points[p].x, points[a].x, points[b].x), middle(points[p].y, points[a].y, points[b].y)};
            }

            // Queues the most that merging two of the point's edges saves.
            void queue(std::uint32_t point)
            {
                ++versions_[point];
                Saving best;
                const std::vector<std::uint32_t> &near = neighbours_[point];
                for (std::size_t i = 0; i < near.size(); ++i)
                    for (std::size_t j = i + 1; j < near.size(); ++j)
                    {
                        const std::uint32_t a = std::min(near[i], near[j]), b = std::max(near[i], near[j]);
                        const Saving saving{distance(tree_.points[point], median(point, a, b)), point, a, b, versions_[point]};
                        if (saving.length > 0 && best < saving)
                            best = saving;
                    }
                if (best.length > 0)
                    queue_.push(best);
            }

            void merge(const Saving &saving)
            {
                const le::Point at = median(saving.point, saving.a, saving.b);
                disconnect(saving.point, saving.a);
                disconnect(saving.point, saving.b);
                std::uint32_t branch;
                if (at == tree_.points[saving.a])
                    branch = saving.a;
                else if (at == tree_.points[saving.b])
                    branch = saving.b;
                else
                {
                    branch = std::uint32_t(tree_.points.size());
                    tree_.points.push_back(at);
                    neighbours_.emplace_back();
                    versions_.push_back(0);
                }
                for (const std::uint32_t end : {saving.point, saving.a, saving.b})
                    if (end != branch)
                    {
                        neighbours_[end].push_back(branch);
                        neighbours_[branch].push_back(end);
                    }
                for (const std::uint32_t point : {saving.point, saving.a, saving.b})
                    queue(point);
                if (branch != saving.a && branch != saving.b)
                    queue(branch);
            }

            void disconnect(std::uint32_t a, std::uint32_t b)
            {
                std::erase(neighbours_[a], b);
                std::erase(neighbours_[b], a);
            }

            Tree &tree_;
            std::vector<std::vector<std::uint32_t>> neighbours_;
            std::vector<std::uint32_t> versions_;
            std::priority_queue<Saving> queue_;
        };
    }

    detail::Edges detail::spanning_tree_small(std::span<const le::Point> points)
    {
        Edges edges;
        if (points.size() < 2)
            return edges;
        constexpr std::int64_t kDone = -1;
        std::vector<std::int64_t> nearest(points.size(), std::numeric_limits<std::int64_t>::max());
        std::vector<std::uint32_t> from(points.size(), 0);
        std::uint32_t added = 0;
        nearest[0] = kDone;
        while (edges.size() + 1 < points.size())
        {
            std::uint32_t next = 0;
            for (std::uint32_t i = 0; i < points.size(); ++i)
            {
                if (nearest[i] == kDone)
                    continue;
                if (const std::int64_t length = distance(points[i], points[added]); length < nearest[i])
                {
                    nearest[i] = length;
                    from[i] = added;
                }
                if (nearest[next] == kDone || nearest[i] < nearest[next])
                    next = i;
            }
            edges.emplace_back(from[next], next);
            nearest[next] = kDone;
            added = next;
        }
        return edges;
    }

    detail::Edges detail::spanning_tree_large(std::span<const le::Point> points)
    {
        // A point's nearest in each of the eight octants around it is enough
        // for a minimum spanning tree; four sweeps find them, since an edge
        // is in opposite octants of its two ends.
        struct Candidate
        {
            std::int64_t length;
            std::uint32_t a, b;
            auto operator<=>(const Candidate &) const = default;
        };
        std::vector<Candidate> candidates;
        candidates.reserve(points.size() * 4);
        std::vector<le::Point> turned(points.begin(), points.end());
        std::vector<std::uint32_t> order(points.size());
        std::iota(order.begin(), order.end(), 0);
        for (int sweep = 0; sweep < 4; ++sweep)
        {
            std::ranges::sort(order, [&](std::uint32_t a, std::uint32_t b) {
                return std::tuple(turned[a].x + turned[a].y, turned[a].x, a) < std::tuple(turned[b].x + turned[b].y, turned[b].x, b);
            });
            std::map<std::int64_t, std::uint32_t> waiting; // by -y: those with no neighbour in this octant yet
            for (const std::uint32_t i : order)
            {
                for (auto it = waiting.lower_bound(-turned[i].y); it != waiting.end(); it = waiting.erase(it))
                {
                    const std::int64_t dx = turned[i].x - turned[it->second].x, dy = turned[i].y - turned[it->second].y;
                    if (dy > dx)
                        break;
                    candidates.push_back({dx + dy, std::min(i, it->second), std::max(i, it->second)});
                }
                waiting[-turned[i].y] = i;
            }
            for (le::Point &point : turned)
                if (sweep & 1)
                    point.x = -point.x;
                else
                    std::swap(point.x, point.y);
        }
        std::ranges::sort(candidates);

        std::vector<std::uint32_t> group(points.size());
        std::iota(group.begin(), group.end(), 0);
        const auto root = [&](std::uint32_t i) {
            while (group[i] != i)
                i = group[i] = group[group[i]];
            return i;
        };
        Edges edges;
        for (const Candidate &candidate : candidates)
        {
            const std::uint32_t a = root(candidate.a), b = root(candidate.b);
            if (a == b)
                continue;
            group[std::max(a, b)] = std::min(a, b);
            edges.emplace_back(candidate.a, candidate.b);
        }
        return edges;
    }

    detail::Edges detail::spanning_tree(std::span<const le::Point> points)
    {
        return points.size() <= kSmallNet ? spanning_tree_small(points) : spanning_tree_large(points);
    }

    void share_wire(Tree &tree) { Merger(tree).run(); }

    Tree steiner_tree(std::span<const le::Point> points)
    {
        Tree tree{.points = {points.begin(), points.end()}, .edges = detail::spanning_tree(points)};
        if (points.size() > 2)
            share_wire(tree);
        return tree;
    }

    std::int64_t tree_length(const Tree &tree)
    {
        std::int64_t length = 0;
        for (const auto &[a, b] : tree.edges)
            length += distance(tree.points[a], tree.points[b]);
        return length;
    }
}
