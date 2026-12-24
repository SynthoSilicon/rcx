#include "rcx/test_layout.hpp"

#include "rcx/estimate.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <istream>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <ostream>
#include <sstream>
#include <string_view>
#include <utility>

namespace rcx
{
    namespace
    {
        // The shorter length of a wire, or more on a layer with a wide pitch:
        // enough for its two ends not to affect each other.
        constexpr double kLengthUm = 50.0;
        constexpr std::int64_t kLengthTracks = 40;
        // Between one tile and the next.
        constexpr double kMarginUm = 10.0;
        constexpr std::int64_t kMarginTracks = 20;
        // How far the layers above and below go past the wires.
        constexpr double kReachUm = 2.0;
        constexpr std::int64_t kReachTracks = 10, kReachLines = 4;
        // How far its own layer is full, to check that this doesn't matter.
        constexpr double kSurroundUm = 20.0;
        // Strips that touch cover all of a layer, this many wires wide each.
        constexpr std::int64_t kSolidWidths = 8;
        // Vias in the two chains for each kind.
        constexpr std::array<int, 2> kChainVias{2, 10};

        // Which layer each of a tile's covers is, from the wire's own.
        constexpr std::array<int, kCovers> kCoverLayers{1, -1, 2, -2};
        // How often a layer has a line, in tracks, besides TestLayout's own: an
        // empty one, one with strips that touch, and one between those that a
        // table has rows for.
        constexpr int kEmpty = 0, kSolid = -1, kBetweenLines = 4;
        static_assert(TestLayout::kFewLines % kBetweenLines == 0 && kBetweenLines % TestLayout::kLines == 0);

        constexpr const char *kPower = "VSS";
        constexpr std::array<const char *, 2> kSides{"left", "right"};

        std::int64_t round_up(std::int64_t value, std::int64_t step) { return (value + step - 1) / step * step; }
        std::int64_t round_down(std::int64_t value, std::int64_t step) { return value / step * step; }

        std::string um(double value) { return value == CapacitanceTable::kNone ? "none" : std::format("{}", value); }

        // The via to draw between two layers: a default one with a single cut
        // if there is one, else any default one, else any.
        std::string choose_via(const le::Root &root, le::TechnologyId technology, const std::string &lower, const std::string &cut, const std::string &upper)
        {
            std::string best;
            int best_rank = 3;
            for (const le::ViaId id : root.get_technology_vias(technology))
            {
                const le::ViaData &via = *root.get_via(id);
                bool on_lower = false, on_upper = false;
                std::size_t cuts = 0;
                for (const le::ViaLayerId layer_id : root.get_via_layers(id))
                {
                    const le::ViaLayerData &layer = *root.get_via_layer(layer_id);
                    on_lower |= layer.layer_name == lower;
                    on_upper |= layer.layer_name == upper;
                    if (layer.layer_name == cut)
                        cuts += layer.rects.size() + layer.polygons.size();
                }
                const int rank = !via.is_default ? 2 : cuts == 1 ? 0 : 1;
                if (on_lower && on_upper && cuts > 0 && rank < best_rank)
                {
                    best = via.name;
                    best_rank = rank;
                }
            }
            return best;
        }
    }

    // A net's wires in dbu. A path's ends stick out by half its width, as DEF
    // draws them.
    struct TestLayout::Net
    {
        struct Path
        {
            std::uint32_t layer = 0;
            le::Point from, to;
        };
        std::string name;
        std::int64_t width = 0; // 0: each layer's own
        std::vector<Path> paths = {};
        std::string via = {}; // at the end of every path but the last
        le::Point first = {};
        std::optional<le::Point> last = {};
        std::uint32_t pin_layer = 0;
    };

    // A tile's own coordinates, from the middle of the start of its wire: `u`
    // along it and `v` across.
    struct TestLayout::Box
    {
        const Tile &tile;
        bool horizontal;
        std::int64_t half; // from the wire's middle to the tile's edge

        le::Point at(std::int64_t u, std::int64_t v) const
        {
            const std::int64_t along = tile.reach + u, across = half + v;
            return horizontal ? le::Point{tile.at.x + along, tile.at.y + across} : le::Point{tile.at.x + across, tile.at.y + along};
        }
    };

    // From the wire's edge to the far side of the wires beside it.
    std::int64_t TestLayout::extent(const Tile &tile, int side)
    {
        const std::int64_t gap = tile.gaps[std::size_t(side)];
        return gap > 0 ? gap + tile.beside_width + (tile.next_gap > 0 ? tile.next_gap + tile.next_width : 0) : 0;
    }

