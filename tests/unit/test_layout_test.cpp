// Test layouts: the DEF is read back, and what is drawn around each wire is
// measured from its shapes and compared with what the list says.

#include "chip.hpp"

#include "rcx/test_layout.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <tuple>
#include <unistd.h>

using namespace rcx;
using namespace rcx::test;

namespace
{
    constexpr double kNone = CapacitanceTable::kNone;

    void expect_error(const auto &result, const std::string &text)
    {
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().find(text), std::string::npos) << result.error();
    }

    // The Chip's layers on a 5 nm grid, with a via between each two.
    struct Process : Chip
    {
        std::filesystem::path directory = std::filesystem::temp_directory_path() / ("rcx_test_layout_" + std::to_string(getpid()));

        Process()
        {
            le::WriteView view = session.write("edit");
            ok(view.update_technology(technology, {.manufacturing_grid = 0.005}));
            for (int i = 1; i < 8; ++i)
                via(view, "VIA" + std::to_string(i), i);
        }
        ~Process()
        {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
        }

        // From M`lower` to the layer above.
        void via(le::WriteView &view, const std::string &name, int lower, bool is_default = true, std::size_t cuts = 1)
        {
            const le::ViaId id = ok(view.create_via({.technology = technology, .name = name, .is_default = is_default}));
            const le::Rect box{{-50, -50}, {50, 50}};
            const std::string below = std::to_string(lower), above = std::to_string(lower + 1);
            for (const auto &[layer, count] : {std::pair{"M" + below, std::size_t(1)}, {"V" + below, cuts}, {"M" + above, std::size_t(1)}})
                ok(view.create_via_layer({.via = id, .layer_name = layer, .rects = std::vector<le::Rect>(count, box)}));
        }

        // A rule for one layer.
        void rule(const std::string &name, const std::string &layer, std::optional<std::int64_t> width, std::optional<std::int64_t> spacing)
        {
            le::WriteView view = session.write("edit");
            le::NonDefaultRuleId id;
            for (const le::NonDefaultRuleId each : view.root().get_technology_non_default_rules(technology))
                if (view.root().get_non_default_rule(each)->name == name)
                    id = each;
            if (!view.root().get_non_default_rule(id))
                id = ok(view.create_non_default_rule({.technology = technology, .name = name}));
            ok(view.create_non_default_rule_layer({.non_default_rule = id, .layer_name = layer, .width = width, .spacing = spacing}));
        }

        void change(const std::string &layer, const le::LayerChanges &changes) { ok(session.write("edit").update_layer(layers.at(layer), changes)); }

        std::expected<TestLayout, std::string> make(const TestLayoutOptions &options = {}, const std::string &name = "tiles")
        {
            const le::ReadView view = session.read();
            return TestLayout::make(view.root(), technology, name, options);
        }
    };

    // What a DEF draws, by layer and by net.
    struct Drawn
    {
        struct Box
        {
            le::Rect rect;
            std::string net;
        };
        static constexpr std::int64_t kCell = 10000;
        using Cells = std::map<std::pair<std::int64_t, std::int64_t>, std::vector<Box>>;
        std::map<std::string, Cells> by_layer; // in every square cell it reaches
        std::map<std::string, std::vector<std::pair<std::string, le::Rect>>> by_net; // layer and box
        std::map<std::string, std::vector<std::string>> vias;
        std::map<std::string, std::vector<std::pair<std::string, le::Point>>> pins; // of each net
        le::Rect die;

        // Reads it into the process's own session.
        Drawn(Process &process, const TestLayout &layout, const std::string &name = "tiles")
        {
            std::filesystem::create_directories(process.directory);
            const std::string path = process.directory / (name + ".def");
            {
                std::ofstream file(path);
                layout.write_def(file);
            }
            le::WriteView view = process.session.write("read");
            ok(view.read_def(path, name));
            const le::Root &root = view.root();
            // The width that each net's rule gives its layers, from the text:
            // read_def gives its wires their layer's own.
            std::map<std::string, std::map<std::string, std::int64_t>> rules;
            std::map<std::string, std::string> rule_of;
            std::ifstream lines(path);
            for (std::string line; std::getline(lines, line);)
            {
                std::istringstream words(line);
                std::string word, first;
                words >> word >> first;
                for (std::string layer; words >> word;)
                    if (word == "LAYER")
                        words >> layer;
                    else if (word == "WIDTH")
                        words >> rules[first][layer];
                    else if (word == "NONDEFAULTRULE")
                        words >> rule_of[first];
            }
            le::LayoutId id;
            for (const le::LayoutId each : root.get_layout_ids())
                if (root.get_design(root.get_layout(each)->design)->name == name)
                    id = each;
            die = ok(view.shape_bbox({le::GeometryId(root.get_layout_diearea(id))}));
            for (const le::RouteId route : root.get_layout_routes(id))
            {
                const std::string &net = root.get_route(route)->name;
                by_net[net];
                for (const le::WireId wire_id : root.get_route_wires(route))
                {
                    const le::WireData &wire = *root.get_wire(wire_id);
                    const std::string &layer = root.get_layer(wire.layer)->name;
                    EXPECT_EQ(wire.is_special, net == "VSS");
                    for (const le::WireSegment &segment : wire.segments)
                    {
                        const std::int64_t width = rule_of.contains(net)  ? rules.at(rule_of.at(net)).at(layer)
                                                   : segment.width_index ? wire.widths[segment.width_index - 1]
                                                                         : *root.get_layer(wire.layer)->width;
                        le::Rect box{{segment.x, segment.y}, {segment.x, segment.y}};
                        (segment.vertical ? box.ur.y : box.ur.x) += segment.length;
                        const std::int64_t end = wire.is_special ? 0 : width / 2;
                        const le::Point more = segment.vertical ? le::Point{width / 2, end} : le::Point{end, width / 2};
                        box = {{std::min(box.ll.x, box.ur.x) - more.x, std::min(box.ll.y, box.ur.y) - more.y},
                               {std::max(box.ll.x, box.ur.x) + more.x, std::max(box.ll.y, box.ur.y) + more.y}};
                        by_net[net].emplace_back(layer, box);
                        Cells &cells = by_layer[layer];
                        for (std::int64_t x = box.ll.x / kCell; x <= box.ur.x / kCell; ++x)
                            for (std::int64_t y = box.ll.y / kCell; y <= box.ur.y / kCell; ++y)
                                cells[{x, y}].push_back({box, net});
                    }
                    for (const le::WireVia &via : wire.vias)
                        vias[net].push_back(root.get_via(via.via)->name);
                }
            }
            for (const le::PhysicalPortId port : root.get_layout_physical_ports(id))
            {
                const le::PhysicalPortData &data = *root.get_physical_port(port);
                pins[data.net_name.value_or("")].emplace_back(data.name, data.location.value());
            }
        }

        // Calls `each` with every box of a layer that overlaps or touches one.
        void near(const std::string &layer, const le::Rect &window, auto &&each) const
        {
            const auto cells = by_layer.find(layer);
            if (cells == by_layer.end())
                return;
            for (std::int64_t x = window.ll.x / kCell; x <= window.ur.x / kCell; ++x)
                for (std::int64_t y = window.ll.y / kCell; y <= window.ur.y / kCell; ++y)
                    if (const auto cell = cells->second.find({x, y}); cell != cells->second.end())
                        for (const Box &box : cell->second)
                        {
                            const le::Point from{std::max(box.rect.ll.x, window.ll.x), std::max(box.rect.ll.y, window.ll.y)};
                            // Once, in the first cell that both reach.
                            if (from.x <= std::min(box.rect.ur.x, window.ur.x) && from.y <= std::min(box.rect.ur.y, window.ur.y) && from.x / kCell == x &&
                                from.y / kCell == y)
                                each(box);
                        }
        }

        // How much of a window a layer covers. Boxes that overlap would count
        // twice.
        double share(const std::string &layer, const le::Rect &window) const
        {
            double area = 0.0;
            near(layer, window, [&](const Box &box) {
                area += double(std::min(box.rect.ur.x, window.ur.x) - std::max(box.rect.ll.x, window.ll.x)) *
                        double(std::min(box.rect.ur.y, window.ur.y) - std::max(box.rect.ll.y, window.ll.y));
            });
            return area / (double(window.ur.x - window.ll.x) * double(window.ur.y - window.ll.y));
        }
    };

    // The Chip's odd layers are horizontal.
    int number(const std::string &layer) { return std::stoi(layer.substr(1)); }
    bool horizontal(const std::string &layer) { return number(layer) % 2; }
    std::int64_t pitch(int layer) { return layer >= 6 ? 400 : 200; }
}

