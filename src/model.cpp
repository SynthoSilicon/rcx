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
        std::expected<void, std::string> check_name(const std::vector<T> &others, const std::string &name, const char *what)
        {
            if (name.empty())
                return std::unexpected(std::format("a {} needs a name", what));
            if (std::ranges::find(others, name, &T::name) != others.end())
                return std::unexpected(std::format("the model has {} {} already", what, name));
            return {};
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
        return check_name(model.layers, layer.name, "layer")
            .and_then([&] { return check_value("its width", layer.width_um); })
            .and_then([&] { return check_value("its resistance", layer.ohms); })
            .and_then([&] { return check_value("its capacitance", layer.femtofarads); })
            .and_then([&] { return check_value("what metal beside it adds", layer.beside_femtofarads, true); })
            .and_then([&] { return check_value("what metal above it adds", layer.above_femtofarads, true); })
            .and_then([&] { return check_value("what metal below it adds", layer.below_femtofarads, true); })
            .and_then([&]() -> std::expected<void, std::string> {
                const double most = layer.femtofarads + layer.beside_femtofarads + layer.above_femtofarads + layer.below_femtofarads;
                if (layer.femtofarads < kLeastFemtofarads || most > kMostFemtofarads)
                    return std::unexpected(std::format("its capacitance is {:g} fF per micron, where wires have about 0.05 to 0.5: check the unit",
                                                       layer.femtofarads < kLeastFemtofarads ? layer.femtofarads : most));
                model.layers.push_back(std::move(layer));
                return {};
            });
    }

    std::expected<void, std::string> add_via(Model &model, ModelVia via)
    {
        return check_name(model.vias, via.name, "via")
            .and_then([&] { return check_value("its resistance", via.ohms); })
            .and_then([&] { return check_value("its capacitance", via.femtofarads, true); })
            .transform([&] { model.vias.push_back(std::move(via)); });
    }

    std::expected<void, std::string> add_corner(Model &model, ModelCorner corner)
    {
        return check_name(model.corners, corner.name, "corner")
            .and_then([&] { return check_value("its resistance scale", corner.resistance_scale); })
            .and_then([&] { return check_value("its capacitance scale", corner.capacitance_scale); })
            .transform([&] { model.corners.push_back(std::move(corner)); });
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
        for (const ModelLayer &layer : model.layers)
        {
            text += std::format("    rcx_layer {} -width {} -resistance {} -capacitance {}", word(layer.name), layer.width_um, layer.ohms,
                                layer.femtofarads);
            if (layer.beside_femtofarads > 0.0 || layer.above_femtofarads > 0.0 || layer.below_femtofarads > 0.0)
                text += std::format(" -beside_capacitance {} -above_capacitance {} -below_capacitance {}", layer.beside_femtofarads,
                                    layer.above_femtofarads, layer.below_femtofarads);
            text += '\n';
        }
        for (const ModelVia &via : model.vias)
            text += std::format("    rcx_via {} -resistance {} -capacitance {}\n", word(via.name), via.ohms, via.femtofarads);
        for (const ModelCorner &corner : model.corners)
            text += std::format("    rcx_corner {} -resistance_scale {} -capacitance_scale {}\n", word(corner.name), corner.resistance_scale,
                                corner.capacitance_scale);
        return text + "}\n";
    }
}
