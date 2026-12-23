#include "rcx/model.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <utility>

namespace rcx
{
    namespace
    {
        struct Models
        {
            std::map<std::string, Model> by_name;
        };

        // A wire's capacitance per micron hardly depends on the process: it's
        // 0.05 to 0.5 fF. Far from it, the unit is wrong.
        constexpr double kLeastFemtofarads = 0.001, kMostFemtofarads = 10.0;

        std::expected<void, std::string> check_value(const char *what, double value, bool zero = false)
        {
            if (std::isfinite(value) && (value > 0.0 || (zero && value == 0.0)))
                return {};
            return std::unexpected(std::format("{} must be a number {}, not {:g}", what, zero ? "of 0 or more" : "above 0", value));
        }

        template <class T>
        const T *find(const std::vector<T> &all, const std::string &name)
        {
            const auto it = std::ranges::find(all, name, &T::name);
            return it == all.end() ? nullptr : &*it;
        }

        // `others` are those of `owner`: the model, or one of its corners.
        template <class T>
        std::expected<void, std::string> check_name(const std::vector<T> &others, const std::string &name, const char *what,
                                                    const std::string &owner = "the model")
        {
            if (name.empty())
                return std::unexpected(std::format("a {} needs a name", what));
            if (find(others, name))
                return std::unexpected(std::format("{} has {} {} already", owner, what, name));
            return {};
        }

        std::expected<void, std::string> check_values(const ModelLayer &layer)
        {
            return check_value("its width", layer.width_um)
                .and_then([&] { return check_value("its resistance", layer.ohms); })
                .and_then([&] { return check_value("its ground capacitance", layer.ground_femtofarads, true); })
                .and_then([&] { return check_value("its coupling capacitance", layer.coupling_femtofarads, true); })
                .and_then([&] { return check_value("what metal beside it adds", layer.beside_femtofarads, true); })
                .and_then([&] { return check_value("what metal above it adds", layer.above_femtofarads, true); })
                .and_then([&] { return check_value("what metal below it adds", layer.below_femtofarads, true); })
                .and_then([&]() -> std::expected<void, std::string> {
                    const double alone = layer.ground_femtofarads + layer.coupling_femtofarads;
                    const double most = alone + layer.beside_femtofarads + layer.above_femtofarads + layer.below_femtofarads;
                    if (alone < kLeastFemtofarads || most > kMostFemtofarads)
                        return std::unexpected(std::format("its capacitance is {:g} fF per micron in all, where wires have about 0.05 to 0.5: check the unit",
                                                           alone < kLeastFemtofarads ? alone : most));
                    return {};
                });
        }

        std::expected<void, std::string> check_values(const ModelVia &via)
        {
            return check_value("its resistance", via.ohms).and_then([&] { return check_value("its capacitance", via.femtofarads, true); });
        }

        // The corner's own row of that name, else the model's by `scale`.
        template <class T>
        std::optional<T> at_corner(const std::vector<T> &all, const std::vector<T> *own, const std::string &name, auto scale)
        {
            if (const T *row = own ? find(*own, name) : nullptr)
                return *row;
            const T *row = find(all, name);
            if (!row)
                return std::nullopt;
            T scaled = *row;
            if (own)
                scale(scaled);
            return scaled;
        }

        // A name as one word of a Tcl list.
        std::string word(const std::string &text)
        {
            std::string out;
            for (const char c : text)
            {
                if (c == '\n')
                {
                    out += "\\n";
                    continue;
                }
                if (std::string_view(" \t\r\v\f;\"$[]{}\\#").contains(c))
                    out += '\\';
                out += c;
            }
            return out.empty() ? "{}" : out;
        }
    }

    std::expected<void, std::string> add_layer(Model &model, ModelLayer layer)
    {
        return check_name(model.layers, layer.name, "layer").and_then([&] { return check_values(layer); }).transform([&] {
            model.layers.push_back(std::move(layer));
        });
    }

    std::expected<void, std::string> add_via(Model &model, ModelVia via)
    {
        return check_name(model.vias, via.name, "via").and_then([&] { return check_values(via); }).transform([&] {
            model.vias.push_back(std::move(via));
        });
    }

    std::expected<void, std::string> add_corner(Model &model, ModelCorner corner)
    {
        // Its own values again, for a corner that wasn't filled in with
        // add_layer and add_via.
        const std::vector<ModelLayer> layers = std::exchange(corner.layers, {});
        const std::vector<ModelVia> vias = std::exchange(corner.vias, {});
        std::expected<void, std::string> checked = check_name(model.corners, corner.name, "corner")
                                                       .and_then([&] { return check_value("its resistance scale", corner.resistance_scale); })
                                                       .and_then([&] { return check_value("its capacitance scale", corner.capacitance_scale); });
        const auto in_corner = [&](const auto &row, const std::string &error) { return std::format("{} at corner {}: {}", row.name, corner.name, error); };
        for (const ModelLayer &layer : layers)
            if (checked)
                checked = add_layer(model, corner, layer).transform_error([&](const std::string &error) { return in_corner(layer, error); });
        for (const ModelVia &via : vias)
            if (checked)
                checked = add_via(model, corner, via).transform_error([&](const std::string &error) { return in_corner(via, error); });
        if (checked)
            model.corners.push_back(std::move(corner));
        return checked;
    }