    std::expected<TestLayout, std::string> TestLayout::make(const le::Root &root, le::TechnologyId technology, std::string name,
                                                            const TestLayoutOptions &options)
    {
        const auto letter = [](char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; };
        if (name.empty() || !letter(name[0]) || !std::ranges::all_of(name, [&](char c) { return letter(c) || std::isdigit(static_cast<unsigned char>(c)); }))
            return std::unexpected(std::format("\"{}\" can't be a design's name: use letters, digits and _", name));
        const le::TechnologyData *data = root.get_technology(technology);
        if (!data)
            return std::unexpected("there is no technology: read a technology LEF first");
        if (data->database_units_microns <= 0)
            return std::unexpected("the technology has no database units");

        TestLayout layout;
        layout.name_ = std::move(name);
        layout.dbu_per_um_ = data->database_units_microns;
        const auto dbu = [&](double um) { return std::int64_t(std::llround(um * layout.dbu_per_um_)); };
        const auto in_um = [&](std::int64_t dbu) { return double(dbu) / layout.dbu_per_um_; };
        layout.grid_ = std::max<std::int64_t>(1, dbu(data->manufacturing_grid.value_or(0.0)));

        std::vector<Layer> &layers = layout.layers_;
        std::vector<std::string> cuts; // above each routing layer
        std::string cut;
        for (const le::LayerId id : root.get_technology_layers(technology))
        {
            const le::LayerData &layer = *root.get_layer(id);
            if (layer.type == "CUT" && cut.empty())
                cut = layer.name;
            if (layer.type != "ROUTING")
                continue;
            if (!layers.empty())
                cuts.push_back(std::exchange(cut, {}));
            cut.clear();
            const le::Point pitch = layer.pitch_xy.value_or(le::Point{layer.pitch.value_or(0), layer.pitch.value_or(0)});
            const std::int64_t width = layer.width.value_or(0);
            Layer read{.name = layer.name,
                       .horizontal = layer.direction == le::RoutingDirection::H,
                       .width = width,
                       .max_width = layer.max_width.value_or(std::numeric_limits<std::int64_t>::max())};
            read.pitch = read.horizontal ? pitch.y : pitch.x;
            const le::Point offset = layer.offset_xy.value_or(le::Point{layer.offset.value_or(pitch.x / 2), layer.offset.value_or(pitch.y / 2)});
            read.offset = read.horizontal ? offset.y : offset.x;
            read.solid = std::max(width, round_down(std::min(kSolidWidths * width, read.max_width), 2 * layout.grid_));
            if (layer.direction != le::RoutingDirection::H && layer.direction != le::RoutingDirection::V)
                read.problem = "has no DIRECTION";
            else if (width <= 0)
                read.problem = "has no WIDTH";
            else if (read.pitch <= width)
                read.problem = "has no PITCH that is wider than its WIDTH";
            else if (width % 2 != 0)
                read.problem = std::format("has a WIDTH of {:g} um, which isn't a whole number of steps on each side of its middle", in_um(width));
            layers.push_back(std::move(read));
        }
        const std::uint32_t count = std::uint32_t(layers.size());
        if (count < 2)
            return std::unexpected("the technology has fewer than two routing layers");
        std::uint32_t lowest = 0, highest = count > 4 ? count - 3 : count - 1;
        for (const auto &[option, at] : {std::pair{&options.min_layer, &lowest}, {&options.max_layer, &highest}})
            if (!option->empty())
            {
                const auto it = std::ranges::find(layers, *option, &Layer::name);
                if (it == layers.end())
                    return std::unexpected(std::format("{} isn't a routing layer", *option));
                *at = std::uint32_t(it - layers.begin());
            }
        if (lowest > highest)
            return std::unexpected(std::format("the lowest layer, {}, is above the highest, {}", layers[lowest].name, layers[highest].name));
        for (std::uint32_t layer = 0; layer < std::min(count, highest + 3); ++layer)
            if (const Layer &read = layers[layer]; !read.problem.empty())
                return std::unexpected(std::format("layer {} {}", read.name, read.problem));

        // The widths to measure on each layer and the gap that goes with each:
        // 0 for the layer's own.
        struct Width
        {
            std::int64_t width = 0, spacing = 0;
        };
        std::vector<std::vector<Width>> widths(count);
        for (std::uint32_t layer = lowest; layer <= highest; ++layer)
            widths[layer].push_back({.width = layers[layer].width});
        for (const std::string &rule : options.rules)
        {
            const std::vector<le::NonDefaultRuleId> rules = root.get_technology_non_default_rules(technology);
            const auto id = std::ranges::find_if(rules, [&](le::NonDefaultRuleId each) { return root.get_non_default_rule(each)->name == rule; });
            if (id == rules.end())
                return std::unexpected(std::format("the technology has no non-default rule {}", rule));
            bool used = false;
            for (const le::NonDefaultRuleLayerId each : root.get_non_default_rule_layers(*id))
            {
                const le::NonDefaultRuleLayerData &changed = *root.get_non_default_rule_layer(each);
                const auto it = std::ranges::find(layers, changed.layer_name, &Layer::name);
                const std::uint32_t layer = std::uint32_t(it - layers.begin());
                if (it == layers.end() || layer < lowest || layer > highest)
                    continue;
                used = true;
                const Width width{.width = changed.width.value_or(it->width), .spacing = changed.spacing.value_or(0)};
                if (width.width <= 0 || width.width % 2 != 0 || width.spacing < 0)
                    return std::unexpected(std::format("rule {} can't be drawn on layer {}: its width is {:g} um and its spacing {:g} um", rule, it->name,
                                                       in_um(width.width), in_um(width.spacing)));
                widths[layer].push_back(width);
            }
            if (!used)
                return std::unexpected(
                    std::format("non-default rule {} says nothing of the layers from {} to {}", rule, layers[lowest].name, layers[highest].name));
        }

        const auto next_layer = [&](std::uint32_t layer, Cover cover) -> const Layer * {
            const std::int64_t at = std::int64_t(layer) + kCoverLayers[std::size_t(cover)];
            return at >= 0 && at < std::int64_t(count) ? &layers[std::size_t(at)] : nullptr;
        };
        // The shorter length of a layer's wires. A whole number of the lines that
        // cross them, so that one length has just as many more than another as
        // it is longer.
        const auto shorter_length = [&](std::uint32_t layer) {
            const Layer &own = layers[layer];
            std::int64_t step = layout.grid_, longest = layout.grid_;
            for (std::size_t i = 0; i < kCovers; ++i)
                if (const Layer *other = next_layer(layer, Cover(i)); other && other->horizontal != own.horizontal)
                {
                    step = std::lcm(step, kFewLines * other->pitch);
                    longest = std::max(longest, std::lcm(layout.grid_, kFewLines * other->pitch));
                }
            const std::int64_t least = std::max(dbu(kLengthUm), kLengthTracks * own.pitch);
            return round_up(least, step <= least ? step : longest);
        };
        // Of a layer that lines cover, to six places, as it's for people to read.
        const auto share = [](const Layer &layer, int every) { return std::round(1e6 * double(layer.width) / double(every * layer.pitch)) / 1e6; };
        // Adds a wire at so many times its shorter length. `covers` has how
        // often each layer has a line, in tracks: kSolid or kEmpty if it's all
        // covered or not at all.
        using Covers = std::array<int, kCovers>;
        const auto add = [&](std::string check, Tile tile, const Covers &covers, std::initializer_list<int> lengths) {
            const Layer &own = layers[tile.layer];
            tile.next_width = own.width;
            TestWire wire{.net = {}, .check = std::move(check), .layer = own.name, .width_um = in_um(tile.width)};
            std::int64_t widest = own.pitch;
            for (std::size_t i = 0; i < kCovers; ++i)
            {
                const Layer *layer = next_layer(tile.layer, Cover(i));
                if (!layer)
                    continue;
                const bool hidden = i >= 2 && covers[i - 2] == kSolid;
                if (!hidden)
                    wire.covers[i] = covers[i] == kEmpty ? 0.0 : covers[i] == kSolid ? 1.0 : share(*layer, covers[i]);
                if (hidden || covers[i] == kEmpty)
                    continue;
                widest = std::max(widest, layer->pitch);
                tile.covers[i] = covers[i] == kSolid ? Lines{.width = layer->solid, .every = layer->solid}
                                                     : Lines{.width = layer->width, .every = covers[i] * layer->pitch};
            }
            tile.margin = round_up(std::max(dbu(kMarginUm), kMarginTracks * widest), layout.grid_);
            tile.reach = round_up(std::max({dbu(kReachUm), kReachTracks * own.pitch, kReachLines * widest}), layout.grid_);
            tile.surround = tile.dense ? round_up(dbu(kSurroundUm), own.pitch) : 0;

            for (int side = 0; side < 2; ++side)
                wire.gaps_um[std::size_t(side)] = tile.gaps[std::size_t(side)] > 0 ? in_um(tile.gaps[std::size_t(side)]) : CapacitanceTable::kNone;
            const bool beside = tile.gaps[0] > 0 || tile.gaps[1] > 0;
            wire.next_gap_um = beside && tile.next_gap > 0 ? in_um(tile.next_gap) : CapacitanceTable::kNone;
            wire.beside_width_um = beside ? in_um(tile.beside_width) : 0.0;
            wire.dense = tile.dense;

            for (const int times : lengths)
            {
                tile.length = times * shorter_length(tile.layer);
                wire.length_um = in_um(tile.length);
                wire.net = std::format("tile_{}", layout.tiles_.size());
                layout.tiles_.push_back(tile);
                layout.wires_.push_back(wire);
            }
        };

        for (std::uint32_t layer = lowest; layer <= highest; ++layer)
        {
            const Layer &own = layers[layer];
            // To a wire so many tracks away.
            const auto on_track = [&](int tracks, std::int64_t width) { return tracks * own.pitch - (width + own.width) / 2; };
            // What the layers above can be, then those below.
            const auto choices = [&](Cover next) {
                std::vector<std::pair<int, int>> all;
                const bool second = next_layer(layer, Cover(std::size_t(next) + 2));
                all.emplace_back(kEmpty, kEmpty);
                if (second)
                    all.emplace_back(kEmpty, kLines);
                if (!next_layer(layer, next))
                    return all;
                all.emplace_back(kFewLines, kEmpty);
                if (second)
                    all.emplace_back(kFewLines, kLines);
                all.emplace_back(kLines, kLines);
                all.emplace_back(kSolid, kEmpty);
                return all;
            };
            std::vector<Width> &all = widths[layer];
            std::vector<std::int64_t> drawn;
            for (const Width &each : all)
            {
                if (std::ranges::contains(drawn, each.width))
                    continue;
                drawn.push_back(each.width);
                // Its rules' spacings, and the first tracks that are as far
                // away as the least of them or as wires usually are.
                std::vector<std::int64_t> gaps;
                std::int64_t nearest = std::numeric_limits<std::int64_t>::max();
                for (const Width &other : all)
                    if (other.width == each.width)
                    {
                        nearest = std::min(nearest, other.spacing > 0 ? other.spacing : own.pitch - own.width);
                        if (other.spacing > 0)
                            gaps.push_back(other.spacing);
                    }
                for (int track = 1, found = 0; found < AveragedTable::kTracks; ++track)
                    if (on_track(track, each.width) >= nearest)
                    {
                        gaps.push_back(on_track(track, each.width));
                        ++found;
                    }
                std::ranges::sort(gaps);
                gaps.erase(std::ranges::unique(gaps).begin(), gaps.end());
                gaps.push_back(0);
                for (const std::int64_t gap : gaps)
                    for (const auto &[above, above_2] : choices(Cover::ABOVE))
                        for (const auto &[below, below_2] : choices(Cover::BELOW))
                            add({}, {.layer = layer, .width = each.width, .gaps = {gap, gap}, .next_gap = gap, .beside_width = own.width},
                                {above, below, above_2, below_2}, {1, 2});
            }

            // The checks: a wire with others on the next tracks, and lines on
            // the layers above and below.
            const std::int64_t gap = on_track(1, own.width);
            const Tile usual{.layer = layer, .width = own.width, .gaps = {gap, gap}, .next_gap = gap, .beside_width = own.width};
            const Tile alone{.layer = layer, .width = own.width};
            const Covers lines{kLines, kLines, kLines, kLines};
            const auto with = [&](const auto &change) {
                Tile tile = usual;
                change(tile);
                return tile;
            };
            add("next_gap", with([](Tile &tile) { tile.next_gap = 0; }), lines, {1, 2});
            for (const int times : {3, 10})
                if (times * own.width <= own.max_width)
                    add("beside_width", with([&](Tile &tile) { tile.beside_width = times * own.width; }), lines, {1, 2});
            add("other_gap", with([](Tile &tile) { tile.gaps[1] = 0; }), lines, {1, 2});
            add("other_gap", with([&](Tile &tile) { tile.gaps[1] = on_track(3, own.width); }), lines, {1, 2});
            const std::int64_t between = round_down((gap + on_track(2, own.width)) / 2, layout.grid_);
            add("gap", with([&](Tile &tile) { tile.gaps = {between, between}, tile.next_gap = between; }), lines, {1, 2});
            for (const Tile &tile : {usual, alone})
                add("share", tile, {kBetweenLines, kBetweenLines, kLines, kLines}, {1, 2});
            if (next_layer(layer, Cover::ABOVE_2) || next_layer(layer, Cover::BELOW_2))
            {
                for (const int every : {kFewLines, kSolid})
                    add("share_2", alone, {kEmpty, kEmpty, every, every}, {1, 2});
                add("hidden", alone, {kLines, kLines, kEmpty, kEmpty}, {1, 2});
            }
            add("density", with([](Tile &tile) { tile.dense = true; }), lines, {1, 2});
            add("length", usual, lines, {4});
        }

        for (std::uint32_t lower = 0; lower < highest; ++lower)
        {
            const Layer &below = layers[lower], &above = layers[lower + 1];
            const std::string via = choose_via(root, technology, below.name, cuts[lower], above.name);
            if (via.empty())
                return std::unexpected(std::format("there is no via between layers {} and {} to draw: the technology needs a VIA with a shape on each of them "
                                                   "and on cut layer {}",
                                                   below.name, above.name, cuts[lower].empty() ? "between them" : cuts[lower]));
            const std::int64_t widest = std::max(below.pitch, above.pitch), length = std::max(dbu(kLengthUm), kLengthTracks * widest);
            for (const int vias : kChainVias)
            {
                Chain chain{.lower = lower, .via = via, .vias = vias};
                const std::array<std::int64_t, 2> legs{(vias + 2) / 2, (vias + 1) / 2};
                for (std::size_t i = 0; i < 2; ++i)
                    chain.legs[i] = round_up((length + legs[i] - 1) / legs[i], layout.grid_);
                chain.margin = round_up(std::max(dbu(kMarginUm), kMarginTracks * widest), layout.grid_);
                for (std::size_t i = 0; i < 2; ++i)
                    ((i == 0 ? below : above).horizontal ? chain.size.x : chain.size.y) += legs[i] * chain.legs[i];
                layout.chains_.push_back({.net = std::format("chain_{}", layout.drawn_.size()),
                                          .lower = below.name,
                                          .cut = cuts[lower],
                                          .upper = above.name,
                                          .via = via,
                                          .vias = vias,
                                          .lower_um = in_um(legs[0] * chain.legs[0]),
                                          .upper_um = in_um(legs[1] * chain.legs[1])});
                layout.drawn_.push_back(std::move(chain));
            }
        }
        layout.arrange();
        return layout;
    }

