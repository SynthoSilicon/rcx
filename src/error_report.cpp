#include "rcx/error_report.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace rcx
{
    namespace
    {
        // A share as a percentage with one digit after the point. Never -0.0.
        std::string percent(double share, bool sign)
        {
            const double value = std::round(1000.0 * share) / 10.0 + 0.0;
            return sign ? std::format("{:+.1f}", value) : std::format("{:.1f}", value);
        }

        // The checks of one corner, or the worst of all of them: a line for each
        // and a column for each layer.
        std::string table(const TestLayoutModel &made, const std::string *corner, const std::vector<std::string> &names, double limit, std::size_t &beyond)
        {
            std::vector<std::string> checks;
            std::map<std::pair<std::string, std::string>, const CheckError *> worst; // by check and layer
            for (const CheckError &error : made.errors)
            {
                if (!std::ranges::contains(checks, error.check))
                    checks.push_back(error.check);
                if (corner && error.corner != *corner)
                    continue;
                const CheckError *&at = worst[{error.check, error.layer}];
                if (!at || std::abs(error.error) > std::abs(at->error))
                    at = &error;
            }
            const auto width = [&](std::size_t layer) { return std::max<std::size_t>(names[layer].size(), 7) + 2; };
            std::string text = std::format("{:<20}", "");
            for (std::size_t layer = 0; layer < names.size(); ++layer)
                text += std::format("{:>{}} ", names[layer], width(layer));
            text += "\n";
            for (const std::string &check : checks)
            {
                text += std::format("{:<20}", check);
                for (std::size_t layer = 0; layer < names.size(); ++layer)
                {
                    const auto at = worst.find({check, made.model.layers[layer].name});
                    const bool far = at != worst.end() && std::abs(at->second->error) > limit;
                    beyond += far;
                    text += std::format("{:>{}}", at == worst.end() ? "- " : percent(at->second->error, true) + (far ? "*" : " "), width(layer) + 1);
                }
                text += "\n";
            }
            return text;
        }

        std::string marked(std::size_t beyond, double limit)
        {
            return beyond > 0 ? std::format("* {} more than {:g}% off: TEST_LAYOUTS.md says what each one checks\n", beyond == 1 ? "is" : "are", 100.0 * limit) : std::string{};
        }

        std::string raised(const BelowZero &below)
        {
            return below.count == 0 ? std::string{}
                                    : std::format("{} of the tables' capacitances came out below 0, by up to {}% of their wire's, and {} 0 in the model\n", below.count,
                                                  percent(below.most, false), below.count == 1 ? "is" : "are");
        }

        // "10,000 to 100,000 nets", as an exact number may tell which design it
        // is.
        std::string roughly(std::size_t count)
        {
            if (count < 100)
                return "under 100 nets";
            const auto grouped = [](std::size_t number) {
                std::string text = std::to_string(number);
                for (std::ptrdiff_t at = std::ptrdiff_t(text.size()) - 3; at > 0; at -= 3)
                    text.insert(std::size_t(at), ",");
                return text;
            };
            std::size_t from = 100;
            while (count >= from * 10)
                from *= 10;
            return std::format("{} to {} nets", grouped(from), grouped(from * 10));
        }

        // What an estimate is off by for one net. That of the ground and the
        // coupling is a share of the whole capacitance too, so that the two add
        // up to the first, and a net with little of one has no great error in it.
        struct NetError
        {
            std::array<double, 4> off = {}; // capacitance, ground, coupling, resistance
            double tracks = 0.0;
            std::uint32_t layer = 0; // that most of its capacitance is on
        };
        NetError error_of(const RoutedNets &design, const RoutedNet &net, const PartFactors &factors)
        {
            const NetRc &extracted = net.extracted;
            const NetRc estimate = estimated(net, factors);
            const double whole = extracted.femtofarads();
            NetError error{.off = {(estimate.femtofarads() - whole) / whole, (estimate.ground_femtofarads - extracted.ground_femtofarads) / whole,
                                   (estimate.coupling_femtofarads - extracted.coupling_femtofarads) / whole,
                                   (estimate.ohms - extracted.ohms) / extracted.ohms},
                           .tracks = net.length_um / design.track_um};
            double most = -1.0;
            for (const auto &[part, rc] : net.parts)
                if (part < design.layers.size() && rc.femtofarads() > most)
                {
                    most = rc.femtofarads();
                    error.layer = part;
                }
            return error;
        }

        // Three figures for each of the four: how large an error is on average,
        // the average itself, and what 95 of 100 nets are within.
        std::string line(const std::string &label, const std::vector<NetError> &all, const auto &chosen)
        {
            std::string text = std::format("  {:<22}", label);
            std::vector<const NetError *> nets;
            for (const NetError &error : all)
                if (chosen(error))
                    nets.push_back(&error);
            text += std::format("{:>6}", nets.empty() ? "-" : percent(double(nets.size()) / double(all.size()), false));
            if (nets.empty())
                return text + "\n";
            std::vector<double> sizes(nets.size());
            for (std::size_t value = 0; value < 4; ++value)
            {
                double size = 0.0, sum = 0.0;
                for (std::size_t i = 0; i < nets.size(); ++i)
                {
                    const double off = nets[i]->off[value];
                    size += sizes[i] = std::abs(off);
                    sum += off;
                }
                const auto at = sizes.begin() + std::ptrdiff_t(std::ceil(0.95 * double(sizes.size()))) - 1;
                std::ranges::nth_element(sizes, at);
                text += std::format("  {:>6}{:>7}{:>7}", percent(size / double(nets.size()), false), percent(sum / double(nets.size()), true), percent(*at, false));
            }
            return text + (nets.size() < 10 ? "  few nets\n" : "\n");
        }

        std::string section(const RouteFit &fit, const RoutedNets &design, bool with_factors)
        {
            std::vector<NetError> nets;
            for (const RoutedNet &net : design.nets)
                if (counts(design, net))
                    nets.push_back(error_of(design, net, with_factors ? fit.factors : PartFactors{}));
            std::string text = std::format("{}\n  {:<22}{:>6}  {:<20}  {:<20}  {:<20}  {:<20}\n  {:<22}{:>6}", with_factors ? "With route factors:" : "Without route factors:", "", "", "  Capacitance",
                                           "  Ground", "  Coupling", "  Resistance", "", "Nets");
            for (int i = 0; i < 4; ++i)
                text += std::format("  {:>6}{:>7}{:>7}", "size", "mean", "95%");
            text += "\n";
            const auto is_long = [](const NetError &net) { return net.tracks >= kLongTracks; };
            text += line(std::format("{:g} tracks or more", kLongTracks), nets, is_long);
            constexpr std::array kClasses{kLeastTracks, kLongTracks, 500.0, 1500.0};
            for (std::size_t i = 0; i < kClasses.size(); ++i)
            {
                const double from = kClasses[i];
                const bool last = i + 1 == kClasses.size();
                text += line(last ? std::format("{:g} or more", from) : std::format("{:g} to {:g}", from, kClasses[i + 1]), nets,
                             [&](const NetError &net) { return net.tracks >= from && (last || net.tracks < kClasses[i + 1]); });
            }
            for (std::size_t i = 0; i < design.wire_layers.size(); ++i)
                text += line(std::format("{:g} or more, layer {}", kLongTracks, i + 1), nets, [&](const NetError &net) { return is_long(net) && net.layer == design.wire_layers[i]; });
            return text;
        }

        // Which factors are far from 1, without saying what they are.
        std::string far_factors(const RouteFit &fit)
        {
            const RoutedNets &design = fit.designs.front().nets;
            const std::uint32_t lowest = design.wire_layers.front();
            std::string text;
            for (std::size_t part = 0; part < fit.factors.size(); ++part)
            {
                // The vias between layers 1 and 2 are via 1. What is below the
                // first layer has numbers from 0 down.
                const bool layer = part < design.layers.size();
                const std::ptrdiff_t number = std::ptrdiff_t(layer ? part : part - design.layers.size()) - lowest + 1;
                const RouteFactors &factors = fit.factors[part];
                for (const auto &[what, factor] : {std::pair{"resistance", factors.resistance}, {"ground capacitance", factors.ground_capacitance},
                                                   {"coupling capacitance", factors.coupling_capacitance}})
                    if (factor < kLowFactor || factor > kHighFactor)
                        text += std::format("  {} {}'s {}: {}\n", layer ? "layer" : "via", number, what, factor < kLowFactor ? std::format("below {:g}", kLowFactor) : std::format("above {:g}", kHighFactor));
            }
            return text.empty() ? std::format("Every route factor is from {:g} to {:g}.\n", kLowFactor, kHighFactor)
                                : std::format("Route factors that aren't from {:g} to {:g}, so that wires may be on the wrong layers:\n{}", kLowFactor, kHighFactor, text);
        }
    }

    std::string error_report(const RouteFit &fit)
    {
        const RoutedNets &first = fit.designs.front().nets;
        const auto track_layer = std::ranges::lower_bound(first.wire_layers, first.track_layer) - first.wire_layers.begin() + 1;
        std::string text = std::format("rcx error report: estimates {}\n"
                                       "\n"
                                       "How far each net's estimate is from what the extractor found on its finished route, in %.\n"
                                       "  size   how large the error is, on average\n"
                                       "  mean   the average error: above 0 if the estimate has too much\n"
                                       "  95%    95 of 100 nets are no further off than this\n"
                                       "The errors in ground and coupling capacitance are shares of a net's whole capacitance.\n"
                                       "Layer 1 is the lowest that signals use. Lengths are in tracks of {}. Nets under {:g} tracks are left out,\n"
                                       "and Nets is the share of the rest. A net is on the layer that most of its capacitance is on.\n"
                                       "\n",
                                       first.from_routes ? "from global routes" : "before routing", track_layer == 1 ? "it" : std::format("layer {}", track_layer),
                                       kLeastTracks);
        text += far_factors(fit);
        for (std::size_t i = 0; i < fit.designs.size(); ++i)
        {
            const RoutedNets &design = fit.designs[i].nets;
            const double all = double(std::max<std::size_t>(design.nets.size() + design.unplaced + design.not_extracted + design.unrouted, 1));
            text += std::format("\nDesign {}, {}: {}, {}% of them without RC from the extractor{} and {}% with a cell that isn't placed\n", i + 1,
                                fit.designs[i].fitted ? "which the route factors are fitted to" : "kept out of the fit", roughly(std::size_t(all)),
                                percent(double(design.not_extracted) / all, false),
                                design.from_routes ? std::format(", {}% without a global route", percent(double(design.unrouted) / all, false)) : std::string{},
                                percent(double(design.unplaced) / all, false));
            text += section(fit, design, false) + section(fit, design, true);
        }
        return text;
    }

    std::string error_report(const TestLayoutModel &made, double limit)
    {
        std::vector<std::string> names;
        for (std::size_t i = 0; i < made.model.layers.size(); ++i)
            names.push_back(std::format("layer {}", i + 1));
        std::string text = "rcx error report: a test layout's checks\n"
                           "\n"
                           "How far the model is from what the extractor found, in %. Layer 1 is the lowest that was measured.\n";
        std::size_t beyond = 0;
        const std::vector<ModelCorner> corners = made.model.corners.empty() ? std::vector{ModelCorner{}} : made.model.corners;
        for (std::size_t i = 0; i < corners.size(); ++i)
            text += std::format("\nCorner {}\n{}", i + 1, table(made, &corners[i].name, names, limit, beyond));
        return text + marked(beyond, limit) + raised(made.below_zero);
    }

    std::string check_table(const TestLayoutModel &made, double limit)
    {
        std::vector<std::string> names;
        for (const ModelLayer &layer : made.model.layers)
            names.push_back(layer.name);
        std::size_t beyond = 0;
        const std::string rows = table(made, nullptr, names, limit, beyond);
        return std::format("How far the model is from what was extracted, in %{}:\n{}{}{}", made.model.corners.size() > 1 ? ", at the worst corner" : "", rows,
                           marked(beyond, limit), raised(made.below_zero));
    }
}
