#include "rcx/route_factors.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <set>
#include <string_view>
#include <utility>

namespace rcx
{
    namespace
    {
        // Pulls each factor towards 1, which steadies those of layers that are
        // mostly used together.
        constexpr double kPull = 0.001;
        // The size that a net's error is divided by is its estimate, which
        // changes with the factors. It settles in a few rounds.
        constexpr int kRounds = 8;
        constexpr double kLeastShare = 0.3; // of what was extracted

        // A least squares fit of factors, a net at a time.
        class LeastSquares
        {
        public:
            explicit LeastSquares(std::size_t parts) : parts_(parts), products_(parts * parts), right_(parts) {}

            // One net: what each part gives, what they should add up to, and how
            // much the square of the difference counts.
            void add(const RoutedNet &net, double NetRc::*value, double weight)
            {
                for (const auto &[i, a] : net.parts)
                {
                    right_[i] += weight * a.*value * net.extracted.*value;
                    for (const auto &[j, b] : net.parts)
                        products_[i * parts_ + j] += weight * a.*value * b.*value;
                }
                ++nets_;
            }

            // The best factors that are no smaller than `least`: each in turn
            // with the others held, until none changes. With the pull towards 1
            // there is a single best set, which this always comes to.
            std::vector<double> solve(double least) const
            {
                const double pull = kPull * double(nets_);
                std::vector<double> factors(parts_, 1.0);
                for (int sweep = 0; sweep < 100'000; ++sweep)
                {
                    double most = 0.0;
                    for (std::size_t i = 0; i < parts_; ++i)
                    {
                        double left = right_[i] + pull;
                        for (std::size_t j = 0; j < parts_; ++j)
                            if (j != i)
                                left -= products_[i * parts_ + j] * factors[j];
                        const double better = std::max(left / (products_[i * parts_ + i] + pull), least);
                        most = std::max(most, std::abs(better - std::exchange(factors[i], better)));
                    }
                    if (most < 1e-9)
                        break;
                }
                return factors;
            }

        private:
            std::size_t parts_, nets_ = 0;
            std::vector<double> products_, right_;
        };

        // Four digits: a fit isn't any better than that.
        double rounded(double factor) { return std::round(factor * 1e4) / 1e4; }

        std::expected<RoutedNets, std::string> read_file(const std::string &path)
        {
            std::ifstream file(path);
            if (!file)
                return std::unexpected(std::format("can't read {}", path));
            return read_routed_nets(file).transform_error([&](const std::string &error) { return std::format("{}: {}", path, error); });
        }

        // The headings in a model's notes, whose lines after them are indented.
        struct Headings
        {
            std::string_view fitted, checked;
        };
        constexpr Headings kTree{"Route factors, from finished designs:", "Kept out of the fits, for checking:"},
            kGlobalRoute{"Route factors for global routes, from finished designs:", "Kept out of the fits for global routes, for checking:"};

        // Puts the designs in the place of any from an earlier fit for this wiring.
        void take_note(std::vector<std::string> &notes, const std::vector<FinishedDesign> &designs, Wiring wiring)
        {
            const Headings &headings = wiring == Wiring::TREE ? kTree : kGlobalRoute;
            for (auto at = notes.begin(); at != notes.end();)
            {
                if (*at != headings.fitted && *at != headings.checked)
                {
                    ++at;
                    continue;
                }
                const auto end = std::find_if(at + 1, notes.end(), [](const std::string &note) { return !note.starts_with("  "); });
                at = notes.erase(at, end);
            }
            std::size_t widest_name = 0, widest_path = 0;
            for (const FinishedDesign &design : designs)
            {
                widest_name = std::max(widest_name, design.nets.design.size());
                for (const RcSource &source : design.nets.sources)
                    widest_path = std::max(widest_path, source.path.size());
            }
            for (const bool fitted : {true, false})
            {
                if (!std::ranges::contains(designs, fitted, &FinishedDesign::fitted))
                    continue;
                notes.emplace_back(fitted ? headings.fitted : headings.checked);
                std::set<std::string> programs, routers;
                for (const FinishedDesign &design : designs)
                {
                    if (design.fitted != fitted)
                        continue;
                    for (const RcSource &source : design.nets.sources)
                        notes.push_back(source.sum.empty() ? std::format("  {:<{}}  {}", design.nets.design, widest_name, source.path)
                                                           : std::format("  {:<{}}  {:<{}}  {}  sha256 {}", design.nets.design, widest_name, source.path, widest_path,
                                                                         source.changed, source.sum));
                    programs.insert(design.nets.programs.begin(), design.nets.programs.end());
                    routers.insert(design.nets.routers.begin(), design.nets.routers.end());
                }
                for (const std::string &program : programs)
                    notes.push_back("  Extractor, as these files name it: " + program);
                routers.erase(""); // which didn't give its name
                for (const std::string &router : routers)
                    notes.push_back("  Global routes made by " + router);
                if (fitted && !designs.front().nets.options.empty())
                    notes.push_back("  For estimates with " + designs.front().nets.options);
            }
        }
    }

