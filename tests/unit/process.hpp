#pragma once
// A technology to make test layouts of.

#include "chip.hpp"

#include "rcx/test_layout.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>

namespace rcx::test
{
    inline void expect_error(const auto &result, const std::string &text)
    {
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().find(text), std::string::npos) << result.error();
    }

    // The Chip's layers on a 5 nm grid, with a via between each two.
    struct Process : Chip
    {
        std::filesystem::path directory = std::filesystem::temp_directory_path() / ("rcx_process_" + std::to_string(getpid()));

        Process()
        {
            le::WriteView view = session.write("edit");
            ok(view.update_technology(technology, {.manufacturing_grid = 0.005}));
            for (int i = 1; i < 8; ++i)
                via(view, "VIA" + std::to_string(i), i);
        }
        ~Process()
        {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
        }

        // From M`lower` to the layer above.
        void via(le::WriteView &view, const std::string &name, int lower, bool is_default = true, std::size_t cuts = 1)
        {
            const le::ViaId id = ok(view.create_via({.technology = technology, .name = name, .is_default = is_default}));
            const le::Rect box{{-50, -50}, {50, 50}};
            const std::string below = std::to_string(lower), above = std::to_string(lower + 1);
            for (const auto &[layer, count] : {std::pair{"M" + below, std::size_t(1)}, {"V" + below, cuts}, {"M" + above, std::size_t(1)}})
                ok(view.create_via_layer({.via = id, .layer_name = layer, .rects = std::vector<le::Rect>(count, box)}));
        }

        // A rule for one layer.
        void rule(const std::string &name, const std::string &layer, std::optional<std::int64_t> width, std::optional<std::int64_t> spacing)
        {
            le::WriteView view = session.write("edit");
            le::NonDefaultRuleId id;
            for (const le::NonDefaultRuleId each : view.root().get_technology_non_default_rules(technology))
                if (view.root().get_non_default_rule(each)->name == name)
                    id = each;
            if (!view.root().get_non_default_rule(id))
                id = ok(view.create_non_default_rule({.technology = technology, .name = name}));
            ok(view.create_non_default_rule_layer({.non_default_rule = id, .layer_name = layer, .width = width, .spacing = spacing}));
        }

        void change(const std::string &layer, const le::LayerChanges &changes) { ok(session.write("edit").update_layer(layers.at(layer), changes)); }

        std::expected<TestLayout, std::string> make(const TestLayoutOptions &options = {}, const std::string &name = "tiles")
        {
            const le::ReadView view = session.read();
            return TestLayout::make(view.root(), technology, name, options);
        }
    };
}
