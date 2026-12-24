#include "rcx/nearby_metal.hpp"

#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>

namespace rcx
{
    namespace
    {
        bool used(const Wires &wires, std::uint32_t layer)
        {
            return std::ranges::any_of(wires.pairs, [&](const LayerPair &pair) { return pair.horizontal == layer || pair.vertical == layer; });
        }

        // Fixed metal never leaves less of a cell than this for wires: the
        // rest would fill up with the first one.
        constexpr double kLeastFree = 0.1;
    }

    bool NearbyMetal::matters(const Wires &wires)
    {
        for (std::uint32_t i = 0; i < wires.layers.size(); ++i)
            if (used(wires, i) && wires.layers[i].table)
                return true;
        return false;
    }

    std::expected<NearbyMetal, std::string> NearbyMetal::make(const le::Rect &die, const Wires &wires)
    {
        const std::int64_t width = die.ur.x - die.ll.x, height = die.ur.y - die.ll.y;
        if (width <= 0 || height <= 0)
            return std::unexpected("the layout has no die area, which the model's nearby metal is measured over");
        std::uint32_t lowest = std::numeric_limits<std::uint32_t>::max(), highest = 0;
        for (const LayerPair &pair : wires.pairs)
        {
            lowest = std::min({lowest, pair.horizontal, pair.vertical});
            highest = std::max({highest, pair.horizontal, pair.vertical});
        }
        // How many layers away a table looks.
        std::uint32_t reach = 1;
        for (std::uint32_t i = lowest; i <= highest; ++i)
            if (const auto &table = wires.layers[i].table; used(wires, i) && table && (has(*table, Cover::ABOVE_2) || has(*table, Cover::BELOW_2)))
                reach = 2;
        NearbyMetal metal;
        metal.farads_ = 1e-15 / wires.dbu_per_um;
        metal.first_ = lowest > reach ? lowest - reach : 0;
        for (std::uint32_t i = metal.first_; i <= std::min<std::size_t>(highest + reach, wires.layers.size() - 1); ++i)
        {
            const WireLayer &wire = wires.layers[i];
            if (used(wires, i) && wire.pitch_um <= 0.0)
                return std::unexpected(std::format("layer {} has no PITCH (update_layer -pitch), which the model needs to tell how full it is", wire.name));
            metal.layers_.push_back({.width = wire.width_um * wires.dbu_per_um,
                                     .pitch = wire.pitch_um * wires.dbu_per_um,
                                     .table = std::nullopt,
                                     .horizontal = wire.direction == le::RoutingDirection::H});
            if (used(wires, i) && wire.table)
                metal.layers_.back().table.emplace(*wire.table, wire.width_um, wire.pitch_um);
        }
        metal.die_ = die;
        const double tracks = double(kTracks) * wires.layers[lowest].pitch_um * wires.dbu_per_um;
        metal.size_ = std::max<std::int64_t>(1, std::llround(std::max(tracks, std::sqrt(double(width) * double(height) / double(kMostCells)))));
        metal.columns_ = std::max<std::int64_t>(1, (width + metal.size_ / 2) / metal.size_);
        metal.rows_ = std::max<std::int64_t>(1, (height + metal.size_ / 2) / metal.size_);
        const std::size_t cells = metal.layers_.size() * std::size_t(metal.cells_per_layer());
        metal.lengths_.resize(cells);
        metal.fixed_area_.resize(cells);
        metal.fixed_tracks_.resize(cells);
        metal.beside_.resize(cells);
        metal.covered_.resize(cells);
        metal.changed_.resize(cells);
        return metal;
    }

    // Calls each(cell of layer 0, length) for the cells a wire runs through.
    template <class Each>
    void NearbyMetal::walk(const Span &span, Each &&each) const
    {
        const bool across = span.from.y == span.to.y;
        const auto [low, high] = across ? std::minmax(span.from.x, span.to.x) : std::minmax(span.from.y, span.to.y);
        const std::int64_t start = across ? die_.ll.x : die_.ll.y;
        const std::int64_t fixed = across ? row(span.from.y) : column(span.from.x);
        const std::int64_t first = across ? column(low) : row(low), last = across ? column(high) : row(high);
        // The first and last cells take what is outside the die.
        for (std::int64_t i = first; i <= last; ++i)
        {
            const std::int64_t from = i == first ? low : start + i * size_, to = i == last ? high : start + (i + 1) * size_;
            if (to > from)
                each(across ? cell(0, i, fixed) : cell(0, fixed, i), to - from);
        }
    }