    // Puts the tiles in rows, the tallest first, on a die that is about square.
    void TestLayout::arrange()
    {
        struct Item
        {
            le::Point size;
            std::int64_t margin;
            le::Point *at;
        };
        std::vector<Item> items;
        double area = 0.0;
        std::int64_t side = 0;
        const auto add = [&](auto &drawn) {
            items.push_back({drawn.size, drawn.margin, &drawn.at});
            area += double(drawn.size.x + drawn.margin) * double(drawn.size.y + drawn.margin);
            side = std::max(side, drawn.size.x + 2 * drawn.margin);
        };
        for (Tile &tile : tiles_)
        {
            const std::int64_t along = tile.length + 2 * tile.reach, across = 2 * half_height(tile);
            tile.size = layers_[tile.layer].horizontal ? le::Point{along, across} : le::Point{across, along};
            add(tile);
        }
        for (Chain &chain : drawn_)
            add(chain);
        side = std::max(side, std::int64_t(std::sqrt(1.1 * area)));
        std::ranges::stable_sort(items, std::ranges::greater{}, [](const Item &item) { return item.size.y; });

        std::int64_t y = 0, last_margin = 0;
        for (auto row = items.begin(); row != items.end();)
        {
            std::int64_t x = 0, before = 0, margin = 0;
            auto end = row;
            for (; end != items.end(); ++end)
            {
                const std::int64_t at = x + std::max(before, end->margin);
                if (end != row && at + end->size.x + end->margin > side)
                    break;
                end->at->x = at;
                x = at + end->size.x;
                before = end->margin;
                margin = std::max(margin, end->margin);
            }
            y += std::max(last_margin, margin);
            for (auto item = row; item != end; ++item)
                item->at->y = y;
            y += row->size.y; // the tallest
            width_ = std::max(width_, x + before);
            last_margin = margin;
            row = end;
        }
        height_ = y + last_margin;
        // Each wire on a track, which is less than one away.
        for (Tile &tile : tiles_)
        {
            const Layer &own = layers_[tile.layer];
            std::int64_t &at = own.horizontal ? tile.at.y : tile.at.x;
            const std::int64_t middle = at + half_height(tile);
            at += on_track(own, tile.width, middle + own.pitch / 2) - middle;
        }
    }

