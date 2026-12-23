#pragma once
// A process's R and C from outside the LEF, such as fitted to an extractor's
// results. Made in Tcl with rcx_model, or here with set_model.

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
        /// @brief To what doesn't switch, such as the substrate and the power
        /// grid, and to other signals' wires. A wire's is the sum: in typical
        /// surroundings, or with no other metal near if the next three aren't 0.
        double ground_femtofarads = 0.0;
        double coupling_femtofarads = 0.0;
        /// @brief What is added if all the tracks beside a wire are in use, and
        /// if the layer above or below it is covered; less in proportion. It's
        /// coupling where that metal is signals' wires, and to ground where
        /// it's the power grid.
        double beside_femtofarads = 0.0, above_femtofarads = 0.0, below_femtofarads = 0.0;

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
        /// @brief None: one with no name and scales of 1.
        std::vector<ModelCorner> corners;

        friend bool operator==(const Model &, const Model &) = default;
    };

    // Each adds to a model what's right by itself, or says what isn't.
    std::expected<void, std::string> add_layer(Model &model, ModelLayer layer);
    std::expected<void, std::string> add_via(Model &model, ModelVia via);
    std::expected<void, std::string> add_corner(Model &model, ModelCorner corner);
    // Its own values for a layer or via that the model has already.
    std::expected<void, std::string> add_layer(const Model &model, ModelCorner &corner, ModelLayer layer);
    std::expected<void, std::string> add_via(const Model &model, ModelCorner &corner, ModelVia via);

    /// @brief A layer or via as it is at a corner (null: with the model's
    /// values as they are); nothing if the model doesn't have it.
    std::optional<ModelLayer> layer_at(const Model &model, const ModelCorner *corner, const std::string &name);
    std::optional<ModelVia> via_at(const Model &model, const ModelCorner *corner, const std::string &name);

    /// @brief Keeps a model for this session, in place of any of its name, or
    /// says why it can't be used. Models aren't saved with the database, and
    /// making one is no undo step.
    std::expected<void, std::string> set_model(le::ext::ExtensionContext &ctx, Model model);

    /// @brief The model of that name.
    std::expected<Model, std::string> get_model(le::ext::ExtensionContext &ctx, const std::string &name);

    /// @brief The rcx_model command that makes the model again, exactly.
    std::string to_tcl(const Model &model);
}