    std::vector<NearbyMetal::Piece> NearbyMetal::pieces(std::span<const Span> spans) const
    {
        std::vector<std::pair<std::uint32_t, std::int64_t>> all;
        for (const Span &span : spans)
            if (const std::size_t at = slot(span.layer); at < layers_.size())
                walk(span, [&](std::uint32_t cell, std::int64_t length) { all.emplace_back(cell + std::uint32_t(std::int64_t(at) * cells_per_layer()), length); });
        std::ranges::sort(all);
        std::vector<Piece> pieces;
        for (std::size_t i = 0; i < all.size();)
        {
            std::int64_t length = 0;
            const std::uint32_t cell = all[i].first;
            for (; i < all.size() && all[i].first == cell; ++i)
                length += all[i].second;
            pieces.push_back({.cell = cell, .length = std::int32_t(std::min<std::int64_t>(length, std::numeric_limits<std::int32_t>::max()))});
        }
        return pieces;
    }

    void NearbyMetal::count(std::span<const Piece> pieces, int sign)
    {
        for (const Piece &piece : pieces)
        {
            lengths_[piece.cell] += sign * std::int64_t(piece.length);
            if (!all_touched_)
                touched_.push_back(piece.cell);
        }
    }

    void NearbyMetal::set_fixed(const FixedMetal &fixed)
    {
        for (std::size_t at = 0; at < layers_.size(); ++at)
        {
            const auto &straps = fixed.straps_[at];
            std::vector<std::int64_t> under(static_cast<std::size_t>(columns_)); // in each column, from this row down
            for (std::int64_t row = rows_ - 1; row >= 0; --row)
                for (std::int64_t column = 0; column < columns_; ++column)
                {
                    const std::uint32_t cell = this->cell(at, column, row);
                    under[std::size_t(column)] += fixed.under_[cell];
                    const std::int64_t covered = fixed.area_[cell] + under[std::size_t(column)] * size_;
                    fixed_area_[cell] = float(straps ? straps->first : double(covered) / area(cell));
                    // A track is taken up from both sides.
                    fixed_tracks_[cell] = float(straps ? straps->second : double(fixed.sides_[cell]) / 2.0 * layers_[at].pitch / area(cell));
                }
        }
        all_touched_ = true;
        touched_.clear();
    }

    double NearbyMetal::area(std::uint32_t cell) const
    {
        const std::int64_t at = std::int64_t(cell) % cells_per_layer(), column = at % columns_, row = at / columns_;
        const std::int64_t width = column == columns_ - 1 ? die_.ur.x - die_.ll.x - column * size_ : size_;
        const std::int64_t height = row == rows_ - 1 ? die_.ur.y - die_.ll.y - row * size_ : size_;
        return double(width) * double(height);
    }

    void NearbyMetal::refresh()
    {
        for (const std::uint32_t cell : changed_cells_)
            changed_[cell] = false;
        changed_cells_.clear();
        if (all_touched_)
            for (std::uint32_t cell = 0; cell < lengths_.size(); ++cell)
                work_out(cell);
        else
            for (const std::uint32_t cell : touched_)
                work_out(cell);
        touched_.clear();
        all_touched_ = false;
        started_ = true;
    }

    void NearbyMetal::work_out(std::uint32_t cell)
    {
        const std::size_t at = cell / std::size_t(cells_per_layer());
        const Layer &layer = layers_[at];
        const double length = double(lengths_[cell]) / area(cell), fixed = fixed_area_[cell];
        // The two parts keep their proportion where together they are over 1.
        const auto steps = [](double signals, double power) -> Steps {
            const double sum = signals + power;
            const std::uint8_t all = std::uint8_t(std::lround(std::clamp(sum, 0.0, 1.0) * kSteps));
            return {.all = all, .power = sum > 0.0 ? std::uint8_t(std::lround(all * (power / sum))) : std::uint8_t(0)};
        };
        const double free = std::max(1.0 - fixed, kLeastFree);
        const Steps beside = steps(length * layer.pitch / free, fixed_tracks_[cell] / free);
        const Steps covered = steps(length * layer.width, fixed);
        if (started_)
        {
            if (beside != beside_[cell] && layer.table)
                mark(cell);
            // The wires that are so many layers up, and see this one as `cover`.
            const auto reaches = [&](std::ptrdiff_t up, Cover cover) {
                const std::ptrdiff_t to = std::ptrdiff_t(at) + up;
                if (to >= 0 && to < std::ptrdiff_t(layers_.size()) && layers_[std::size_t(to)].table && layers_[std::size_t(to)].table->varies(cover))
                    mark(std::uint32_t(std::int64_t(cell) + up * cells_per_layer()));
            };
            if (covered != covered_[cell])
            {
                reaches(-1, Cover::ABOVE);
                reaches(1, Cover::BELOW);
            }
            // Whose metal it is matters on the next layers alone.
            if (covered.all != covered_[cell].all)
            {
                reaches(-2, Cover::ABOVE_2);
                reaches(2, Cover::BELOW_2);
            }
        }
        beside_[cell] = beside;
        covered_[cell] = covered;
    }