    bool counts(const RoutedNets &design, const RoutedNet &net)
    {
        const NetRc estimate = estimated(net, {});
        return net.length_um >= kLeastTracks * design.track_um && net.extracted.ohms > 0.0 && net.extracted.femtofarads() > 0.0 && estimate.ohms > 0.0 &&
               estimate.femtofarads() > 0.0;
    }

    NetRc estimated(const RoutedNet &net, const PartFactors &factors)
    {
        static const RouteFactors kNone;
        NetRc total;
        for (const auto &[part, rc] : net.parts)
        {
            const RouteFactors &by = part < factors.size() ? factors[part] : kNone;
            total.ohms += rc.ohms * by.resistance;
            total.ground_femtofarads += rc.ground_femtofarads * by.ground_capacitance;
            total.coupling_femtofarads += rc.coupling_femtofarads * by.coupling_capacitance;
        }
        return total;
    }

    std::expected<PartFactors, std::string> fit_route_factors(std::span<const RoutedNets *const> designs)
    {
        struct Counted
        {
            const RoutedNet *net;
            double weight;
        };
        std::vector<Counted> nets;
        for (const RoutedNets *design : designs)
            for (const RoutedNet &net : design->nets)
                if (counts(*design, net))
                    nets.push_back({.net = &net, .weight = std::min(net.length_um / (kLongTracks * design->track_um), 1.0)});
        if (nets.empty())
            return std::unexpected(std::format("no net to fit to is {:g} tracks long or more, with R and C from both the extractor and the estimate", kLeastTracks));

        const RoutedNets &first = *designs.front();
        PartFactors factors;
        for (const std::string &layer : first.layers)
            factors.push_back({.name = layer});
        for (const std::vector<std::string> &cuts : first.vias)
            factors.push_back({.name = cuts.empty() ? std::string{} : cuts.front()});

        // Ground and coupling are fitted apart, but the errors of both are
        // shares of the whole capacitance: then a net with hardly any coupling
        // has hardly any say in the coupling.
        const auto fit = [&](double NetRc::*value, double RouteFactors::*factor, double least, const std::vector<double> &sizes) {
            LeastSquares squares(factors.size());
            for (std::size_t i = 0; i < nets.size(); ++i)
                squares.add(*nets[i].net, value, nets[i].weight / (sizes[i] * sizes[i]));
            const std::vector<double> found = squares.solve(least);
            for (std::size_t part = 0; part < factors.size(); ++part)
                factors[part].*factor = found[part];
        };
        std::vector<double> ohms(nets.size()), femtofarads(nets.size());
        for (int round = 0; round < kRounds; ++round)
        {
            for (std::size_t i = 0; i < nets.size(); ++i)
            {
                const NetRc &extracted = nets[i].net->extracted;
                const NetRc now = round > 0 ? estimated(*nets[i].net, factors) : extracted;
                ohms[i] = std::max(now.ohms, kLeastShare * extracted.ohms);
                femtofarads[i] = std::max(now.femtofarads(), kLeastShare * extracted.femtofarads());
            }
            // A resistance can't be 0.
            fit(&NetRc::ohms, &RouteFactors::resistance, 0.1, ohms);
            fit(&NetRc::ground_femtofarads, &RouteFactors::ground_capacitance, 0.0, femtofarads);
            fit(&NetRc::coupling_femtofarads, &RouteFactors::coupling_capacitance, 0.0, femtofarads);
        }
        for (RouteFactors &each : factors)
        {
            each.resistance = rounded(each.resistance);
            each.ground_capacitance = rounded(each.ground_capacitance);
            each.coupling_capacitance = rounded(each.coupling_capacitance);
        }
        return factors;
    }

