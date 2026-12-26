#include "rcx/topology.hpp"

#include "rcx/steiner.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>
#include <numeric>
#include <optional>
#include <set>
#include <tuple>

namespace rcx
{
    namespace
    {
        std::tuple<std::int64_t, std::int64_t> by_place(le::Point point) { return {point.x, point.y}; }

        // The distinct places of the terminals, in the order of their coordinates.
        std::vector<le::Point> places_of(std::span<const Terminal> terminals)
        {
            std::vector<le::Point> places;
            places.reserve(terminals.size());
            for (const Terminal &terminal : terminals)
                places.push_back(terminal.at);
            std::ranges::sort(places, {}, by_place);
            places.erase(std::ranges::unique(places).begin(), places.end());
            return places;
        }
        std::uint32_t index_of(const std::vector<le::Point> &places, le::Point at)
        {
            return std::uint32_t(std::ranges::lower_bound(places, by_place(at), {}, by_place) - places.begin());
        }

        void add_terminal(Topology &topology, std::uint32_t point, const Terminal &terminal)
        {
            topology.terminals.push_back({.point = point, .layer = terminal.layer});
            topology.junctions.push_back(topology.terminals.back());
        }

        void add_wire(Topology &topology, const Topology::Wire &wire)
        {
            topology.wires.push_back(wire);
            topology.junctions.push_back({.point = wire.from, .layer = wire.layer});
            topology.junctions.push_back({.point = wire.to, .layer = wire.layer});
            topology.length += wire.length;
        }

        // A branch of a tree, on the pair of layers for its length.
        void add_branch(Topology &topology, const Wires &wires, std::uint32_t a, std::uint32_t b)
        {
            std::vector<le::Point> &points = topology.points;
            // From the leftmost end across, then up or down.
            const bool swapped = by_place(points[b]) < by_place(points[a]);
            const std::uint32_t from = swapped ? b : a, to = swapped ? a : b;
            const std::int64_t across = points[to].x - points[from].x, along = std::abs(points[to].y - points[from].y);
            assert(across + along > 0); // else nothing would join the two
            const LayerPair &pair = wires.pair_for(across + along);
            std::uint32_t corner = across == 0 ? from : to;
            if (across != 0 && along != 0)
            {
                corner = std::uint32_t(points.size());
                points.push_back({points[to].x, points[from].y});
            }
            if (across != 0)
                add_wire(topology, {.from = from, .to = corner, .layer = pair.horizontal, .length = across});
            if (along != 0)
                add_wire(topology, {.from = corner, .to = to, .layer = pair.vertical, .length = along});
        }

        // Takes out the wires with an end that nothing is joined to, and the layers
        // that vias went to for them.
        void trim(Topology &topology, const std::vector<bool> &joined)
        {
            std::vector<std::uint32_t> first(topology.points.size() + 1), of(2 * topology.wires.size()), count(topology.points.size());
            for (const Topology::Wire &wire : topology.wires)
                ++count[wire.from], ++count[wire.to];
            std::partial_sum(count.begin(), count.end(), first.begin() + 1);
            std::vector<std::uint32_t> next(first.begin(), first.end() - 1);
            for (std::uint32_t i = 0; i < topology.wires.size(); ++i)
                for (const std::uint32_t point : {topology.wires[i].from, topology.wires[i].to})
                    of[next[point]++] = i;

            std::vector<bool> gone(topology.wires.size());
            for (std::uint32_t start = 0; start < count.size(); ++start)
                for (std::uint32_t point = start; count[point] == 1 && !joined[point];)
                {
                    std::uint32_t at = first[point];
                    while (gone[of[at]])
                        ++at;
                    const Topology::Wire &wire = topology.wires[of[at]];
                    gone[of[at]] = true;
                    count[point] = 0;
                    point = wire.from == point ? wire.to : wire.from;
                    --count[point];
                }

            std::vector<Topology::Wire> kept;
            for (std::uint32_t i = 0; i < gone.size(); ++i)
                if (!gone[i])
                    kept.push_back(topology.wires[i]);
            topology.wires.clear();
            topology.junctions = topology.terminals;
            topology.length = 0;
            for (const Topology::Wire &wire : kept)
                add_wire(topology, wire);
        }

