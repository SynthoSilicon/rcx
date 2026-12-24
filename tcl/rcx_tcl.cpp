// rcx's Tcl commands' C++ (built into the le_tcl module only): thin wrappers
// that make a context for the console's session and call the core.

#include "rcx/estimate.hpp"
#include "rcx/read_test_layout.hpp"

#include <le/extension_tcl.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

namespace
{
    // What a number in a model file is multiplied by.
    struct Units
    {
        double um, ohms, femtofarads;
    };

    // Per session, never in statics.
    struct Buffers
    {
        // The model that an rcx_model block is making, and whether an
        // rcx_corner block is filling in the last of its corners.
        std::optional<rcx::Model> model;
        std::optional<Units> units;
        bool in_corner = false;

        std::string result;     // what the command returns
        std::string last_error; // why it failed
        std::string messages;   // what it prints
    };

    le::ext::ExtensionContext context() { return le::ext::ExtensionContext(le::ext::tcl_session(), "rcx"); }

    int fail(le::ext::ExtensionContext &ctx, std::string error)
    {
        ctx.data<Buffers>().last_error = std::move(error);
        return 1;
    }

    // Adds to the model of the block this is called in. `add` gets the model,
    // its units and the corner whose block it is, if any, and says what's
    // wrong.
    int add_to_model(auto add)
    {
        le::ext::ExtensionContext ctx = context();
        Buffers &buffers = ctx.data<Buffers>();
        if (!buffers.model)
            return fail(ctx, "only works in an rcx_model block");
        if (!buffers.units)
            return fail(ctx, "comes after rcx_units, which gives the units");
        const std::expected<void, std::string> added = add(*buffers.model, *buffers.units, buffers.in_corner ? &buffers.model->corners.back() : nullptr);
        return added ? 0 : fail(ctx, added.error());
    }

    // Takes a value that the proc has checked is a number, or empty for one
    // that was left out, which stays as it is.
    void take(double &value, const char *text, double unit)
    {
        if (*text)
            value = std::strtod(text, nullptr) * unit;
    }

    // Numbers separated by spaces, which the proc has checked: infinite ones
    // too, which rcx refuses.
    std::vector<double> numbers(const char *text)
    {
        std::vector<double> values;
        for (char *end = nullptr;; text = end)
        {
            const double value = std::strtod(text, &end);
            if (end == text)
                return values;
            values.push_back(value);
        }
    }

    // "name width pitch" for each layer, on lines of their own.
    std::vector<rcx::PowerLayer> power_layers(const char *text)
    {
        std::vector<rcx::PowerLayer> layers;
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);)
        {
            // The name last, as it's the one that may hold a space.
            char *end = nullptr;
            rcx::PowerLayer layer;
            layer.width_um = std::strtod(line.c_str(), &end);
            layer.pitch_um = std::strtod(end, &end);
            layer.layer = *end == ' ' ? end + 1 : end;
            layers.push_back(std::move(layer));
        }
        return layers;
    }

    std::string model_name(const std::string &model, const std::string &corner)
    {
        return corner.empty() ? "model " + model : std::format("model {} at {}", model, corner);
    }

    std::string describe(const rcx::Report &report)
    {
        std::string text = std::format("rcx: RC corner {}, {}{}{} net{}: {} made, {} changed, {} the same", report.corner_name,
                                       report.model.empty() ? "" : model_name(report.model, report.model_corner) + ", ", report.full ? "all " : "", report.nets, report.nets == 1 ? "" : "s", report.created, report.updated,
                                       report.unchanged);
        const auto add = [&](std::size_t count, const char *what) {
            if (count > 0)
                text += std::format(", {} {}", count, what);
        };
        add(report.replaced, "replaced");
        add(report.deleted, "deleted");
        text += std::format("; {:.1f} um of wire\n", report.wire_um);
        const auto note = [&](std::size_t count, const char *what) {
            if (count > 0)
                text += std::format("rcx: {} {}\n", count, what);
        };
        note(report.unplaced, "net(s) have no estimate: a cell on them isn't placed");
        note(report.unlinked, "placement(s) aren't matched to the netlist: run link");
        note(report.kept, "net(s) keep the RC another source gave them (-replace replaces it)");
        note(report.shapeless_pins, "pin(s) have no shape in their cell's LEF: put at the middle of the cell");
        note(report.unplaced_ports, "top port(s) have no place in the layout: put on another pin of their net");
        return text;
    }

    // What the model is made of, and a table of how far off its checks are: a
    // line for each check and a column for each layer, with the worst corner's.
    std::string describe(const rcx::TestLayoutModel &made, double limit)
    {
        const auto count = [](std::size_t number, const char *what) { return std::format("{} {}{}", number, what, number == 1 ? "" : "s"); };
        std::string text = std::format("rcx: model {}: {} and {} at {}, from {} and {}\n", made.model.name, count(made.model.layers.size(), "layer"),
                                       count(made.model.vias.size(), "cut layer"), count(std::max<std::size_t>(made.model.corners.size(), 1), "corner"),
                                       count(made.wires - made.unused_wires, "wire"), count(made.chains, "via chain"));
        if (made.unused_wires > 0)
            text += std::format("rcx: {} of rules' widths left out: a model has each layer's own width only\n", count(made.unused_wires, "wire"));
        std::vector<std::string> checks;
        std::map<std::pair<std::string, std::string>, const rcx::CheckError *> worst; // by check and layer
        for (const rcx::CheckError &error : made.errors)
        {
            if (!std::ranges::contains(checks, error.check))
                checks.push_back(error.check);
            const rcx::CheckError *&at = worst[{error.check, error.layer}];
            if (!at || std::abs(error.error) > std::abs(at->error))
                at = &error;
        }
        text += std::format("How far the model is from what was extracted, in %{}:\n{:<20}", made.model.corners.size() > 1 ? ", at the worst corner" : "", "");
        const auto width = [](const rcx::ModelLayer &layer) { return std::max<std::size_t>(layer.name.size(), 7) + 2; };
        for (const rcx::ModelLayer &layer : made.model.layers)
            text += std::format("{:>{}} ", layer.name, width(layer));
        text += "\n";
        std::size_t beyond = 0;
        for (const std::string &check : checks)
        {
            text += std::format("{:<20}", check);
            for (const rcx::ModelLayer &layer : made.model.layers)
            {
                const auto at = worst.find({check, layer.name});
                const bool far = at != worst.end() && std::abs(at->second->error) > limit;
                beyond += far;
                // + 0.0, as -0.0 is no error either.
                text += std::format("{:>{}}", at == worst.end() ? "- " : std::format("{:+.1f}{}", std::round(1000.0 * at->second->error) / 10.0 + 0.0, far ? "*" : " "), width(layer) + 1);
            }
            text += "\n";
        }
        if (beyond > 0)
            text += std::format("* {} more than {:g}% off: TEST_LAYOUTS.md says what each one checks\n", beyond == 1 ? "is" : "are", 100.0 * limit);
        return text;
    }
}