    std::expected<void, std::string> add_layer(const Model &model, ModelCorner &corner, ModelLayer layer)
    {
        const ModelLayer *known = find(model.layers, layer.name);
        if (!known)
            return std::unexpected(std::format("the model has no layer {}: give it before the corner", layer.name));
        return check_name(corner.layers, layer.name, "layer", "corner " + corner.name)
            .and_then([&] { return check_values(layer); })
            .and_then([&]() -> std::expected<void, std::string> {
                if (std::abs(layer.width_um - known->width_um) > 1e-6 * known->width_um)
                    return std::unexpected(std::format("its width is {:g} um, and {:g} um in the model", layer.width_um, known->width_um));
                corner.layers.push_back(std::move(layer));
                return {};
            });
    }

    std::expected<void, std::string> add_via(const Model &model, ModelCorner &corner, ModelVia via)
    {
        if (!find(model.vias, via.name))
            return std::unexpected(std::format("the model has no via {}: give it before the corner", via.name));
        return check_name(corner.vias, via.name, "via", "corner " + corner.name).and_then([&] { return check_values(via); }).transform([&] {
            corner.vias.push_back(std::move(via));
        });
    }

    std::optional<ModelLayer> layer_at(const Model &model, const ModelCorner *corner, const std::string &name)
    {
        return at_corner(model.layers, corner ? &corner->layers : nullptr, name, [&](ModelLayer &layer) {
            layer.ohms *= corner->resistance_scale;
            layer.ground_femtofarads *= corner->capacitance_scale;
            layer.coupling_femtofarads *= corner->capacitance_scale;
            layer.beside_femtofarads *= corner->capacitance_scale;
            layer.above_femtofarads *= corner->capacitance_scale;
            layer.below_femtofarads *= corner->capacitance_scale;
        });
    }

    std::optional<ModelVia> via_at(const Model &model, const ModelCorner *corner, const std::string &name)
    {
        return at_corner(model.vias, corner ? &corner->vias : nullptr, name, [&](ModelVia &via) {
            via.ohms *= corner->resistance_scale;
            via.femtofarads *= corner->capacitance_scale;
        });
    }

    std::expected<void, std::string> set_model(le::ext::ExtensionContext &ctx, Model model)
    {
        if (model.name.empty())
            return std::unexpected("a model needs a name");
        // Again, for one that wasn't made with add_layer and the others.
        Model checked{.name = model.name, .layers = {}, .vias = {}, .corners = {}};
        for (ModelLayer &layer : model.layers)
            if (const auto added = add_layer(checked, std::move(layer)); !added)
                return added;
        for (ModelVia &via : model.vias)
            if (const auto added = add_via(checked, std::move(via)); !added)
                return added;
        for (ModelCorner &corner : model.corners)
            if (const auto added = add_corner(checked, std::move(corner)); !added)
                return added;
        if (checked.layers.size() < 2)
            return std::unexpected("it has fewer than two layers");
        if (checked.vias.empty())
            return std::unexpected("it has no vias");
        ctx.with_data<Models>([&](Models &models) { models.by_name.insert_or_assign(model.name, std::move(checked)); });
        return {};
    }

    std::expected<Model, std::string> get_model(le::ext::ExtensionContext &ctx, const std::string &name)
    {
        return ctx.with_data<Models>([&](const Models &models) -> std::expected<Model, std::string> {
            if (const auto it = models.by_name.find(name); it != models.by_name.end())
                return it->second;
            std::string known;
            for (const auto &[other, model] : models.by_name)
                known += (known.empty() ? "" : ", ") + other;
            return std::unexpected(std::format("there is no model {}: {}", name, known.empty() ? "source a model file first" : "there is " + known));
        });
    }

    std::string to_tcl(const Model &model)
    {
        // {} writes the shortest number that reads back as the same double.
        // The units are those the values are kept in, so that none is scaled.
        std::string text = std::format("rcx_model {} {{\n    rcx_units -length um -resistance ohm -capacitance fF\n", word(model.name));
        // In a corner's block, what is left out is the model's.
        const auto near = [](const ModelLayer &layer) {
            return layer.beside_femtofarads > 0.0 || layer.above_femtofarads > 0.0 || layer.below_femtofarads > 0.0;
        };
        const auto add_rows = [&](const auto &owner, const char *indent) {
            for (const ModelLayer &layer : owner.layers)
            {
                text += std::format("{}rcx_layer {} -width {} -resistance {} -ground_capacitance {} -coupling_capacitance {}", indent, word(layer.name),
                                    layer.width_um, layer.ohms, layer.ground_femtofarads, layer.coupling_femtofarads);
                if (near(layer) || near(*find(model.layers, layer.name)))
                    text += std::format(" -beside_capacitance {} -above_capacitance {} -below_capacitance {}", layer.beside_femtofarads,
                                        layer.above_femtofarads, layer.below_femtofarads);
                text += '\n';
            }
            for (const ModelVia &via : owner.vias)
                text += std::format("{}rcx_via {} -resistance {} -capacitance {}\n", indent, word(via.name), via.ohms, via.femtofarads);
        };
        add_rows(model, "    ");
        for (const ModelCorner &corner : model.corners)
        {
            text += std::format("    rcx_corner {} -resistance_scale {} -capacitance_scale {}", word(corner.name), corner.resistance_scale,
                                corner.capacitance_scale);
            if (!corner.layers.empty() || !corner.vias.empty())
            {
                text += " {\n";
                add_rows(corner, "        ");
                text += "    }";
            }
            text += "\n";
        }
        return text + "}\n";
    }
}
