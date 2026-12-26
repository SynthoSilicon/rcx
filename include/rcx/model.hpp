#pragma once
// A process's R and C from outside the LEF, such as fitted to an extractor's
// results. Made in Tcl with rcx_model, or here with set_model.

#include "rcx/capacitance_table.hpp"

#include <le/extension.hpp>

#include <expected>
#include <optional>
#include <string>
#include <vector>

namespace rcx
{
    /// @brief Wires of a routing layer's default width, per micron.
    struct ModelLayer
    {
        std::string name;
        /// @brief That width. An estimate checks that it's the LEF's.
        double width_um = 0.0;
        double ohms = 0.0;
        /// @brief In typical surroundings, to what doesn't switch, such as the
        /// substrate and the power grid, and to other signals' wires. A wire's
        /// is the sum. 0 with a table.
        double ground_femtofarads = 0.0;
        double coupling_femtofarads = 0.0;
        /// @brief Or by what is around it. What goes to signals' wires is
        /// coupling, and what goes to the power grid is to ground.
        std::optional<CapacitanceTable> table = std::nullopt;

        friend bool operator==(const ModelLayer &, const ModelLayer &) = default;
    };

    /// @brief One via through a cut layer.
    struct ModelVia
    {
        std::string name; // the cut layer's
        double ohms = 0.0;
        double femtofarads = 0.0;

        friend bool operator==(const ModelVia &, const ModelVia &) = default;
    };

    /// @brief Where a net's wires come from: a tree that rcx makes over its pins,
    /// or a global router.
    enum class Wiring
    {
        TREE,
        GLOBAL_ROUTE
    };

    /// @brief What an estimate multiplies the R and C of a layer's wires, or of a
    /// cut layer's vias, by: a router makes detours, changes layers and adds
    /// vias, which can't be seen before it has run. The same at every corner.
    struct RouteFactors
    {
        std::string name; // the layer's or the cut layer's
        double resistance = 1.0;
        double ground_capacitance = 1.0;
        double coupling_capacitance = 1.0; // of a layer alone

        friend bool operator==(const RouteFactors &, const RouteFactors &) = default;
    };

    /// @brief What R and C are at a corner: the model's times its factors, or
    /// values of its own.
    struct ModelCorner
    {
        std::string name;
        double resistance_scale = 1.0;
        /// @brief Of the capacitance to ground and the coupling alike.
        double capacitance_scale = 1.0;
        /// @brief The layers and vias, of the model's, that have their own
        /// values at this corner. The factors aren't for these.
        std::vector<ModelLayer> layers = {};
        std::vector<ModelVia> vias = {};

        friend bool operator==(const ModelCorner &, const ModelCorner &) = default;
    };

    struct Model
    {
        std::string name;
        std::vector<ModelLayer> layers;
        std::vector<ModelVia> vias;
        /// @brief For nets with a tree. Layers and vias with none have factors of
        /// 1.
        std::vector<RouteFactors> route_factors = {};
        /// @brief For nets with a global route, which has some of the router's
        /// detours, layers and vias in it already.
        std::vector<RouteFactors> global_route_factors = {};
        /// @brief Those for one kind of wiring.
        std::vector<RouteFactors> &factors(Wiring wiring) { return wiring == Wiring::TREE ? route_factors : global_route_factors; }
        const std::vector<RouteFactors> &factors(Wiring wiring) const { return wiring == Wiring::TREE ? route_factors : global_route_factors; }
        /// @brief None: one with no name and scales of 1.
        std::vector<ModelCorner> corners;
        /// @brief Where its values come from, for the start of its file: a line
        /// each.
        std::vector<std::string> notes = {};

        friend bool operator==(const Model &, const Model &) = default;
    };

    // Each adds to a model what's right by itself, or says what isn't.
    std::expected<void, std::string> add_layer(Model &model, ModelLayer layer);
    std::expected<void, std::string> add_via(Model &model, ModelVia via);
    std::expected<void, std::string> add_corner(Model &model, ModelCorner corner);
    // For a layer or via that the model has already.
    std::expected<void, std::string> add_route_factors(Model &model, RouteFactors factors, Wiring wiring = Wiring::TREE);
    // Its own values for a layer or via that the model has already. A layer
    // with a table in the model has one here too.
    std::expected<void, std::string> add_layer(const Model &model, ModelCorner &corner, ModelLayer layer);
    std::expected<void, std::string> add_via(const Model &model, ModelCorner &corner, ModelVia via);

    /// @brief A layer or via as it is at a corner (null: with the model's
    /// values as they are); nothing if the model doesn't have it.
    std::optional<ModelLayer> layer_at(const Model &model, const ModelCorner *corner, const std::string &name);
    std::optional<ModelVia> via_at(const Model &model, const ModelCorner *corner, const std::string &name);

    /// @brief The factors for a layer or via; all 1 if the model has none for it.
    RouteFactors route_factors_of(const Model &model, const std::string &name, Wiring wiring = Wiring::TREE);

    /// @brief Keeps a model for this session, in place of any of its name, or
    /// says why it can't be used. Models aren't saved with the database, and
    /// making one is no undo step.
    std::expected<void, std::string> set_model(le::ext::ExtensionContext &ctx, Model model);

    /// @brief The model of that name.
    std::expected<Model, std::string> get_model(le::ext::ExtensionContext &ctx, const std::string &name);

    /// @brief A checksum of everything that the model says of a corner, but for its
    /// route factors: another one means other tables, resistances or vias.
    std::string checksum(const Model &model, const std::string &corner);

    /// @brief The rcx_model command that makes the model again, exactly.
    std::string to_tcl(const Model &model);
}