TEST(TestLayout, WiresAreWhatTheListSays)
{
    Process process;
    process.rule("wide", "M4", 200, 300);
    process.rule("wide", "M7", 400, std::nullopt);
    const TestLayout layout = ok(process.make({.rules = {"wide"}}));
    const Drawn drawn(process, layout);
    std::set<std::string> checks;
    for (const TestWire &wire : layout.wires())
    {
        SCOPED_TRACE(wire.net + " " + wire.check);
        checks.insert(wire.check);
        const auto &boxes = drawn.by_net.at(wire.net);
        ASSERT_EQ(boxes.size(), 1u);
        EXPECT_EQ(boxes.front().first, wire.layer);
        const le::Rect at = boxes.front().second;
        const bool flat = horizontal(wire.layer);
        const auto along = [&](const le::Point &point) { return flat ? point.x : point.y; };
        const auto across = [&](const le::Point &point) { return flat ? point.y : point.x; };
        const auto window = [&](std::int64_t from, std::int64_t to) {
            return flat ? le::Rect{{at.ll.x, from}, {at.ur.x, to}} : le::Rect{{from, at.ll.y}, {to, at.ur.y}};
        };
        ASSERT_NEAR(double(along(at.ur) - along(at.ll)), wire.length_um * 1000.0, 1e-6);
        ASSERT_NEAR(double(across(at.ur) - across(at.ll)), wire.width_um * 1000.0, 1e-6);
        // On a track, from half a pitch in the first.
        const auto on_track = [](std::int64_t from, std::int64_t to, int layer) { return ((from + to) / 2 - pitch(layer) / 2) % pitch(layer) == 0; };
        EXPECT_TRUE(on_track(across(at.ll), across(at.ur), number(wire.layer)));

        // Its pins are at its ends.
        const auto &pins = drawn.pins.at(wire.net);
        ASSERT_EQ(pins.size(), 2u);
        const std::int64_t half = (across(at.ur) - across(at.ll)) / 2;
        EXPECT_EQ(pins[0].first, wire.net + "_a");
        EXPECT_EQ(pins[0].second, (le::Point{at.ll.x + half, at.ll.y + half}));
        EXPECT_EQ(pins[1].first, wire.net + "_b");
        EXPECT_EQ(pins[1].second, (le::Point{at.ur.x - half, at.ur.y - half}));

        // Outwards from each side on its own layer: the gap and width of each
        // wire, which is as long as it is.
        for (const int side : {0, 1})
        {
            SCOPED_TRACE(side);
            const std::int64_t far = wire.dense ? 24000 : 8000; // not as far as another tile
            std::vector<std::tuple<double, double, std::string>> beside; // from, to and the net, in um from its edge
            drawn.near(wire.layer, side == 0 ? window(across(at.ll) - far, across(at.ll) - 1) : window(across(at.ur) + 1, across(at.ur) + far),
                       [&](const Drawn::Box &box) {
                           if (!box.net.starts_with(wire.net + "_") && box.net != "VSS")
                               return; // another tile
                           EXPECT_EQ(along(box.rect.ll), along(at.ll));
                           EXPECT_EQ(along(box.rect.ur), along(at.ur));
                           const double from = side == 0 ? double(across(at.ll) - across(box.rect.ur)) : double(across(box.rect.ll) - across(at.ur));
                           const double to = side == 0 ? double(across(at.ll) - across(box.rect.ll)) : double(across(box.rect.ur) - across(at.ur));
                           beside.emplace_back(from / 1000.0, to / 1000.0, box.net);
                       });
            std::ranges::sort(beside);
            const std::string name = wire.net + (side == 0 ? "_left" : "_right");
            const double gap = wire.gaps_um[std::size_t(side)];
            std::size_t signals = 0;
            if (gap != kNone)
            {
                ASSERT_GE(beside.size(), 1u);
                EXPECT_NEAR(std::get<0>(beside[0]), gap, 1e-9);
                EXPECT_NEAR(std::get<1>(beside[0]) - std::get<0>(beside[0]), wire.beside_width_um, 1e-9);
                EXPECT_EQ(std::get<2>(beside[0]), name);
                signals = 1;
                if (wire.next_gap_um != kNone)
                {
                    ASSERT_GE(beside.size(), 2u);
                    EXPECT_NEAR(std::get<0>(beside[1]) - std::get<1>(beside[0]), wire.next_gap_um, 1e-9);
                    EXPECT_NEAR(std::get<1>(beside[1]) - std::get<0>(beside[1]), number(wire.layer) >= 6 ? 0.2 : 0.1, 1e-9);
                    EXPECT_EQ(std::get<2>(beside[1]), name + "2");
                    signals = 2;
                }
            }
            if (!wire.dense)
            {
                EXPECT_EQ(beside.size(), signals);
                continue;
            }
            // The rest is on every track, out to 20 um.
            EXPECT_GE(std::get<1>(beside.back()), 20.0);
            for (std::size_t i = signals; i < beside.size(); ++i)
            {
                EXPECT_EQ(std::get<2>(beside[i]), "VSS");
                EXPECT_NEAR(std::get<0>(beside[i]) - (i ? std::get<1>(beside[i - 1]) : 0.0), double(pitch(number(wire.layer))) / 2000.0, 1e-9);
            }
        }

        // The layers above and below, over its whole length and across the
        // steps of the sparsest lines.
        for (std::size_t i = 0; i < kCovers; ++i)
        {
            const int layer = number(wire.layer) + std::array{1, -1, 2, -2}[i];
            const std::string cover = "M" + std::to_string(layer);
            SCOPED_TRACE(cover);
            if (layer < 1 || layer > 8)
            {
                EXPECT_FALSE(wire.covers[i].has_value());
                continue;
            }
            const std::int64_t middle = (across(at.ll) + across(at.ur)) / 2, step = 4 * pitch(layer);
            const le::Rect over = window(middle - step, middle + step);
            const double share = drawn.share(cover, over);
            const bool hidden = i >= 2 && wire.covers[i - 2] == 1.0; // and not drawn
            EXPECT_EQ(wire.covers[i].has_value(), !hidden);
            EXPECT_NEAR(share, wire.covers[i].value_or(0.0), 1e-9);
            drawn.near(cover, over, [&](const Drawn::Box &box) {
                EXPECT_EQ(box.net, i >= 2 ? "VSS" : wire.net + (i == 0 ? "_above" : "_below"));
                const auto [ll, ur] = box.rect;
                EXPECT_TRUE(share > 0.99 || on_track(horizontal(cover) ? ll.y : ll.x, horizontal(cover) ? ur.y : ur.x, layer));
            });
            if (share == 0.0)
                continue;
            // It goes on past the ends and the sides by 2 um, but for less than
            // a step between its lines.
            le::Rect all = at;
            drawn.near(cover, {{at.ll.x - 2000, at.ll.y - 2000}, {at.ur.x + 2000, at.ur.y + 2000}}, [&](const Drawn::Box &box) {
                all = {{std::min(all.ll.x, box.rect.ll.x), std::min(all.ll.y, box.rect.ll.y)},
                       {std::max(all.ur.x, box.rect.ur.x), std::max(all.ur.y, box.rect.ur.y)}};
            });
            const std::int64_t least = share > 0.99 ? 2000 : 2000 - 8 * pitch(layer);
            EXPECT_GE(at.ll.x - all.ll.x, least);
            EXPECT_GE(at.ll.y - all.ll.y, least);
            EXPECT_GE(all.ur.x - at.ur.x, least);
            EXPECT_GE(all.ur.y - at.ur.y, least);
            const double around = drawn.share(cover, {{at.ll.x - 2000, at.ll.y - 2000}, {at.ur.x + 2000, at.ur.y + 2000}});
            EXPECT_TRUE(share < 0.99 || std::abs(around - 1.0) < 1e-9) << around;
        }
    }
    EXPECT_EQ(checks, (std::set<std::string>{"", "next_gap", "beside_width", "other_gap", "gap", "share", "share_2", "hidden", "density", "length"}));
}

