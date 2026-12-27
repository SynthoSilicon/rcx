#include "global_routes.hpp"

#include "edit_ops.hpp"

#include <algorithm>
#include <format>

namespace rcx
{
    namespace
    {
        // The width that a net's rule gives each of the technology's routing layers,
        // in microns; 0 where it gives none. A net in several segments may have the
        // rule on any of them.
        std::expected<std::vector<double>, std::string> rule_widths(const le::Root &root, const le::FlatConnectivity &flat, le::FlatConnectivity::Index net,
                                                                    const Wires &wires)
        {
            le::NonDefaultRuleId rule;
            for (const le::FlatConnectivity::Segment &segment : flat.segments(net))
            {
                const le::NonDefaultRuleId other = root.get_net(segment.net)->non_default_rule;
                const le::NonDefaultRuleData *data = root.get_non_default_rule(other);
                if (!data || other == rule)
                    continue;
                if (rule.valid())
                    return std::unexpected(std::format("it has two non-default rules, {} and {}", root.get_non_default_rule(rule)->name, data->name));
                rule = other;
            }
            std::vector<double> widths(wires.layers.size());
            if (rule.valid())
                for (std::size_t i = 0; i < widths.size(); ++i)
                    widths[i] = double(le::rule_width(root, rule, *root.get_layer(wires.layers[i].id)).value_or(0)) / wires.dbu_per_um;
            return widths;
        }

        bool has_wire(const le::GlobalRouteData &route, le::LayerId layer)
        {
            return std::ranges::any_of(route.wire_layer, [&](std::uint32_t index) { return index < route.layers.size() && route.layers[index] == layer; });
        }
    }

    std::string net_name(const le::Root &root, const le::OccurrenceOf<le::NetId> &net)
    {
        std::string name;
        for (const le::InstanceId instance : net.occurrence.path)
            name += root.get_instance(instance)->name + "/";
        return name + root.get_net(net.id)->name;
    }

    std::expected<GlobalRoutes, std::string> GlobalRoutes::read(const le::Root &root, const le::FlatConnectivity &flat, le::LayoutId layout)
    {
        GlobalRoutes found;
        found.layout_ = layout;
        for (const le::GlobalRouteId route : root.get_layout_global_routes(layout))
            if (const auto added = found.add(root, flat, route); !added)
                return std::unexpected(added.error());
        return found;
    }

    std::expected<GlobalRoutes::Index, std::string> GlobalRoutes::add(const le::Root &root, const le::FlatConnectivity &flat, le::GlobalRouteId route)
    {
        const le::GlobalRouteData *data = root.get_global_route(route);
        if (!data || data->layout != layout_)
            return none;
        const Index net = flat.net(data->net);
        if (net == none || flat.nets()[net].removed)
        {
            without_net_.insert(route);
            return none;
        }
        if (net >= routes_.size())
            routes_.resize(flat.nets().size());
        const le::GlobalRouteId other = routes_[net];
        // One that is gone, or is for another net by now, has a change of its own.
        if (const le::GlobalRouteData *there = root.get_global_route(other); there && there->layout == layout_ && flat.net(there->net) == net)
            return std::unexpected(std::format("net {} has two global routes: delete one", net_name(root, flat.net_occurrence(net))));
        nets_.erase(other);
        routes_[net] = route;
        nets_.emplace(route, net);
        for (const le::LayerId layer : data->layers)
            if (!std::ranges::contains(layers_, layer, &std::pair<le::LayerId, le::GlobalRouteId>::first) && has_wire(*data, layer))
                layers_.emplace_back(layer, route);
        return net;
    }

    GlobalRoutes::Index GlobalRoutes::remove(le::GlobalRouteId route)
    {
        without_net_.erase(route);
        const auto at = nets_.find(route);
        if (at == nets_.end())
            return none;
        const Index net = at->second;
        routes_[net] = {};
        nets_.erase(at);
        return net;
    }

