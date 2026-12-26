#include "rcx/network.hpp"

#include <algorithm>
#include <cmath>

namespace rcx
{
    namespace
    {
        // A node's capacitances, in farads.
        struct Load
        {
            double ground = 0.0, coupling = 0.0;
        };

        class Builder
        {
        public:
            Builder(const Topology &topology, const Wires &wires, double max_segment_um, const NearbyMetal *metal)
                : topology_(topology), wires_(wires), max_segment_(max_segment_um * wires.dbu_per_um), metal_(metal), junctions_(topology.junctions)
            {
            }

            // Adds what each layer has of the network to `parts`, if there is one.
            Network build(std::vector<Rc> *parts = nullptr)
            {
                parts_ = parts;
                out_.length = topology_.length;
                make_nodes();
                for (const Topology::Wire &wire : topology_.wires)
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
                            const auto many = topology_.cuts.find({.point = junctions_[i].point, .layer = layer});
                            const double cuts = many == topology_.cuts.end() ? 1.0 : double(many->second);
                            const Rc via{.ohms = wires_.via_ohms[layer] / cuts, .ground_farads = wires_.via_farads[layer] * cuts};
                            ohms += via.ohms;
                            farads += via.ground_farads;
                            if (parts_)
                                (*parts_)[wires_.layers.size() + layer] += via;
                        }
                    if (same_point && ohms <= 0.0)
                    {
                        junction_nodes_.push_back(junction_nodes_.back());
                        loads_[junction_nodes_.back()].ground += farads;
                        continue;
                    }
                    junction_nodes_.push_back(add_node(topology_.points[junctions_[i].point]));
                    if (!same_point)
                        continue;
                    add_resistor(junction_nodes_[i - 1], junction_nodes_[i], ohms);
                    loads_[junction_nodes_[i - 1]].ground += farads / 2.0;
                    loads_[junction_nodes_[i]].ground += farads / 2.0;
                }
                for (const Topology::Junction &terminal : topology_.terminals)
                    out_.terminal_nodes.push_back(node_at(terminal.point, terminal.layer));
            }

            std::uint32_t node_at(std::uint32_t point, std::uint32_t layer) const
            {
                const auto it = std::ranges::lower_bound(junctions_, Topology::Junction{.point = point, .layer = layer});
                return junction_nodes_[std::size_t(it - junctions_.begin())];
            }

            void add_wire(const Topology::Wire &wire)
            {
                const WireLayer &layer = wires_.layers[wire.layer];
                const double length_um = double(wire.length) / wires_.dbu_per_um;
                const std::int64_t segments = std::max<std::int64_t>(1, std::int64_t(std::ceil(double(wire.length) / max_segment_)));
                const double segment_um = length_um / double(segments);
                double ohms = layer.ohms * segment_um, fixed_ground = layer.ground_farads * segment_um;
                if (wire.width_um > 0.0)
                {
                    ohms *= layer.width_um / wire.width_um;
                    fixed_ground += layer.area_farads * (wire.width_um - layer.width_um) * segment_um;
                }
                const le::Point from = topology_.points[wire.from], to = topology_.points[wire.to];
                le::Point start = from;
                std::uint32_t last = node_at(wire.from, wire.layer);
                for (std::int64_t segment = 1; segment <= segments; ++segment)
                {
                    const le::Point end{from.x + (to.x - from.x) * segment / segments, from.y + (to.y - from.y) * segment / segments};
                    const std::uint32_t next = segment == segments ? node_at(wire.to, wire.layer) : add_node(end);
                    const NearbyMetal::Farads near = metal_ ? metal_->farads({.layer = wire.layer, .from = start, .to = end}) : NearbyMetal::Farads{};
                    const Rc rc{.ohms = ohms,
                                .ground_farads = fixed_ground + near.ground * layer.ground_factor,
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

            const Topology &topology_;
            const Wires &wires_;
            double max_segment_;
            const NearbyMetal *metal_;
            std::vector<Rc> *parts_ = nullptr;
            Network out_;
            std::vector<Topology::Junction> junctions_;
            std::vector<std::uint32_t> junction_nodes_;
            std::vector<Load> loads_;
        };
    }

    Network build_network(const Topology &topology, const Wires &wires, double max_segment_um, const NearbyMetal *metal)
    {
        return Builder(topology, wires, max_segment_um, metal).build();
    }

    Network build_network(std::span<const Terminal> terminals, const Wires &wires, double max_segment_um, const NearbyMetal *metal)
    {
        return build_network(tree_topology(terminals, wires), wires, max_segment_um, metal);
    }

    std::vector<Rc> network_parts(const Topology &topology, const Wires &wires, double max_segment_um, const NearbyMetal *metal)
    {
        std::vector<Rc> parts(wires.layers.size() + wires.via_ohms.size());
        Builder(topology, wires, max_segment_um, metal).build(&parts);
        return parts;
    }
}