TEST(TestLayout, RowsMakeATable)
{
    Process process;
    process.rule("wide", "M4", 200, 300);
    const TestLayout layout = ok(process.make({.rules = {"wide"}}));
    // By layer and width: the wires of each length.
    std::map<std::pair<std::string, double>, std::map<double, CapacitanceTable>> tables;
    for (const TestWire &wire : layout.wires())
        if (wire.check.empty())
        {
            EXPECT_EQ(wire.gaps_um[0], wire.gaps_um[1]);
            EXPECT_EQ(wire.next_gap_um, wire.gaps_um[0]);
            EXPECT_FALSE(wire.dense);
            CapacitanceTable::Row row{.gap_um = wire.gaps_um[0],
                                      .above = wire.covers[0].value_or(0.0),
                                      .below = wire.covers[1].value_or(0.0),
                                      .above_2 = wire.covers[2],
                                      .below_2 = wire.covers[3],
                                      .femtofarads = {.ground = 0.1}};
            CapacitanceTable &table = tables[{wire.layer, wire.width_um}][wire.length_um];
            // A line on every second track is as good as solid metal on a
            // layer two away, and on the next one it hides that layer.
            const auto also = [](double next, std::optional<double> second) {
                if (!second)
                    return std::vector{-1.0};
                EXPECT_TRUE(*second == 0.0 || *second == 0.25);
                return next == 0.25 ? std::vector{0.0, 0.25, 1.0} : *second == 0.25 ? std::vector{0.25, 1.0} : std::vector{0.0};
            };
            for (const double above : also(row.above, row.above_2))
                for (const double below : also(row.below, row.below_2))
                {
                    CapacitanceTable::Row each = row;
                    if (row.above_2)
                        each.above_2 = above;
                    if (row.below_2)
                        each.below_2 = below;
                    table.rows.push_back(each);
                }
        }
    ASSERT_EQ(tables.size(), 7u); // M1 to M6, and M4 twice
    const auto gaps = [&](const std::string &layer, double width) {
        std::set<double> found;
        for (const CapacitanceTable::Row &row : tables.at({layer, width}).begin()->second.rows)
            found.insert(row.gap_um);
        return found;
    };
    for (auto &[key, lengths] : tables)
    {
        SCOPED_TRACE(key.first);
        ASSERT_EQ(lengths.size(), 2u);
        const auto &[shorter, first] = *lengths.begin();
        const auto &[longer, second] = *std::next(lengths.begin());
        EXPECT_GE(shorter, 50.0);
        EXPECT_NEAR(longer, 2.0 * shorter, 1e-9);
        const auto a = checked(first), b = checked(second);
        ASSERT_TRUE(a.has_value()) << a.error();
        ASSERT_TRUE(b.has_value()) << b.error();
        EXPECT_EQ(*a, *b);
        const int layer = number(key.first);
        for (const auto &[cover, there] : {std::pair{Cover::ABOVE, true}, {Cover::BELOW, layer > 1}, {Cover::ABOVE_2, true}, {Cover::BELOW_2, layer > 2}})
            EXPECT_EQ(varies(*a, cover), there);
    }
    // To the wires on the next four tracks. For the wide ones, from the
    // spacing their rule asks for.
    const auto near = [](const std::set<double> &found, const std::vector<double> &expected) {
        ASSERT_EQ(found.size(), expected.size() + 1);
        for (std::size_t i = 0; i < expected.size(); ++i)
            EXPECT_NEAR(*std::next(found.begin(), std::ptrdiff_t(i)), expected[i], 1e-9);
        EXPECT_TRUE(found.contains(kNone));
    };
    near(gaps("M1", 0.1), {0.1, 0.3, 0.5, 0.7});
    near(gaps("M6", 0.2), {0.2, 0.6, 1.0, 1.4});
    near(gaps("M4", 0.1), {0.1, 0.3, 0.5, 0.7});
    near(gaps("M4", 0.2), {0.3, 0.45, 0.65, 0.85, 1.05});
}