    std::expected<RouteFit, std::string> fit_route_factors(Model model, const std::vector<std::string> &fit, const std::vector<std::string> &check)
    {
        if (fit.empty())
            return std::unexpected("needs one finished design or more to fit to");
        std::set<std::string> sums{checksum(model, {})};
        for (const ModelCorner &corner : model.corners)
            sums.insert(checksum(model, corner.name));

        RouteFit made;
        std::set<std::string> paths;
        for (const auto *each : {&fit, &check})
            for (const std::string &path : *each)
            {
                if (!paths.insert(path).second)
                    return std::unexpected(std::format("{} is given twice", path));
                auto nets = read_file(path);
                if (!nets)
                    return std::unexpected(nets.error());
                if (!sums.contains(nets->model_sum))
                    return std::unexpected(std::format("{} was written with other values than model {} has now: write it again with rcx_write_routed_nets", path, model.name));
                if (!made.designs.empty())
                {
                    const FinishedDesign &first = made.designs.front();
                    if (nets->options != first.nets.options)
                    {
                        const auto shown = [](const std::string &options) { return options.empty() ? std::string{"no options"} : options; };
                        return std::unexpected(std::format("{} was written with {}, and {} with {}: factors are for one choice of layers", first.path,
                                                           shown(first.nets.options), path, shown(nets->options)));
                    }
                    if (nets->from_routes != first.nets.from_routes)
                        return std::unexpected(std::format("{} was written with global routes, and {} without: each has factors of its own", nets->from_routes ? path : first.path,
                                                           nets->from_routes ? first.path : path));
                    // Which layers a router used is up to the design.
                    if (nets->layers != first.nets.layers || nets->vias != first.nets.vias || nets->track_layer != first.nets.track_layer ||
                        nets->track_um != first.nets.track_um || (!nets->from_routes && nets->wire_layers != first.nets.wire_layers))
                        return std::unexpected(std::format("{} and {} are for different technologies: their layers aren't the same", first.path, path));
                }
                made.designs.push_back({.path = path, .nets = std::move(*nets), .fitted = each == &fit});
            }

        std::set<std::uint32_t> wire_layers;
        for (const FinishedDesign &design : made.designs)
            wire_layers.insert(design.nets.wire_layers.begin(), design.nets.wire_layers.end());
        for (FinishedDesign &design : made.designs)
            design.nets.wire_layers.assign(wire_layers.begin(), wire_layers.end());

        std::vector<const RoutedNets *> fitted;
        for (const FinishedDesign &design : made.designs)
            if (design.fitted)
                fitted.push_back(&design.nets);
        auto factors = fit_route_factors(fitted);
        if (!factors)
            return std::unexpected(factors.error());
        made.factors = std::move(*factors);

        const RoutedNets &first = made.designs.front().nets;
        std::vector<bool> used(first.part_count());
        for (const RoutedNets *design : fitted)
            for (const RoutedNet &net : design->nets)
                for (const auto &[part, rc] : net.parts)
                    used[part] = true;
        made.wiring = first.from_routes ? Wiring::GLOBAL_ROUTE : Wiring::TREE;
        model.factors(made.wiring).clear();
        for (std::size_t part = 0; part < used.size(); ++part)
        {
            if (!used[part])
                continue;
            const bool layer = part < first.layers.size();
            for (const std::string &name : layer ? std::vector{first.layers[part]} : first.vias[part - first.layers.size()])
            {
                // A via above the wires' layers may not be in it.
                if (!std::ranges::contains(model.layers, name, &ModelLayer::name) && !std::ranges::contains(model.vias, name, &ModelVia::name))
                    continue;
                RouteFactors factors = made.factors[part];
                factors.name = name;
                if (const auto added = add_route_factors(model, factors, made.wiring); !added)
                    return std::unexpected(added.error());
            }
        }
        take_note(model.notes, made.designs, made.wiring);
        made.model = std::move(model);
        return made;
    }
}