        // The metal of a route's wires: no two overlap.
        struct Piece
        {
            std::uint32_t layer = 0;
            bool horizontal = false;
            std::int64_t fixed = 0, low = 0, high = 0; // y, and from x to x, if horizontal
            double width_um = 0.0;

            le::Point at(std::int64_t along) const { return horizontal ? le::Point{along, fixed} : le::Point{fixed, along}; }
        };

        // A layer at a place of the route.
        struct Node
        {
            le::Point at;
            std::uint32_t layer = 0;

            friend bool operator==(const Node &, const Node &) = default;
        };
        auto by_node(const Node &node) { return std::tuple{node.at.x, node.at.y, node.layer}; }

        class RouteBuilder
        {
        public:
            RouteBuilder(const Wires &wires, const NetRoute &route) : wires_(wires), vias_(route.vias) {}

            std::expected<void, std::string> read(const NetRoute &route)
            {
                std::vector<Piece> drawn;
                for (const NetRoute::Wire &wire : route.wires)
                {
                    if (wire.layer >= wires_.layers.size())
                        return std::unexpected("a wire is on a layer that isn't there");
                    if (wire.from.x != wire.to.x && wire.from.y != wire.to.y)
                        return std::unexpected(std::format("the wire on {} from {} isn't straight", wires_.layers[wire.layer].name, place(wire.from)));
                    if (!std::isfinite(wire.width_um) || wire.width_um < 0.0)
                        return std::unexpected(std::format("the wire on {} from {} has no width", wires_.layers[wire.layer].name, place(wire.from)));
                    // With no length it joins what is there, as a via does.
                    if (wire.from == wire.to)
                    {
                        vias_.push_back({.at = wire.from, .from = wire.layer, .to = wire.layer});
                        continue;
                    }
                    const bool horizontal = wire.from.y == wire.to.y;
                    const auto [low, high] = horizontal ? std::minmax(wire.from.x, wire.to.x) : std::minmax(wire.from.y, wire.to.y);
                    drawn.push_back({.layer = wire.layer,
                                     .horizontal = horizontal,
                                     .fixed = horizontal ? wire.from.y : wire.from.x,
                                     .low = low,
                                     .high = high,
                                     .width_um = wire.width_um > 0.0 ? wire.width_um : wires_.layers[wire.layer].width_um});
                }
                for (const NetRoute::Via &via : vias_)
                    if (via.from > via.to || via.to >= wires_.layers.size() || via.cuts == 0)
                        return std::unexpected(std::format("the via at {} isn't from one layer up to another", place(via.at)));
                if (drawn.empty() && vias_.empty())
                    return std::unexpected("it has no wires");
                std::ranges::sort(vias_, {}, [](const NetRoute::Via &via) { return std::tuple{via.at.x, via.at.y, via.from, via.to, via.cuts}; });
                merge(std::move(drawn));
                return {};
            }

            // Everything that a pin may be joined to.
            std::vector<NetRoute::Wire> targets() const
            {
                std::vector<NetRoute::Wire> all;
                for (const Piece &piece : pieces_)
                    all.push_back({.layer = piece.layer, .from = piece.at(piece.low), .to = piece.at(piece.high)});
                for (const NetRoute::Via &via : vias_)
                    all.push_back({.layer = via.from, .from = via.at, .to = via.at});
                return all;
            }

            // Makes a place on the route a point of the topology.
            void join_at(const Node &node) { joined_.push_back(node); }