int rcx_estimate_cmd(const char *corner, const char *model, const char *model_corner, const char *min_layer, const char *max_layer,
                     const char *pair_lengths, const char *power_layers_text, double max_segment, int replace)
{
    le::ext::ExtensionContext ctx = context();
    const auto report = rcx::estimate(ctx, {.corner = corner,
                                            .min_layer = min_layer,
                                            .max_layer = max_layer,
                                            .pair_lengths_um = numbers(pair_lengths),
                                            .max_segment_um = max_segment,
                                            .model = model,
                                            .model_corner = model_corner,
                                            .power_layers = power_layers(power_layers_text),
                                            .replace = replace != 0});
    if (!report)
        return fail(ctx, report.error());
    Buffers &buffers = ctx.data<Buffers>();
    buffers.messages = describe(*report);
    buffers.result = "rc_corner:" + report->corner_name;
    return 0;
}

int rcx_update_cmd()
{
    le::ext::ExtensionContext ctx = context();
    const auto reports = rcx::update(ctx);
    if (!reports)
        return fail(ctx, reports.error());
    Buffers &buffers = ctx.data<Buffers>();
    buffers.messages.clear();
    std::size_t changed = 0;
    for (const rcx::Report &report : *reports)
    {
        buffers.messages += describe(report);
        changed += report.created + report.updated + report.replaced + report.deleted;
    }
    buffers.result = std::to_string(changed);
    return 0;
}

