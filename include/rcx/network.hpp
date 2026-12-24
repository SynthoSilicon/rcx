#pragma once
// One net's RC network from where its pins are.

#include "rcx/nearby_metal.hpp"
#include "rcx/wires.hpp"

#include <le/extension.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rcx
{
    /// @brief A pin or port of a net: where a wire reaches it.
    struct Terminal
    {
        le::Point at;
        /// @brief Its routing layer, an index into Wires::layers.
        std::uint32_t layer = 0;
    };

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

    /// @brief The network of a wire tree over the terminals. Every branch goes
    /// on a pair of layers by its length, its horizontal part on one and its
    /// vertical part on the other, with a via wherever two layers meet and
    /// from each pin up to its wires. The same terminals always give the same
    /// nodes, resistors and capacitances, whatever their order.
    /// `metal` is needed for the wires on layers with a table.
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

    /// @brief How much of that network's R and C each layer's wires have, by index
    /// of Wires::layers, and then the vias, by index of Wires::via_ohms. Gives the
    /// length of its wires too, in dbu.
    std::vector<Rc> network_parts(std::span<const Terminal> terminals, const Wires &wires, double max_segment_um, const NearbyMetal *metal, std::int64_t &length);

    /// @brief The wires of that network.
    std::vector<Span> wire_spans(std::span<const Terminal> terminals, const Wires &wires);
}