            // Adds the route's points and wires to an empty topology.
            std::expected<void, std::string> build(Topology &topology)
            {
                break_up();
                make_points(topology);
                std::vector<std::uint32_t> group(topology.points.size());
                std::iota(group.begin(), group.end(), 0U);
                const auto root = [&](std::uint32_t i) {
                    while (group[i] != i)
                        i = group[i] = group[group[i]];
                    return i;
                };
                for (std::size_t i = 0; i < pieces_.size(); ++i)
                {
                    const Piece &piece = pieces_[i];
                    std::vector<std::int64_t> &ends = breaks_[i];
                    std::ranges::sort(ends);
                    ends.erase(std::ranges::unique(ends).begin(), ends.end());
                    const double width = piece.width_um == wires_.layers[piece.layer].width_um ? 0.0 : piece.width_um;
                    for (std::size_t end = 1; end < ends.size(); ++end)
                    {
                        const std::uint32_t from = point_at({piece.at(ends[end - 1]), piece.layer}), to = point_at({piece.at(ends[end]), piece.layer});
                        add_wire(topology, {.from = from, .to = to, .layer = piece.layer, .length = ends[end] - ends[end - 1], .width_um = width});
                        group[root(from)] = root(to);
                    }
                }
                for (std::uint32_t point = 1; point < group.size(); ++point)
                    if (root(point) != root(0))
                        return std::unexpected(std::format("it is in more than one piece: nothing joins its metal at {} to that at {}", described(topology, 0),
                                                           described(topology, point)));
                return {};
            }

            std::uint32_t point_at(const Node &node) const
            {
                const auto at = std::ranges::lower_bound(nodes_, by_node(node), {}, by_node);
                assert(at != nodes_.end() && *at == node);
                return node_points_[std::size_t(at - nodes_.begin())];
            }

        private:
            std::string place(le::Point at) const { return std::format("({:g}, {:g})", double(at.x) / wires_.dbu_per_um, double(at.y) / wires_.dbu_per_um); }

            std::string described(const Topology &topology, std::uint32_t point) const
            {
                const auto at = std::ranges::find(node_points_, point);
                return std::format("{} on {}", place(topology.points[point]), wires_.layers[nodes_[std::size_t(at - node_points_.begin())].layer].name);
            }

            // Makes one piece of wires that lie on or against each other, as wide
            // as the widest where there are several.
            void merge(std::vector<Piece> drawn)
            {
                const auto line = [](const Piece &piece) { return std::tuple{piece.layer, piece.horizontal, piece.fixed}; };
                std::ranges::sort(drawn, {}, [&](const Piece &piece) { return std::tuple_cat(line(piece), std::tuple{piece.low, piece.high, piece.width_um}); });
                for (std::size_t begin = 0; begin < drawn.size();)
                {
                    std::size_t end = begin;
                    std::vector<std::tuple<std::int64_t, bool, double>> ends; // whether it starts, and its width
                    for (; end < drawn.size() && line(drawn[end]) == line(drawn[begin]); ++end)
                    {
                        ends.emplace_back(drawn[end].low, true, drawn[end].width_um);
                        ends.emplace_back(drawn[end].high, false, drawn[end].width_um);
                    }
                    std::ranges::sort(ends);
                    std::multiset<double> widths; // of those that are here
                    bool first = true;
                    for (std::size_t i = 0; i < ends.size(); ++i)
                    {
                        const auto &[at, starts, width] = ends[i];
                        if (starts)
                            widths.insert(width);
                        else
                            widths.erase(widths.find(width));
                        if (widths.empty() || std::get<0>(ends[i + 1]) == at)
                            continue;
                        const std::int64_t next = std::get<0>(ends[i + 1]);
                        const double widest = *widths.rbegin();
                        if (!first && pieces_.back().high == at && pieces_.back().width_um == widest)
                            pieces_.back().high = next;
                        else
                        {
                            Piece piece = drawn[begin];
                            piece.low = at;
                            piece.high = next;
                            piece.width_um = widest;
                            pieces_.push_back(piece);
                        }
                        first = false;
                    }
                    begin = end;
                }
            }