    std::expected<void, std::string> GlobalRoutes::route_changed(const le::Root &root, const le::FlatConnectivity &flat, le::GlobalRouteId route,
                                                                 std::vector<Index> &nets)
    {
        const Index before = remove(route);
        const auto after = add(root, flat, route);
        if (!after)
            return std::unexpected(after.error());
        for (const Index net : {before, *after})
            if (net != none)
                nets.push_back(net);
        return {};
    }

    std::expected<void, std::string> GlobalRoutes::nets_changed(const le::Root &root, const le::FlatConnectivity &flat, std::span<const Index> changed_nets,
                                                                std::vector<Index> &nets)
    {
        if (changed_nets.empty())
            return {};
        const auto net_of = [&](le::GlobalRouteId route) {
            const Index net = flat.net(root.get_global_route(route)->net);
            return net == none || flat.nets()[net].removed ? none : net;
        };
        std::vector<le::GlobalRouteId> again;
        for (const le::GlobalRouteId route : without_net_)
            if (net_of(route) != none)
                again.push_back(route);
        for (const Index net : changed_nets)
            if (const le::GlobalRouteId route = of(net); route.valid() && net_of(route) != net)
                again.push_back(route);
        for (const le::GlobalRouteId route : again)
            if (const auto changed = route_changed(root, flat, route, nets); !changed)
                return changed;
        return {};
    }

    std::vector<le::LayerId> GlobalRoutes::layers() const
    {
        std::vector<le::LayerId> all;
        for (const auto &[layer, route] : layers_)
            all.push_back(layer);
        return all;
    }

    void GlobalRoutes::check_layers(const le::Root &root)
    {
        std::erase_if(layers_, [&](auto &layer) {
            const auto has = [&](le::GlobalRouteId id) {
                const le::GlobalRouteData *route = nets_.contains(id) ? root.get_global_route(id) : nullptr;
                return route && has_wire(*route, layer.first);
            };
            if (has(layer.second))
                return false;
            const auto other = std::ranges::find_if(routes_, has);
            if (other == routes_.end())
                return true;
            layer.second = *other;
            return false;
        });
    }

    std::expected<NetRoute, std::string> net_route(const le::Root &root, const le::FlatConnectivity &flat, le::FlatConnectivity::Index net,
                                                   const le::GlobalRouteData &route, const Wires &wires)
    {
        if (const auto wrong = le::edit::check_global_route(root, route))
            return std::unexpected(*wrong);
        // Its layers, by index of Wires::layers.
        std::vector<std::uint32_t> layers;
        for (const le::LayerId id : route.layers)
        {
            const auto layer = std::ranges::find(wires.layers, id, &WireLayer::id);
            if (layer == wires.layers.end())
                return std::unexpected(std::format("layer {} isn't of the same technology", root.get_layer(id)->name));
            layers.push_back(std::uint32_t(layer - wires.layers.begin()));
        }
        std::vector<double> widths(wires.layers.size());
        if (route.wire_width.empty())
        {
            auto found = rule_widths(root, flat, net, wires);
            if (!found)
                return std::unexpected(found.error());
            widths = std::move(*found);
        }
        NetRoute made;
        made.wires.reserve(route.wire_layer.size());
        for (std::size_t i = 0; i < route.wire_layer.size(); ++i)
        {
            const std::uint32_t layer = layers[route.wire_layer[i]];
            made.wires.push_back({.layer = layer,
                                  .from = {route.wire_x1[i], route.wire_y1[i]},
                                  .to = {route.wire_x2[i], route.wire_y2[i]},
                                  .width_um = route.wire_width.empty() ? widths[layer] : double(route.wire_width[i]) / wires.dbu_per_um});
        }
        made.vias.reserve(route.via_x.size());
        for (std::size_t i = 0; i < route.via_x.size(); ++i)
            made.vias.push_back({.at = {route.via_x[i], route.via_y[i]},
                                 .from = layers[route.via_from[i]],
                                 .to = layers[route.via_to[i]],
                                 .cuts = route.via_cuts.empty() ? 1 : route.via_cuts[i]});
        return made;
    }
}