int rcx_report_layers_cmd(const char *model, const char *model_corner, const char *min_layer, const char *max_layer, const char *pair_lengths)
{
    le::ext::ExtensionContext ctx = context();
    const auto wires = rcx::wires(ctx, {.min_layer = min_layer,
                                        .max_layer = max_layer,
                                        .pair_lengths_um = numbers(pair_lengths),
                                        .model = model,
                                        .model_corner = model_corner});
    if (!wires)
        return fail(ctx, wires.error());
    // The least and the most that a layer's table has, if any layer has one.
    const bool tables = std::ranges::any_of(wires->layers, [](const rcx::WireLayer &layer) { return layer.table.has_value(); });
    const auto in_table = [&](const std::string &shown) { return tables ? std::format(" {:>16}", shown) : std::string{}; };
    std::string text = std::format("{:<12} {:<10} {:>10} {:>12} {:>13} {:>15}{} {:>10} {:>10}  {}\n", "Layer", "Direction", "Width um", "Ohm/um",
                                   "Ground fF/um", "Coupling fF/um", in_table("Table fF/um"), "Via ohm", "Via fF", "Branches");
    for (std::size_t i = 0; i < wires->layers.size(); ++i)
    {
        const rcx::WireLayer &layer = wires->layers[i];
        std::string branches = "none";
        for (std::size_t pair = 0; pair < wires->pairs.size(); ++pair)
        {
            if (wires->pairs[pair].horizontal != i && wires->pairs[pair].vertical != i)
                continue;
            const double from = double(wires->pairs[pair].min_length) / wires->dbu_per_um;
            branches = pair + 1 == wires->pairs.size()
                           ? std::format("from {:g} um", from)
                           : std::format("{:g} to {:g} um", from, double(wires->pairs[pair + 1].min_length) / wires->dbu_per_um);
        }
        const char *direction = layer.direction == le::RoutingDirection::H ? "horizontal" : layer.direction == le::RoutingDirection::V ? "vertical" : "-";
        const bool top = i >= wires->via_ohms.size();
        const auto shown = [&](double farads) { return layer.table ? "-" : std::format("{:.4g}", farads * 1e15); };
        std::string range = "-";
        if (layer.table)
        {
            const auto total = [](const rcx::CapacitanceTable::Row &row) { return row.femtofarads.total(); };
            range = std::format("{:.4g} to {:.4g}", total(std::ranges::min(layer.table->rows, {}, total)), total(std::ranges::max(layer.table->rows, {}, total)));
        }
        text += std::format("{:<12} {:<10} {:>10.4g} {:>12.4g} {:>13} {:>15}{} {:>10} {:>10}  {}\n", layer.name, direction, layer.width_um, layer.ohms,
                            shown(layer.ground_farads), shown(layer.coupling_farads),
                            in_table(range),
                            top ? "-" : std::format("{:.4g}", wires->via_ohms[i]),
                            top ? "-" : std::format("{:.4g}", wires->via_farads[i] * 1e15), branches);
    }
    ctx.data<Buffers>().messages = std::move(text);
    return 0;
}

int rcx_begin_model_cmd(const char *name)
{
    le::ext::ExtensionContext ctx = context();
    Buffers &buffers = ctx.data<Buffers>();
    if (buffers.model)
        return fail(ctx, std::format("is inside the block of model {}", buffers.model->name));
    if (!*name)
        return fail(ctx, "a model needs a name");
    buffers.model = rcx::Model{.name = name, .layers = {}, .vias = {}, .corners = {}};
    buffers.units.reset();
    buffers.in_corner = false;
    return 0;
}

int rcx_model_units_cmd(const char *length, const char *resistance, const char *capacitance)
{
    static const std::map<std::string, double, std::less<>> kMicrons{{"um", 1.0}, {"nm", 1e-3}}, kOhms{{"ohm", 1.0}, {"kohm", 1e3}},
        kFemtofarads{{"F", 1e15}, {"pF", 1e3}, {"fF", 1.0}, {"aF", 1e-3}};
    le::ext::ExtensionContext ctx = context();
    Buffers &buffers = ctx.data<Buffers>();
    if (!buffers.model)
        return fail(ctx, "only works in an rcx_model block");
    if (buffers.units)
        return fail(ctx, "the units are given already");
    const auto um = kMicrons.find(length), ohms = kOhms.find(resistance), femtofarads = kFemtofarads.find(capacitance);
    if (um == kMicrons.end())
        return fail(ctx, std::format("-length is um or nm, not {}", length));
    if (ohms == kOhms.end())
        return fail(ctx, std::format("-resistance is ohm or kohm, not {}", resistance));
    if (femtofarads == kFemtofarads.end())
        return fail(ctx, std::format("-capacitance is F, pF, fF or aF, not {}", capacitance));
    buffers.units = Units{.um = um->second, .ohms = ohms->second, .femtofarads = femtofarads->second};
    return 0;
}

int rcx_model_layer_cmd(const char *name, const char *width, const char *resistance, const char *ground, const char *coupling, const char *table)
{
    return add_to_model([&](rcx::Model &model, const Units &units, rcx::ModelCorner *corner) -> std::expected<void, std::string> {
        if (*table && (*ground || *coupling))
            return std::unexpected("takes -table, or -ground_capacitance and -coupling_capacitance, not both");
        if (!corner && !*table && !*ground)
            return std::unexpected(*coupling ? "needs -ground_capacitance" : "needs -table, or -ground_capacitance and -coupling_capacitance");
        if (!corner && !*table && !*coupling)
            return std::unexpected("needs -coupling_capacitance");
        rcx::ModelLayer layer;
        if (corner)
            layer = rcx::layer_at(model, corner, name).value_or(layer);
        layer.name = name;
        take(layer.width_um, width, units.um);
        take(layer.ohms, resistance, units.ohms / units.um);
        const double femtofarads = units.femtofarads / units.um;
        take(layer.ground_femtofarads, ground, femtofarads);
        take(layer.coupling_femtofarads, coupling, femtofarads);
        if (*ground || *coupling)
            layer.table.reset();
        if (*table)
        {
            auto parsed = rcx::parse_table(table, units.um, femtofarads);
            if (!parsed)
                return std::unexpected(parsed.error());
            layer.table = std::move(*parsed);
            layer.ground_femtofarads = layer.coupling_femtofarads = 0.0;
        }
        return corner ? rcx::add_layer(model, *corner, std::move(layer)) : rcx::add_layer(model, std::move(layer));
    });
}