            // Those of `pieces_` on a layer that run one way.
            std::span<const Piece> pieces_on(std::uint32_t layer, bool horizontal) const
            {
                const auto way = [](const Piece &piece) { return std::tuple{piece.layer, piece.horizontal}; };
                const auto found = std::ranges::equal_range(pieces_, std::tuple{layer, horizontal}, {}, way);
                return {found.begin(), found.end()};
            }

            // Breaks the pieces of a layer that go through a place there.
            void break_at(const Node &node)
            {
                for (const bool horizontal : {false, true})
                {
                    const std::span<const Piece> on = pieces_on(node.layer, horizontal);
                    const std::int64_t fixed = horizontal ? node.at.y : node.at.x, along = horizontal ? node.at.x : node.at.y;
                    const auto after = std::ranges::upper_bound(on, std::tuple{fixed, along}, {}, [](const Piece &piece) { return std::tuple{piece.fixed, piece.low}; });
                    // The last that starts here or before, and one that ends where it starts.
                    for (auto piece = after; piece != on.begin();)
                    {
                        --piece;
                        if (piece->fixed != fixed || piece->high < along)
                            break;
                        breaks_[std::size_t(&*piece - pieces_.data())].push_back(along);
                        nodes_.push_back(node);
                    }
                }
            }

            // Finds every place where metal meets.
            void break_up()
            {
                breaks_.resize(pieces_.size());
                for (std::size_t i = 0; i < pieces_.size(); ++i)
                    for (const std::int64_t end : {pieces_[i].low, pieces_[i].high})
                        break_at({pieces_[i].at(end), pieces_[i].layer});
                for (std::size_t begin = 0; begin < pieces_.size();)
                {
                    const std::uint32_t layer = pieces_[begin].layer;
                    const std::span<const Piece> up = pieces_on(layer, false), across = pieces_on(layer, true);
                    for (const Piece &piece : up)
                    {
                        const auto first = std::ranges::lower_bound(across, piece.low, {}, &Piece::fixed);
                        for (auto other = first; other != across.end() && other->fixed <= piece.high; ++other)
                            if (other->low <= piece.fixed && piece.fixed <= other->high)
                                break_at({{piece.fixed, other->fixed}, layer});
                    }
                    begin += up.size() + across.size();
                }
                for (const NetRoute::Via &via : vias_)
                {
                    for (std::uint32_t layer = via.from; layer <= via.to; ++layer)
                        break_at({via.at, layer});
                    nodes_.push_back({via.at, via.from});
                    nodes_.push_back({via.at, via.to});
                }
                for (const Node &node : joined_)
                {
                    break_at(node);
                    nodes_.push_back(node);
                }
                std::ranges::sort(nodes_, {}, by_node);
                nodes_.erase(std::ranges::unique(nodes_).begin(), nodes_.end());
            }

            // A point for the layers at each place that vias join, and one for each
            // of the others.
            void make_points(Topology &topology)
            {
                auto via = vias_.begin();
                for (std::size_t i = 0; i < nodes_.size();)
                {
                    const le::Point at = nodes_[i].at;
                    // Up to where vias have joined what is below: they start in
                    // rising order.
                    std::int64_t joined = -1;
                    for (bool first = true; i < nodes_.size() && nodes_[i].at == at; ++i, first = false)
                    {
                        const std::uint32_t layer = nodes_[i].layer;
                        if (first || std::int64_t(layer) > joined)
                            topology.points.push_back(at);
                        const std::uint32_t point = std::uint32_t(topology.points.size() - 1);
                        node_points_.push_back(point);
                        topology.junctions.push_back({.point = point, .layer = layer});
                        for (; via != vias_.end() && via->at == at && via->from == layer; ++via)
                        {
                            joined = std::max(joined, std::int64_t(via->to));
                            for (std::uint32_t below = via->from; via->cuts > 1 && below < via->to; ++below)
                                topology.cuts[{.point = point, .layer = below}] = std::max(topology.cuts[{.point = point, .layer = below}], via->cuts);
                        }
                    }
                }
            }