    // The middle of the track nearest to `at`, moved if need be to put the edge
    // of a wire of that width on the manufacturing grid.
    std::int64_t TestLayout::on_track(const Layer &layer, std::int64_t width, std::int64_t at) const
    {
        const std::int64_t tracks = std::llround(double(at - layer.offset) / double(layer.pitch));
        return round_down(layer.offset + tracks * layer.pitch - width / 2 + grid_ / 2, grid_) + width / 2;
    }

    // From the middle of a tile's wire to its edge.
    std::int64_t TestLayout::half_height(const Tile &tile) const
    {
        const std::int64_t wires = std::max(extent(tile, 0), extent(tile, 1));
        return tile.width / 2 + round_up(wires + tile.reach + tile.surround, grid_);
    }

    // The lines or strips cover all of the tile, so the last ones may go past its
    // edge by up to a step.
    template <class Each>
    void TestLayout::for_each_line(const Tile &tile, std::size_t cover, Each &&each) const
    {
        const Lines &lines = tile.covers[cover];
        if (lines.every == 0)
            return;
        const std::uint32_t layer = std::uint32_t(std::int64_t(tile.layer) + kCoverLayers[cover]);
        const bool horizontal = layers_[tile.layer].horizontal;
        const Box box{tile, horizontal, half_height(tile)};
        const std::int64_t end = lines.width / 2;
        const auto steps = [&](std::int64_t length) { return (length + lines.every - 1) / lines.every; };
        // Lines are on the layer's own tracks, and strips where they touch.
        const auto place = [&](std::int64_t origin, std::int64_t at) {
            return (lines.every > lines.width ? on_track(layers_[layer], lines.width, origin + at) : round_down(origin + at - end, grid_) + end) - origin;
        };
        const le::Point origin = box.at(0, 0);
        if (layers_[layer].horizontal != horizontal)
        {
            // The first one is half a step in.
            const std::int64_t before = steps(tile.reach), all = steps(tile.length + tile.reach) + before;
            for (std::int64_t i = 0; i < all; ++i)
            {
                const std::int64_t u = place(horizontal ? origin.x : origin.y, (i - before) * lines.every + lines.every / 2);
                each(layer, box.at(u, end - box.half), box.at(u, box.half - end));
            }
        }
        else
        {
            // One is a quarter of a step from being straight over the wire.
            const std::int64_t one = lines.every / 4, most = box.half + end;
            for (std::int64_t at = one - round_down(most + one, lines.every); at <= most; at += lines.every)
            {
                const std::int64_t v = place(horizontal ? origin.y : origin.x, at);
                each(layer, box.at(end - tile.reach, v), box.at(tile.length + tile.reach - end, v));
            }
        }
    }

