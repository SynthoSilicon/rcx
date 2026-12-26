#pragma once
// The global routes of a design's Layout, which a router wrote, and the net that
// each is for.

#include "rcx/topology.hpp"
#include "rcx/wires.hpp"

#include <le/extension.hpp>

#include <expected>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rcx
{
    /// @brief It is told what changed (route_changed, nets_changed). After an error
    /// it has to be made again.
    class GlobalRoutes
    {
    public:
        using Index = le::FlatConnectivity::Index;
        static constexpr Index none = le::FlatConnectivity::none;

        GlobalRoutes() = default;
        /// @brief Those of one Layout. An error if a net has two.
        static std::expected<GlobalRoutes, std::string> read(const le::Root &root, const le::FlatConnectivity &flat, le::LayoutId layout);

        /// @brief Whether there are none, or none for a net that is there.
        bool empty() const { return nets_.empty(); }
        /// @brief A net's route; invalid if it has none.
        le::GlobalRouteId of(Index net) const { return net < routes_.size() ? routes_[net] : le::GlobalRouteId{}; }
        /// @brief The layers that they have wires on.
        std::vector<le::LayerId> layers() const;

        /// @brief A route was made, changed or deleted: adds the nets that it was
        /// for and is for now to `nets`.
        std::expected<void, std::string> route_changed(const le::Root &root, const le::FlatConnectivity &flat, le::GlobalRouteId route, std::vector<Index> &nets);
        /// @brief Nets of the connectivity are new, changed or gone. Adds those that
        /// a route is for now or no more. Every route that changed was told first.
        std::expected<void, std::string> nets_changed(const le::Root &root, const le::FlatConnectivity &flat, std::span<const Index> changed_nets,
                                                      std::vector<Index> &nets);
        /// @brief Takes out of layers() those that no wire is on after any of these.
        void check_layers(const le::Root &root);

    private:
        // Finds a route's net, which it isn't kept under yet.
        std::expected<Index, std::string> add(const le::Root &root, const le::FlatConnectivity &flat, le::GlobalRouteId route);
        Index remove(le::GlobalRouteId route);

        le::LayoutId layout_;
        std::vector<le::GlobalRouteId> routes_;                  // by net
        std::unordered_map<le::GlobalRouteId, Index> nets_;      // the other way
        std::unordered_set<le::GlobalRouteId> without_net_;      // whose net isn't there, until an undo
        // Each layer with a wire, and a route that has one there. Only when that
        // one changes are the others looked through.
        std::vector<std::pair<le::LayerId, le::GlobalRouteId>> layers_;
    };

    /// @brief A net's route, as route_topology() takes it. Wires that give no width
    /// have that of the net's non-default rule.
    std::expected<NetRoute, std::string> net_route(const le::Root &root, const le::FlatConnectivity &flat, le::FlatConnectivity::Index net,
                                                   const le::GlobalRouteData &route, const Wires &wires);

    /// @brief A net's name, with the instances it's in: `u1/u2/n`.
    std::string net_name(const le::Root &root, const le::OccurrenceOf<le::NetId> &net);
}
