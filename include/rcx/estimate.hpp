#pragma once
// rcx's C++ API: RC networks for a placed design's nets, estimated before
// routing and written as the core's NetParasitics, where a timer such as sta
// reads them.

#include "rcx/options.hpp"
#include "rcx/wires.hpp"

#include <le/extension.hpp>

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

namespace rcx
{
    /// @brief The NetParasitics `source` of every network rcx makes. It only
    /// ever changes or deletes those (unless Options::replace).
    inline constexpr const char *kSource = "rcx";

    /// @brief What a run did. The counts are of the nets it looked at: every
    /// one for estimate(), the changed ones for update().
    struct Report
    {
        le::RcCornerId corner;
        std::string corner_name;
        /// @brief The model that R and C came from, and its corner; both empty
        /// for the LEF's.
        std::string model, model_corner;
        /// @brief Every net was looked at.
        bool full = false;
        std::size_t nets = 0;
        /// @brief Networks made, changed, made in place of another source's,
        /// already right, and deleted since the net can't be estimated any more.
        std::size_t created = 0, updated = 0, replaced = 0, unchanged = 0, deleted = 0;
        /// @brief Nets with none: a cell on it isn't placed, or something else
        /// made its network. Power, ground and one-pin nets aren't counted.
        std::size_t unplaced = 0, kept = 0;
        /// @brief Placements that no Instance is known for, which `link` finds,
        /// if nets are unplaced and every net was looked at.
        std::size_t unlinked = 0;
        /// @brief Pins whose cell has no shape for them, put at the middle of
        /// the cell, and top ports with no place, put on the net's first pin.
        std::size_t shapeless_pins = 0, unplaced_ports = 0;
        /// @brief Length of the wires of the nets with a network of rcx's.
        double wire_um = 0.0;
    };

    /// @brief Estimates every net of `design` (invalid: the current Layout's,
    /// or the only one's), as one undo step. Networks that are already right
    /// are left alone, so a timer only sees the nets that changed.
    std::expected<Report, std::string> estimate(le::ext::ExtensionContext &ctx, const Options &options, le::DesignId design = {});

    /// @brief Brings every estimate made in this session up to date, as one
    /// undo step: the same result as calling estimate() again for each, but it
    /// only looks at nets that something changed. An estimate whose design,
    /// Layout or RcCorner is gone is left out, until undo brings it back.
    /// An error if there are none.
    std::expected<std::vector<Report>, std::string> update(le::ext::ExtensionContext &ctx);

    /// @brief The only Technology there is, or the current one: reading a file
    /// makes one without making it the current one.
    le::TechnologyId technology_of(const le::ext::ReadView &view);

    /// @brief The layers `options` put wires on, and their R and C.
    std::expected<Wires, std::string> wires(le::ext::ExtensionContext &ctx, const Options &options);
}
