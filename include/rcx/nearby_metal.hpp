#pragma once
// The metal near a net's wires, which their capacitance goes to: how many of
// the tracks beside a wire are in use, and how much of the layers above and
// below is covered. It comes from the wires estimated for every net and from
// the power grid, as shares of the cells of a coarse grid over the die.

#include "rcx/wires.hpp"

#include <le/extension.hpp>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rcx
{
    /// @brief A straight wire on a routing layer, an index into Wires::layers.
    struct Span
    {
        std::uint32_t layer = 0;
        le::Point from, to;
    };

    class FixedMetal;

    class NearbyMetal
    {
    public:
        /// @brief A grid cell is as wide as this many tracks of the lowest
        /// layer that wires go on, or wider if that makes more than kMostCells.
        static constexpr std::int64_t kTracks = 30;
        static constexpr std::int64_t kMostCells = 2'000'000;
        /// @brief Shares are rounded to hundredths, so that a small change
        /// nearby leaves most nets' capacitance as it is.
        static constexpr int kSteps = AveragedTable::kSteps;

        /// @brief Whether any wire's capacitance depends on nearby metal.
        static bool matters(const Wires &wires);

        /// @brief An empty grid over the box of the die, or what's missing.
        static std::expected<NearbyMetal, std::string> make(const le::Rect &die, const Wires &wires);

        const le::Rect &die() const { return die_; }
        /// @brief The side of a grid cell, in dbu. Those at the right and top
        /// edges are from half to one and a half of it.
        std::int64_t cell_size() const { return size_; }

        /// @brief How much of a net's wires is in one grid cell on one layer.
        struct Piece
        {
            std::uint32_t cell = 0;
            std::int32_t length = 0; // dbu

            friend bool operator==(const Piece &, const Piece &) = default;
        };
        /// @brief A net's, in rising order of cell: the same for the same
        /// wires in any order.
        std::vector<Piece> pieces(std::span<const Span> spans) const;

        // What is there. Shares follow at the next refresh().
        void add(std::span<const Piece> pieces) { count(pieces, 1); }
        void remove(std::span<const Piece> pieces) { count(pieces, -1); }
        /// @brief Takes the place of the fixed metal there was.
        void set_fixed(const FixedMetal &fixed);

        /// @brief Works out the shares again wherever something changed.
        void refresh();
        /// @brief Whether the last refresh() changed the capacitance of a net
        /// with these pieces. Always false after the first.
        bool changed(std::span<const Piece> pieces) const;

        /// @brief A share, and how much of it is the power grid's: the rest is
        /// signals' wires.
        struct Share
        {
            double all = 0.0, power = 0.0;
        };
        /// @brief The share of the tracks beside a wire on `layer` that are in
        /// use, and the share of `layer` that is covered, around a point.
        Share beside(std::uint32_t layer, le::Point at) const;
        Share covered(std::uint32_t layer, le::Point at) const;

        /// @brief A wire's capacitance in farads, by its layer's table: coupling
        /// to signals' wires, and the rest to ground. 0 on a layer without one.
        struct Farads
        {
            double ground = 0.0, coupling = 0.0;
        };
        Farads farads(const Span &span) const;

    private:
        friend class FixedMetal;
        struct Layer
        {
            double width = 0.0, pitch = 0.0; // dbu
            std::optional<AveragedTable> table; // of a layer that wires go on
            bool horizontal = false;
        };
        // A share in steps, each rounded.
        struct Steps
        {
            std::uint8_t all = 0, power = 0;

            friend bool operator==(const Steps &, const Steps &) = default;
        };

        NearbyMetal() = default;
        std::uint32_t cell(std::size_t slot, std::int64_t column, std::int64_t row) const
        {
            return std::uint32_t((std::int64_t(slot) * rows_ + row) * columns_ + column);
        }
        std::int64_t column(std::int64_t x) const { return std::clamp((x - die_.ll.x) / size_, std::int64_t(0), columns_ - 1); }
        std::int64_t row(std::int64_t y) const { return std::clamp((y - die_.ll.y) / size_, std::int64_t(0), rows_ - 1); }
        std::int64_t cells_per_layer() const { return columns_ * rows_; }
        // Where a layer is in layers_, or past the end if nothing depends on it.
        std::size_t slot(std::uint32_t layer) const { return layer < first_ ? layers_.size() : std::min<std::size_t>(layer - first_, layers_.size()); }
        template <class Each>
        void walk(const Span &span, Each &&each) const;
        double area(std::uint32_t cell) const;
        Share share(const std::vector<Steps> &steps, std::uint32_t layer, le::Point at) const;
        void count(std::span<const Piece> pieces, int sign);
        void work_out(std::uint32_t cell);
        void mark(std::uint32_t cell);

        le::Rect die_{};
        std::int64_t size_ = 1, columns_ = 1, rows_ = 1;
        double farads_ = 0.0; // of 1 fF per micron, for each dbu
        // From below the lowest layer that wires go on to above the highest, by
        // as many as the tables look at; first_ is the first one's index in
        // Wires::layers.
        std::uint32_t first_ = 0;
        std::vector<Layer> layers_;

        // By layer, then row, then column.
        std::vector<std::int64_t> lengths_;    // of the nets' wires, dbu
        std::vector<float> fixed_area_;        // the share that fixed metal covers
        std::vector<float> fixed_tracks_;      // the share of the tracks that its sides take up
        std::vector<Steps> beside_, covered_;

        bool started_ = false; // refresh() ran
        bool all_touched_ = true;
        std::vector<std::uint32_t> touched_;       // cells to work out again
        std::vector<bool> changed_;                // by cell, from the last refresh()
        std::vector<std::uint32_t> changed_cells_; // those that are set
    };

    /// @brief Metal that isn't a net's estimated wires: the power grid. Its
    /// sums are of whole numbers, so they don't depend on the order of adding.
    class FixedMetal
    {
    public:
        /// @brief For a grid that has to outlive it.
        explicit FixedMetal(const NearbyMetal &grid);

        /// @brief Adds a rectangle on a routing layer.
        void add(std::uint32_t layer, const le::Rect &box);
        /// @brief Adds a polygon.
        void add(std::uint32_t layer, std::span<const le::Point> outline);
        /// @brief Puts straps all over a layer, one every `pitch_um`, in place
        /// of what is added to it.
        void set_straps(std::uint32_t layer, double width_um, double pitch_um, double dbu_per_um);

    private:
        friend class NearbyMetal;
        void add_area(std::size_t slot, const le::Rect &box);
        void add_under(std::size_t slot, std::int64_t left, std::int64_t right, std::int64_t top, int sign);
        template <class Each>
        void for_columns(std::int64_t left, std::int64_t right, Each &&each) const;
        void add_side(std::size_t slot, le::Point from, le::Point to);

        const NearbyMetal &grid_;
        std::vector<std::int64_t> area_;  // dbu^2
        std::vector<std::int64_t> under_; // dbu of its width, covered from top to bottom from this cell down
        std::vector<std::int64_t> sides_; // dbu, of the sides that run along the layer's direction
        // By layer: the area covered and the tracks taken up, as shares.
        std::vector<std::optional<std::pair<double, double>>> straps_;
    };
}
