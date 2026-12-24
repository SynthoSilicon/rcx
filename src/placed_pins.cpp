#include "rcx/placed_pins.hpp"

#include <algorithm>
#include <ranges>

namespace rcx
{
    namespace
    {
        bool has_place(const le::PlacementData &placement)
        {
            return placement.location && placement.placement_status != le::PlacementStatus::UNPLACED;
        }

        le::Point middle(const le::Rect &box) { return {(box.ll.x + box.ur.x) / 2, (box.ll.y + box.ur.y) / 2}; }

        std::optional<le::Rect> box_of(const le::ext::ReadView &view, le::ShapeId shape)
        {
            if (!view.root().get_shape(shape))
                return std::nullopt;
            const std::expected<le::Rect, std::string> box = view.shape_bbox({le::GeometryId(shape)});
            return box ? std::optional(*box) : std::nullopt;
        }

        // What a placement point aligns the lower left corner of: an
        // Abstract's SIZE box, which its ORIGIN shifts, or its boundary.
        std::optional<le::Rect> abstract_box(const le::ext::ReadView &view, le::AbstractId id)
        {
            const le::AbstractData *abstract = view.root().get_abstract(id);
            if (!abstract)
                return std::nullopt;
            if (!abstract->size)
                return box_of(view, view.root().get_abstract_boundary(id));
            const le::Point origin = abstract->origin.value_or(le::Point{0, 0});
            return le::Rect{{-origin.x, -origin.y}, {abstract->size->x - origin.x, abstract->size->y - origin.y}};
        }

        std::optional<le::Rect> layout_box(const le::ext::ReadView &view, le::LayoutId id)
        {
            return view.root().get_layout(id) ? box_of(view, view.root().get_layout_diearea(id)) : std::nullopt;
        }
    }

    Transform Transform::operator*(const Transform &inner) const
    {
        const le::Point move = apply({inner.dx, inner.dy});
        return {.xx = xx * inner.xx + xy * inner.yx,
                .xy = xx * inner.xy + xy * inner.yy,
                .yx = yx * inner.xx + yy * inner.yx,
                .yy = yx * inner.xy + yy * inner.yy,
                .dx = move.x,
                .dy = move.y};
    }

    Transform place(le::Orientation orientation, const le::Rect &box, le::Point location)
    {
        Transform turn;
        switch (orientation)
        {
            using enum le::Orientation;
        case N: break;
        case W: turn = {.xx = 0, .xy = -1, .yx = 1, .yy = 0}; break;
        case S: turn = {.xx = -1, .xy = 0, .yx = 0, .yy = -1}; break;
        case E: turn = {.xx = 0, .xy = 1, .yx = -1, .yy = 0}; break;
        case FN: turn = {.xx = -1, .xy = 0, .yx = 0, .yy = 1}; break;
        case FS: turn = {.xx = 1, .xy = 0, .yx = 0, .yy = -1}; break;
        case FE: turn = {.xx = 0, .xy = -1, .yx = -1, .yy = 0}; break;
        case FW: turn = {.xx = 0, .xy = 1, .yx = 1, .yy = 0}; break;
        }
        const le::Point a = turn.apply(box.ll), b = turn.apply(box.ur);
        turn.dx = location.x - std::min(a.x, b.x);
        turn.dy = location.y - std::min(a.y, b.y);
        return turn;
    }