TEST(TestLayout, RulesAddWidthsAndGaps)
{
    Process process;
    const auto gaps = [&](const TestLayoutOptions &options, const std::string &layer, double width) {
        std::set<double> found;
        const TestLayout layout = ok(process.make(options));
        for (const TestWire &wire : layout.wires())
            if (wire.check.empty() && wire.layer == layer && std::abs(wire.width_um - width) < 1e-9 && wire.gaps_um[0] != kNone)
                found.insert(std::round(wire.gaps_um[0] * 1e6) / 1e6);
        return found;
    };
    // Only wider: from the usual spacing.
    process.rule("wide", "M2", 200, std::nullopt);
    process.rule("wide", "M8", 400, 400); // a layer that isn't measured
    EXPECT_EQ(gaps({.rules = {"wide"}}, "M2", 0.2), (std::set{0.25, 0.45, 0.65, 0.85}));
    EXPECT_TRUE(gaps({}, "M2", 0.2).empty());
    EXPECT_TRUE(gaps({.rules = {"wide"}}, "M3", 0.2).empty());
    // Only further apart: one more gap for the usual width.
    process.rule("spaced", "M2", std::nullopt, 200);
    EXPECT_EQ(gaps({.rules = {"spaced"}}, "M2", 0.1), (std::set{0.1, 0.2, 0.3, 0.5, 0.7}));
    // Two rules of one width share its wires, from the smaller spacing.
    process.rule("both", "M2", 200, 200);
    process.rule("more", "M2", 200, 400);
    EXPECT_EQ(gaps({.rules = {"both", "more"}}, "M2", 0.2), (std::set{0.2, 0.25, 0.4, 0.45, 0.65, 0.85}));
    EXPECT_EQ(ok(process.make({.rules = {"both"}})).wires().size(), ok(process.make({.rules = {"both", "both"}})).wires().size());

    expect_error(process.make({.rules = {"thick"}}), "no non-default rule thick");
    expect_error(process.make({.max_layer = "M1", .rules = {"spaced"}}), "rule spaced says nothing of the layers from M1 to M1");
    process.rule("odd", "M2", 151, 200);
    expect_error(process.make({.rules = {"odd"}}), "rule odd can't be drawn on layer M2: its width is 0.151 um");
}

