#pragma once
// Finished designs, for the second fit: what the nets of one have in an
// extractor's SPEF, beside what rcx estimates for them from the placement alone
// or from their global routes.

#include "rcx/estimate.hpp"

#include <le/extension.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <iosfwd>
#include <string>
#include <utility>
#include <vector>

namespace rcx
{
    /// @brief A net's R and C, added up.
    struct NetRc
    {
        double ohms = 0.0;
        double ground_femtofarads = 0.0;
        double coupling_femtofarads = 0.0;
        double femtofarads() const { return ground_femtofarads + coupling_femtofarads; }

        friend bool operator==(const NetRc &, const NetRc &) = default;
    };

    struct RoutedNet
    {
        /// @brief With the instances it's in: `u1/u2/n`.
        std::string name;
        /// @brief Of the estimate's wires.
        double length_um = 0.0;
        /// @brief What the extractor found on the finished route.
        NetRc extracted;
        /// @brief What the estimate has from each layer, before any route
        /// factors, by index of RoutedNets::parts. Those with nothing are left out.
        std::vector<std::pair<std::uint32_t, NetRc>> parts;

        friend bool operator==(const RoutedNet &, const RoutedNet &) = default;
    };

    /// @brief A file that R and C came from.
    struct RcSource
    {
        std::string path;
        /// @brief When it was last changed, and the start of its SHA-256 checksum.
        /// Empty if `path` is a program that wrote R and C without a file.
        std::string changed, sum;

        friend bool operator==(const RcSource &, const RcSource &) = default;
    };

    /// @brief Everything a fit needs of one design, and what makes it fit
    /// together with others.
    struct RoutedNets
    {
        std::string design;
        /// @brief The model's checksum() at the corner that the estimates are
        /// for: the parts are only right for its values.
        std::string model_sum;
        /// @brief The options that choose layers, as rcx_estimate takes them.
        /// Factors are only right for estimates with the same ones.
        std::string options;
        /// @brief The estimates are from global routes, which `routers` made: only
        /// the nets that have one are here, and `unrouted` more have none.
        bool from_routes = false;
        std::vector<std::string> routers;
        std::size_t unrouted = 0;
        /// @brief From one track to the next on the lowest layer that the options
        /// put wires on, and which of `layers` that is. A global route may go
        /// lower.
        double track_um = 0.0;
        std::uint32_t track_layer = 0;
        /// @brief What an estimate's R and C are split into: each routing layer,
        /// from the bottom, then the vias between each two, by the names of
        /// their cut layers.
        std::vector<std::string> layers;
        std::vector<std::vector<std::string>> vias;
        /// @brief Which of `layers` wires go on, rising.
        std::vector<std::uint32_t> wire_layers;
        std::size_t part_count() const { return layers.size() + vias.size(); }

        /// @brief The SPEF files, and the programs that they say made them.
        std::vector<RcSource> sources;
        std::vector<std::string> programs;
        std::vector<RoutedNet> nets;
        /// @brief Signal nets with two pins or more that aren't in `nets`: a cell
        /// isn't placed, or the SPEF has no R and C for it.
        std::size_t unplaced = 0, not_extracted = 0;

        friend bool operator==(const RoutedNets &, const RoutedNets &) = default;
    };

    /// @brief The nets of the current Layout's design: if it has global routes, and
    /// the options don't say to ignore them, those with one. options.corner is the
    /// RcCorner that has the extractor's R and C; empty: the only one. It's an
    /// error if no net has any there. Changes nothing.
    std::expected<RoutedNets, std::string> routed_nets(le::ext::ExtensionContext &ctx, const Options &options);

    // As text, in a file for each design, so that each can be done by itself.
    void write_routed_nets(const RoutedNets &nets, std::ostream &out);
    /// @brief An error names the line.
    std::expected<RoutedNets, std::string> read_routed_nets(std::istream &in);
}