    template <class Each>
    void TestLayout::for_each_net(Each &&each) const
    {
        for (std::size_t i = 0; i < tiles_.size(); ++i)
        {
            const Tile &tile = tiles_[i];
            const std::string &name = wires_[i].net;
            const Box box{tile, layers_[tile.layer].horizontal, half_height(tile)};
            const auto wire = [&](std::string net, std::int64_t v, std::int64_t width) {
                const le::Point from = box.at(width / 2, v), to = box.at(tile.length - width / 2, v);
                each(Net{.name = std::move(net),
                         .width = width == layers_[tile.layer].width ? 0 : width,
                         .paths = {{tile.layer, from, to}},
                         .first = from,
                         .last = to,
                         .pin_layer = tile.layer});
            };
            wire(name, 0, tile.width);
            for (std::size_t side = 0; side < 2; ++side)
            {
                if (tile.gaps[side] == 0)
                    continue;
                const std::int64_t sign = side == 0 ? -1 : 1, edge = tile.width / 2 + tile.gaps[side];
                wire(std::format("{}_{}", name, kSides[side]), sign * (edge + tile.beside_width / 2), tile.beside_width);
                if (tile.next_gap > 0)
                    wire(std::format("{}_{}2", name, kSides[side]), sign * (edge + tile.beside_width + tile.next_gap + tile.next_width / 2), tile.next_width);
            }
            // The lines on the next layers are one net each, joined where they
            // end. Strips that touch need no joining.
            for (std::size_t cover = 0; cover < 2; ++cover)
            {
                const Lines &lines = tile.covers[cover];
                Net net{.name = std::format("{}_{}", name, rcx::name(Cover(cover))), .width = lines.width};
                for_each_line(tile, cover, [&](std::uint32_t layer, le::Point from, le::Point to) {
                    net.pin_layer = layer;
                    net.paths.push_back({layer, from, to});
                });
                if (net.paths.empty())
                    continue;
                if (lines.width == layers_[net.pin_layer].width)
                    net.width = 0;
                if (lines.every > lines.width && net.paths.size() > 1)
                    net.paths.push_back({net.pin_layer, net.paths.front().to, net.paths.back().to});
                net.first = net.paths.front().from;
                each(std::move(net));
            }
        }
        for (std::size_t i = 0; i < drawn_.size(); ++i)
        {
            const Chain &chain = drawn_[i];
            Net net{.name = chains_[i].net, .via = chain.via, .first = chain.at, .pin_layer = chain.lower};
            le::Point at = chain.at;
            for (int leg = 0; leg <= chain.vias; ++leg)
            {
                const std::uint32_t layer = chain.lower + std::uint32_t(leg % 2);
                const le::Point from = at;
                (layers_[layer].horizontal ? at.x : at.y) += chain.legs[std::size_t(leg % 2)];
                net.paths.push_back({layer, from, at});
            }
            net.last = at;
            each(std::move(net));
        }
    }