TEST(TestLayout, SharesAreToSixPlaces)
{
    Process process;
    process.change("M3", {.pitch = 190});
    const TestLayout layout = ok(process.make({.min_layer = "M2", .max_layer = "M2"}));
    std::set<double> above;
    for (const TestWire &wire : layout.wires())
        above.insert(wire.covers[0].value());
    EXPECT_EQ(above, (std::set{0.0, 0.065789, 0.131579, 0.263158, 1.0}));
}

TEST(TestLayout, NetsDontTouch)
{
    Process process;
    const TestLayout layout = ok(process.make({.max_layer = "M4"}));
    const Drawn drawn(process, layout);
    EXPECT_EQ(drawn.by_net.size(), layout.net_count() + 1); // VSS
    EXPECT_EQ(drawn.die.ll, (le::Point{0, 0}));
    EXPECT_EQ(double(drawn.die.ur.x) / 1000.0, layout.width_um());
    EXPECT_EQ(double(drawn.die.ur.y) / 1000.0, layout.height_um());
    // About square.
    EXPECT_LT(layout.height_um(), 1.4 * layout.width_um());
    EXPECT_LT(layout.width_um(), 1.4 * layout.height_um());
    const auto tile = [](const std::string &net) { return net.substr(0, net.find('_', net.find('_') + 1)); };
    for (const auto &[net, boxes] : drawn.by_net)
        for (const auto &[layer, rect] : boxes)
        {
            const Drawn::Box box{rect, net};
            for (const std::int64_t edge : {box.rect.ll.x, box.rect.ll.y, box.rect.ur.x, box.rect.ur.y})
                ASSERT_EQ(edge % 5, 0) << box.net << " isn't on the grid";
            // In the die, and 10 um from other tiles.
            ASSERT_GE(std::min(box.rect.ll.x, box.rect.ll.y), 10000 - 2000);
            ASSERT_LE(box.rect.ur.x, drawn.die.ur.x - 8000);
            ASSERT_LE(box.rect.ur.y, drawn.die.ur.y - 8000);
            const le::Rect around = box.net == "VSS" ? box.rect : le::Rect{{box.rect.ll.x - 7000, box.rect.ll.y - 7000}, {box.rect.ur.x + 7000, box.rect.ur.y + 7000}};
            drawn.near(layer, around, [&](const Drawn::Box &other) {
                if (other.net == box.net || other.net == "VSS")
                    return;
                const bool touches = other.rect.ll.x <= box.rect.ur.x && other.rect.ur.x >= box.rect.ll.x && other.rect.ll.y <= box.rect.ur.y &&
                                     other.rect.ur.y >= box.rect.ll.y;
                ASSERT_FALSE(touches) << box.net << " and " << other.net << " on " << layer;
                ASSERT_TRUE(box.net == "VSS" || tile(box.net) == tile(other.net)) << box.net << " is near " << other.net << " on " << layer;
            });
        }
    // Each net is in one piece.
    for (const auto &[net, boxes] : drawn.by_net)
    {
        if (net == "VSS")
            continue;
        std::vector<std::size_t> todo{0};
        std::vector<bool> seen(boxes.size());
        seen[0] = true;
        std::size_t count = 0;
        while (!todo.empty())
        {
            const le::Rect at = boxes[todo.back()].second;
            todo.pop_back();
            ++count;
            for (std::size_t i = 0; i < boxes.size(); ++i)
                if (const le::Rect &other = boxes[i].second;
                    !seen[i] && other.ll.x <= at.ur.x && other.ur.x >= at.ll.x && other.ll.y <= at.ur.y && other.ur.y >= at.ll.y)
                {
                    seen[i] = true;
                    todo.push_back(i);
                }
        }
        ASSERT_EQ(count, boxes.size()) << net;
    }
}

