#pragma once
// One net's RC network, from where its wires go.

#include "rcx/nearby_metal.hpp"
#include "rcx/topology.hpp"
#include "rcx/wires.hpp"

#include <le/extension.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rcx
{
    struct Network
    {
        /// @brief Each node's place; terminals[i] is on node terminal_nodes[i].
        std::vector<le::Point> nodes;
        std::vector<std::uint32_t> terminal_nodes;
        std::vector<std::uint32_t> res_a, res_b;
        std::vector<double> ohms;
        /// @brief Nodes with capacitance to ground, rising.
        std::vector<std::uint32_t> ground_nodes;
        std::vector<double> ground_farads;
        /// @brief Nodes with capacitance to other signals' wires, rising.
        std::vector<std::uint32_t> coupling_nodes;
        std::vector<double> coupling_farads;
        /// @brief The length of its wires, in dbu.
        std::int64_t length = 0;
    };

    /// @brief The network of a net's wires, with a via wherever two layers meet
    /// and from each pin up to its wires. `metal` is needed for the wires on
    /// layers with a table.
    Network build_network(const Topology &topology, const Wires &wires, double max_segment_um, const NearbyMetal *metal = nullptr);

    /// @brief That of a tree over the terminals. The same terminals always give the
    /// same nodes, resistors and capacitances, whatever their order.
    Network build_network(std::span<const Terminal> terminals, const Wires &wires, double max_segment_um, const NearbyMetal *metal = nullptr);

    struct Rc
    {
        double ohms = 0.0, ground_farads = 0.0, coupling_farads = 0.0;

        Rc &operator+=(const Rc &other)
        {
            ohms += other.ohms;
            ground_farads += other.ground_farads;
            coupling_farads += other.coupling_farads;
            return *this;
        }
        friend bool operator==(const Rc &, const Rc &) = default;
    };

    /// @brief How much of a network's R and C each layer's wires have, by index
    /// of Wires::layers, and then the vias, by index of Wires::via_ohms.
    std::vector<Rc> network_parts(const Topology &topology, const Wires &wires, double max_segment_um, const NearbyMetal *metal);
}