    void NearbyMetal::mark(std::uint32_t cell)
    {
        if (changed_[cell])
            return;
        changed_[cell] = true;
        changed_cells_.push_back(cell);
    }

    bool NearbyMetal::changed(std::span<const Piece> pieces) const
    {
        return !changed_cells_.empty() && std::ranges::any_of(pieces, [&](const Piece &piece) { return changed_[piece.cell]; });
    }

    NearbyMetal::Share NearbyMetal::share(const std::vector<Steps> &steps, std::uint32_t layer, le::Point at) const
    {
        const std::size_t in = slot(layer);
        if (in == layers_.size())
            return {};
        const Steps here = steps[cell(in, column(at.x), row(at.y))];
        return {.all = double(here.all) / kSteps, .power = double(here.power) / kSteps};
    }

    NearbyMetal::Share NearbyMetal::beside(std::uint32_t layer, le::Point at) const { return share(beside_, layer, at); }
    NearbyMetal::Share NearbyMetal::covered(std::uint32_t layer, le::Point at) const { return share(covered_, layer, at); }

    NearbyMetal::Farads NearbyMetal::farads(const Span &span) const
    {
        const std::size_t at = slot(span.layer);
        if (at == layers_.size() || !layers_[at].table)
            return {};
        Farads sum;
        // Always from the left or the bottom, so that a wire gives the same
        // from either end.
        walk(span, [&](std::uint32_t cell, std::int64_t length) {
            const auto covered = [&](std::ptrdiff_t up) -> Steps {
                const std::ptrdiff_t of = std::ptrdiff_t(at) + up;
                return of >= 0 && of < std::ptrdiff_t(layers_.size()) ? covered_[std::size_t(of) * std::size_t(cells_per_layer()) + cell] : Steps{};
            };
            const Steps beside = beside_[at * std::size_t(cells_per_layer()) + cell], above = covered(1), below = covered(-1);
            const Capacitance per_um = layers_[at].table->at({.beside = beside.all, .covers = {above.all, below.all, covered(2).all, covered(-2).all}});
            const double farads = double(length) * farads_;
            sum.ground += farads * per_um.ground;
            // Each part is shared out as the metal that it goes to is.
            const auto add = [&](double part, Steps steps) {
                const double power = steps.all > 0 ? double(steps.power) / steps.all : 1.0;
                sum.ground += farads * part * power;
                sum.coupling += farads * part * (1.0 - power);
            };
            add(per_um.beside, beside);
            add(per_um.over, above);
            add(per_um.under, below);
        });
        return sum;
    }

    FixedMetal::FixedMetal(const NearbyMetal &grid)
        : grid_(grid), area_(grid.lengths_.size()), under_(grid.lengths_.size()), sides_(grid.lengths_.size()), straps_(grid.layers_.size())
    {
    }

    void FixedMetal::add(std::uint32_t layer, const le::Rect &box)
    {
        const std::size_t slot = grid_.slot(layer);
        if (slot == grid_.layers_.size() || box.ur.x <= box.ll.x || box.ur.y <= box.ll.y)
            return;
        add_area(slot, box);
        if (grid_.layers_[slot].horizontal)
        {
            add_side(slot, box.ll, {box.ur.x, box.ll.y});
            add_side(slot, {box.ll.x, box.ur.y}, box.ur);
        }
        else
        {
            add_side(slot, box.ll, {box.ll.x, box.ur.y});
            add_side(slot, {box.ur.x, box.ll.y}, box.ur);
        }
    }