TEST(TestLayout, ChainsDifferInTheirVias)
{
    Process process;
    {
        // Better ones than these are there already.
        le::WriteView view = process.session.write("edit");
        process.via(view, "ANY", 1, false);
        process.via(view, "DOUBLE", 1, true, 2);
    }
    const TestLayout layout = ok(process.make({.min_layer = "M6"}));
    const Drawn drawn(process, layout);
    ASSERT_EQ(layout.chains().size(), 10u);
    for (std::size_t i = 0; i < 10; ++i)
    {
        const TestChain &chain = layout.chains()[i];
        SCOPED_TRACE(chain.net);
        const std::string below = std::to_string(i / 2 + 1), above = std::to_string(i / 2 + 2);
        EXPECT_EQ(chain.lower, "M" + below);
        EXPECT_EQ(chain.cut, "V" + below);
        EXPECT_EQ(chain.upper, "M" + above);
        EXPECT_EQ(chain.via, "VIA" + below);
        EXPECT_EQ(chain.vias, i % 2 ? 10 : 2);
        EXPECT_EQ(drawn.vias.at(chain.net), std::vector<std::string>(std::size_t(chain.vias), chain.via));
        // A path's ends stick out by half its width.
        std::map<std::string, double> lengths;
        for (const auto &[layer, box] : drawn.by_net.at(chain.net))
            lengths[layer] += double(std::max(box.ur.x - box.ll.x, box.ur.y - box.ll.y) - std::min(box.ur.x - box.ll.x, box.ur.y - box.ll.y)) / 1000.0;
        EXPECT_NEAR(lengths.at(chain.lower), chain.lower_um, 1e-9);
        EXPECT_NEAR(lengths.at(chain.upper), chain.upper_um, 1e-9);
        EXPECT_NEAR(chain.lower_um, 50.0, 0.1);
        EXPECT_NEAR(chain.upper_um, 50.0, 0.1);
        ASSERT_EQ(drawn.pins.at(chain.net).size(), 2u);
        EXPECT_EQ(drawn.pins.at(chain.net)[0].first, chain.net + "_a");
    }

    // One that isn't a default, then none at all.
    const auto drop = [&](const std::string &name) {
        le::WriteView view = process.session.write("edit");
        const std::vector<le::ViaId> all = view.root().get_technology_vias(process.technology);
        for (const le::ViaId id : all)
            if (view.root().get_via(id)->name == name)
                ok(view.delete_via(id));
    };
    drop("VIA1");
    EXPECT_EQ(ok(process.make()).chains()[0].via, "DOUBLE");
    drop("DOUBLE");
    EXPECT_EQ(ok(process.make()).chains()[0].via, "ANY");
    drop("ANY");
    expect_error(process.make(), "no via between layers M1 and M2 to draw: the technology needs a VIA with a shape on each of them and on cut layer V1");
    // Only between the layers that are measured.
    // From the lowest layer, as pins are there, to the highest that is measured.
    expect_error(process.make({.min_layer = "M2"}), "no via between layers M1 and M2");
    EXPECT_EQ(ok(process.make({.max_layer = "M1"})).chains().size(), 0u);
}

