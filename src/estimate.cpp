#include "rcx/estimate.hpp"

#include "rcx/nearby_metal.hpp"
#include "rcx/network.hpp"
#include "rcx/placed_pins.hpp"
#include "rcx/topology.hpp"

#include "global_routes.hpp"
#include "net_parts.hpp"

#include <le/parasitics.hpp>

#include <oneapi/tbb/blocked_range.h>
#include <oneapi/tbb/parallel_for.h>
#include <oneapi/tbb/task_arena.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace rcx
{
    namespace
    {
        using Flat = le::FlatConnectivity;
        using Index = Flat::Index;

        // Networks made at once are one entry in the change log, which tells
        // a timer only that many changed. One by one each net is named, but
        // the log holds 65,536 entries, so past a quarter of it there's
        // nothing to gain.
        constexpr std::size_t kMostNamed = 16384;

        template <class Each>
        void in_parallel(std::size_t count, const Each &each)
        {
            // Isolated: while it waits, this thread must not start another
            // task that wants the session's lock.
            oneapi::tbb::this_task_arena::isolate([&] {
                oneapi::tbb::parallel_for(oneapi::tbb::blocked_range<std::size_t>(0, count, 64), [&](const auto &range) {
                    for (std::size_t i = range.begin(); i != range.end(); ++i)
                        each(i);
                });
            });
        }

        // What one net's network should be.
        struct Wanted
        {
            enum class Kind
            {
                NONE,     // no network: removed, power, or fewer than two pins
                UNPLACED, // no network: a cell on it isn't placed
                NETWORK
            } kind = Kind::NONE;
            le::NetParasiticsData data{};
            std::size_t shapeless_pins = 0, unplaced_ports = 0;
            std::int64_t length = 0;
            bool routed = false; // from a global route
            std::size_t far_pins = 0;
            std::string error; // no network, since its global route is wrong
        };

        // An edit to make: with no `data` a deletion, with no `id` a creation.
        struct Edit
        {
            Index net = 0;
            le::NetParasiticsId id;
            std::optional<le::NetParasiticsData> data;
        };

        struct Plan
        {
            Report report;
            std::vector<le::NetParasiticsId> remove;
            std::vector<Edit> write;
            // The database it was made from.
            std::uint64_t mutation_version = 0;
            std::uint64_t sequence = 0;
        };

        // Each net's part of the nearby metal: most as a full run found them,
        // packed together, and those that changed since by themselves.
        class NetPieces
        {
        public:
            using Piece = NearbyMetal::Piece;

            void assign(const std::vector<std::vector<Piece>> &nets)
            {
                changed_.clear();
                starts_.assign(1, 0);
                starts_.reserve(nets.size() + 1);
                for (const std::vector<Piece> &pieces : nets)
                    starts_.push_back(starts_.back() + pieces.size());
                pieces_.clear();
                pieces_.reserve(starts_.back());
                for (const std::vector<Piece> &pieces : nets)
                    pieces_.insert(pieces_.end(), pieces.begin(), pieces.end());
            }
            std::span<const Piece> of(Index net) const
            {
                if (const auto it = changed_.find(net); it != changed_.end())
                    return it->second;
                return packed(net);
            }
            void set(Index net, std::vector<Piece> pieces) { changed_.insert_or_assign(net, std::move(pieces)); }
            // Adds the nets that `test` is true for.
            void find(std::vector<Index> &nets, const auto &test) const
            {
                std::vector<char> found(starts_.size() - 1);
                in_parallel(found.size(), [&](std::size_t net) { found[net] = test(packed(Index(net))) && !changed_.contains(Index(net)); });
                for (std::size_t net = 0; net < found.size(); ++net)
                    if (found[net])
                        nets.push_back(Index(net));
                for (const auto &[net, pieces] : changed_)
                    if (test(pieces))
                        nets.push_back(net);
            }

        private:
            std::span<const Piece> packed(Index net) const
            {
                return net + 1 < starts_.size() ? std::span(pieces_).subspan(starts_[net], starts_[net + 1] - starts_[net]) : std::span<const Piece>{};
            }

            std::vector<std::size_t> starts_{0};
            std::vector<Piece> pieces_;
            std::unordered_map<Index, std::vector<Piece>> changed_;
        };

        // What an estimate needs to be brought up to date. Everything here
        // comes from the database at change log sequence `sequence`:
        //  - `routes` from the top Layout's GlobalRoutes, and which net of the
        //    netlist each names; none if the options say so;
        //  - `wires` from the Technology, its Layers and Vias, the
        //    estimate's options, the model they name, and the layers in
        //    `routes`; `route_wires`, for nets in `routes`, too;
        //  - `pins` from the Placements, the cells' and blocks' Abstracts and
        //    Layouts, the physical ports, and the netlist's leaves;
        //  - `metal` from the top Layout's die area, the special wiring of it
        //    and the placed blocks' Layouts, options.power_layers, and
        //    `pieces`; only if the model depends on it;
        //  - `pieces`, each net's wires in `metal`, from `pins`, `wires` and its
        //    global route, whose wires may take their width from the net's
        //    non-default rule;
        //  - `networks` from the corner's NetParasitics.
        // Planner::find_changes() says how each kind of change reaches them.
        // Not nested in Estimate: a nested struct's default member values
        // aren't known until the outer one is complete, so Clang finds that
        // an optional of it there can't be constructed.
        struct Saved
        {
            std::uint64_t sequence = 0;
            // The connectivity whose indices these are, at `version`. A
            // rebuilt one is another object, and may have the same
            // version. Never a shared_ptr: that makes every edit copy it.
            std::weak_ptr<const Flat> connectivity;
            std::uint64_t version = 0;
            le::LayoutId layout;
            GlobalRoutes routes;
            // With the model's route factors for each kind of wiring.
            Wires wires, route_wires;
            std::optional<PlacedPins> pins;
            std::optional<NearbyMetal> metal;
            NetPieces pieces;
            std::vector<le::NetParasiticsId> networks; // by net
            std::unordered_map<le::NetParasiticsId, Index> network_nets;
        };

        // One estimate, and what it was made with.
        struct Estimate
        {
            Options options;
            le::DesignId design;
            le::RcCornerId corner;

            // The names the objects had at a change log sequence: read_db
            // breaks the log, and then other objects may have the ids.
            std::uint64_t seen = 0;
            std::string design_name, corner_name;

            std::optional<Saved> saved;
        };

        struct State
        {
            // By design and corner.
            std::map<std::pair<le::DesignId, le::RcCornerId>, Estimate> estimates;
        };

        // What changed since an estimate was last brought up to date.
        struct Changes
        {
            bool all = false;
            // The power grid or the die area may have.
            bool fixed_metal = false;
            std::vector<Index> nets;
        };

        bool same_network(const le::NetParasiticsData &a, const le::NetParasiticsData &b)
        {
            return a.net == b.net && a.source == b.source && a.node_count == b.node_count && a.node_pins == b.node_pins &&
                   a.node_pin_index == b.node_pin_index && a.node_ports == b.node_ports && a.node_port_index == b.node_port_index &&
                   a.node_x == b.node_x && a.node_y == b.node_y && a.node_names == b.node_names && a.res_a == b.res_a && a.res_b == b.res_b &&
                   a.res_ohms == b.res_ohms && a.cap_node == b.cap_node && a.cap_farads == b.cap_farads && a.cc_node == b.cc_node &&
                   a.cc_other == b.cc_other && a.cc_other_node == b.cc_other_node && a.cc_farads == b.cc_farads &&
                   a.part_instances == b.part_instances && a.part_sources == b.part_sources && a.part_node_start == b.part_node_start &&
                   a.part_res_start == b.part_res_start && a.part_cap_start == b.part_cap_start && a.part_cc_start == b.part_cc_start &&
                   a.c1 == b.c1 && a.r == b.r && a.c2 == b.c2;
        }

        // Everything of a network, so that nothing of an edited one is left.
        le::NetParasiticsChanges changes_to(const le::NetParasiticsData &data)
        {
            le::NetParasiticsChanges changes;
            changes.net = data.net;
            changes.source = data.source;
            changes.node_count = data.node_count;
            changes.node_pins = data.node_pins;
            changes.node_pin_index = data.node_pin_index;
            changes.node_ports = data.node_ports;
            changes.node_port_index = data.node_port_index;
            changes.node_x = data.node_x;
            changes.node_y = data.node_y;
            changes.node_names = data.node_names;
            changes.res_a = data.res_a;
            changes.res_b = data.res_b;
            changes.res_ohms = data.res_ohms;
            changes.cap_node = data.cap_node;
            changes.cap_farads = data.cap_farads;
            changes.cc_node = data.cc_node;
            changes.cc_other = data.cc_other;
            changes.cc_other_node = data.cc_other_node;
            changes.cc_farads = data.cc_farads;
            changes.part_instances = data.part_instances;
            changes.part_sources = data.part_sources;
            changes.part_node_start = data.part_node_start;
            changes.part_res_start = data.part_res_start;
            changes.part_cap_start = data.part_cap_start;
            changes.part_cc_start = data.part_cc_start;
            changes.clear_c1 = changes.clear_r = changes.clear_c2 = true;
            return changes;
        }

        // A net's pins, then its ports, each in an order that depends only on
        // the database: the connectivity's own changes with edits.
        struct Member
        {
            le::OccurrenceOf<le::PinId> pin;
            le::OccurrenceOf<le::PortId> port;
            std::optional<Terminal> at;
        };
        struct Members
        {
            Wanted::Kind kind = Wanted::Kind::NONE;
            std::vector<Member> members;
            std::size_t pin_count = 0;
            std::vector<Terminal> terminals; // where each is
            std::size_t shapeless_pins = 0, unplaced_ports = 0;
        };
        Members members_of(const le::Root &root, const Flat &flat, const PlacedPins &pins, Index net)
        {
            Members found;
            const Flat::Net &flat_net = flat.nets()[net];
            if (flat_net.removed || flat_net.supply)
                return found;
            std::vector<Member> &members = found.members;
            members.reserve(flat.net_pins(net).size() + flat.net_ports(net).size());
            for (const Index pin : flat.net_pins(net))
            {
                bool shapeless = false;
                members.push_back({.pin = flat.pin_occurrence(pin), .port = {}, .at = pins.pin(root, flat, pin, shapeless)});
                if (!members.back().at)
                    return {.kind = Wanted::Kind::UNPLACED};
                found.shapeless_pins += shapeless;
            }
            std::ranges::sort(members, {}, &Member::pin);
            const std::size_t pin_count = found.pin_count = members.size();
            for (const Index port : flat.net_ports(net))
                members.push_back({.pin = {}, .port = {.id = flat.ports()[port].port, .occurrence = {}}, .at = pins.port(port)});
            std::ranges::sort(members.begin() + std::ptrdiff_t(pin_count), members.end(), {}, &Member::port);
            const auto first = std::ranges::find_if(members, [](const Member &member) { return member.at.has_value(); });
            if (members.size() < 2 || first == members.end())
                return {};

            found.terminals.reserve(members.size());
            for (const Member &member : members)
            {
                found.unplaced_ports += !member.at;
                found.terminals.push_back(member.at.value_or(*first->at));
            }
            found.kind = Wanted::Kind::NETWORK;
            return found;
        }

        // The Schematic an occurrence starts from.
        le::SchematicId top_of(const le::Root &root, const le::OccurrenceOf<le::NetId> &net)
        {
            if (!net.occurrence.empty())
            {
                const le::InstanceData *first = root.get_instance(net.occurrence.path.front());
                return first ? first->schematic : le::SchematicId{};
            }
            const le::NetData *data = root.get_net(net.id);
            return data ? data->schematic : le::SchematicId{};
        }

        // Works out an estimate's edits, bringing what it saves up to date.
        class Planner
        {
        public:
            Planner(const le::ext::ReadView &view, Estimate &estimate, const std::shared_ptr<const Flat> &flat, le::TechnologyId technology,
                    const std::optional<Model> &model)
                : view_(view), root_(view.root()), estimate_(estimate), connectivity_(flat), flat_(*flat), technology_(technology), model_(model)
            {
            }

            // After an error nothing is saved: the changes were read already.
            std::expected<Plan, std::string> plan()
            {
                auto made = make_plan();
                if (!made)
                    estimate_.saved.reset();
                return made;
            }

            // What each net gets from each layer, for an estimate that has nothing
            // saved and is never written.
            std::expected<DesignParts, std::string> parts()
            {
                if (const auto started = start_again(); !started)
                    return std::unexpected(started.error());
                const Saved &saved = *estimate_.saved;
                const NearbyMetal *metal = saved.metal ? &*saved.metal : nullptr;
                const bool from_routes = !saved.routes.empty();
                std::vector<Wanted::Kind> kinds(flat_.nets().size());
                std::vector<NetParts> all(kinds.size());
                std::vector<std::string> errors(kinds.size());
                in_parallel(all.size(), [&](std::size_t i) {
                    const Index net = Index(i);
                    const Members found = members_of(root_, flat_, *saved.pins, net);
                    kinds[i] = found.kind;
                    if (found.kind != Wanted::Kind::NETWORK || saved.routes.of(net).valid() != from_routes)
                        return;
                    const auto wiring = wiring_of(net, found.terminals);
                    if (!wiring)
                    {
                        errors[i] = wiring.error();
                        return;
                    }
                    all[i].net = flat_.net_occurrence(net);
                    all[i].length = wiring->topology.length;
                    all[i].parts = network_parts(wiring->topology, *wiring->wires, estimate_.options.max_segment_um, metal);
                    const le::NetParasiticsData *have = root_.get_net_parasitics(saved.networks[i]);
                    if (have && have->source != kSource)
                        all[i].other = saved.networks[i];
                });
                if (const auto wrong = std::ranges::find_if(errors, [](const std::string &error) { return !error.empty(); }); wrong != errors.end())
                    return std::unexpected(*wrong);
                DesignParts found{.name = root_.get_design(estimate_.design)->name,
                                  .wires = saved.wires,
                                  .nets = {},
                                  .from_routes = from_routes,
                                  .unplaced = std::size_t(std::ranges::count(kinds, Wanted::Kind::UNPLACED)),
                                  .supplies = {}};
                for (const auto &[id, net] : saved.network_nets)
                    if (flat_.nets()[net].supply)
                        found.supplies.push_back(id);
                std::set<std::string> routers;
                for (std::size_t i = 0; i < all.size(); ++i)
                {
                    if (kinds[i] != Wanted::Kind::NETWORK)
                        continue;
                    const le::GlobalRouteData *route = root_.get_global_route(saved.routes.of(Index(i)));
                    if (from_routes && !route)
                    {
                        ++found.unrouted;
                        continue;
                    }
                    if (route)
                        routers.insert(route->source);
                    found.nets.push_back(std::move(all[i]));
                }
                found.routers.assign(routers.begin(), routers.end());
                return found;
            }

        private:
            std::expected<Plan, std::string> make_plan()
            {
                auto found = find_changes();
                if (!found)
                    return std::unexpected(found.error());
                Changes &changes = *found;
                if (!changes.all)
                {
                    const auto wires = read_both_wires(estimate_.saved->routes);
                    if (!wires)
                        return std::unexpected(wires.error());
                    changes.all = wires->tree != estimate_.saved->wires || wires->route != estimate_.saved->route_wires;
                }
                if (changes.fixed_metal && !changes.all && estimate_.saved->metal)
                    changes.all = estimate_.saved->pins->die(view_) != estimate_.saved->metal->die();
                if (changes.all)
                {
                    if (const auto started = start_again(); !started)
                        return std::unexpected(started.error());
                    changes.nets.resize(flat_.nets().size());
                    std::ranges::iota(changes.nets, Index(0));
                }
                Saved &saved = *estimate_.saved;
                std::ranges::sort(changes.nets);
                changes.nets.erase(std::ranges::unique(changes.nets).begin(), changes.nets.end());
                if (saved.metal && !changes.all)
                    update_metal(changes);
                saved.networks.resize(flat_.nets().size());
                saved.version = flat_.version();
                saved.sequence = root_.change_log().end_sequence();

                plan_.report.full = changes.all;
                plan_.report.corner = estimate_.corner;
                plan_.report.corner_name = root_.get_rc_corner(estimate_.corner)->name;
                plan_.mutation_version = root_.mutation_version();
                plan_.sequence = saved.sequence;
                if (const auto decided = decide(changes.nets); !decided)
                    return std::unexpected(decided.error());
                return std::move(plan_);
            }

            // The nets to look at again. `all` when what changed isn't a few
            // nets, or can't be told.
            std::expected<Changes, std::string> find_changes()
            {
                const Changes everything{.all = true, .fixed_metal = true, .nets = {}};
                if (!estimate_.saved)
                    return everything;
                Saved &saved = *estimate_.saved;
                const le::ChangeLog &log = root_.change_log();
                const bool same_connectivity = !saved.connectivity.owner_before(connectivity_) && !connectivity_.owner_before(saved.connectivity);
                if (!same_connectivity || !log.covers(saved.sequence))
                    return everything;
                const Flat::Changes netlist = flat_.changes_since(saved.version);
                if (netlist.all)
                    return everything;

                Changes changes{.all = false, .fixed_metal = false, .nets = netlist.nets};
                std::vector<Index> leaves;
                std::vector<le::GlobalRouteId> routes;
                saved.networks.resize(flat_.nets().size());
                bool ports = false;
                std::vector<le::ChangeLogEntry> entries;
                log.for_each_since(saved.sequence, [&](const le::ChangeLogEntry &entry) { entries.push_back(entry); });
                for (const le::ChangeLogEntry &entry : entries)
                    if (!apply(entry, changes, leaves, routes, ports))
                        return everything;

                for (const Index leaf : leaves)
                {
                    const Flat::Leaf &data = flat_.leaves()[leaf];
                    for (Index pin = data.first_pin; pin < data.first_pin + data.pin_count; ++pin)
                        if (flat_.pins()[pin].net != Flat::none)
                            changes.nets.push_back(flat_.pins()[pin].net);
                }
                if (ports)
                {
                    saved.pins->ports_changed(view_, flat_);
                    for (const Flat::Port &port : flat_.ports())
                        if (port.net != Flat::none)
                            changes.nets.push_back(port.net);
                }
                if (!estimate_.options.ignore_global_routes)
                    if (const auto changed = update_routes(netlist.nets, routes, changes.nets); !changed)
                        return std::unexpected(changed.error());
                return changes;
            }

            // What one change reaches. False: everything.
            bool apply(const le::ChangeLogEntry &entry, Changes &changes, std::vector<Index> &leaves, std::vector<le::GlobalRouteId> &routes, bool &ports)
            {
                Saved &saved = *estimate_.saved;
                const bool bulk = entry.op == le::ChangeOp::BULK;
                switch (entry.klass)
                {
                    using enum le::ChangeKlass;
                case Placement:
                    return !bulk && saved.pins->placement_changed(view_, flat_, {entry.index, entry.generation}, leaves);
                case Instance:
                    // A new leaf, or its name, which tells its Placements
                    // apart.
                    if (bulk)
                        return false;
                    for (const Index leaf : saved.pins->leaves_of(root_, flat_, {entry.index, entry.generation}))
                    {
                        saved.pins->leaf_changed(view_, flat_, leaf);
                        leaves.push_back(leaf);
                    }
                    return true;
                case Pin:
                    // Its name, which finds its shapes, isn't connectivity.
                    if (bulk)
                        return false;
                    if (entry.parent.klass == Instance)
                        for (const Index leaf : saved.pins->leaves_of(root_, flat_, {entry.parent.index, entry.parent.generation}))
                            leaves.push_back(leaf);
                    return true;
                case NetParasitics:
                    return !bulk && network_changed({entry.index, entry.generation}, changes.nets);
                case GlobalRoute:
                    if (estimate_.options.ignore_global_routes)
                        return true;
                    routes.push_back({entry.index, entry.generation});
                    return !bulk;
                case NonDefaultRule:
                case NonDefaultRuleLayer:
                    // The widths of the global routes' wires. Which rule a net has
                    // comes through the connectivity.
                    return saved.routes.empty();
                case PhysicalPort:
                case PhysicalPortSegment:
                case Port:
                    ports = true;
                    return true;
                case Route:
                case Wire:
                    changes.fixed_metal = true;
                    return true;
                case Shape:
                    if (bulk)
                        return false;
                    if (entry.parent.klass == PhysicalPortSegment)
                        ports = true;
                    changes.fixed_metal |= entry.parent.klass == Route || entry.parent.klass == Layout;
                    // A cell's pins or outline, or a block's or cell's die area.
                    return entry.parent.klass != TerminalPort && entry.parent.klass != Abstract &&
                           (entry.parent.klass != Layout || !saved.pins->uses_die_areas());
                case Abstract:
                case Terminal:
                case TerminalPort:
                case Layout:
                    return false;
                default:
                    // The netlist's come through the connectivity, and the
                    // Technology's through `wires`. A Design takes its
                    // Abstract, Layout and Placements with it.
                    return true;
                }
            }

            // Global routes that changed, and nets of the netlist that did, whose
            // global routes may be for others now. Adds the nets to look at to
            // `nets`.
            std::expected<void, std::string> update_routes(const std::vector<Index> &changed_nets, std::vector<le::GlobalRouteId> &routes, std::vector<Index> &nets)
            {
                GlobalRoutes &saved = estimate_.saved->routes;
                std::ranges::sort(routes);
                routes.erase(std::ranges::unique(routes).begin(), routes.end());
                for (const le::GlobalRouteId route : routes)
                    if (const auto changed = saved.route_changed(root_, flat_, route, nets); !changed)
                        return changed;
                if (const auto changed = saved.nets_changed(root_, flat_, changed_nets, nets); !changed)
                    return changed;
                saved.check_layers(root_);
                return {};
            }

            // A NetParasitics that something else changed, or undo did.
            bool network_changed(le::NetParasiticsId id, std::vector<Index> &nets)
            {
                Saved &saved = *estimate_.saved;
                if (const auto it = saved.network_nets.find(id); it != saved.network_nets.end())
                {
                    nets.push_back(it->second);
                    // Unless it's another's by now.
                    if (saved.networks[it->second] == id)
                        saved.networks[it->second] = {};
                    saved.network_nets.erase(it);
                }
                const le::NetParasiticsData *data = root_.get_net_parasitics(id);
                if (!data || data->rc_corner != estimate_.corner)
                    return true;
                const Index net = flat_.net(data->net);
                if (net == Flat::none)
                    return !orphan(*data);
                // Two for one net: read them all, to choose.
                if (saved.networks[net].valid() && root_.get_net_parasitics(saved.networks[net]))
                    return false;
                nets.push_back(net);
                keep_network(net, id);
                return true;
            }

            // Whether a network of no net here is one that rcx left behind:
            // its net is gone, and it isn't another design's. A Schematic
            // stays when its Design is deleted.
            bool orphan(const le::NetParasiticsData &data) const
            {
                if (data.source != kSource)
                    return false;
                const le::SchematicId of = top_of(root_, data.net);
                const le::SchematicData *schematic = root_.get_schematic(of);
                return !schematic || !root_.get_design(schematic->design) || of == root_.get_design_schematic(estimate_.design);
            }

            void keep_network(Index net, le::NetParasiticsId id)
            {
                estimate_.saved->networks[net] = id;
                estimate_.saved->network_nets.insert_or_assign(id, net);
            }

            // The special wiring of the Layouts, or what the options have in
            // its place.
            FixedMetal fixed_metal() const
            {
                const Saved &saved = *estimate_.saved;
                FixedMetal metal(*saved.metal);
                std::unordered_map<le::LayerId, std::uint32_t> layers;
                for (std::uint32_t layer = 0; layer < saved.wires.layers.size(); ++layer)
                    layers.emplace(saved.wires.layers[layer].id, layer);
                const auto box = [](const Transform &transform, le::Point a, le::Point b) {
                    a = transform.apply(a);
                    b = transform.apply(b);
                    return le::Rect{{std::min(a.x, b.x), std::min(a.y, b.y)}, {std::max(a.x, b.x), std::max(a.y, b.y)}};
                };
                for (const auto &[layout, transform] : saved.pins->layouts())
                    for (const le::RouteId route : root_.get_layout_routes(layout))
                    {
                        for (const le::WireId id : root_.get_route_wires(route))
                        {
                            const le::WireData &wire = *root_.get_wire(id);
                            const auto layer = layers.find(wire.layer);
                            if (!wire.is_special || layer == layers.end())
                                continue;
                            // A layer's own width as saved, so that this
                            // depends on no more than `wires` does.
                            const auto normal = std::llround(saved.wires.layers[layer->second].width_um * saved.wires.dbu_per_um);
                            for (const le::WireSegment &segment : wire.segments)
                                add_wire(metal, layer->second, transform, le::wire_segment_start(segment), le::wire_segment_end(segment),
                                         segment.width_index == 0 ? normal : le::wire_width(root_, wire, segment.width_index));
                        }
                        for (const le::ShapeId id : root_.get_route_shapes(route))
                        {
                            const le::ShapeData &shape = *root_.get_shape(id);
                            const auto layer = layers.find(shape.layer);
                            if (!shape.is_special || layer == layers.end())
                                continue;
                            for (const le::Rect &rect : shape.rects)
                                metal.add(layer->second, box(transform, rect.ll, rect.ur));
                            for (const le::Path &path : shape.paths)
                                for (std::size_t i = 1; i < path.polygon.points.size(); ++i)
                                    add_wire(metal, layer->second, transform, path.polygon.points[i - 1], path.polygon.points[i], path.width);
                            for (const le::Polygon &polygon : shape.polygons)
                            {
                                std::vector<le::Point> outline;
                                for (const le::Point point : polygon.points)
                                    outline.push_back(transform.apply(point));
                                metal.add(layer->second, outline);
                            }
                        }
                    }
                for (const PowerLayer &straps : estimate_.options.power_layers)
                    for (std::uint32_t layer = 0; layer < saved.wires.layers.size(); ++layer)
                        if (saved.wires.layers[layer].name == straps.layer)
                            metal.set_straps(layer, straps.width_um, straps.pitch_um, saved.wires.dbu_per_um);
                return metal;
            }

            // A straight wire from the middle of one end to that of the other.
            static void add_wire(FixedMetal &metal, std::uint32_t layer, const Transform &transform, le::Point from, le::Point to, std::int64_t width)
            {
                from = transform.apply(from);
                to = transform.apply(to);
                const double length = std::hypot(double(to.x - from.x), double(to.y - from.y));
                if (length <= 0.0 || width <= 0)
                    return;
                const std::int64_t x = std::llround(double(from.y - to.y) / length * double(width) / 2.0),
                                   y = std::llround(double(to.x - from.x) / length * double(width) / 2.0);
                const std::array<le::Point, 4> outline{{{from.x + x, from.y + y}, {from.x - x, from.y - y}, {to.x - x, to.y - y}, {to.x + x, to.y + y}}};
                if (x == 0 || y == 0)
                {
                    const auto [left, right] = std::ranges::minmax(outline, {}, &le::Point::x);
                    const auto [low, high] = std::ranges::minmax(outline, {}, &le::Point::y);
                    metal.add(layer, le::Rect{{left.x, low.y}, {right.x, high.y}});
                }
                else
                    metal.add(layer, outline);
            }

            // R and C for each kind of wiring, on the layers that the options and
            // these routes have wires on.
            struct BothWires
            {
                Wires tree, route;
            };
            std::expected<BothWires, std::string> read_both_wires(const GlobalRoutes &routes) const
            {
                auto tree = read_wires(root_, technology_, estimate_.options, model_, Wiring::TREE, routes.layers());
                if (!tree)
                    return std::unexpected(tree.error());
                // Without a route, a change to its factors changes nothing.
                auto route = routes.empty() ? tree : read_wires(root_, technology_, estimate_.options, model_, Wiring::GLOBAL_ROUTE, routes.layers());
                if (!route)
                    return std::unexpected(route.error());
                return BothWires{std::move(*tree), std::move(*route)};
            }

            // Where a net's wires go, and what gives their R and C.
            struct NetWiring
            {
                Topology topology;
                const Wires *wires = nullptr;
            };
            std::expected<NetWiring, std::string> wiring_of(Index net, std::span<const Terminal> terminals) const
            {
                const Saved &saved = *estimate_.saved;
                const le::GlobalRouteData *data = root_.get_global_route(saved.routes.of(net));
                if (!data)
                    return NetWiring{tree_topology(terminals, saved.wires), &saved.wires};
                return net_route(root_, flat_, net, *data, saved.route_wires)
                    .and_then([&](const NetRoute &route) { return route_topology(terminals, saved.route_wires, route); })
                    .transform([&](Topology &&topology) { return NetWiring{std::move(topology), &saved.route_wires}; })
                    .transform_error([&](const std::string &error) {
                        return std::format("the global route of net {} can't be used: {}", net_name(root_, flat_.net_occurrence(net)), error);
                    });
            }

            // The wires a net's network has, whoever's network it keeps. None if
            // its global route is wrong, which decide() says.
            std::vector<NearbyMetal::Piece> pieces_of(Index net) const
            {
                const Saved &saved = *estimate_.saved;
                const Members found = members_of(root_, flat_, *saved.pins, net);
                if (found.kind != Wanted::Kind::NETWORK)
                    return {};
                const auto wiring = wiring_of(net, found.terminals);
                return wiring ? saved.metal->pieces(wire_spans(wiring->topology)) : std::vector<NearbyMetal::Piece>{};
            }

            // Brings the nearby metal up to date, and adds the nets whose
            // capacitance it changes.
            void update_metal(Changes &changes)
            {
                Saved &saved = *estimate_.saved;
                std::vector<std::vector<NearbyMetal::Piece>> pieces(changes.nets.size());
                in_parallel(pieces.size(), [&](std::size_t i) { pieces[i] = pieces_of(changes.nets[i]); });
                for (std::size_t i = 0; i < pieces.size(); ++i)
                {
                    const std::span<const NearbyMetal::Piece> before = saved.pieces.of(changes.nets[i]);
                    if (std::ranges::equal(before, pieces[i]))
                        continue;
                    saved.metal->remove(before);
                    saved.metal->add(pieces[i]);
                    saved.pieces.set(changes.nets[i], std::move(pieces[i]));
                }
                if (changes.fixed_metal)
                    saved.metal->set_fixed(fixed_metal());
                saved.metal->refresh();
                saved.pieces.find(changes.nets, [&](std::span<const NearbyMetal::Piece> net) { return saved.metal->changed(net); });
                std::ranges::sort(changes.nets);
                changes.nets.erase(std::ranges::unique(changes.nets).begin(), changes.nets.end());
            }

            std::expected<void, std::string> start_metal()
            {
                Saved &saved = *estimate_.saved;
                auto metal = NearbyMetal::make(saved.pins->die(view_).value_or(le::Rect{}), saved.wires);
                if (!metal)
                    return std::unexpected(metal.error());
                saved.metal = std::move(*metal);
                std::vector<std::vector<NearbyMetal::Piece>> pieces(flat_.nets().size());
                in_parallel(pieces.size(), [&](std::size_t net) { pieces[net] = pieces_of(Index(net)); });
                for (const auto &net : pieces)
                    saved.metal->add(net);
                saved.pieces.assign(pieces);
                saved.metal->set_fixed(fixed_metal());
                saved.metal->refresh();
                return {};
            }

            std::expected<void, std::string> start_again()
            {
                Saved &saved = estimate_.saved.emplace();
                saved.connectivity = connectivity_;
                saved.layout = root_.get_design_layout(estimate_.design);
                if (!estimate_.options.ignore_global_routes)
                {
                    auto routes = GlobalRoutes::read(root_, flat_, saved.layout);
                    if (!routes)
                        return std::unexpected(routes.error());
                    saved.routes = std::move(*routes);
                }
                auto wires = read_both_wires(saved.routes);
                if (!wires)
                    return std::unexpected(wires.error());
                saved.wires = std::move(wires->tree);
                saved.route_wires = std::move(wires->route);
                saved.pins.emplace(view_, flat_, saved.layout, saved.wires);
                if (NearbyMetal::matters(saved.wires))
                    if (const auto started = start_metal(); !started)
                        return started;
                saved.networks.resize(flat_.nets().size());
                plan_.remove.clear();
                for (const le::NetParasiticsId id : root_.get_rc_corner_net_parasitics(estimate_.corner))
                {
                    const le::NetParasiticsData &data = *root_.get_net_parasitics(id);
                    const bool ours = data.source == kSource;
                    const Index net = flat_.net(data.net);
                    if (net == Flat::none || flat_.nets()[net].removed)
                    {
                        if (orphan(data))
                            plan_.remove.push_back(id);
                        continue;
                    }
                    // One network for each net: someone else's before rcx's,
                    // else the newest.
                    const le::NetParasiticsId have = saved.networks[net];
                    if (have.valid())
                    {
                        const bool have_ours = root_.get_net_parasitics(have)->source == kSource;
                        if (ours)
                            plan_.remove.push_back(have_ours ? have : id);
                        else if (have_ours)
                            plan_.remove.push_back(have);
                        if (ours && !have_ours)
                            continue;
                        saved.network_nets.erase(have);
                    }
                    keep_network(net, id);
                }
                return {};
            }

            // The network a net should have, from the database and the metal near
            // its wires.
            Wanted want(Index net) const
            {
                const Saved &saved = *estimate_.saved;
                Members found = members_of(root_, flat_, *saved.pins, net);
                Wanted wanted{.kind = found.kind, .shapeless_pins = found.shapeless_pins, .unplaced_ports = found.unplaced_ports, .error = {}};
                if (found.kind != Wanted::Kind::NETWORK)
                    return wanted;
                const auto wiring = wiring_of(net, found.terminals);
                if (!wiring)
                {
                    wanted.error = wiring.error();
                    return wanted;
                }
                wanted.routed = saved.routes.of(net).valid();
                // If the LEF gives no pitch, wires are as far apart as they are wide.
                const WireLayer &lowest = saved.wires.layers[track_layer(saved.wires)];
                const double far = kFarTracks * (lowest.pitch_um > 0.0 ? lowest.pitch_um : 2.0 * lowest.width_um) * saved.wires.dbu_per_um;
                wanted.far_pins = std::size_t(std::ranges::count_if(wiring->topology.from_route, [&](std::int64_t distance) { return double(distance) > far; }));
                std::vector<Member> &members = found.members;
                const std::size_t pin_count = found.pin_count;
                Network network = build_network(wiring->topology, *wiring->wires, estimate_.options.max_segment_um, saved.metal ? &*saved.metal : nullptr);
                wanted.length = network.length;
                le::NetParasiticsData &data = wanted.data;
                data.rc_corner = estimate_.corner;
                data.net = flat_.net_occurrence(net);
                data.source = kSource;
                data.node_count = int(network.nodes.size());
                for (std::size_t i = 0; i < pin_count; ++i)
                    data.node_pins.push_back(std::move(members[i].pin));
                for (std::size_t i = pin_count; i < members.size(); ++i)
                    data.node_ports.push_back(std::move(members[i].port));
                const std::span<const std::uint32_t> nodes(network.terminal_nodes);
                data.node_pin_index = nodes.first(pin_count);
                data.node_port_index = nodes.subspan(pin_count);
                std::vector<std::int64_t> x, y;
                for (const le::Point &node : network.nodes)
                {
                    x.push_back(node.x);
                    y.push_back(node.y);
                }
                data.node_x = x;
                data.node_y = y;
                data.res_a = network.res_a;
                data.res_b = network.res_b;
                data.res_ohms = network.ohms;
                data.cap_node = network.ground_nodes;
                data.cap_farads = network.ground_farads;
                // To wires that aren't routed yet, so it names no other net: a
                // timer can still treat it as coupling.
                data.cc_node = network.coupling_nodes;
                data.cc_farads = network.coupling_farads;
                data.cc_other.resize(network.coupling_nodes.size());
                data.cc_other_node = std::vector<std::uint32_t>(network.coupling_nodes.size(), 0);
                assert(!le::edit::check_net_parasitics(root_, data));
                return wanted;
            }

            // Compares what each net has with what it should.
            std::expected<void, std::string> decide(const std::vector<Index> &nets)
            {
                const Saved &saved = *estimate_.saved;
                std::vector<Wanted> wanted(nets.size());
                in_parallel(nets.size(), [&](std::size_t i) {
                    wanted[i] = want(nets[i]);
                    // Most are as they were: don't hold both.
                    const le::NetParasiticsData *have = root_.get_net_parasitics(saved.networks[nets[i]]);
                    if (have && wanted[i].kind == Wanted::Kind::NETWORK && same_network(*have, wanted[i].data))
                        wanted[i].data = {};
                });
                for (const Wanted &want : wanted)
                    if (!want.error.empty())
                        return std::unexpected(want.error);

                Report &report = plan_.report;
                report.model = estimate_.options.model;
                report.model_corner = estimate_.options.model_corner;
                report.nets = nets.size();
                report.deleted = plan_.remove.size();
                std::int64_t length = 0;
                for (std::size_t i = 0; i < nets.size(); ++i)
                {
                    Wanted &want = wanted[i];
                    const le::NetParasiticsId id = saved.networks[nets[i]];
                    const le::NetParasiticsData *have = root_.get_net_parasitics(id);
                    const bool ours = have && have->source == kSource;
                    if (have && !ours && (!estimate_.options.replace || want.kind != Wanted::Kind::NETWORK))
                    {
                        ++report.kept;
                        continue;
                    }
                    report.unplaced += want.kind == Wanted::Kind::UNPLACED;
                    if (want.kind != Wanted::Kind::NETWORK)
                    {
                        if (have)
                        {
                            plan_.write.push_back({.net = nets[i], .id = id, .data = std::nullopt});
                            ++report.deleted;
                        }
                        continue;
                    }
                    report.shapeless_pins += want.shapeless_pins;
                    report.unplaced_ports += want.unplaced_ports;
                    report.routed += want.routed;
                    report.unrouted += !want.routed && !saved.routes.empty();
                    report.far_pins += want.far_pins;
                    length += want.length;
                    if (want.data.node_count == 0)
                    {
                        ++report.unchanged;
                        continue;
                    }
                    ++(ours ? report.updated : have ? report.replaced : report.created);
                    // Another source's is replaced by a new object: other
                    // nets' coupling capacitances name nodes of the old one.
                    if (have && !ours)
                        plan_.remove.push_back(id);
                    plan_.write.push_back({.net = nets[i], .id = ours ? id : le::NetParasiticsId{}, .data = std::move(want.data)});
                }
                report.wire_um = double(length) / saved.wires.dbu_per_um;
                report.no_global_route_factors = report.full && !saved.routes.empty() && model_ && !model_->route_factors.empty() && model_->global_route_factors.empty();
                if (report.full && !estimate_.options.ignore_global_routes)
                    report.block_routes = block_routes();
                if (report.full && report.unplaced > 0)
                    report.unlinked = std::size_t(std::ranges::count_if(root_.get_layout_placements(saved.layout), [&](le::PlacementId id) {
                        const le::PlacementData &placement = *root_.get_placement(id);
                        return !placement.instance.valid() && !placement.physical_only;
                    }));
                return {};
            }

            std::size_t block_routes() const
            {
                const Saved &saved = *estimate_.saved;
                std::unordered_set<le::LayoutId> seen{saved.layout};
                std::size_t found = 0;
                for (const auto &[layout, transform] : saved.pins->layouts())
                    if (seen.insert(layout).second)
                        found += root_.get_layout_global_routes(layout).size();
                return found;
            }

            const le::ext::ReadView &view_;
            const le::Root &root_;
            Estimate &estimate_;
            const std::shared_ptr<const Flat> &connectivity_;
            const Flat &flat_;
            le::TechnologyId technology_;
            const std::optional<Model> &model_;
            Plan plan_;
        };

        // Makes a plan's edits, calling keep_up() every so many. The database is
        // as the plan was made from, but for other estimates' networks.
        std::expected<void, std::string> write(le::ext::WriteView &view, Estimate &estimate, Plan &plan, auto &keep_up)
        {
            Saved &saved = *estimate.saved;
            const auto forget = [&](Index net, le::NetParasiticsId id) {
                saved.network_nets.erase(id);
                if (saved.networks[net] == id)
                    saved.networks[net] = {};
            };
            const auto keep = [&](Index net, le::NetParasiticsId id) {
                saved.networks[net] = id;
                saved.network_nets.insert_or_assign(id, net);
            };
            std::vector<le::NetParasiticsId> remove = std::move(plan.remove);
            // Of a design that is gone: another's plan may have it too.
            std::erase_if(remove, [&](le::NetParasiticsId id) { return !view.root().get_net_parasitics(id); });
            for (const le::NetParasiticsId id : remove)
                if (const auto it = saved.network_nets.find(id); it != saved.network_nets.end())
                    forget(Index(it->second), id);
            for (const Edit &edit : plan.write)
                if (!edit.data)
                {
                    remove.push_back(edit.id);
                    forget(edit.net, edit.id);
                }
            for (std::span<const le::NetParasiticsId> rest = remove; !rest.empty(); rest = rest.subspan(std::min(rest.size(), kMostNamed)))
            {
                if (const auto deleted = view.delete_net_parasitics_batch(rest.first(std::min(rest.size(), kMostNamed))); !deleted)
                    return std::unexpected(deleted.error());
                keep_up();
            }

            std::vector<Index> nets;
            std::vector<le::NetParasiticsData> create;
            for (Edit &edit : plan.write)
            {
                if (!edit.data)
                    continue;
                if (!edit.id.valid())
                {
                    nets.push_back(edit.net);
                    create.push_back(std::move(*edit.data));
                    continue;
                }
                if (const auto updated = view.update_net_parasitics(edit.id, changes_to(*edit.data)); !updated)
                    return std::unexpected(updated.error());
                keep_up();
            }
            if (create.size() > kMostNamed)
            {
                const auto ids = view.create_net_parasitics_batch(std::move(create));
                if (!ids)
                    return std::unexpected(ids.error());
                for (std::size_t i = 0; i < nets.size(); ++i)
                    keep(nets[i], (*ids)[i]);
            }
            else
                for (std::size_t i = 0; i < nets.size(); ++i)
                {
                    const auto id = view.create_net_parasitics(std::move(create[i]));
                    if (!id)
                        return std::unexpected(id.error());
                    keep(nets[i], *id);
                }
            return {};
        }

        // As technology_of().
        le::LayoutId layout_of(const le::ext::ReadView &view)
        {
            const std::vector<le::LayoutId> all = view.root().get_layout_ids();
            return all.size() == 1 ? all.front() : view.current_layout();
        }

        std::expected<le::DesignId, std::string> design_of(const le::ext::ReadView &view)
        {
            if (const le::LayoutData *layout = view.root().get_layout(layout_of(view)))
                return layout->design;
            return std::unexpected(view.root().get_layout_ids().empty() ? "there is no layout: read a placed DEF first"
                                                                        : "there are several layouts and none is current: use current_layout");
        }

        void see(const le::Root &root, Estimate &estimate)
        {
            estimate.seen = root.change_log().end_sequence();
            estimate.design_name = root.get_design(estimate.design)->name;
            estimate.corner_name = root.get_rc_corner(estimate.corner)->name;
        }

        // Whether an estimate's objects are all there.
        bool alive(const le::Root &root, const Estimate &estimate)
        {
            const le::DesignData *design = root.get_design(estimate.design);
            const le::RcCornerData *corner = root.get_rc_corner(estimate.corner);
            if (!design || !corner || !root.get_layout(root.get_design_layout(estimate.design)) ||
                !root.get_schematic(root.get_design_schematic(estimate.design)))
                return false;
            return root.change_log().covers(estimate.seen) || (design->name == estimate.design_name && corner->name == estimate.corner_name);
        }

        // The model that options name, if they do.
        std::expected<std::optional<Model>, std::string> model_of(le::ext::ExtensionContext &ctx, const Options &options)
        {
            if (options.model.empty())
            {
                if (!options.model_corner.empty())
                    return std::unexpected("a model's corner needs a model");
                return std::nullopt;
            }
            return get_model(ctx, options.model);
        }

        // The log from `begin` on is rcx's own edits: no news to the estimates
        // that were up to date then.
        void pass_over(State &state, const le::Root &root, std::uint64_t begin)
        {
            for (Estimate &estimate : state.estimates | std::views::values)
                if (estimate.saved && estimate.saved->sequence == begin)
                    estimate.saved->sequence = root.change_log().end_sequence();
        }

        // Plans with the session locked for reading, so that the GUI keeps
        // drawing, then writes; again if something was edited in between. All of
        // `estimates` in one go: each reads the log up to the same point, and
        // what is written after that isn't news to any.
        std::expected<std::vector<Report>, std::string> run(le::ext::ExtensionContext &ctx, State &state, std::span<Estimate *const> estimates)
        {
            std::vector<std::optional<Model>> models;
            for (Estimate *estimate : estimates)
            {
                auto model = model_of(ctx, estimate->options);
                if (!model)
                    return std::unexpected(model.error());
                // A model that had no corners may have been made again with one.
                if (*model)
                {
                    const auto chosen = choose_corner(**model, estimate->options, {});
                    if (!chosen)
                        return std::unexpected(chosen.error());
                    estimate->options.model_corner = *chosen;
                }
                models.push_back(std::move(*model));
            }
            // What they save says that their plans were carried out.
            const auto forget = [](std::span<Estimate *const> planned) {
                for (Estimate *estimate : planned)
                    estimate->saved.reset();
            };
            while (true)
            {
                std::vector<Plan> plans;
                {
                    const le::ext::ReadView view = ctx.read();
                    for (std::size_t i = 0; i < estimates.size(); ++i)
                    {
                        const auto flat = view.connectivity(estimates[i]->design);
                        std::expected<Plan, std::string> made =
                            flat ? Planner(view, *estimates[i], *flat, technology_of(view), models[i]).plan() : std::unexpected(flat.error());
                        if (!made)
                        {
                            forget(estimates.first(i));
                            return std::unexpected(made.error());
                        }
                        plans.push_back(std::move(*made));
                    }
                }
                std::vector<Report> reports;
                for (const Plan &plan : plans)
                    reports.push_back(plan.report);
                if (std::ranges::all_of(plans, [](const Plan &plan) { return plan.write.empty() && plan.remove.empty(); }))
                    return reports;

                le::ext::WriteView view = ctx.write();
                const le::Root &root = view.root();
                const std::uint64_t begin = root.change_log().end_sequence();
                if (root.mutation_version() != plans.front().mutation_version || begin != plans.front().sequence)
                {
                    forget(estimates);
                    continue;
                }
                // The connectivity follows the change log only when asked, or
                // as the view ends. Left behind by more than the log holds,
                // it's built again, and then the next update has to start again.
                auto keep_up = [&, last = begin]() mutable {
                    if (root.change_log().end_sequence() - last < kMostNamed)
                        return;
                    last = root.change_log().end_sequence();
                    for (const Estimate &estimate : state.estimates | std::views::values)
                        if (estimate.saved)
                            (void)view.connectivity(estimate.design);
                };
                for (std::size_t i = 0; i < estimates.size(); ++i)
                    if (const auto written = write(view, *estimates[i], plans[i], keep_up); !written)
                    {
                        view.fail();
                        forget(estimates);
                        return std::unexpected(written.error());
                    }
                pass_over(state, root, begin);
                for (Estimate *estimate : estimates) // one may be new
                    estimate->saved->sequence = root.change_log().end_sequence();
                return reports;
            }
        }
    }

    std::expected<Report, std::string> estimate(le::ext::ExtensionContext &ctx, const Options &options, le::DesignId design)
    {
        return ctx.with_data<State>([&](State &state) -> std::expected<Report, std::string> {
            Estimate estimate{.options = options, .design = design, .corner = {}, .design_name = {}, .corner_name = {}, .saved = std::nullopt};
            std::string corner = options.corner;
            const auto model = model_of(ctx, options);
            if (!model)
                return std::unexpected(model.error());
            {
                const le::ext::ReadView view = ctx.read();
                const le::Root &root = view.root();
                if (!design.valid())
                {
                    const auto found = design_of(view);
                    if (!found)
                        return std::unexpected(found.error());
                    estimate.design = *found;
                }
                if (!root.get_layout(root.get_design_layout(estimate.design)))
                    return std::unexpected("the design has no layout: read a placed DEF first");
                if (corner.empty())
                {
                    const std::vector<le::RcCornerId> corners = root.get_rc_corner_ids();
                    if (corners.size() > 1)
                        return std::unexpected("there are several RC corners: name one");
                    corner = corners.empty() ? "rcx" : root.get_rc_corner(corners.front())->name;
                }
                estimate.corner = root.get_rc_corner_by_name(corner);
                // Which of the model's corners stays the same if the RcCorner
                // is renamed.
                if (*model)
                {
                    const auto chosen = choose_corner(**model, options, corner);
                    if (!chosen)
                        return std::unexpected(chosen.error());
                    estimate.options.model_corner = *chosen;
                }
                // So that an error leaves no corner behind.
                if (const auto read = read_wires(root, technology_of(view), estimate.options, *model); !read)
                    return std::unexpected(read.error());
            }

            le::ext::Transaction step = ctx.transaction("rcx_estimate");
            if (!estimate.corner.valid())
            {
                le::ext::WriteView view = ctx.write();
                const std::uint64_t begin = view.root().change_log().end_sequence();
                const auto made = view.create_rc_corner({.name = corner});
                if (!made)
                {
                    step.fail();
                    return std::unexpected(made.error());
                }
                estimate.corner = *made;
                pass_over(state, view.root(), begin);
            }
            const std::array<Estimate *, 1> only{&estimate};
            const auto reports = run(ctx, state, only);
            if (!reports)
            {
                step.fail();
                return std::unexpected(reports.error());
            }
            see(ctx.read().root(), estimate);
            state.estimates.insert_or_assign({estimate.design, estimate.corner}, std::move(estimate));
            return reports->front();
        });
    }

    std::expected<std::vector<Report>, std::string> update(le::ext::ExtensionContext &ctx)
    {
        return ctx.with_data<State>([&](State &state) -> std::expected<std::vector<Report>, std::string> {
            std::vector<Estimate *> live;
            {
                const le::ext::ReadView view = ctx.read();
                for (Estimate &estimate : state.estimates | std::views::values)
                    if (alive(view.root(), estimate))
                    {
                        see(view.root(), estimate);
                        live.push_back(&estimate);
                    }
                    else
                        estimate.saved.reset();
            }
            if (live.empty())
                return std::unexpected("there is no estimate to update: run rcx_estimate first");

            le::ext::Transaction step = ctx.transaction("rcx_update");
            auto reports = run(ctx, state, live);
            if (!reports)
                step.fail();
            return reports;
        });
    }

    std::expected<DesignParts, std::string> design_parts(const le::ext::ReadView &view, const Options &options, le::RcCornerId corner,
                                                         const std::optional<Model> &model)
    {
        const auto design = design_of(view);
        if (!design)
            return std::unexpected(design.error());
        const auto flat = view.connectivity(*design);
        if (!flat)
            return std::unexpected(flat.error());
        Estimate estimate{.options = options, .design = *design, .corner = corner, .design_name = {}, .corner_name = {}, .saved = std::nullopt};
        return Planner(view, estimate, *flat, technology_of(view), model).parts();
    }

    std::uint32_t track_layer(const Wires &wires) { return std::min(wires.pairs.front().horizontal, wires.pairs.front().vertical); }

    le::TechnologyId technology_of(const le::ext::ReadView &view)
    {
        const std::vector<le::TechnologyId> all = view.root().get_technology_ids();
        return all.size() == 1 ? all.front() : view.current_technology();
    }

    std::expected<Wires, std::string> wires(le::ext::ExtensionContext &ctx, const Options &options)
    {
        const auto model = model_of(ctx, options);
        if (!model)
            return std::unexpected(model.error());
        Options chosen = options;
        if (*model)
        {
            const auto corner = choose_corner(**model, options, options.corner);
            if (!corner)
                return std::unexpected(corner.error());
            chosen.model_corner = *corner;
        }
        const le::ext::ReadView view = ctx.read();
        return read_wires(view.root(), technology_of(view), chosen, *model);
    }
}

static_assert(LE_EXTENSION_API_VERSION == 1, "rcx was written against extension API 1");

// Called once at startup.
void le_ext_rcx_register(le::ext::Registry &)
{
}