            const Wires &wires_;
            std::vector<NetRoute::Via> vias_;
            std::vector<Piece> pieces_; // by layer, way, place across it and low end
            std::vector<Node> joined_;
            std::vector<std::vector<std::int64_t>> breaks_; // along each piece, its ends too
            std::vector<Node> nodes_;                       // in order of by_node()
            std::vector<std::uint32_t> node_points_;        // the point of each
        };

        detail::Nearest nearest_on(const NetRoute::Wire &wire, le::Point place)
        {
            const auto [left, right] = std::minmax(wire.from.x, wire.to.x);
            const auto [low, high] = std::minmax(wire.from.y, wire.to.y);
            const le::Point at{std::clamp(place.x, left, right), std::clamp(place.y, low, high)};
            return {.distance = std::abs(place.x - at.x) + std::abs(place.y - at.y), .layer = wire.layer, .at = at};
        }

        // Up to this many pairs of a wire and a place, all are looked at.
        constexpr std::size_t kFewPairs = 4096;

        // The shortest way to join places to a route.
        struct Join
        {
            std::vector<detail::Nearest> nearest; // of each place
            // The places, then those on the route that they are joined to.
            Tree tree;
            std::vector<std::optional<std::uint32_t>> layers; // the route's, for those on it
            std::vector<std::uint32_t> direct; // the places joined to the route and not to another one
        };

        // Of the places' own shortest tree's edges and those to the route, the
        // shortest ones that close no loop.
        Join join(const std::vector<le::Point> &places, const std::vector<NetRoute::Wire> &targets)
        {
            Join made{.nearest = targets.size() * places.size() <= kFewPairs ? detail::nearest_small(targets, places) : detail::nearest_large(targets, places),
                      .tree = {.points = places, .edges = {}},
                      .layers = std::vector<std::optional<std::uint32_t>>(places.size()),
                      .direct = {}};
            constexpr std::uint32_t kRoute = 0;
            struct Edge
            {
                std::int64_t length;
                std::uint32_t a, b; // kRoute, or a place's index and 1
                auto operator<=>(const Edge &) const = default;
            };
            std::vector<Edge> edges;
            for (std::uint32_t i = 0; i < places.size(); ++i)
                edges.push_back({made.nearest[i].distance, kRoute, i + 1});
            for (const auto &[a, b] : detail::spanning_tree(places))
                edges.push_back({std::abs(places[a].x - places[b].x) + std::abs(places[a].y - places[b].y), std::min(a, b) + 1, std::max(a, b) + 1});
            std::ranges::sort(edges);
            std::vector<std::uint32_t> group(places.size() + 1);
            std::iota(group.begin(), group.end(), 0U);
            const auto root = [&](std::uint32_t i) {
                while (group[i] != i)
                    i = group[i] = group[group[i]];
                return i;
            };
            std::map<std::tuple<std::int64_t, std::int64_t>, std::uint32_t> ends;
            for (std::uint32_t i = 0; i < places.size(); ++i)
                if (made.nearest[i].distance == 0)
                {
                    made.layers[i] = made.nearest[i].layer;
                    ends.emplace(by_place(places[i]), i);
                }
            for (const Edge &edge : edges)
            {
                const std::uint32_t a = root(edge.a), b = root(edge.b);
                if (a == b)
                    continue;
                group[std::max(a, b)] = std::min(a, b);
                if (edge.a != kRoute)
                {
                    made.tree.edges.emplace_back(edge.a - 1, edge.b - 1);
                    continue;
                }
                made.direct.push_back(edge.b - 1);
                if (edge.length == 0)
                    continue;
                const detail::Nearest &to = made.nearest[edge.b - 1];
                const auto [end, is_new] = ends.emplace(by_place(to.at), std::uint32_t(made.tree.points.size()));
                if (is_new)
                {
                    made.tree.points.push_back(to.at);
                    made.layers.push_back(to.layer);
                }
                made.tree.edges.emplace_back(edge.b - 1, end->second);
            }
            return made;
        }

