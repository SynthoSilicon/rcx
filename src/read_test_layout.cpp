#include "rcx/read_test_layout.hpp"

#include "source_file.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace rcx
{
    namespace
    {
        // A net of the test layout: a measured one or one around it, by index of
        // the wires and then the chains.
        struct Owner
        {
            std::size_t measured = 0;
            double Capacitance::*part = nullptr; // null: the measured one itself
        };
        constexpr std::array<std::pair<const char *, double Capacitance::*>, 6> kAround{{{"_left", &Capacitance::beside},
                                                                                         {"_right", &Capacitance::beside},
                                                                                         {"_left2", &Capacitance::beside},
                                                                                         {"_right2", &Capacitance::beside},
                                                                                         {"_above", &Capacitance::over},
                                                                                         {"_below", &Capacitance::under}}};

        // A capacitance between two nets, as the measured one sees it. SPEF
        // may give it on either net or on both.
        struct Coupling
        {
            std::uint32_t node = 0;
            le::NetParasiticsId other;
            std::uint32_t other_node = 0;
            double farads = 0.0;
        };

        // Takes every node of a network but two out, one at a time: a star of
        // conductances is the same as one between each two of its ends. Nothing
        // if the two aren't joined.
        std::optional<double> resistance_between(const le::NetParasiticsData &net, std::uint32_t from, std::uint32_t to)
        {
            std::vector<std::map<std::uint32_t, double>> joined(std::size_t(std::max(net.node_count, 0)));
            const auto join = [&](std::uint32_t a, std::uint32_t b, double siemens) {
                joined[a][b] += siemens;
                joined[b][a] += siemens;
            };
            constexpr double kLeastOhms = 1e-6; // some write a short as 0
            for (std::size_t i = 0; i < net.res_ohms.size(); ++i)
                if (net.res_a[i] != net.res_b[i])
                    join(net.res_a[i], net.res_b[i], 1.0 / std::max(net.res_ohms[i], kLeastOhms));
            std::vector<std::uint32_t> left; // those with the fewest neighbours last
            for (std::uint32_t node = 0; node < joined.size(); ++node)
                if (node != from && node != to && !joined[node].empty())
                    left.push_back(node);
            const auto count = [&](std::uint32_t node) { return joined[node].size(); };
            while (!left.empty())
            {
                // The ends and middles of lines first, which add no more
                // neighbours to others.
                auto next = std::ranges::find_if(left.rbegin(), left.rend(), [&](std::uint32_t node) { return count(node) <= 2; });
                const auto at = next != left.rend() ? std::prev(next.base()) : std::ranges::min_element(left, {}, count);
                const std::uint32_t node = *at;
                left.erase(at);
                const std::map<std::uint32_t, double> star = std::exchange(joined[node], {});
                double sum = 0.0;
                for (const auto &[end, siemens] : star)
                {
                    joined[end].erase(node);
                    sum += siemens;
                }
                for (auto a = star.begin(); a != star.end(); ++a)
                    for (auto b = std::next(a); b != star.end(); ++b)
                        join(a->first, b->first, a->second * b->second / sum);
            }
            const auto found = joined[from].find(to);
            return found == joined[from].end() ? std::nullopt : std::optional(1.0 / found->second);
        }

        // A net's own values in SI units, but its couplings in `extracted`'s.
        std::expected<double, std::string> pin_to_pin(const le::NetParasiticsData &net)
        {
            if (net.res_ohms.size() == 0 && net.r)
                return std::unexpected("is reduced to a pi model: extract it without reduction");
            if (net.node_ports.size() != 2)
                return std::unexpected(std::format("has {} of its two pins", net.node_ports.size()));
            const std::optional<double> ohms = resistance_between(net, net.node_port_index[0], net.node_port_index[1]);
            if (!ohms)
                return std::unexpected("has no resistance from one pin to the other");
            return *ohms;
        }

        // To six digits, which is as many as SPEF files have: the rest would
        // only make a model harder to read.
        double rounded(double value)
        {
            const double unit = value == 0.0 || !std::isfinite(value) ? 1.0 : std::pow(10.0, 5.0 - std::floor(std::log10(std::abs(value))));
            return std::round(value * unit) / unit;
        }

        // Everything about a wire but its name, its length and what it checks.
        auto surroundings(const TestWire &wire)
        {
            return std::tuple(wire.layer, wire.width_um, wire.gaps_um, wire.next_gap_um, wire.beside_width_um, wire.covers, wire.dense);
        }
        using Surroundings = decltype(surroundings(TestWire{}));

        std::string check_name(const TestWire &wire)
        {
            const bool alone = wire.gaps_um[0] == CapacitanceTable::kNone;
            if (wire.check == "beside_width")
                return std::format("{} x{:g}", wire.check, std::round(10.0 * wire.beside_width_um / wire.width_um) / 10.0);
            if (wire.check == "other_gap")
                return wire.gaps_um[1] == CapacitanceTable::kNone ? "other_gap none" : "other_gap 3 tracks";
            if (wire.check == "share")
                return alone ? "share, alone" : "share";
            if (wire.check == "share_2")
                return std::ranges::contains(wire.covers, 1.0) ? "share_2, solid" : "share_2";
            return wire.check;
        }

        // The rows that a table needs and the layout has no wires for, from the
        // nearest that it has: a layer that hides the ones beyond it has only
        // one value for those, and lines on them are as good as solid metal.
        void fill_hidden(CapacitanceTable &table)
        {
            using Row = CapacitanceTable::Row;
            const auto fill = [&](double Row::*next, std::optional<double> Row::*second) {
                std::vector<double> all;
                std::map<double, std::vector<double>> measured; // of the second, by the next
                for (const Row &row : table.rows)
                    if (row.*second)
                    {
                        all.push_back(*(row.*second));
                        measured[row.*next].push_back(*(row.*second));
                    }
                std::ranges::sort(all);
                all.erase(std::ranges::unique(all).begin(), all.end());
                if (!all.empty() && all.back() > 0.0 && all.back() < 1.0)
                    all.push_back(1.0);
                std::vector<Row> more;
                for (const auto &[share, there] : measured)
                    for (const double value : all)
                    {
                        if (std::ranges::contains(there, value))
                            continue;
                        const double nearest = *std::ranges::min_element(there, {}, [&](double each) { return std::abs(each - value); });
                        for (Row row : table.rows)
                            if (row.*next == share && row.*second == nearest)
                            {
                                row.*second = value;
                                more.push_back(row);
                            }
                    }
                table.rows.insert(table.rows.end(), more.begin(), more.end());
            };
            fill(&Row::above, &Row::above_2);
            fill(&Row::below, &Row::below_2);
        }

        struct Part
        {
            double Capacitance::*femtofarads;
            const char *to;
        };
        constexpr std::array kParts{Part{&Capacitance::ground, "to ground"}, Part{&Capacitance::beside, "to the wires beside it"},
                                    Part{&Capacitance::over, "to the lines above it"}, Part{&Capacitance::under, "to the lines below it"}};

        // How far below 0 a part may come out, as a share of the whole: by
        // rounding in the SPEF, which isn't worth a word, and at most.
        constexpr double kRounding = 0.01, kMostBelowZero = 0.05;
    }

    std::expected<ExtractedLayout, std::string> read_extracted(const TestList &list, const std::string &spef_path)
    {
        // The names are found in a session of its own, which has the layout's
        // nets and nothing else.
        le::Session session;
        le::WriteView view = session.write();
        std::unordered_map<le::NetId, Owner> owners;
        std::vector<le::NetId> measured;
        const auto made = [&]() -> std::expected<void, std::string> {
            const auto library = view.create_library({.name = "tiles"});
            if (!library)
                return std::unexpected(library.error());
            const auto design = view.create_design({.library = *library, .name = "tiles"});
            if (!design)
                return std::unexpected(design.error());
            const auto schematic = view.create_schematic({.design = *design});
            if (!schematic)
                return std::unexpected(schematic.error());
            const auto add = [&](const std::string &name, const Owner &owner) -> std::expected<le::NetId, std::string> {
                const auto net = view.create_net({.schematic = *schematic, .name = name});
                if (!net)
                    return std::unexpected(net.error());
                for (const char *end : {"_a", "_b"})
                    if (const auto port = view.create_port({.schematic = *schematic, .name = name + end, .direction = le::SignalDirection::INOUT, .net = *net}); !port)
                        return std::unexpected(port.error());
                owners.emplace(*net, owner);
                return *net;
            };
            const auto add_measured = [&](const std::string &name) {
                return add(name, {.measured = measured.size()}).transform([&](le::NetId net) { measured.push_back(net); });
            };
            for (const TestWire &wire : list.wires)
            {
                if (const auto added = add_measured(wire.net); !added)
                    return added;
                for (const auto &[ending, part] : kAround)
                    if (const auto added = add(wire.net + ending, {.measured = measured.size() - 1, .part = part}); !added)
                        return std::unexpected(added.error());
            }
            for (const TestChain &chain : list.chains)
                if (const auto added = add_measured(chain.net); !added)
                    return added;
            view.set_current_schematic(*schematic);
            return {};
        }();
        if (!made)
            return std::unexpected("the list's nets can't be made: " + made.error());
        const auto report = view.read_spef(spef_path, {.corner = "extracted"});
        if (!report)
            return std::unexpected(report.error());

        const le::Root &root = view.root();
        std::vector<le::NetParasiticsId> networks(measured.size());
        std::vector<std::vector<Coupling>> couplings(measured.size());
        const auto owner_of = [&](le::NetParasiticsId id) -> const Owner * {
            const le::NetParasiticsData *net = root.get_net_parasitics(id);
            const auto owner = net ? owners.find(net->net.id) : owners.end();
            return owner == owners.end() ? nullptr : &owner->second;
        };
        for (const le::NetParasiticsId id : root.get_rc_corner_net_parasitics(report->corner))
        {
            const le::NetParasiticsData &net = *root.get_net_parasitics(id);
            const Owner *own = owner_of(id);
            if (own && !own->part)
                networks[own->measured] = id;
            for (std::size_t i = 0; i < net.cc_farads.size(); ++i)
            {
                const le::NetParasiticsId other_id = net.cc_other[i];
                if (other_id == id)
                    continue;
                if (own && !own->part)
                    couplings[own->measured].push_back({net.cc_node[i], other_id, net.cc_other_node[i], net.cc_farads[i]});
                if (const Owner *other = owner_of(other_id); other && !other->part)
                    couplings[other->measured].push_back({net.cc_other_node[i], id, net.cc_node[i], net.cc_farads[i]});
            }
        }

        const auto name = [&](std::size_t i) { return i < list.wires.size() ? list.wires[i].net : list.chains[i - list.wires.size()].net; };
        if (const auto missing = std::ranges::count_if(networks, [](le::NetParasiticsId id) { return !id.valid(); }))
            return std::unexpected(std::format("{} has no RC for {} of the test layout's {} measured nets, such as {}", spef_path, missing, networks.size(),
                                               name(std::size_t(std::ranges::find_if(networks, [](le::NetParasiticsId id) { return !id.valid(); }) - networks.begin()))));
        ExtractedLayout found;
        for (std::size_t i = 0; i < networks.size(); ++i)
        {
            const le::NetParasiticsData &net = *root.get_net_parasitics(networks[i]);
            const auto ohms = pin_to_pin(net);
            if (!ohms)
                return std::unexpected(std::format("in {}, {} {}", spef_path, name(i), ohms.error()));
            Extracted extracted{.ohms = *ohms};
            for (const double farads : net.cap_farads)
                extracted.femtofarads.ground += farads * 1e15;
            const auto key = [](const Coupling &coupling) { return std::tuple(coupling.node, coupling.other, coupling.other_node); };
            std::ranges::sort(couplings[i], {}, key);
            couplings[i].erase(std::ranges::unique(couplings[i], {}, key).begin(), couplings[i].end());
            for (const Coupling &coupling : couplings[i])
            {
                const Owner *other = owner_of(coupling.other);
                const bool its_own = other && other->part && other->measured == i;
                extracted.femtofarads.*(its_own ? other->part : &Capacitance::ground) += coupling.farads * 1e15;
            }
            (i < list.wires.size() ? found.wires : found.chains).push_back(extracted);
        }
        return found;
    }

    std::expected<ExtractedValues, std::string> values_of(const TestList &list, const ExtractedLayout &extracted, const std::string &corner)
    {
        // Wires that differ only in length, by what they check. Each has its
        // shortest and its longest.
        struct Group
        {
            std::size_t shorter = 0, longer = 0;
        };
        std::map<std::pair<std::string, Surroundings>, Group> groups;
        std::vector<std::string> layers;       // in the list's order
        std::map<std::string, double> usual;   // each layer's own width: that of the wires beside the others
        for (std::size_t i = 0; i < list.wires.size(); ++i)
        {
            const TestWire &wire = list.wires[i];
            if (!std::ranges::contains(layers, wire.layer))
                layers.push_back(wire.layer);
            if (wire.check.empty() && wire.beside_width_um > 0.0)
                usual.try_emplace(wire.layer, wire.beside_width_um);
            Group &group = groups.try_emplace({wire.check, surroundings(wire)}, Group{i, i}).first->second;
            if (wire.length_um < list.wires[group.shorter].length_um)
                group.shorter = i;
            if (wire.length_um > list.wires[group.longer].length_um)
                group.longer = i;
        }
        const auto length = [&](std::size_t i) { return list.wires[i].length_um; };
        // What a micron has: the ends are the same in both.
        const auto per_micron = [&](const Group &group) -> std::expected<Extracted, std::string> {
            const double more = length(group.longer) - length(group.shorter);
            const Extracted &a = extracted.wires[group.shorter], &b = extracted.wires[group.longer];
            const std::string &name = list.wires[group.shorter].net;
            if (!(more > 0.0))
                return std::unexpected(std::format("the list has no other length of {}", name));
            Extracted each{.ohms = rounded((b.ohms - a.ohms) / more)};
            for (const Part &part : kParts)
                each.femtofarads.*part.femtofarads = rounded((b.femtofarads.*part.femtofarads - a.femtofarads.*part.femtofarads) / more);
            if (!(each.femtofarads.total() > 0.0))
                return std::unexpected(std::format("{} has no more capacitance than {}, which is shorter", list.wires[group.longer].net, name));
            if (!(each.ohms > 0.0))
                return std::unexpected(std::format("{} has no more resistance than {}, which is shorter", list.wires[group.longer].net, name));
            return each;
        };

        ExtractedValues found;
        // A table has nothing below 0. The whole is right even so, and stays as
        // it is.
        const auto raise = [&](const Group &group, Capacitance &femtofarads) -> std::expected<void, std::string> {
            const double total = femtofarads.total();
            for (const Part &part : kParts)
            {
                double &value = femtofarads.*part.femtofarads;
                if (value >= 0.0)
                    continue;
                const double below = -value / total;
                if (below > kMostBelowZero)
                    return std::unexpected(std::format("{} has less capacitance {} than {}, which is shorter", list.wires[group.longer].net, part.to,
                                                       list.wires[group.shorter].net));
                value = 0.0;
                if (below > kRounding)
                {
                    ++found.below_zero.count;
                    found.below_zero.most = std::max(found.below_zero.most, below);
                }
            }
            if (const double now = femtofarads.total(); now > total)
                for (const Part &part : kParts)
                    femtofarads.*part.femtofarads = rounded(femtofarads.*part.femtofarads * total / now);
            return {};
        };
        bool coupled = false;
        for (const std::string &name : layers)
        {
            const auto width = usual.find(name);
            if (width == usual.end())
                return std::unexpected(std::format("the list has no wires on layer {} with others beside them", name));
            ModelLayer layer{.name = name, .width_um = width->second, .table = CapacitanceTable{}};
            std::vector<double> ohms;
            for (const auto &[key, group] : groups)
            {
                const TestWire &wire = list.wires[group.shorter];
                if (!wire.check.empty() || wire.layer != name || wire.width_um != layer.width_um)
                    continue;
                auto each = per_micron(group);
                if (!each)
                    return std::unexpected(each.error());
                if (const auto raised = raise(group, each->femtofarads); !raised)
                    return std::unexpected(raised.error());
                ohms.push_back(each->ohms);
                layer.table->rows.push_back({.gap_um = wire.gaps_um[0],
                                             .above = wire.covers[0].value_or(0.0),
                                             .below = wire.covers[1].value_or(0.0),
                                             .above_2 = wire.covers[2],
                                             .below_2 = wire.covers[3],
                                             .femtofarads = each->femtofarads});
                coupled |= each->femtofarads.beside > 0.0;
            }
            if (ohms.empty())
                return std::unexpected(std::format("the list has no wires on layer {} that are {:g} um wide, as those beside the others are", name, layer.width_um));
            for (const double each : ohms)
                layer.ohms += each / double(ohms.size());
            layer.ohms = rounded(layer.ohms);
            const auto [least, most] = std::ranges::minmax(ohms);
            const double over = layer.ohms / least - 1.0, under = layer.ohms / most - 1.0;
            fill_hidden(*layer.table);
            auto table = checked(std::move(*layer.table));
            if (!table)
                return std::unexpected(std::format("layer {}: {}", name, table.error()));
            layer.table = std::move(*table);

            const auto check = [&](const TestWire &wire, double femtofarads, double expected) {
                found.errors.push_back({.corner = corner, .layer = name, .check = check_name(wire), .error = expected / femtofarads - 1.0});
            };
            // In the list's order.
            for (std::size_t i = 0; i < list.wires.size(); ++i)
            {
                const TestWire &wire = list.wires[i];
                if (wire.layer != name || wire.check.empty())
                    continue;
                if (wire.check == "length")
                {
                    // Against the line through the two that the table has.
                    const auto same = groups.find({std::string{}, surroundings(wire)});
                    if (same == groups.end())
                        return std::unexpected(std::format("the list has no shorter wire like {}", wire.net));
                    const std::size_t shorter = same->second.shorter, longer = same->second.longer;
                    const double from = extracted.wires[shorter].femtofarads.total(), to = extracted.wires[longer].femtofarads.total();
                    if (!(extracted.wires[i].femtofarads.total() > 0.0))
                        return std::unexpected(std::format("{} has no capacitance", wire.net));
                    check(wire, extracted.wires[i].femtofarads.total(),
                          from + (to - from) * (wire.length_um - length(shorter)) / (length(longer) - length(shorter)));
                    continue;
                }
                const Group &group = groups.at({wire.check, surroundings(wire)});
                if (group.shorter != i)
                    continue;
                const auto each = per_micron(group);
                if (!each)
                    return std::unexpected(each.error());
                std::array<double, kCovers> covers;
                for (std::size_t cover = 0; cover < kCovers; ++cover)
                    covers[cover] = wire.covers[cover].value_or(0.0);
                double expected = 0.0;
                for (const double gap : wire.gaps_um)
                    expected += capacitance(*layer.table, gap, covers).total() / 2.0;
                check(wire, each->femtofarads.total(), expected);
            }
            found.errors.push_back({.corner = corner, .layer = name, .check = "resistance", .error = -under > over ? under : over});
            found.layers.push_back(std::move(layer));
        }
        if (!coupled)
            return std::unexpected("no wire has any coupling to those beside it: extract every net, with the coupling between nets kept");
        found.unused_wires = std::size_t(
            std::ranges::count_if(list.wires, [&](const TestWire &wire) { return wire.width_um != usual.at(wire.layer); }));

        // Two chains between the same two layers, with the same wire but for
        // rounding.
        std::map<std::string, std::pair<std::size_t, std::size_t>> pairs; // the fewest and the most vias, by cut layer
        std::vector<std::string> cuts;
        for (std::size_t i = 0; i < list.chains.size(); ++i)
        {
            const auto [pair, first] = pairs.try_emplace(list.chains[i].cut, i, i);
            if (first)
                cuts.push_back(list.chains[i].cut);
            if (list.chains[i].vias < list.chains[pair->second.first].vias)
                pair->second.first = i;
            if (list.chains[i].vias > list.chains[pair->second.second].vias)
                pair->second.second = i;
        }
        for (const std::string &cut : cuts)
        {
            const auto [few, many] = pairs.at(cut);
            const TestChain &a = list.chains[few], &b = list.chains[many];
            const int more = b.vias - a.vias;
            if (more == 0)
                return std::unexpected(std::format("the list has one kind of chain for {}: it takes two, with different numbers of vias", cut));
            double ohms = extracted.chains[many].ohms - extracted.chains[few].ohms;
            double femtofarads = extracted.chains[many].femtofarads.total() - extracted.chains[few].femtofarads.total();
            for (const auto &[layer_name, extra] : {std::pair{&a.lower, b.lower_um - a.lower_um}, {&a.upper, b.upper_um - a.upper_um}})
                if (const auto layer = std::ranges::find(found.layers, *layer_name, &ModelLayer::name); layer != found.layers.end())
                {
                    ohms -= extra * layer->ohms;
                    femtofarads -= extra * capacitance(*layer->table, CapacitanceTable::kNone, {}).total();
                }
            if (!(ohms > 0.0))
                return std::unexpected(std::format("chain {} has {} more vias than {}, but no more resistance", b.net, more, a.net));
            found.vias.push_back({.name = cut, .ohms = rounded(ohms / more), .femtofarads = rounded(std::max(femtofarads / more, 0.0))});
        }
        return found;
    }

    std::expected<TestLayoutModel, std::string> read_test_layout(const std::string &name, const std::string &list_path,
                                                                 const std::vector<Extraction> &extractions)
    {
        // What is wrong with these is said before any large file is read.
        if (extractions.empty())
            return std::unexpected("needs the SPEF of one corner or more");
        for (const Extraction &extraction : extractions)
        {
            if (extraction.corner.empty() && extractions.size() > 1)
                return std::unexpected(std::format("{} needs the name of its corner, as there are several", extraction.spef_path));
            if (std::ranges::count(extractions, extraction.corner, &Extraction::corner) > 1)
                return std::unexpected(std::format("corner {} is given twice", extraction.corner));
        }
        const auto list = [&]() -> std::expected<TestList, std::string> {
            std::ifstream file(list_path);
            if (!file)
                return std::unexpected(std::format("can't read {}", list_path));
            return read_list(file).transform_error([&](const std::string &error) { return std::format("{}: {}", list_path, error); });
        }();
        if (!list)
            return std::unexpected(list.error());

        TestLayoutModel made{.model = {.name = name}, .wires = list->wires.size(), .chains = list->chains.size()};
        Model &model = made.model;
        model.notes.push_back(std::format("Layers and vias, from the test layout {}:", list_path));
        std::size_t widest_corner = 0, widest_path = 0;
        for (const Extraction &extraction : extractions)
        {
            widest_corner = std::max(widest_corner, extraction.corner.size());
            widest_path = std::max(widest_path, extraction.spef_path.size());
        }
        std::vector<std::string> programs;
        for (const Extraction &extraction : extractions)
        {
            const bool first = &extraction == &extractions.front();
            const auto source = source_file(extraction.spef_path);
            if (!source)
                return std::unexpected(source.error());
            auto values = read_extracted(*list, extraction.spef_path).and_then([&](const ExtractedLayout &extracted) {
                return values_of(*list, extracted, extraction.corner).transform_error([&](const std::string &error) { return std::format("in {}, {}", extraction.spef_path, error); });
            });
            if (!values)
                return std::unexpected(values.error());
            made.unused_wires = values->unused_wires;
            made.errors.insert(made.errors.end(), values->errors.begin(), values->errors.end());
            made.below_zero.count += values->below_zero.count;
            made.below_zero.most = std::max(made.below_zero.most, values->below_zero.most);
            const auto failed = [&](const std::string &row, const std::string &error) {
                return std::unexpected(std::format("in {}, {}: {}", extraction.spef_path, row, error));
            };
            if (first)
            {
                for (ModelLayer &layer : values->layers)
                    if (const auto added = add_layer(model, layer); !added)
                        return failed(layer.name, added.error());
                for (ModelVia &via : values->vias)
                    if (const auto added = add_via(model, via); !added)
                        return failed(via.name, added.error());
                values->layers.clear();
                values->vias.clear();
            }
            if (!extraction.corner.empty())
                if (const auto added = add_corner(model, {.name = extraction.corner, .layers = std::move(values->layers), .vias = std::move(values->vias)}); !added)
                    return failed("corner " + extraction.corner, added.error());
            // A corner by itself may have no name.
            const std::string corner = widest_corner > 0 ? std::format("{:<{}}  ", extraction.corner, widest_corner) : std::string{};
            model.notes.push_back(std::format("  {}{:<{}}  {}  sha256 {}", corner, extraction.spef_path, widest_path, source->changed, source->sha256.substr(0, 16)));
            if (!source->program.empty() && !std::ranges::contains(programs, source->program))
                programs.push_back(source->program);
        }
        for (const std::string &program : programs)
            model.notes.push_back("Extractor, as these files name it: " + program);
        return made;
    }
}