    void FixedMetal::add(std::uint32_t layer, std::span<const le::Point> outline)
    {
        const std::size_t slot = grid_.slot(layer);
        if (slot == grid_.layers_.size() || outline.size() < 3)
            return;
        // The area is what is under the sides that run one way less what is
        // under those that run the other way.
        double twice = 0.0;
        for (std::size_t i = 0; i < outline.size(); ++i)
        {
            const le::Point a = outline[i], b = outline[(i + 1) % outline.size()];
            twice += double(b.x - a.x) * double(a.y + b.y - 2 * grid_.die_.ll.y);
        }
        for (std::size_t i = 0; i < outline.size(); ++i)
        {
            const le::Point a = outline[i], b = outline[(i + 1) % outline.size()];
            const int sign = (b.x > a.x) == (twice > 0.0) ? 1 : -1;
            // A slanted side is taken as steps, eight or more to a grid cell.
            const std::int64_t steps = 1 + std::min(std::abs(b.x - a.x), std::abs(b.y - a.y)) * 8 / grid_.size_;
            le::Point from = a;
            for (std::int64_t step = 1; step <= steps; ++step)
            {
                const le::Point to{a.x + (b.x - a.x) * step / steps, a.y + (b.y - a.y) * step / steps};
                add_under(slot, std::min(from.x, to.x), std::max(from.x, to.x), (from.y + to.y) / 2, sign);
                from = to;
            }
            if (grid_.layers_[slot].horizontal ? a.y == b.y : a.x == b.x)
                add_side(slot, a, b);
        }
    }

    // What is under `top`, down to the bottom of the die.
    void FixedMetal::add_under(std::size_t slot, std::int64_t left, std::int64_t right, std::int64_t top, int sign)
    {
        const le::Rect &die = grid_.die_;
        left = std::max(left, die.ll.x);
        right = std::min(right, die.ur.x);
        top = std::min(top, die.ur.y);
        if (left >= right || top <= die.ll.y)
            return;
        const std::int64_t row = grid_.row(top);
        for_columns(left, right, [&](std::int64_t column, std::int64_t width) {
            area_[grid_.cell(slot, column, row)] += sign * width * (top - (die.ll.y + row * grid_.size_));
            if (row > 0)
                under_[grid_.cell(slot, column, row - 1)] += sign * width;
        });
    }

    void FixedMetal::add_area(std::size_t slot, const le::Rect &box)
    {
        const le::Rect &die = grid_.die_;
        const std::int64_t left = std::max(box.ll.x, die.ll.x), right = std::min(box.ur.x, die.ur.x);
        const std::int64_t bottom = std::max(box.ll.y, die.ll.y), top = std::min(box.ur.y, die.ur.y);
        if (left >= right || bottom >= top)
            return;
        for (std::int64_t row = grid_.row(bottom), last = grid_.row(top); row <= last; ++row)
        {
            const std::int64_t low = std::max(bottom, die.ll.y + row * grid_.size_), high = row == last ? top : die.ll.y + (row + 1) * grid_.size_;
            for_columns(left, right, [&](std::int64_t column, std::int64_t width) { area_[grid_.cell(slot, column, row)] += width * (high - low); });
        }
    }

    // Calls each(column, width) for the columns from `left` to `right`, which
    // are in the die.
    template <class Each>
    void FixedMetal::for_columns(std::int64_t left, std::int64_t right, Each &&each) const
    {
        const std::int64_t start = grid_.die_.ll.x, size = grid_.size_;
        for (std::int64_t column = grid_.column(left), last = grid_.column(right); column <= last; ++column)
            each(column, (column == last ? right : start + (column + 1) * size) - std::max(left, start + column * size));
    }

    void FixedMetal::add_side(std::size_t slot, le::Point from, le::Point to)
    {
        // A side on the edge of the die or outside it has no tracks beside it.
        const le::Rect &die = grid_.die_;
        const bool across = from.y == to.y;
        if (across ? from.y <= die.ll.y || from.y >= die.ur.y : from.x <= die.ll.x || from.x >= die.ur.x)
            return;
        const le::Point low{std::clamp(std::min(from.x, to.x), die.ll.x, die.ur.x), std::clamp(std::min(from.y, to.y), die.ll.y, die.ur.y)};
        const le::Point high{std::clamp(std::max(from.x, to.x), die.ll.x, die.ur.x), std::clamp(std::max(from.y, to.y), die.ll.y, die.ur.y)};
        grid_.walk({.layer = 0, .from = low, .to = high},
                   [&](std::uint32_t cell, std::int64_t length) { sides_[cell + std::uint32_t(std::int64_t(slot) * grid_.cells_per_layer())] += length; });
    }

    void FixedMetal::set_straps(std::uint32_t layer, double width_um, double pitch_um, double dbu_per_um)
    {
        const std::size_t slot = grid_.slot(layer);
        if (slot < grid_.layers_.size())
            straps_[slot] = {width_um / pitch_um, grid_.layers_[slot].pitch / (pitch_um * dbu_per_um)};
    }
}