    template <class Each>
    void TestLayout::for_each_strap(Each &&each) const
    {
        for (const Tile &tile : tiles_)
        {
            // DEF doesn't lengthen these, so they get their whole length here.
            const auto strap = [&](std::uint32_t layer, std::int64_t width, le::Point from, le::Point to) {
                (from.y == to.y ? from.x : from.y) -= width / 2;
                (from.y == to.y ? to.x : to.y) += width / 2;
                each(layer, width, from, to);
            };
            for (std::size_t cover = 2; cover < kCovers; ++cover)
                for_each_line(tile, cover, [&](std::uint32_t layer, le::Point from, le::Point to) { strap(layer, tile.covers[cover].width, from, to); });
            if (!tile.dense)
                continue;
            const Layer &own = layers_[tile.layer];
            const Box box{tile, own.horizontal, half_height(tile)};
            for (int side = 0; side < 2; ++side)
                for (std::int64_t v = 0; v < tile.surround; v += own.pitch)
                {
                    const std::int64_t across = (side == 0 ? -1 : 1) * (tile.width / 2 + extent(tile, side) + own.pitch - own.width / 2 + v);
                    strap(tile.layer, own.width, box.at(own.width / 2, across), box.at(tile.length - own.width / 2, across));
                }
        }
    }

    std::size_t TestLayout::net_count() const
    {
        std::size_t count = 0;
        for_each_net([&](const Net &) { ++count; });
        return count;
    }

    // DEF gives a net a width other than its layer's by a rule.
    std::string TestLayout::rule_name(std::uint32_t layer, std::int64_t width) const { return std::format("rcx_{}_{}", layers_[layer].name, width); }

