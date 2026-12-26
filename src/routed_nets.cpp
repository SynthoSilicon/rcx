#include "rcx/routed_nets.hpp"

#include "global_routes.hpp"
#include "net_parts.hpp"
#include "source_file.hpp"

#include <oneapi/tbb/blocked_range.h>
#include <oneapi/tbb/parallel_for.h>
#include <oneapi/tbb/task_arena.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <istream>
#include <iterator>
#include <numeric>
#include <optional>
#include <ostream>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace rcx
{
    namespace
    {
        constexpr std::string_view kFormat = "rcx_routed_nets 1";
        constexpr double kFemtofarad = 1e-15;

        template <class Each>
        void in_parallel(std::size_t count, const Each &each)
        {
            // Isolated: this thread has the session's lock, and must not start
            // another task that wants it.
            oneapi::tbb::this_task_arena::isolate([&] {
                oneapi::tbb::parallel_for(oneapi::tbb::blocked_range<std::size_t>(0, count, 64), [&](const auto &range) {
                    for (std::size_t i = range.begin(); i != range.end(); ++i)
                        each(i);
                });
            });
        }

        // What the corner's networks have in all. A coupling may be listed under
        // either of its nets or both, and counts once for each net.
        class Extracted
        {
        public:
            Extracted(const le::Root &root, le::RcCornerId corner, const std::vector<le::NetParasiticsId> &supplies)
            {
                for (const le::NetParasiticsId id : root.get_rc_corner_net_parasitics(corner))
                {
                    index_.emplace(id, nets_.size());
                    nets_.push_back({.id = id, .data = root.get_net_parasitics(id)});
                }
                for (const le::NetParasiticsId id : supplies)
                    nets_[index_.at(id)].supply = true;
                in_parallel(nets_.size(), [&](std::size_t i) { sort(nets_[i]); });
                in_parallel(nets_.size(), [&](std::size_t i) { add_up(i); });
                // One at a time, so that the sums are the same every time.
                for (std::size_t i = 0; i < nets_.size(); ++i)
                    for (const auto &[other, farads] : std::exchange(nets_[i].only_here, {}))
                        nets_[other].coupling(nets_[i].supply) += farads;
            }

            // Nothing for a net with no resistors: one that was reduced, or has
            // no R.
            std::optional<NetRc> of(le::NetParasiticsId id) const
            {
                const auto at = index_.find(id);
                if (at == index_.end() || nets_[at->second].data->res_ohms.size() == 0)
                    return std::nullopt;
                const Rc &total = nets_[at->second].total;
                return NetRc{.ohms = total.ohms, .ground_femtofarads = total.ground_farads / kFemtofarad, .coupling_femtofarads = total.coupling_farads / kFemtofarad};
            }

        private:
            struct Net
            {
                le::NetParasiticsId id;
                const le::NetParasiticsData *data = nullptr;
                bool supply = false;
                std::vector<std::uint32_t> by_key; // its couplings, in order of key()
                std::vector<std::pair<std::size_t, double>> only_here; // the other net, and how much
                Rc total;

                // A power or ground net doesn't switch.
                double &coupling(bool to_supply) { return to_supply ? total.ground_farads : total.coupling_farads; }
            };
            using Key = std::tuple<std::uint32_t, le::NetParasiticsId, std::uint32_t>;
            static Key key(const le::NetParasiticsData &net, std::size_t i) { return {net.cc_node[i], net.cc_other[i], net.cc_other_node[i]}; }

            static void sort(Net &net)
            {
                net.by_key.resize(net.data->cc_farads.size());
                std::iota(net.by_key.begin(), net.by_key.end(), 0U);
                std::ranges::sort(net.by_key, {}, [&](std::uint32_t i) { return key(*net.data, i); });
            }

            void add_up(std::size_t at)
            {
                Net &net = nets_[at];
                const le::NetParasiticsData &data = *net.data;
                for (const double ohms : data.res_ohms)
                    net.total.ohms += ohms;
                for (const double farads : data.cap_farads)
                    net.total.ground_farads += farads;
                for (std::size_t i = 0; i < data.cc_farads.size(); ++i)
                {
                    const auto other = index_.find(data.cc_other[i]);
                    if (other == index_.end())
                    {
                        net.total.coupling_farads += data.cc_farads[i];
                        continue;
                    }
                    if (other->second == at)
                        continue; // between two of its own nodes
                    const Net &neighbour = nets_[other->second];
                    net.coupling(neighbour.supply) += data.cc_farads[i];
                    const auto same = [&](std::uint32_t j) { return key(*neighbour.data, j); };
                    if (!std::ranges::binary_search(neighbour.by_key, Key{data.cc_other_node[i], net.id, data.cc_node[i]}, {}, same))
                        net.only_here.emplace_back(other->second, data.cc_farads[i]);
                }
            }

            std::unordered_map<le::NetParasiticsId, std::size_t> index_;
            std::vector<Net> nets_;
        };

        // The options that choose which layers wires go on, but for the defaults.
        std::string options_text(const Options &options)
        {
            std::string text;
            const auto add = [&](const std::string &flag, const std::string &value) { text += (text.empty() ? "-" : " -") + flag + " " + value; };
            if (!options.min_layer.empty())
                add("min_layer", options.min_layer);
            if (!options.max_layer.empty())
                add("max_layer", options.max_layer);
            if (options.pair_lengths_um != Options{}.pair_lengths_um)
            {
                std::string lengths;
                for (const double length : options.pair_lengths_um)
                    lengths += std::format("{}{}", lengths.empty() ? "" : " ", length);
                add("pair_lengths", "{" + lengths + "}");
            }
            return text;
        }

        // The files that the corner's networks were read from.
        std::expected<void, std::string> add_sources(RoutedNets &nets, const std::set<std::string> &sources)
        {
            for (const std::string &source : sources)
            {
                constexpr std::string_view kSpef = "spef:";
                if (!source.starts_with(kSpef))
                {
                    nets.sources.push_back({.path = source});
                    continue;
                }
                const std::string path = source.substr(kSpef.size());
                const auto file = source_file(path);
                if (!file)
                    return std::unexpected(std::format("the RC is from {}, to be named in the model's file: {}", path, file.error()));
                nets.sources.push_back({.path = path, .changed = file->changed, .sum = file->sha256.substr(0, 16)});
                if (!file->program.empty() && !std::ranges::contains(nets.programs, file->program))
                    nets.programs.push_back(file->program);
            }
            return {};
        }

        // One word, as a net's name and the layers' are.
        std::string word(const std::string &text)
        {
            std::string out;
            for (const char c : text)
                if (c == '%' || static_cast<unsigned char>(c) <= ' ')
                    out += std::format("%{:02x}", static_cast<unsigned char>(c));
                else
                    out += c;
            return out.empty() ? "%" : out;
        }
        std::string from_word(std::string_view text)
        {
            std::string out;
            for (std::size_t i = 0; i < text.size(); ++i)
            {
                unsigned value = 0;
                if (text[i] != '%')
                    out += text[i];
                else if (i + 2 < text.size() && std::from_chars(text.data() + i + 1, text.data() + i + 3, value, 16).ec == std::errc{})
                {
                    out += char(value);
                    i += 2;
                }
            }
            return out;
        }

        // Takes the next word off a line; empty at its end.
        std::string_view next(std::string_view &line)
        {
            const std::size_t from = std::min(line.find_first_not_of(' '), line.size()), to = std::min(line.find(' ', from), line.size());
            const std::string_view found = line.substr(from, to - from);
            line.remove_prefix(to);
            return found;
        }

        // Any finite number of 0 or more.
        template <class T>
        bool parse(std::string_view text, T &value)
        {
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            return error == std::errc{} && end == text.data() + text.size() && std::isfinite(double(value)) && value >= T(0);
        }

        bool parse(std::string_view &line, NetRc &rc)
        {
            return parse(next(line), rc.ohms) && parse(next(line), rc.ground_femtofarads) && parse(next(line), rc.coupling_femtofarads);
        }
    }

    std::expected<RoutedNets, std::string> routed_nets(le::ext::ExtensionContext &ctx, const Options &options)
    {
        std::optional<Model> model;
        {
            auto found = get_model(ctx, options.model);
            if (!found)
                return std::unexpected(found.error());
            model = std::move(*found);
        }
        // The factors are what the parts are for finding.
        model->route_factors.clear();
        model->global_route_factors.clear();
        Options chosen = options;

        const le::ext::ReadView view = ctx.read();
        const le::Root &root = view.root();
        const std::vector<le::RcCornerId> corners = root.get_rc_corner_ids();
        if (options.corner.empty() && corners.size() > 1)
            return std::unexpected("there are several RC corners: say which one has the extractor's R and C");
        const le::RcCornerId corner = options.corner.empty() && corners.size() == 1 ? corners.front() : root.get_rc_corner_by_name(options.corner);
        const le::RcCornerData *data = root.get_rc_corner(corner);
        if (!data)
            return std::unexpected(std::format("there is no RC corner{}: read the finished design's SPEF first", options.corner.empty() ? "" : " " + options.corner));
        const auto model_corner = choose_corner(*model, options, data->name);
        if (!model_corner)
            return std::unexpected(model_corner.error());
        chosen.model_corner = *model_corner;
        const auto design = design_parts(view, chosen, corner, model);
        if (!design)
            return std::unexpected(design.error());

        const Wires &wires = design->wires;
        RoutedNets found{.design = design->name, .model_sum = checksum(*model, *model_corner), .options = options_text(options)};
        for (const WireLayer &layer : wires.layers)
            found.layers.push_back(layer.name);
        found.vias = wires.via_cuts;
        for (std::uint32_t layer = 0; layer < wires.layers.size(); ++layer)
            if (wires.has_wires(layer))
                found.wire_layers.push_back(layer);
        found.track_layer = track_layer(wires);
        const WireLayer &lowest = wires.layers[found.track_layer];
        if (!(lowest.pitch_um > 0.0))
            return std::unexpected(std::format("layer {} has no PITCH in the LEF, which lengths are counted in", lowest.name));
        found.track_um = lowest.pitch_um;
        found.unplaced = design->unplaced;
        found.from_routes = design->from_routes;
        found.routers = design->routers;
        found.unrouted = design->unrouted;

        const Extracted extracted(root, corner, design->supplies);
        std::set<std::string> sources;
        for (const NetParts &net : design->nets)
        {
            const std::optional<NetRc> there = net.other.valid() ? extracted.of(net.other) : std::nullopt;
            if (!there)
            {
                ++found.not_extracted;
                continue;
            }
            const le::NetParasiticsData &data = *root.get_net_parasitics(net.other);
            sources.insert(data.source);
            sources.insert(data.part_sources.begin(), data.part_sources.end());
            RoutedNet &made = found.nets.emplace_back();
            made.name = net_name(root, net.net);
            made.length_um = double(net.length) / wires.dbu_per_um;
            made.extracted = *there;
            for (std::uint32_t i = 0; i < net.parts.size(); ++i)
                if (const Rc &part = net.parts[i]; part != Rc{})
                    made.parts.emplace_back(i, NetRc{.ohms = part.ohms,
                                                     .ground_femtofarads = part.ground_farads / kFemtofarad,
                                                     .coupling_femtofarads = part.coupling_farads / kFemtofarad});
        }
        if (found.nets.empty() && found.unplaced > 0 && found.not_extracted == 0)
            return std::unexpected("no net has all its cells placed: read the netlist and the DEF, and run link");
        if (found.nets.empty())
            return std::unexpected(std::format("no net has an extractor's R and C at RC corner {}: read the finished design's SPEF, extracted without reduction",
                                               data->name));
        // Its coupling would be taken for ground's, and the factors for coupling
        // would come out near 0.
        const auto coupled = [](const RoutedNet &net) { return net.extracted.coupling_femtofarads > 0.0; };
        const auto may_couple = [](const RoutedNet &net) { return std::ranges::any_of(net.parts, [](const auto &part) { return part.second.coupling_femtofarads > 0.0; }); };
        if (std::ranges::none_of(found.nets, coupled) && std::ranges::any_of(found.nets, may_couple))
            return std::unexpected(std::format("no net has any coupling to another at RC corner {}: extract the design with the coupling between nets kept", data->name));
        if (const auto added = add_sources(found, sources); !added)
            return std::unexpected(added.error());
        return found;
    }

    void write_routed_nets(const RoutedNets &nets, std::ostream &out)
    {
        std::string text = std::format("{}\n", kFormat);
        text += "# Nets of a finished design, for rcx_fit_route_factors: what an extractor found for each, and what rcx\n"
                "# estimates from the placement or from a global route, by layer. In ohm and fF, and lengths in microns.\n";
        const auto add = [&](const char *key, const std::string &value) { text += value.empty() ? std::string{} : std::format("{} {}\n", key, value); };
        add("design", word(nets.design));
        add("model_sum", nets.model_sum);
        add("options", nets.options);
        add("track", std::format("{}", nets.track_um));
        for (const std::string &layer : nets.layers)
            add("layer", word(layer));
        for (const std::vector<std::string> &cuts : nets.vias)
        {
            std::string names;
            for (const std::string &cut : cuts)
                names += (names.empty() ? "" : " ") + word(cut);
            text += "via " + names + "\n";
        }
        for (const std::uint32_t layer : nets.wire_layers)
            add("wires_on", word(nets.layers[layer]));
        // Without global routes the file is as it was before there were any.
        if (nets.track_layer != nets.wire_layers.front())
            add("track_layer", word(nets.layers[nets.track_layer]));
        if (nets.from_routes)
            add("without_global_route", std::to_string(nets.unrouted));
        for (const std::string &router : nets.routers)
            add("router", word(router));
        for (const RcSource &source : nets.sources)
            add("source", std::format("{} {} {}", word(source.path), word(source.changed), word(source.sum)));
        for (const std::string &program : nets.programs)
            add("program", word(program));
        add("unplaced", std::to_string(nets.unplaced));
        add("not_extracted", std::to_string(nets.not_extracted));
        text += "# name, length, the extracted R, ground C and coupling C, then the same of each layer: its number and three values\n"
                "nets\n";
        for (const RoutedNet &net : nets.nets)
        {
            const auto put = [&](const NetRc &rc) {
                std::format_to(std::back_inserter(text), " {:.6g} {:.6g} {:.6g}", rc.ohms, rc.ground_femtofarads, rc.coupling_femtofarads);
            };
            std::format_to(std::back_inserter(text), "{} {:.6g}", word(net.name), net.length_um);
            put(net.extracted);
            for (const auto &[part, rc] : net.parts)
            {
                std::format_to(std::back_inserter(text), " {}", part);
                put(rc);
            }
            text += '\n';
            if (text.size() > 1'000'000)
                out << std::exchange(text, {});
        }
        // So that a file that was cut short is an error.
        out << text << "end\n";
    }

    std::expected<RoutedNets, std::string> read_routed_nets(std::istream &in)
    {
        RoutedNets found;
        std::string text;
        std::size_t number = 1;
        const auto wrong = [&](const std::string &what) { return std::unexpected(std::format("line {}: {}", number, what)); };
        if (!std::getline(in, text) || text != kFormat)
            return wrong(std::format("isn't {}, as rcx_write_routed_nets writes it", kFormat));
        const auto read = [&] {
            ++number;
            return bool(std::getline(in, text));
        };
        bool nets = false, track_layer = false;
        while (!nets)
        {
            if (!read())
                return wrong("the file ends before its nets");
            if (text.starts_with('#'))
                continue;
            std::string_view line = text;
            const std::string_view key = next(line);
            if (key == "design")
                found.design = from_word(next(line));
            else if (key == "model_sum")
                found.model_sum = next(line);
            else if (key == "options")
                found.options = line.empty() ? line : line.substr(1);
            else if (key == "track")
            {
                if (!parse(next(line), found.track_um) || found.track_um <= 0.0)
                    return wrong("the track isn't a number above 0");
            }
            else if (key == "layer")
                found.layers.push_back(from_word(next(line)));
            else if (key == "via")
            {
                found.vias.emplace_back();
                for (std::string_view cut = next(line); !cut.empty(); cut = next(line))
                    found.vias.back().push_back(from_word(cut));
            }
            else if (key == "wires_on" || key == "track_layer")
            {
                const std::string name = from_word(next(line));
                const auto at = std::ranges::find(found.layers, name);
                if (at == found.layers.end())
                    return wrong(std::format("there is no layer {}", name));
                const auto layer = std::uint32_t(at - found.layers.begin());
                if (key == "wires_on")
                    found.wire_layers.push_back(layer);
                else
                    found.track_layer = layer;
                track_layer |= key == "track_layer";
            }
            else if (key == "router")
                found.routers.push_back(from_word(next(line)));
            else if (key == "source")
            {
                RcSource source;
                source.path = from_word(next(line));
                source.changed = from_word(next(line));
                source.sum = from_word(next(line));
                found.sources.push_back(std::move(source));
            }
            else if (key == "program")
                found.programs.push_back(from_word(next(line)));
            else if (key == "unplaced" || key == "not_extracted" || key == "without_global_route")
            {
                found.from_routes |= key == "without_global_route";
                if (!parse(next(line), key == "unplaced" ? found.unplaced : key == "not_extracted" ? found.not_extracted : found.unrouted))
                    return wrong(std::format("{} isn't a number", key));
            }
            else if (key == "nets")
                nets = true;
            else
                return wrong(std::format("{} isn't known", key));
        }
        if (found.model_sum.empty() || found.wire_layers.empty() || !(found.track_um > 0.0) || found.vias.size() + 1 != found.layers.size())
            return wrong("the start of the file isn't whole");
        if (!track_layer)
            found.track_layer = found.wire_layers.front();
        while (true)
        {
            if (!read())
                return wrong("the file was cut short: write it again");
            if (text == "end")
                return found;
            std::string_view line = text;
            RoutedNet net;
            net.name = from_word(next(line));
            if (!parse(next(line), net.length_um) || !parse(line, net.extracted))
                return wrong("a net has its name, its length and three values, numbers of 0 or more");
            for (std::string_view part = next(line); !part.empty(); part = next(line))
            {
                auto &[index, rc] = net.parts.emplace_back();
                if (!parse(part, index) || index >= found.part_count() || !parse(line, rc))
                    return wrong("a layer has its number and three values, numbers of 0 or more");
            }
            found.nets.push_back(std::move(net));
        }
    }
}
