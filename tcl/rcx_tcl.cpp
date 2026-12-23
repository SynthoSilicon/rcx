// rcx's Tcl commands' C++ (built into the le_tcl module only): thin wrappers
// that make a context for the console's session and call the core.

#include "rcx/estimate.hpp"

#include <le/extension_tcl.hpp>

#include <cstdlib>
#include <format>
#include <string>
#include <utility>

namespace
{
    // Per session, never in statics.
    struct Buffers
    {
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

    std::string describe(const rcx::Report &report)
    {
        std::string text = std::format("rcx: RC corner {}, {}{} net{}: {} made, {} changed, {} the same", report.corner_name,
                                       report.full ? "all " : "", report.nets, report.nets == 1 ? "" : "s", report.created, report.updated,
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
}

int rcx_estimate_cmd(const char *corner, const char *min_layer, const char *max_layer, const char *pair_lengths, double max_segment, int replace)
{
    le::ext::ExtensionContext ctx = context();
    const auto report = rcx::estimate(ctx, {.corner = corner,
                                            .min_layer = min_layer,
                                            .max_layer = max_layer,
                                            .pair_lengths_um = numbers(pair_lengths),
                                            .max_segment_um = max_segment,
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

int rcx_report_layers_cmd(const char *min_layer, const char *max_layer, const char *pair_lengths)
{
    le::ext::ExtensionContext ctx = context();
    const auto wires = rcx::wires(ctx, {.min_layer = min_layer, .max_layer = max_layer, .pair_lengths_um = numbers(pair_lengths)});
    if (!wires)
        return fail(ctx, wires.error());
    std::string text = std::format("{:<12} {:<10} {:>10} {:>12} {:>12} {:>10}  {}\n", "Layer", "Direction", "Width um", "Ohm/um", "fF/um", "Via ohm",
                                   "Branches");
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
        text += std::format("{:<12} {:<10} {:>10.4g} {:>12.4g} {:>12.4g} {:>10}  {}\n", layer.name, direction, layer.width_um, layer.ohms,
                            layer.farads * 1e15, i < wires->via_ohms.size() ? std::format("{:.4g}", wires->via_ohms[i]) : "-", branches);
    }
    ctx.data<Buffers>().messages = std::move(text);
    return 0;
}

const char *rcx_last_error_cmd() { return context().data<Buffers>().last_error.c_str(); }
const char *rcx_last_result_cmd() { return context().data<Buffers>().result.c_str(); }
const char *rcx_last_messages_cmd() { return context().data<Buffers>().messages.c_str(); }