    void TestLayout::write_def(std::ostream &out) const
    {
        const auto print = [&]<class... Args>(std::format_string<Args...> format, Args &&...args) {
            std::format_to(std::ostreambuf_iterator<char>(out), format, std::forward<Args>(args)...);
        };
        std::size_t nets = 0, pins = 0, straps = 0;
        std::vector<std::pair<std::uint32_t, std::int64_t>> rules;
        for_each_net([&](const Net &net) {
            ++nets;
            pins += net.last ? 2 : 1;
            if (net.width > 0 && !std::ranges::contains(rules, std::pair(net.pin_layer, net.width)))
                rules.emplace_back(net.pin_layer, net.width);
        });
        std::ranges::sort(rules);
        std::optional<Net> power; // for its pin
        for_each_strap([&](std::uint32_t layer, std::int64_t width, le::Point from, le::Point to) {
            if (straps++ == 0)
                power = Net{.name = kPower, .width = width, .first = from.y == to.y ? le::Point{from.x + width / 2, from.y} : le::Point{from.x, from.y + width / 2}, .pin_layer = layer};
        });

        print("VERSION 5.8 ;\nDIVIDERCHAR \"/\" ;\nBUSBITCHARS \"[]\" ;\nDESIGN {} ;\nUNITS DISTANCE MICRONS {} ;\nDIEAREA ( 0 0 ) ( {} {} ) ;\n", name_,
              std::llround(dbu_per_um_), width_, height_);
        if (!rules.empty())
        {
            print("NONDEFAULTRULES {} ;\n", rules.size());
            for (const auto &[layer, width] : rules)
            {
                print("- {}", rule_name(layer, width));
                for (std::uint32_t other = 0; other < layers_.size(); ++other)
                    if (layers_[other].problem.empty())
                        print(" + LAYER {} WIDTH {} SPACING {}", layers_[other].name, other == layer ? width : layers_[other].width,
                              layers_[other].pitch - layers_[other].width);
                print(" ;\n");
            }
            print("END NONDEFAULTRULES\n");
        }

        const auto pin = [&](const Net &net, const std::string &name, le::Point at, const char *use) {
            const std::int64_t half = (net.width > 0 ? net.width : layers_[net.pin_layer].width) / 2;
            print("- {} + NET {}{} + USE {} + LAYER {} ( {} {} ) ( {} {} ) + PLACED ( {} {} ) N ;\n", name, net.name, use == std::string_view("GROUND") ? " + SPECIAL + DIRECTION INOUT" : name.ends_with("_b") ? " + DIRECTION OUTPUT" : " + DIRECTION INPUT",
                  use, layers_[net.pin_layer].name, -half, -half, half, half, at.x, at.y);
        };
        print("PINS {} ;\n", pins + (power ? 1 : 0));
        for_each_net([&](const Net &net) {
            pin(net, net.name + "_a", net.first, "SIGNAL");
            if (net.last)
                pin(net, net.name + "_b", *net.last, "SIGNAL");
        });
        if (power)
            pin(*power, kPower, power->first, "GROUND");
        print("END PINS\n");

        if (power)
        {
            print("SPECIALNETS 1 ;\n- {} ( PIN {} )\n", kPower, kPower);
            const char *word = "  + ROUTED";
            for_each_strap([&](std::uint32_t layer, std::int64_t width, le::Point from, le::Point to) {
                print("{} {} {} + SHAPE STRIPE ( {} {} ) ( {} {} )\n", std::exchange(word, "    NEW"), layers_[layer].name, width, from.x, from.y, to.x, to.y);
            });
            print("  + USE GROUND ;\nEND SPECIALNETS\n");
        }

        print("NETS {} ;\n", nets);
        for_each_net([&](const Net &net) {
            print("- {} ( PIN {}_a )", net.name, net.name);
            if (net.last)
                print(" ( PIN {}_b )", net.name);
            if (net.width > 0)
                print(" + NONDEFAULTRULE {}", rule_name(net.pin_layer, net.width));
            const char *word = "  + ROUTED";
            for (std::size_t i = 0; i < net.paths.size(); ++i)
            {
                const auto &[layer, from, to] = net.paths[i];
                print("\n{} {} ( {} {} ) ( {} {} )", std::exchange(word, "    NEW"), layers_[layer].name, from.x, from.y, to.x, to.y);
                if (!net.via.empty() && i + 1 < net.paths.size())
                    print(" {}", net.via);
            }
            print("\n  + USE SIGNAL ;\n");
        });
        print("END NETS\nEND DESIGN\n");
    }

    void TestLayout::write_verilog(std::ostream &out) const
    {
        out << "// The nets and pins of " << name_ << ".def, for a tool that needs a netlist as well.\nmodule " << name_ << " (\n";
        const char *comma = "  ";
        for_each_net([&](const Net &net) {
            out << std::exchange(comma, ",\n  ") << "input " << net.name << "_a";
            if (net.last)
                out << ",\n  output " << net.name << "_b";
        });
        out << "\n);\n";
        for_each_net([&](const Net &net) {
            out << "  wire " << net.name << ";\n  assign " << net.name << " = " << net.name << "_a;\n";
            if (net.last)
                out << "  assign " << net.name << "_b = " << net.name << ";\n";
        });
        out << "endmodule\n";
    }

    void TestLayout::write_list(std::ostream &out) const
    {
        const auto optional = [](const std::optional<double> &value) { return value ? std::format("{}", *value) : std::string("-"); };
        std::vector<std::vector<std::string>> lines{{"wire", "check", "layer", "width", "length", "gap", "other_gap", "next_gap", "beside_width", "above", "below",
                                                     "above_2", "below_2", "density"}};
        for (const TestWire &wire : wires_)
        {
            lines.push_back({wire.net, wire.check.empty() ? "-" : wire.check, wire.layer, um(wire.width_um), um(wire.length_um), um(wire.gaps_um[0]),
                             um(wire.gaps_um[1]), um(wire.next_gap_um), um(wire.beside_width_um)});
            for (const std::optional<double> &cover : wire.covers)
                lines.back().push_back(optional(cover));
            lines.back().push_back(wire.dense ? "dense" : "-");
        }
        const auto print = [&] {
            std::vector<std::size_t> widths(lines.front().size());
            for (const auto &line : lines)
                for (std::size_t i = 0; i < line.size(); ++i)
                    widths[i] = std::max(widths[i], line[i].size());
            for (const auto &line : lines)
                for (std::size_t i = 0; i < line.size(); ++i)
                    out << (i + 1 == line.size() ? line[i] + "\n" : std::format("{:<{}}  ", line[i], widths[i]));
        };
        out << "# What the measured nets of " << name_ << ".def are, written with it by rcx. Lengths are in microns.\n\n";
        print();
        lines = {{"chain", "lower", "cut", "upper", "via", "vias", "lower_length", "upper_length"}};
        for (const TestChain &chain : chains_)
            lines.push_back({chain.net, chain.lower, chain.cut, chain.upper, chain.via, std::to_string(chain.vias), um(chain.lower_um), um(chain.upper_um)});
        out << "\n";
        print();
    }