TEST(TestLayout, LayersToMeasure)
{
    Process process;
    const auto measured = [&](const TestLayoutOptions &options) {
        std::set<std::string> found;
        const TestLayout layout = ok(process.make(options));
        for (const TestWire &wire : layout.wires())
            found.insert(wire.layer);
        return found;
    };
    EXPECT_EQ(measured({}), (std::set<std::string>{"M1", "M2", "M3", "M4", "M5", "M6"}));
    EXPECT_EQ(measured({.min_layer = "M7", .max_layer = "M8"}), (std::set<std::string>{"M7", "M8"}));
    expect_error(process.make({.min_layer = "M9"}), "M9 isn't a routing layer");
    expect_error(process.make({.max_layer = "V1"}), "V1 isn't a routing layer");
    expect_error(process.make({.min_layer = "M5", .max_layer = "M4"}), "the lowest layer, M5, is above the highest, M4");

    // What can't be drawn, on a layer that is or on one over it.
    process.change("M8", {.clear_width = true});
    expect_error(process.make(), "layer M8 has no WIDTH");
    EXPECT_TRUE(process.make({.max_layer = "M5"}).has_value());
    process.change("M8", {.width = 201});
    expect_error(process.make(), "layer M8 has a WIDTH of 0.201 um, which isn't a whole number of steps on each side of its middle");
    process.change("M8", {.width = 200, .pitch = 200});
    expect_error(process.make(), "layer M8 has no PITCH that is wider than its WIDTH");
    // The pitch across its wires.
    process.change("M8", {.pitch_xy = le::Point{400, 100}, .clear_pitch = true});
    EXPECT_TRUE(process.make().has_value());
    process.change("M8", {.direction = le::RoutingDirection::DIAG45});
    expect_error(process.make(), "layer M8 has no DIRECTION");
}

