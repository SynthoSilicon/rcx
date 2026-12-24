#include "rcx/network.hpp"

#include "rcx/steiner.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <tuple>

namespace rcx
{
    namespace
    {
        // A layer that a wire or pin uses at a point.
        struct Junction
        {
            std::uint32_t point = 0;
            std::uint32_t layer = 0;

            friend auto operator<=>(const Junction &, const Junction &) = default;
        };

        // A straight wire between two points of the plane, on one layer.
        struct Wire
        {
            std::uint32_t from = 0, to = 0;
            std::uint32_t layer = 0;
            std::int64_t length = 0;
        };

        // A node's capacitances, in farads.
        struct Load
        {
            double ground = 0.0, coupling = 0.0;
        };

        class Builder
        {
        public:
            Builder(std::span<const Terminal> terminals, const Wires &wires, double max_segment_um, const NearbyMetal *metal)
                : terminals_(terminals), wires_(wires), max_segment_(max_segment_um * wires.dbu_per_um), metal_(metal)
            {
            }

            std::vector<Span> spans()
            {
                place_points();
                route();
                std::vector<Span> spans;
                spans.reserve(wires_out_.size());
                for (const Wire &wire : wires_out_)
                    spans.push_back({.layer = wire.layer, .from = points_[wire.from], .to = points_[wire.to]});
                return spans;
            }

            // Adds what each layer has of the network to `parts`, if there is one.
            Network build(std::vector<Rc> *parts = nullptr)
            {
                parts_ = parts;
                place_points();
                route();
                make_nodes();
                for (const Wire &wire : wires_out_)
                    add_wire(wire);
                for (std::uint32_t node = 0; node < loads_.size(); ++node)
                {
                    if (loads_[node].ground > 0.0)
                    {
                        out_.ground_nodes.push_back(node);
                        out_.ground_farads.push_back(loads_[node].ground);
                    }
                    if (loads_[node].coupling > 0.0)
                    {
                        out_.coupling_nodes.push_back(node);
                        out_.coupling_farads.push_back(loads_[node].coupling);
                    }
                }
                return std::move(out_);
            }

        private:
            // The distinct places of the terminals, in the order of their
            // coordinates.
            void place_points()
            {
                points_.reserve(terminals_.size());
                for (const Terminal &terminal : terminals_)
                    points_.push_back(terminal.at);
                std::ranges::sort(points_, {}, by_place);
                points_.erase(std::ranges::unique(points_).begin(), points_.end());
                for (const Terminal &terminal : terminals_)
                {
                    const auto it = std::ranges::lower_bound(points_, by_place(terminal.at), {}, by_place);
                    terminal_points_.push_back(std::uint32_t(it - points_.begin()));
                    junctions_.push_back({.point = terminal_points_.back(), .layer = terminal.layer});
                }
            }

            static std::tuple<std::int64_t, std::int64_t> by_place(le::Point point) { return {point.x, point.y}; }

            void route()
            {
                Tree tree = steiner_tree(points_);
                points_ = std::move(tree.points);
                for (const auto &[a, b] : tree.edges)
                {
                    // From the leftmost end across, then up or down.
                    const bool swapped = by_place(points_[b]) < by_place(points_[a]);
                    const std::uint32_t from = swapped ? b : a, to = swapped ? a : b;
                    const std::int64_t across = points_[to].x - points_[from].x, along = std::abs(points_[to].y - points_[from].y);
                    assert(across + along > 0); // else nothing would join the two
                    const LayerPair &pair = wires_.pair_for(across + along);
                    std::uint32_t corner = across == 0 ? from : to;
                    if (across != 0 && along != 0)
                    {
                        corner = std::uint32_t(points_.size());
                        points_.push_back({points_[to].x, points_[from].y});
                    }
                    if (across != 0)
                        connect(from, corner, pair.horizontal, across);
                    if (along != 0)
                        connect(corner, to, pair.vertical, along);
                    out_.length += across + along;
                }
            }

            void connect(std::uint32_t from, std::uint32_t to, std::uint32_t layer, std::int64_t length)
            {
                wires_out_.push_back({from, to, layer, length});
                junctions_.push_back({.point = from, .layer = layer});
                junctions_.push_back({.point = to, .layer = layer});
            }