    PlacedPins::PlacedPins(const le::ext::ReadView &view, const le::FlatConnectivity &flat, le::LayoutId layout, const Wires &wires) : layout_(layout)
    {
        for (std::uint32_t layer = 0; layer < wires.layers.size(); ++layer)
            layers_.emplace(wires.layers[layer].id, layer);

        const le::Root &root = view.root();
        const std::span<const le::FlatConnectivity::Hier> hiers = flat.hiers();
        for (Index hier = 0; hier < hiers.size(); ++hier)
            schematic_hiers_[hiers[hier].schematic].push_back(hier);
        // Parents come first.
        frames_.reserve(hiers.size());
        frames_.push_back({.layout = layout, .transform = {}, .block = 0});
        layout_blocks_[layout].push_back(0);
        for (Index hier = 1; hier < hiers.size(); ++hier)
        {
            const Frame parent = frames_[hiers[hier].parent];
            frames_.push_back(parent);
            const le::InstanceData *instance = root.get_instance(hiers[hier].instance);
            if (!instance || !root.get_layout(root.get_design_layout(instance->reference_design)))
                continue;
            const le::PlacementId id = find_placement(view, flat, hiers[hier].parent, hiers[hier].instance);
            const le::PlacementData *placement = root.get_placement(id);
            if (!placement)
                continue;
            block_placements_.insert(id);
            if (!has_place(*placement))
                continue;
            const le::LayoutId own = root.get_design_layout(instance->reference_design);
            const Transform turn =
                place(placement->orientation.value_or(le::Orientation::N), layout_box(view, own).value_or(le::Rect{}), *placement->location);
            frames_[hier] = {.layout = own, .transform = parent.transform * turn, .block = hier};
            layout_blocks_[own].push_back(hier);
        }

        leaf_placements_.resize(flat.leaves().size());
        for (Index leaf = 0; leaf < flat.leaves().size(); ++leaf)
            if (occurs_once(hiers[flat.leaves()[leaf].hier].schematic))
                leaf_changed(view, flat, leaf);
        // The others by the Placements' names. Looking for each leaf's among
        // its Instance's would take the square of how often it occurs.
        for (const le::LayoutId id : layout_blocks_ | std::views::keys)
            for (const le::PlacementId placement_id : root.get_layout_placements(id))
            {
                const le::PlacementData &placement = *root.get_placement(placement_id);
                const le::InstanceData *instance = root.get_instance(placement.instance);
                if (!instance || occurs_once(instance->schematic))
                    continue;
                for (const Index leaf : named_leaves(view, flat, placement))
                    if (!leaf_placements_[leaf].valid() || placement_id < leaf_placements_[leaf])
                        set_placement(view, leaf, placement_id);
            }
        ports_changed(view, flat);
    }

    bool PlacedPins::occurs_once(le::SchematicId schematic) const
    {
        const auto it = schematic_hiers_.find(schematic);
        return it == schematic_hiers_.end() || it->second.size() == 1;
    }

    le::OccurrenceOf<le::InstanceId> PlacedPins::named(const le::ext::ReadView &view, const le::FlatConnectivity &flat, Index block,
                                                       const le::PlacementData &placement) const
    {
        const auto found = view.get_instance_occurrences_by_path(flat.hiers()[block].schematic, placement.name);
        if (!found || found->size() != 1 || found->front().id != placement.instance)
            return {};
        le::OccurrenceOf<le::InstanceId> named{.id = placement.instance, .occurrence = flat.path(block)};
        const auto &below = found->front().occurrence.path;
        named.occurrence.path.insert(named.occurrence.path.end(), below.begin(), below.end());
        return named;
    }

    std::vector<PlacedPins::Index> PlacedPins::named_leaves(const le::ext::ReadView &view, const le::FlatConnectivity &flat,
                                                            const le::PlacementData &placement) const
    {
        std::vector<Index> leaves;
        if (const auto blocks = layout_blocks_.find(placement.layout); blocks != layout_blocks_.end())
            for (const Index block : blocks->second)
                // A leaf in a block with a Layout of its own is placed there.
                if (const Index leaf = flat.leaf(named(view, flat, block, placement)); leaf != none && frames_[flat.leaves()[leaf].hier].block == block)
                    leaves.push_back(leaf);
        return leaves;
    }

    le::PlacementId PlacedPins::find_placement(const le::ext::ReadView &view, const le::FlatConnectivity &flat, Index hier,
                                               le::InstanceId instance) const
    {
        const le::Root &root = view.root();
        const Frame &frame = frames_[hier];
        std::vector<le::PlacementId> found;
        for (const le::PlacementId id : root.get_instance_placements(instance))
            if (const le::PlacementData *placement = root.get_placement(id); placement && placement->layout == frame.layout)
                found.push_back(id);
        const bool once = occurs_once(flat.hiers()[hier].schematic);
        if (found.empty() || (once && found.size() == 1))
            return found.empty() ? le::PlacementId{} : found.front();

        std::ranges::sort(found);
        const le::OccurrenceOf<le::InstanceId> wanted{.id = instance, .occurrence = flat.path(hier)};
        for (const le::PlacementId id : found)
            if (named(view, flat, frame.block, *root.get_placement(id)) == wanted)
                return id;
        return once ? found.front() : le::PlacementId{};
    }