TEST(TestLayout, NeedsATechnologyAndAName)
{
    Process process;
    for (const std::string name : {"", "1st", "a b", "a/b", "../a", "t\xc3\xa9st"})
        expect_error(process.make({}, name), "can't be a design's name");
    EXPECT_TRUE(process.make({.max_layer = "M2"}, "_Test_2").has_value());
    le::Session empty;
    le::ext::ExtensionContext ctx{empty.handle(), "rcx"};
    expect_error(write_test_layout(ctx, "tiles", process.directory, {}), "read a technology LEF first");
    EXPECT_FALSE(std::filesystem::exists(process.directory));
}

TEST(TestLayout, StripsAreNoWiderThanTheLayerAllows)
{
    Process process;
    process.change("M3", {.max_width = 333});
    const TestLayout layout = ok(process.make({.max_layer = "M2"}));
    const Drawn drawn(process, layout);
    std::set<std::int64_t> widths;
    for (const TestWire &wire : layout.wires())
        if (wire.layer == "M2" && wire.covers[0] == 1.0)
            for (const auto &[layer, box] : drawn.by_net.at(wire.net + "_above"))
                widths.insert(box.ur.y - box.ll.y);
    EXPECT_EQ(widths, std::set<std::int64_t>{330});
    // Nor are the wires beside one.
    process.change("M2", {.max_width = 500});
    const TestLayout narrower = ok(process.make({.max_layer = "M2"}));
    std::set<double> beside;
    for (const TestWire &wire : narrower.wires())
        if (wire.check == "beside_width" && wire.layer == "M2")
            beside.insert(wire.beside_width_um);
    EXPECT_EQ(beside, std::set<double>{0.3});
}

TEST(TestLayout, WritesItsThreeFiles)
{
    Process process;
    const std::filesystem::path in = process.directory / "new" / "one";
    const TestLayout layout = ok(write_test_layout(process.ctx, "tiles", in, {.max_layer = "M2"}));
    const auto read = [&](const std::string &file) {
        std::ifstream stream(in / file);
        std::stringstream text;
        text << stream.rdbuf();
        return text.str();
    };
    const auto text = [&](void (TestLayout::*write)(std::ostream &) const) {
        std::ostringstream out;
        (layout.*write)(out);
        return out.str();
    };
    EXPECT_EQ(read("tiles.def"), text(&TestLayout::write_def));
    EXPECT_EQ(read("tiles.v"), text(&TestLayout::write_verilog));
    EXPECT_EQ(read("tiles.tiles"), text(&TestLayout::write_list));

    // The list: a line for each wire and each chain, under its columns.
    std::istringstream list(read("tiles.tiles"));
    std::vector<std::vector<std::string>> lines;
    for (std::string line; std::getline(list, line);)
    {
        std::istringstream words(line);
        if (line.empty() || line[0] == '#')
            continue;
        lines.emplace_back(std::istream_iterator<std::string>(words), std::istream_iterator<std::string>());
        EXPECT_NE(line.back(), ' ');
    }
    const std::size_t wires = layout.wires().size();
    ASSERT_EQ(lines.size(), 1 + wires + 1 + layout.chains().size());
    EXPECT_EQ(lines[0], (std::vector<std::string>{"wire", "check", "layer", "width", "length", "gap", "other_gap", "next_gap", "beside_width", "above", "below",
                                                  "above_2", "below_2", "density"}));
    for (std::size_t i = 0; i < wires; ++i)
        ASSERT_EQ(lines[1 + i].size(), lines[0].size());
    EXPECT_EQ(lines[1], (std::vector<std::string>{"tile_0", "-", "M1", "0.1", lines[1][4], "0.1", "0.1", "0.1", "0.1", "0", "-", "0", "-", "-"}));
    EXPECT_EQ(lines[1 + wires], (std::vector<std::string>{"chain", "lower", "cut", "upper", "via", "vias", "lower_length", "upper_length"}));
    EXPECT_EQ(lines[2 + wires], (std::vector<std::string>{"chain_0", "M1", "V1", "M2", "VIA1", "2", "50", "50"}));

    // Where it can't write, it says which file and why.
    std::filesystem::create_directories(in / "other.v");
    expect_error(write_test_layout(process.ctx, "other", in, {.max_layer = "M2"}), "can't write " + (in / "other.v").string() + ": Is a directory");
    std::ofstream(process.directory / "file") << "";
    expect_error(write_test_layout(process.ctx, "tiles", process.directory / "file", {.max_layer = "M2"}), "tiles.def: Not a directory");
}
