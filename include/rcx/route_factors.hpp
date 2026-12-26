#pragma once
// The second fit: how much more or less R and C each layer's estimated wires
// need, for the estimates of finished designs to match what an extractor found
// on their routes.

#include "rcx/model.hpp"
#include "rcx/routed_nets.hpp"

#include <expected>
#include <span>
#include <string>
#include <vector>

namespace rcx
{
    /// @brief Lengths are in tracks of RoutedNets::track_layer, so that they suit
    /// any process. A net shorter than the first isn't in the fit or
    /// the report, and one shorter than the second counts for less in the fit.
    inline constexpr double kLeastTracks = 10.0, kLongTracks = 150.0;
    /// @brief A factor beyond these means that the estimate has its wires on the
    /// wrong layers.
    inline constexpr double kLowFactor = 0.5, kHighFactor = 2.0;

    /// @brief Whether a net is long enough, and has R and C on both sides.
    bool counts(const RoutedNets &design, const RoutedNet &net);

    /// @brief Factors by index of RoutedNets' parts, each with the name of its
    /// layer or first cut layer. Those that no net uses are 1.
    using PartFactors = std::vector<RouteFactors>;

    /// @brief A net's estimate, with each layer's part times its factors.
    NetRc estimated(const RoutedNet &net, const PartFactors &factors);

    /// @brief The factors that bring the estimates of these designs' nets, all
    /// with the same layers, closest to what was extracted. An error if none of
    /// their nets counts.
    std::expected<PartFactors, std::string> fit_route_factors(std::span<const RoutedNets *const> designs);

    struct FinishedDesign
    {
        std::string path;
        RoutedNets nets;
        bool fitted = true; // or kept out, to check the factors with
    };
    struct RouteFit
    {
        /// @brief The model it was given, with the factors in place of any that
        /// it had for this kind of wiring, and the designs' SPEF files in its notes.
        Model model;
        /// @brief What the factors are for: the wiring that the designs' files have.
        Wiring wiring = Wiring::TREE;
        PartFactors factors;
        /// @brief First those that were fitted.
        std::vector<FinishedDesign> designs;
    };
    /// @brief Fits a model's factors to the designs in files that
    /// write_routed_nets() wrote. Those in `check` aren't used for it. It's an
    /// error if one was written with other values of the model, or if two were
    /// with other options, or one with global routes and one without.
    std::expected<RouteFit, std::string> fit_route_factors(Model model, const std::vector<std::string> &fit, const std::vector<std::string> &check);
}