    void PlacedPins::set_placement(const le::ext::ReadView &view, Index leaf, le::PlacementId placement)
    {
        const auto [begin, end] = placement_leaves_.equal_range(leaf_placements_[leaf]);
        for (auto it = begin; it != end; ++it)
            if (it->second == leaf)
            {
                placement_leaves_.erase(it);
                break;
            }
        leaf_placements_[leaf] = placement;
        if (!placement.valid())
            return;
        placement_leaves_.emplace(placement, leaf);
        add_cell(view, view.root().get_placement(placement)->reference_design);
    }

    void PlacedPins::add_cell(const le::ext::ReadView &view, le::DesignId design)
    {
        const auto [it, added] = cells_.try_emplace(design);
        if (!added)
            return;
        Cell &cell = it->second;
        const le::Root &root = view.root();
        const le::AbstractId abstract = root.get_design_abstract(design);
        const std::optional<le::Rect> box = abstract_box(view, abstract);
        cell_without_box_ |= !box;
        cell.box = box.or_else([&] { return layout_box(view, root.get_design_layout(design)); }).value_or(le::Rect{});
        if (!root.get_abstract(abstract))
            return;
        for (const le::TerminalId id : root.get_abstract_terminals(abstract))
            // A terminal's ports are joined inside the cell: the first will do.
            for (const le::TerminalPortId port : root.get_terminal_ports(id))
                if (const std::optional<Terminal> at = terminal(view, root.get_terminal_port_shapes(port)))
                {
                    cell.pins.emplace(root.get_terminal(id)->name, *at);
                    break;
                }
    }

    // The middle of the shapes on the highest routing layer they use, where a
    // router would reach them.
    std::optional<Terminal> PlacedPins::terminal(const le::ext::ReadView &view, const std::vector<le::ShapeId> &shapes) const
    {
        std::optional<std::uint32_t> highest;
        std::vector<le::GeometryId> on_it;
        for (const le::ShapeId id : shapes)
        {
            const le::ShapeData *shape = view.root().get_shape(id);
            const auto layer = shape ? layers_.find(shape->layer) : layers_.end();
            if (layer == layers_.end() || (highest && layer->second < *highest))
                continue;
            if (!highest || layer->second > *highest)
                on_it.clear();
            highest = layer->second;
            on_it.push_back(le::GeometryId(id));
        }
        if (!highest)
            return std::nullopt;
        const std::expected<le::Rect, std::string> box = view.shape_bbox(on_it);
        if (!box)
            return std::nullopt;
        return Terminal{.at = middle(*box), .layer = *highest};
    }

    bool PlacedPins::placed(const le::Root &root, Index leaf) const
    {
        const le::PlacementData *placement = root.get_placement(leaf_placements_[leaf]);
        return placement && has_place(*placement);
    }

    std::optional<Terminal> PlacedPins::pin(const le::Root &root, const le::FlatConnectivity &flat, Index pin, bool &shapeless) const
    {
        const Index leaf = flat.pins()[pin].leaf;
        if (!placed(root, leaf))
            return std::nullopt;
        const le::PlacementData &placement = *root.get_placement(leaf_placements_[leaf]);
        const Cell &cell = cells_.at(placement.reference_design);
        Terminal terminal{.at = middle(cell.box), .layer = 0};
        const auto it = cell.pins.find(root.get_pin(flat.pins()[pin].pin)->name);
        shapeless = it == cell.pins.end();
        if (!shapeless)
            terminal = it->second;
        const Transform &frame = frames_[flat.leaves()[leaf].hier].transform;
        terminal.at = frame.apply(place(placement.orientation.value_or(le::Orientation::N), cell.box, *placement.location).apply(terminal.at));
        return terminal;
    }

    void PlacedPins::leaf_changed(const le::ext::ReadView &view, const le::FlatConnectivity &flat, Index leaf)
    {
        if (leaf >= leaf_placements_.size())
            leaf_placements_.resize(leaf + 1);
        const le::FlatConnectivity::Leaf &data = flat.leaves()[leaf];
        set_placement(view, leaf, data.removed ? le::PlacementId{} : find_placement(view, flat, data.hier, data.instance));
    }