            // One node for each layer used at a point, joined by vias. Layers
            // whose vias have no resistance share a node.
            void make_nodes()
            {
                std::ranges::sort(junctions_);
                junctions_.erase(std::ranges::unique(junctions_).begin(), junctions_.end());
                junction_nodes_.reserve(junctions_.size());
                for (std::size_t i = 0; i < junctions_.size(); ++i)
                {
                    double ohms = 0.0, farads = 0.0;
                    const bool same_point = i > 0 && junctions_[i - 1].point == junctions_[i].point;
                    if (same_point)
                        for (std::uint32_t layer = junctions_[i - 1].layer; layer < junctions_[i].layer; ++layer)
                        {
                            ohms += wires_.via_ohms[layer];
                            farads += wires_.via_farads[layer];
                            if (parts_)
                                (*parts_)[wires_.layers.size() + layer] += {.ohms = wires_.via_ohms[layer], .ground_farads = wires_.via_farads[layer]};
                        }
                    if (same_point && ohms <= 0.0)
                    {
                        junction_nodes_.push_back(junction_nodes_.back());
                        loads_[junction_nodes_.back()].ground += farads;
                        continue;
                    }
                    junction_nodes_.push_back(add_node(points_[junctions_[i].point]));
                    if (!same_point)
                        continue;
                    add_resistor(junction_nodes_[i - 1], junction_nodes_[i], ohms);
                    loads_[junction_nodes_[i - 1]].ground += farads / 2.0;
                    loads_[junction_nodes_[i]].ground += farads / 2.0;
                }
                for (std::size_t i = 0; i < terminals_.size(); ++i)
                    out_.terminal_nodes.push_back(node_at(terminal_points_[i], terminals_[i].layer));
            }

            std::uint32_t node_at(std::uint32_t point, std::uint32_t layer) const
            {
                const auto it = std::ranges::lower_bound(junctions_, Junction{.point = point, .layer = layer});
                return junction_nodes_[std::size_t(it - junctions_.begin())];
            }

            void add_wire(const Wire &wire)
            {
                const WireLayer &layer = wires_.layers[wire.layer];
                const double length_um = double(wire.length) / wires_.dbu_per_um;
                const std::int64_t segments = std::max<std::int64_t>(1, std::int64_t(std::ceil(double(wire.length) / max_segment_)));
                const double segment_um = length_um / double(segments), ohms = layer.ohms * segment_um;
                const le::Point from = points_[wire.from], to = points_[wire.to];
                le::Point start = from;
                std::uint32_t last = node_at(wire.from, wire.layer);
                for (std::int64_t segment = 1; segment <= segments; ++segment)
                {
                    const le::Point end{from.x + (to.x - from.x) * segment / segments, from.y + (to.y - from.y) * segment / segments};
                    const std::uint32_t next = segment == segments ? node_at(wire.to, wire.layer) : add_node(end);
                    const NearbyMetal::Farads near = metal_ ? metal_->farads({.layer = wire.layer, .from = start, .to = end}) : NearbyMetal::Farads{};
                    const Rc rc{.ohms = ohms,
                                .ground_farads = layer.ground_farads * segment_um + near.ground * layer.ground_factor,
                                .coupling_farads = layer.coupling_farads * segment_um + near.coupling * layer.coupling_factor};
                    start = end;
                    add_resistor(last, next, rc.ohms);
                    for (const std::uint32_t node : {last, next})
                    {
                        loads_[node].ground += rc.ground_farads / 2.0;
                        loads_[node].coupling += rc.coupling_farads / 2.0;
                    }
                    if (parts_)
                        (*parts_)[wire.layer] += rc;
                    last = next;
                }
            }

            std::uint32_t add_node(le::Point at)
            {
                out_.nodes.push_back(at);
                loads_.emplace_back();
                return std::uint32_t(out_.nodes.size() - 1);
            }

            void add_resistor(std::uint32_t a, std::uint32_t b, double ohms)
            {
                out_.res_a.push_back(a);
                out_.res_b.push_back(b);
                out_.ohms.push_back(ohms);
            }

            std::span<const Terminal> terminals_;
            const Wires &wires_;
            double max_segment_;
            const NearbyMetal *metal_;
            std::vector<Rc> *parts_ = nullptr;
            Network out_;
            std::vector<le::Point> points_;
            std::vector<std::uint32_t> terminal_points_;
            std::vector<Wire> wires_out_;
            std::vector<Junction> junctions_;
            std::vector<std::uint32_t> junction_nodes_;
            std::vector<Load> loads_;
        };
    }

    Network build_network(std::span<const Terminal> terminals, const Wires &wires, double max_segment_um, const NearbyMetal *metal)
    {
        return Builder(terminals, wires, max_segment_um, metal).build();
    }

    std::vector<Rc> network_parts(std::span<const Terminal> terminals, const Wires &wires, double max_segment_um, const NearbyMetal *metal, std::int64_t &length)
    {
        std::vector<Rc> parts(wires.layers.size() + wires.via_ohms.size());
        length = Builder(terminals, wires, max_segment_um, metal).build(&parts).length;
        return parts;
    }

    std::vector<Span> wire_spans(std::span<const Terminal> terminals, const Wires &wires)
    {
        return Builder(terminals, wires, 0.0, nullptr).spans();
    }
}