int rcx_model_via_cmd(const char *name, const char *resistance, const char *capacitance)
{
    return add_to_model([&](rcx::Model &model, const Units &units, rcx::ModelCorner *corner) {
        rcx::ModelVia via;
        if (corner)
            via = rcx::via_at(model, corner, name).value_or(via);
        via.name = name;
        take(via.ohms, resistance, units.ohms);
        take(via.femtofarads, capacitance, units.femtofarads);
        return corner ? rcx::add_via(model, *corner, std::move(via)) : rcx::add_via(model, std::move(via));
    });
}

int rcx_begin_corner_cmd(const char *name, double resistance_scale, double capacitance_scale)
{
    const int status = add_to_model([&](rcx::Model &model, const Units &, const rcx::ModelCorner *corner) -> std::expected<void, std::string> {
        if (corner)
            return std::unexpected(std::format("is inside the block of corner {}", corner->name));
        return rcx::add_corner(model, {.name = name, .resistance_scale = resistance_scale, .capacitance_scale = capacitance_scale});
    });
    if (status == 0)
        context().data<Buffers>().in_corner = true;
    return status;
}

int rcx_in_corner_cmd() { return context().data<Buffers>().in_corner; }

int rcx_end_corner_cmd(int keep)
{
    Buffers &buffers = context().data<Buffers>();
    if (std::exchange(buffers.in_corner, false) && !keep)
        buffers.model->corners.pop_back();
    return 0;
}

int rcx_end_model_cmd(int keep)
{
    le::ext::ExtensionContext ctx = context();
    std::optional<rcx::Model> model = std::exchange(ctx.data<Buffers>().model, std::nullopt);
    if (!keep || !model)
        return 0;
    const auto kept = rcx::set_model(ctx, std::move(*model));
    return kept ? 0 : fail(ctx, kept.error());
}

int rcx_model_text_cmd(const char *name)
{
    le::ext::ExtensionContext ctx = context();
    const auto model = rcx::get_model(ctx, name);
    if (!model)
        return fail(ctx, model.error());
    ctx.data<Buffers>().result = rcx::to_tcl(*model);
    return 0;
}

int rcx_write_test_layout_cmd(const char *name, const char *directory, const char *min_layer, const char *max_layer, const char *rules)
{
    le::ext::ExtensionContext ctx = context();
    rcx::TestLayoutOptions options{.min_layer = min_layer, .max_layer = max_layer, .rules = {}};
    std::istringstream lines(rules);
    for (std::string rule; std::getline(lines, rule);)
        options.rules.push_back(rule);
    const auto layout = rcx::write_test_layout(ctx, name, directory, options);
    if (!layout)
        return fail(ctx, layout.error());
    Buffers &buffers = ctx.data<Buffers>();
    buffers.messages = std::format("rcx: test layout {}: {} wires to measure on layers {} to {}, {} via chains, {} nets, {:.0f} x {:.0f} um\n", name,
                                   layout->wires().size(), layout->wires().front().layer, layout->wires().back().layer, layout->chains().size(),
                                   layout->net_count(), layout->width_um(), layout->height_um());
    return 0;
}

int rcx_read_test_layout_cmd(const char *name, const char *list, const char *files, double limit)
{
    le::ext::ExtensionContext ctx = context();
    // A corner's name and its file, on lines of their own.
    std::vector<rcx::Extraction> extractions;
    std::istringstream lines(files);
    for (rcx::Extraction each; std::getline(lines, each.corner) && std::getline(lines, each.spef_path);)
        extractions.push_back(each);
    const auto made = rcx::read_test_layout(name, list, extractions);
    if (!made)
        return fail(ctx, made.error());
    if (const auto kept = rcx::set_model(ctx, made->model); !kept)
        return fail(ctx, "the model can't be used: " + kept.error());
    ctx.data<Buffers>().messages = describe(*made, limit);
    return 0;
}

const char *rcx_last_error_cmd() { return context().data<Buffers>().last_error.c_str(); }
const char *rcx_last_result_cmd() { return context().data<Buffers>().result.c_str(); }
const char *rcx_last_messages_cmd() { return context().data<Buffers>().messages.c_str(); }