    std::expected<TestList, std::string> read_list(std::istream &in)
    {
        TestList list;
        std::map<std::string, std::size_t> columns; // of the table that the line is in
        std::string text;
        for (std::size_t number = 1; std::getline(in, text); ++number)
        {
            std::istringstream line(text.substr(0, text.find('#')));
            const std::vector<std::string> words{std::istream_iterator<std::string>(line), {}};
            if (words.empty())
                continue;
            std::optional<std::string> error;
            const auto fail = [&](std::string what) {
                if (!error)
                    error = std::format("line {}: {}", number, what);
            };
            if (words[0] == "wire" || words[0] == "chain")
            {
                columns.clear();
                for (std::size_t i = 0; i < words.size(); ++i)
                    columns.emplace(words[i], i);
                continue;
            }
            if (columns.empty())
                fail("the names of the columns come first, from wire or chain on");
            else if (words.size() != columns.size())
                fail(std::format("{} words for {} columns", words.size(), columns.size()));
            const auto word = [&](const char *column) -> std::string {
                const auto at = columns.find(column);
                if (at != columns.end() && !error)
                    return words[at->second];
                fail(std::format("there is no column {}", column));
                return {};
            };
            // A length or a share, with the word for one that there isn't.
            const auto number_or = [&](const char *column, std::string_view none, double instead) {
                const std::string value = word(column);
                if (!none.empty() && value == none)
                    return instead;
                double read = 0.0;
                const auto [end, problem] = std::from_chars(value.data(), value.data() + value.size(), read);
                if (problem != std::errc{} || end != value.data() + value.size() || !std::isfinite(read) || read < 0.0)
                    fail(std::format("{} is {}, which isn't a number of 0 or more", column, value));
                return read;
            };
            const auto length = [&](const char *column) { return number_or(column, "", 0.0); };
            const auto gap = [&](const char *column) { return number_or(column, "none", CapacitanceTable::kNone); };
            const auto cover = [&](const char *column) {
                const double share = number_or(column, "-", -1.0);
                return share < 0.0 ? std::nullopt : std::optional(share);
            };
            if (columns.contains("chain"))
                list.chains.push_back({.net = word("chain"),
                                       .lower = word("lower"),
                                       .cut = word("cut"),
                                       .upper = word("upper"),
                                       .via = word("via"),
                                       .vias = int(length("vias")),
                                       .lower_um = length("lower_length"),
                                       .upper_um = length("upper_length")});
            else
            {
                const std::string check = word("check"), density = word("density");
                list.wires.push_back({.net = word("wire"),
                                      .check = check == "-" ? "" : check,
                                      .layer = word("layer"),
                                      .width_um = length("width"),
                                      .length_um = length("length"),
                                      .gaps_um = {gap("gap"), gap("other_gap")},
                                      .next_gap_um = gap("next_gap"),
                                      .beside_width_um = length("beside_width"),
                                      .covers = {cover("above"), cover("below"), cover("above_2"), cover("below_2")},
                                      .dense = density == "dense"});
            }
            if (error)
                return std::unexpected(*error);
        }
        if (list.wires.empty())
            return std::unexpected("it has no wires");
        return list;
    }

    std::expected<TestLayout, std::string> write_test_layout(le::ext::ExtensionContext &ctx, const std::string &name, const std::string &directory,
                                                             const TestLayoutOptions &options)
    {
        std::expected<TestLayout, std::string> layout = [&] {
            const le::ext::ReadView view = ctx.read();
            return TestLayout::make(view.root(), technology_of(view), name, options);
        }();
        if (!layout)
            return layout;
        const std::filesystem::path in = directory.empty() ? std::filesystem::path(".") : std::filesystem::path(directory);
        std::error_code error;
        std::filesystem::create_directories(in, error);
        for (const auto &[ending, write] : {std::pair{".def", &TestLayout::write_def}, {".v", &TestLayout::write_verilog}, {".tiles", &TestLayout::write_list}})
        {
            const std::filesystem::path path = in / (name + ending);
            errno = 0;
            std::ofstream file(path, std::ios::binary);
            if (file)
                ((*layout).*write)(file);
            file.close();
            if (!file)
                return std::unexpected(std::format("can't write {}: {}", path.string(), errno ? std::strerror(errno) : "the disk may be full"));
        }
        return layout;
    }
}