    std::vector<PlacedPins::Index> PlacedPins::leaves_of(const le::Root &root, const le::FlatConnectivity &flat, le::InstanceId instance) const
    {
        std::vector<Index> leaves;
        const le::InstanceData *data = root.get_instance(instance);
        const auto hiers = data ? schematic_hiers_.find(data->schematic) : schematic_hiers_.end();
        if (hiers == schematic_hiers_.end())
            return leaves;
        for (const Index hier : hiers->second)
            if (const Index leaf = flat.leaf({.id = instance, .occurrence = flat.path(hier)}); leaf != none)
                leaves.push_back(leaf);
        return leaves;
    }

    bool PlacedPins::placement_changed(const le::ext::ReadView &view, const le::FlatConnectivity &flat, le::PlacementId placement,
                                       std::vector<Index> &leaves)
    {
        if (block_placements_.contains(placement))
            return false;
        const le::Root &root = view.root();
        // Those it was of, then those it is of now.
        std::vector<Index> touched;
        const auto [begin, end] = placement_leaves_.equal_range(placement);
        for (auto it = begin; it != end; ++it)
            touched.push_back(it->second);
        const le::PlacementData *data = root.get_placement(placement);
        if (const le::InstanceData *instance = data ? root.get_instance(data->instance) : nullptr)
        {
            const bool once = occurs_once(instance->schematic);
            // A block's, which may give its cells a Layout to be in.
            if (root.get_layout(root.get_design_layout(instance->reference_design)))
                if (const auto hiers = schematic_hiers_.find(instance->schematic); hiers != schematic_hiers_.end())
                {
                    le::Occurrence path = flat.path(hiers->second.front());
                    path.path.push_back(data->instance);
                    if (flat.hier(path) != none)
                        return false;
                }
            const std::vector<Index> now = once ? leaves_of(root, flat, data->instance) : named_leaves(view, flat, *data);
            touched.insert(touched.end(), now.begin(), now.end());
        }
        for (const Index leaf : touched)
        {
            leaf_changed(view, flat, leaf);
            leaves.push_back(leaf);
        }
        return true;
    }

    std::vector<std::pair<le::LayoutId, Transform>> PlacedPins::layouts() const
    {
        std::vector<std::pair<le::LayoutId, Transform>> layouts;
        for (Index hier = 0; hier < frames_.size(); ++hier)
            if (frames_[hier].block == hier)
                layouts.emplace_back(frames_[hier].layout, frames_[hier].transform);
        return layouts;
    }

    std::optional<le::Rect> PlacedPins::die(const le::ext::ReadView &view) const { return layout_box(view, layout_); }

    void PlacedPins::ports_changed(const le::ext::ReadView &view, const le::FlatConnectivity &flat)
    {
        const le::Root &root = view.root();
        ports_.assign(flat.ports().size(), std::nullopt);
        if (flat.ports().empty())
            return;
        // By name; else the only one linked to the port's net.
        std::unordered_map<le::NetId, std::vector<le::PhysicalPortId>> by_net;
        for (const le::PhysicalPortId id : root.get_layout_physical_ports(layout_))
            if (const le::PhysicalPortData *data = root.get_physical_port(id); data->net.valid())
                by_net[data->net].push_back(id);
        for (Index port = 0; port < ports_.size(); ++port)
        {
            const le::PortData &data = *root.get_port(flat.ports()[port].port);
            le::PhysicalPortId id = root.get_physical_port_by_name(layout_, data.name);
            if (!root.get_physical_port(id))
                if (const auto it = by_net.find(data.net); it != by_net.end() && it->second.size() == 1)
                    id = it->second.front();
            const le::PhysicalPortData *physical = root.get_physical_port(id);
            if (!physical)
                continue;
            for (const le::PhysicalPortSegmentId segment_id : root.get_physical_port_segments(id))
            {
                const le::PhysicalPortSegmentData &segment = *root.get_physical_port_segment(segment_id);
                // Its shapes are in the Layout's coordinates once it has a place.
                const std::optional<le::Point> location = segment.location ? segment.location : physical->location;
                const auto status = segment.placement_status ? segment.placement_status : physical->placement_status;
                if (!location || status == le::PlacementStatus::UNPLACED)
                    continue;
                ports_[port] = terminal(view, root.get_physical_port_segment_shapes(segment_id));
                if (ports_[port])
                    break;
            }
        }
    }
}
