#include "rcx/model.hpp"

#include "source_file.hpp"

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

        // Puts the rows of its table in order too.
        std::expected<void, std::string> check_values(ModelLayer &layer)
        {
            return check_value("its width", layer.width_um)
                .and_then([&] { return check_value("its resistance", layer.ohms); })
                .and_then([&] { return check_value("its ground capacitance", layer.ground_femtofarads, true); })
                .and_then([&] { return check_value("its coupling capacitance", layer.coupling_femtofarads, true); })
                .and_then([&]() -> std::expected<void, std::string> {
                    const double total = layer.ground_femtofarads + layer.coupling_femtofarads;
                    if (!layer.table)
                        return check_wire_capacitance(total).transform_error([](const std::string &error) { return "its capacitance " + error; });
                    if (total > 0.0)
                        return std::unexpected("it has a table, and a capacitance apart from it");
                    auto table = checked(std::move(*layer.table));
                    if (!table)
                        return std::unexpected(table.error());
                    layer.table = std::move(*table);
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

    std::expected<void, std::string> add_route_factors(Model &model, RouteFactors factors, Wiring wiring)
    {
        const bool via = find(model.vias, factors.name) != nullptr;
        if (!via && !find(model.layers, factors.name))
            return std::unexpected(std::format("the model has no layer or via {}: give it first", factors.name));
        if (find(model.factors(wiring), factors.name))
            return std::unexpected(std::format("the model has route factors for {}{} already", factors.name, wiring == Wiring::TREE ? "" : ", for global routes,"));
        if (via && factors.coupling_capacitance != 1.0)
            return std::unexpected("a via has no coupling capacitance: all of it is to ground");
        return check_value("its resistance factor", factors.resistance)
            .and_then([&] { return check_value("its ground capacitance factor", factors.ground_capacitance, true); })
            .and_then([&] { return check_value("its coupling capacitance factor", factors.coupling_capacitance, true); })
            .transform([&] { model.factors(wiring).push_back(std::move(factors)); });
    }

    RouteFactors route_factors_of(const Model &model, const std::string &name, Wiring wiring)
    {
        const RouteFactors *found = find(model.factors(wiring), name);
        return found ? *found : RouteFactors{.name = name};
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
                if (layer.table.has_value() != known->table.has_value())
                    return std::unexpected(known->table ? "it has a table in the model, so it needs one here too"
                                                        : "it has no table in the model, so it can't have one here");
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
            if (layer.table)
                for (CapacitanceTable::Row &row : layer.table->rows)
                    for (double Capacitance::*part : {&Capacitance::ground, &Capacitance::beside, &Capacitance::over, &Capacitance::under})
                        row.femtofarads.*part *= corner->capacitance_scale;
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
        Model checked{.name = model.name, .layers = {}, .vias = {}, .corners = {}, .notes = std::move(model.notes)};
        for (ModelLayer &layer : model.layers)
            if (const auto added = add_layer(checked, std::move(layer)); !added)
                return added;
        for (ModelVia &via : model.vias)
            if (const auto added = add_via(checked, std::move(via)); !added)
                return added;
        for (const Wiring wiring : {Wiring::TREE, Wiring::GLOBAL_ROUTE})
            for (RouteFactors &factors : model.factors(wiring))
                if (const auto added = add_route_factors(checked, std::move(factors), wiring); !added)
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

    std::string checksum(const Model &model, const std::string &corner)
    {
        const ModelCorner *at = find(model.corners, corner);
        Model there{.name = "", .layers = {}, .vias = {}, .corners = {}};
        for (const ModelLayer &layer : model.layers)
            there.layers.push_back(*layer_at(model, at, layer.name));
        for (const ModelVia &via : model.vias)
            there.vias.push_back(*via_at(model, at, via.name));
        return sha256(to_tcl(there)).substr(0, 16);
    }

    std::string to_tcl(const Model &model)
    {
        // {} writes the shortest number that reads back as the same double.
        // The units are those the values are kept in, so that none is scaled.
        std::string text;
        for (std::string note : model.notes)
        {
            // Names from files are in these. A comment ends with its line, which a
            // carriage return ends too, but not after a backslash.
            std::ranges::replace_if(note, [](unsigned char each) { return each < ' '; }, ' ');
            text += "# " + note + (note.ends_with('\\') ? " \n" : "\n");
        }
        if (!text.empty())
            text += "\n";
        text += std::format("rcx_model {} {{\n    rcx_units -length um -resistance ohm -capacitance fF\n", word(model.name));
        const auto add_rows = [&](const auto &owner, const std::string &indent) {
            for (const ModelLayer &layer : owner.layers)
            {
                text += std::format("{}rcx_layer {} -width {} -resistance {}", indent, word(layer.name), layer.width_um, layer.ohms);
                if (layer.table)
                    text += std::format(" -table {{\n{}{}}}\n", to_text(*layer.table, indent + "    "), indent);
                else
                    text += std::format(" -ground_capacitance {} -coupling_capacitance {}\n", layer.ground_femtofarads, layer.coupling_femtofarads);
            }
            for (const ModelVia &via : owner.vias)
                text += std::format("{}rcx_via {} -resistance {} -capacitance {}\n", indent, word(via.name), via.ohms, via.femtofarads);
        };
        add_rows(model, "    ");
        for (const Wiring wiring : {Wiring::TREE, Wiring::GLOBAL_ROUTE})
            for (const RouteFactors &factors : model.factors(wiring))
            {
                text += std::format("    rcx_route_factors {}{} -resistance {} -ground_capacitance {}", word(factors.name), wiring == Wiring::TREE ? "" : " -global_routes",
                                    factors.resistance, factors.ground_capacitance);
                if (find(model.layers, factors.name))
                    text += std::format(" -coupling_capacitance {}", factors.coupling_capacitance);
                text += "\n";
            }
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
