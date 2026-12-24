#pragma once
// Where a design's leaf pins and top ports are, from its Layout.

#include "rcx/network.hpp"

#include <le/extension.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rcx
{
    /// @brief Rotates, mirrors and moves a cell's or block's own coordinates
    /// into its parent's.
    struct Transform
    {
        // x' = xx * x + xy * y + dx, y' = yx * x + yy * y + dy
        std::int64_t xx = 1, xy = 0, yx = 0, yy = 1;
        std::int64_t dx = 0, dy = 0;

        le::Point apply(le::Point p) const { return {xx * p.x + xy * p.y + dx, yx * p.x + yy * p.y + dy}; }
        /// @brief Applies `inner`, then this.
        Transform operator*(const Transform &inner) const;

        friend bool operator==(const Transform &, const Transform &) = default;
    };

    /// @brief A cell with the box `box`, in its own coordinates, placed with
    /// the lower left corner of its turned box at `location`.
    Transform place(le::Orientation orientation, const le::Rect &box, le::Point location);

    /// @brief The placed pins and ports of one top design. It keeps which
    /// Placement each leaf has and where each cell's pins are, and is told
    /// what changed (leaf_changed, placement_changed, ports_changed); anything
    /// else, such as a cell's Abstract or a block's Placement, needs a new one.
    /// Where a cell is placed is read each time.
    class PlacedPins
    {
    public:
        using Index = le::FlatConnectivity::Index;
        static constexpr Index none = le::FlatConnectivity::none;

        PlacedPins(const le::ext::ReadView &view, const le::FlatConnectivity &flat, le::LayoutId layout, const Wires &wires);

        /// @brief Whether a leaf's cell has a place in the Layout.
        bool placed(const le::Root &root, Index leaf) const;
        /// @brief Where a leaf's pin is, or nullopt if the cell isn't placed.
        /// A pin with no shapes is at the middle of its cell; `shapeless`
        /// says so.
        std::optional<Terminal> pin(const le::Root &root, const le::FlatConnectivity &flat, Index pin, bool &shapeless) const;
        /// @brief Where a top port is, or nullopt if it has no place.
        std::optional<Terminal> port(Index port) const { return ports_[port]; }

        /// @brief Finds a leaf's Placement again: a new leaf, or one whose
        /// Placement or design changed.
        void leaf_changed(const le::ext::ReadView &view, const le::FlatConnectivity &flat, Index leaf);
        /// @brief Finds the leaves a changed Placement was or is now of,
        /// again, and adds them to `leaves`. False if it's a block's, so that
        /// this must be made again.
        bool placement_changed(const le::ext::ReadView &view, const le::FlatConnectivity &flat, le::PlacementId placement, std::vector<Index> &leaves);
        /// @brief Reads where every top port is again.
        void ports_changed(const le::ext::ReadView &view, const le::FlatConnectivity &flat);
        /// @brief Whether the die area of a Layout below the top one says where
        /// something is: a block with a Layout of its own, or a cell with no
        /// Abstract to give its box.
        bool uses_die_areas() const { return !block_placements_.empty() || cell_without_box_; }
        /// @brief The leaves an Instance occurs as.
        std::vector<Index> leaves_of(const le::Root &root, const le::FlatConnectivity &flat, le::InstanceId instance) const;

        /// @brief The top Layout and each placed block's own, with where it is.
        std::vector<std::pair<le::LayoutId, Transform>> layouts() const;
        /// @brief The box of the top Layout's die area, if it has one.
        std::optional<le::Rect> die(const le::ext::ReadView &view) const;

    private:
        // A cell: its box and its pins, in its own coordinates.
        struct Cell
        {
            le::Rect box{};
            std::unordered_map<std::string, Terminal> pins;
        };
        // What the leaves of one hierarchical occurrence are placed in: the
        // top Layout, or a placed block's own.
        struct Frame
        {
            le::LayoutId layout;
            Transform transform;
            /// @brief The occurrence whose Layout it is.
            Index block = 0;
        };

        // Which of an Instance's Placements is the one at `hier`: whose name is
        // the path to it, else the oldest. Where the Instance occurs more than
        // once, only the name tells.
        le::PlacementId find_placement(const le::ext::ReadView &view, const le::FlatConnectivity &flat, Index hier, le::InstanceId instance) const;
        // The Instance a Placement in the Layout of `block` names, as an
        // occurrence in the top; an invalid one if its name isn't such a path.
        le::OccurrenceOf<le::InstanceId> named(const le::ext::ReadView &view, const le::FlatConnectivity &flat, Index block,
                                               const le::PlacementData &placement) const;
        // The leaves named by the Placement of an Instance that occurs more
        // than once: one for each place its Layout has.
        std::vector<Index> named_leaves(const le::ext::ReadView &view, const le::FlatConnectivity &flat, const le::PlacementData &placement) const;
        bool occurs_once(le::SchematicId schematic) const;
        void set_placement(const le::ext::ReadView &view, Index leaf, le::PlacementId placement);
        // Reads a cell's pins, once. pin() may run on several threads, so a
        // leaf's cell is read when its Placement is found.
        void add_cell(const le::ext::ReadView &view, le::DesignId design);
        std::optional<Terminal> terminal(const le::ext::ReadView &view, const std::vector<le::ShapeId> &shapes) const;

        le::LayoutId layout_;
        std::unordered_map<le::LayerId, std::uint32_t> layers_;
        std::unordered_map<le::DesignId, Cell> cells_;
        bool cell_without_box_ = false; // one whose Abstract gives none
        std::vector<Frame> frames_; // by hierarchical occurrence
        std::unordered_map<le::LayoutId, std::vector<Index>> layout_blocks_; // the Frame::block of each
        std::unordered_map<le::SchematicId, std::vector<Index>> schematic_hiers_;
        std::vector<le::PlacementId> leaf_placements_;
        // The other way: several where the Placement is in the Layout of a
        // block that's placed several times.
        std::unordered_multimap<le::PlacementId, Index> placement_leaves_;
        std::unordered_set<le::PlacementId> block_placements_; // those of blocks with a Layout, placed or not
        std::vector<std::optional<Terminal>> ports_;
    };
}
