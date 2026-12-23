#pragma once
// A process's R and C from outside the LEF, such as fitted to an extractor's
// results. Made in Tcl with rcx_model, or here with set_model.

#include <le/extension.hpp>

#include <expected>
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
        /// @brief With no other metal near, if the next three aren't 0; else
        /// in typical surroundings.
        double femtofarads = 0.0;
        /// @brief What is added if all the tracks beside a wire are in use, and
        /// if the layer above or below it is covered; less in proportion.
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

    /// @brief What a corner's R and C are of the model's.
    struct ModelCorner
    {
        std::string name;
        double resistance_scale = 1.0;
        double capacitance_scale = 1.0;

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

    /// @brief Keeps a model for this session, in place of any of its name, or
    /// says why it can't be used. Models aren't saved with the database, and
    /// making one is no undo step.
    std::expected<void, std::string> set_model(le::ext::ExtensionContext &ctx, Model model);

    /// @brief The model of that name.
    std::expected<Model, std::string> get_model(le::ext::ExtensionContext &ctx, const std::string &name);

    /// @brief The rcx_model command that makes the model again, exactly.
    std::string to_tcl(const Model &model);
}