        // A place and the point of a route that it's joined to.
        struct Pin
        {
            le::Point place;
            std::uint32_t point = 0;
        };

        // Moves the lines of a route's wires that run one way sideways to the pins
        // that are joined to them: to where the wires that end on the line and those
        // to its pins are shortest, on a pin if they are as short there. A line with
        // no pins stays, since the router may have had a reason for it.
        void move_lines(Topology &topology, const std::vector<Pin> &pins, bool horizontal)
        {
            const auto across = [&](le::Point &point) -> std::int64_t & { return horizontal ? point.y : point.x; };
            std::vector<le::Point> &points = topology.points;
            std::vector<std::uint32_t> group(points.size()); // the first point of each one's line
            std::iota(group.begin(), group.end(), 0U);
            const auto line_of = [&](std::uint32_t i) {
                while (group[i] != i)
                    i = group[i] = group[group[i]];
                return i;
            };
            std::vector<std::pair<std::uint32_t, std::uint32_t>> between; // lines, by the wires that run the other way
            for (const Topology::Wire &wire : topology.wires)
                if (const bool along = across(points[wire.from]) == across(points[wire.to]); along)
                {
                    const std::uint32_t a = line_of(wire.from), b = line_of(wire.to);
                    group[std::max(a, b)] = std::min(a, b);
                }
            for (const Topology::Wire &wire : topology.wires)
                if (across(points[wire.from]) != across(points[wire.to]))
                {
                    const std::uint32_t a = line_of(wire.from), b = line_of(wire.to);
                    between.emplace_back(a, b);
                    between.emplace_back(b, a);
                }
            std::ranges::sort(between);
            std::vector<std::pair<std::uint32_t, std::int64_t>> wanted; // where the pins of each line are
            for (Pin pin : pins)
                wanted.emplace_back(line_of(pin.point), across(pin.place));
            std::ranges::sort(wanted);

            // Lines next to each other may both move, so twice.
            for (int round = 0; round < 2; ++round)
                for (std::size_t begin = 0, end = 0; begin < wanted.size(); begin = end)
                {
                    const std::uint32_t line = wanted[begin].first;
                    std::vector<std::int64_t> all;
                    for (end = begin; end < wanted.size() && wanted[end].first == line; ++end)
                        all.push_back(wanted[end].second);
                    for (const auto &[from, to] : std::ranges::equal_range(between, line, {}, &std::pair<std::uint32_t, std::uint32_t>::first))
                        all.push_back(across(points[to]));
                    std::ranges::sort(all);
                    const std::int64_t low = all[(all.size() - 1) / 2], high = all[all.size() / 2];
                    std::int64_t &at = across(points[line]);
                    std::optional<std::int64_t> best;
                    for (std::size_t i = begin; i < end; ++i)
                        if (const std::int64_t pin = wanted[i].second; low <= pin && pin <= high && (!best || std::abs(pin - at) < std::abs(*best - at)))
                            best = pin;
                    // No further than its pins: they are in the grid cells that it goes
                    // through, and beyond those the router's choice stands.
                    const auto [least, most] = std::minmax({at, wanted[begin].second, wanted[end - 1].second});
                    at = best.value_or(std::clamp(std::clamp(at, low, high), least, most));
                }
            for (std::uint32_t i = 0; i < points.size(); ++i)
                across(points[i]) = across(points[line_of(i)]);
        }

        // A route with its wires nearer to where the finished ones will be: a global
        // router draws them through the middles of its grid cells, and the pins in
        // a cell are to the sides of that. `topology` is the route's own.
        NetRoute fitted(Topology topology, const std::vector<Pin> &pins)
        {
            std::vector<Topology::Junction> junctions = topology.junctions;
            std::ranges::sort(junctions);
            junctions.erase(std::ranges::unique(junctions).begin(), junctions.end());
            std::vector<bool> used(topology.points.size());
            for (const Pin &pin : pins)
                used[pin.point] = true;
            trim(topology, used);
            for (const bool horizontal : {true, false})
                move_lines(topology, pins, horizontal);

            NetRoute made;
            for (const Topology::Wire &wire : topology.wires)
            {
                made.wires.push_back({.layer = wire.layer, .from = topology.points[wire.from], .to = topology.points[wire.to], .width_um = wire.width_um});
                used[wire.from] = used[wire.to] = true;
            }
            // Its vias too, whose cuts the pins there may need.
            for (std::size_t i = 0; i < junctions.size(); ++i)
            {
                const auto [point, layer] = junctions[i];
                if (!used[point])
                    continue;
                made.vias.push_back({.at = topology.points[point], .from = layer, .to = layer});
                if (i > 0 && junctions[i - 1].point == point)
                    for (std::uint32_t below = junctions[i - 1].layer; below < layer; ++below)
                    {
                        const auto many = topology.cuts.find({.point = point, .layer = below});
                        made.vias.push_back({.at = topology.points[point], .from = below, .to = below + 1, .cuts = many == topology.cuts.end() ? 1 : many->second});
                    }
            }
            return made;
        }
    }

    std::vector<detail::Nearest> detail::nearest_small(std::span<const NetRoute::Wire> wires, std::span<const le::Point> places)
    {
        std::vector<Nearest> found;
        found.reserve(places.size());
        for (const le::Point place : places)
        {
            Nearest best = nearest_on(wires.front(), place);
            for (const NetRoute::Wire &wire : wires.subspan(1))
                best = std::min(best, nearest_on(wire, place));
            found.push_back(best);
        }
        return found;
    }

    std::vector<detail::Nearest> detail::nearest_large(std::span<const NetRoute::Wire> wires, std::span<const le::Point> places)
    {
        le::Rect box{wires.front().from, wires.front().from};
        double length = 0.0;
        for (const NetRoute::Wire &wire : wires)
        {
            for (const le::Point end : {wire.from, wire.to})
                box = {{std::min(box.ll.x, end.x), std::min(box.ll.y, end.y)}, {std::max(box.ur.x, end.x), std::max(box.ur.y, end.y)}};
            length += double(std::abs(wire.to.x - wire.from.x) + std::abs(wire.to.y - wire.from.y));
        }
        // About as many cells as wires, and a few of them for each wire.
        const double count = double(wires.size()), width = double(box.ur.x - box.ll.x), height = double(box.ur.y - box.ll.y);
        const std::int64_t size = 1 + std::llround(std::max({length / count, std::sqrt(width * height / count), width / count, height / count}));
        const std::int64_t columns = (box.ur.x - box.ll.x) / size + 1, rows = (box.ur.y - box.ll.y) / size + 1;
        std::vector<std::vector<std::uint32_t>> cells(std::size_t(columns * rows));
        for (std::uint32_t i = 0; i < wires.size(); ++i)
        {
            const auto [left, right] = std::minmax(wires[i].from.x, wires[i].to.x);
            const auto [low, high] = std::minmax(wires[i].from.y, wires[i].to.y);
            for (std::int64_t row = (low - box.ll.y) / size; row <= (high - box.ll.y) / size; ++row)
                for (std::int64_t column = (left - box.ll.x) / size; column <= (right - box.ll.x) / size; ++column)
                    cells[std::size_t(row * columns + column)].push_back(i);
        }

        std::vector<Nearest> found;
        found.reserve(places.size());
        for (const le::Point place : places)
        {
            const le::Point inside{std::clamp(place.x, box.ll.x, box.ur.x), std::clamp(place.y, box.ll.y, box.ur.y)};
            const std::int64_t outside = std::abs(place.x - inside.x) + std::abs(place.y - inside.y);
            const std::int64_t column = (inside.x - box.ll.x) / size, row = (inside.y - box.ll.y) / size;
            Nearest best{.distance = std::numeric_limits<std::int64_t>::max()};
            const auto look = [&](std::int64_t at_column, std::int64_t at_row) {
                if (at_column < 0 || at_column >= columns || at_row < 0 || at_row >= rows)
                    return;
                for (const std::uint32_t i : cells[std::size_t(at_row * columns + at_column)])
                    best = std::min(best, nearest_on(wires[i], place));
            };
            // Rings of cells around the one it's in. What is in one of them is
            // no nearer than all the whole cells between.
            for (std::int64_t ring = 0; ring < std::max(columns, rows) && (ring == 0 || best.distance >= outside + (ring - 1) * size); ++ring)
                for (std::int64_t across = -ring; across <= ring; ++across)
                    if (std::abs(across) == ring)
                        for (std::int64_t along = -ring; along <= ring; ++along)
                            look(column + across, row + along);
                    else
                    {
                        look(column + across, row - ring);
                        look(column + across, row + ring);
                    }
            found.push_back(best);
        }
        return found;
    }

    Topology tree_topology(std::span<const Terminal> terminals, const Wires &wires)
    {
        Topology topology;
        const std::vector<le::Point> places = places_of(terminals);
        for (const Terminal &terminal : terminals)
        {
            add_terminal(topology, index_of(places, terminal.at), terminal);
        }
        Tree tree = steiner_tree(places);
        topology.points = std::move(tree.points);
        for (const auto &[a, b] : tree.edges)
            add_branch(topology, wires, a, b);
        return topology;
    }

    std::expected<Topology, std::string> route_topology(std::span<const Terminal> terminals, const Wires &wires, const NetRoute &route)
    {
        const std::vector<le::Point> places = places_of(terminals);
        RouteBuilder drawn(wires, route);
        if (const auto read = drawn.read(route); !read)
            return std::unexpected(read.error());
        const Join first = join(places, drawn.targets());
        for (const std::uint32_t place : first.direct)
            drawn.join_at({first.nearest[place].at, first.nearest[place].layer});
        Topology topology;
        if (const auto built = drawn.build(topology); !built)
            return std::unexpected(built.error());
        if (terminals.empty())
            return topology;

        std::vector<Pin> pins;
        for (const std::uint32_t place : first.direct)
            pins.push_back({.place = places[place], .point = drawn.point_at({first.nearest[place].at, first.nearest[place].layer})});
        const NetRoute moved = fitted(std::move(topology), pins);

        RouteBuilder builder(wires, moved);
        if (const auto read = builder.read(moved); !read)
            return std::unexpected(read.error());
        Join last = join(places, builder.targets());
        for (std::size_t i = 0; i < last.layers.size(); ++i)
            if (last.layers[i])
                builder.join_at({last.tree.points[i], *last.layers[i]});
        share_wire(last.tree);
        topology = {};
        if (const auto built = builder.build(topology); !built)
            return std::unexpected(built.error());
        std::vector<std::uint32_t> points;
        for (std::size_t i = 0; i < last.tree.points.size(); ++i)
            if (i < last.layers.size() && last.layers[i])
                points.push_back(builder.point_at({last.tree.points[i], *last.layers[i]}));
            else
            {
                points.push_back(std::uint32_t(topology.points.size()));
                topology.points.push_back(last.tree.points[i]);
            }
        for (const Terminal &terminal : terminals)
        {
            const std::uint32_t place = index_of(places, terminal.at);
            add_terminal(topology, points[place], terminal);
            topology.from_route.push_back(first.nearest[place].distance);
        }
        for (const auto &[a, b] : last.tree.edges)
            add_branch(topology, wires, points[a], points[b]);
        std::vector<bool> joined(topology.points.size());
        for (const Topology::Junction &terminal : topology.terminals)
            joined[terminal.point] = true;
        trim(topology, joined);
        return topology;
    }

    std::vector<Span> wire_spans(const Topology &topology)
    {
        std::vector<Span> spans;
        spans.reserve(topology.wires.size());
        for (const Topology::Wire &wire : topology.wires)
            spans.push_back({.layer = wire.layer, .from = topology.points[wire.from], .to = topology.points[wire.to]});
        return spans;
    }
}
