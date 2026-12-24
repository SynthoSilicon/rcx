#pragma once
// A layout of test wires in known surroundings, for a site's own extractor to
// measure. A model's tables and via values are read back from its SPEF.

#include "rcx/capacitance_table.hpp"

#include <le/extension.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace rcx
{
    struct TestLayoutOptions
    {
        /// @brief The lowest and highest routing layers whose wires are
        /// measured, by name. Empty: the lowest there is, and the third from
        /// the top or, of four or fewer, the top one. Vias are measured from
        /// the lowest there is.
        std::string min_layer, max_layer;
        /// @brief Non-default rules, by name, whose widths and spacings are
        /// measured too.
        std::vector<std::string> rules;
    };

    /// @brief A straight wire to measure, and what is around it. Lengths are in
    /// microns.
    struct TestWire
    {
        std::string net;
        /// @brief Empty for a wire that a table is made from. Otherwise it's to
        /// check one, and this is what it checks.
        std::string check;
        std::string layer;
        double width_um = 0.0, length_um = 0.0;
        /// @brief To the wire beside it on each side, or CapacitanceTable::kNone.
        std::array<double, 2> gaps_um = {CapacitanceTable::kNone, CapacitanceTable::kNone};
        /// @brief From that wire to the one after it, or kNone.
        double next_gap_um = CapacitanceTable::kNone;
        /// @brief The width of the wires beside it; 0 if there are none.
        double beside_width_um = 0.0;
        /// @brief The share of each layer that is covered, or nothing if the
        /// technology has no such layer or solid metal hides it.
        std::array<std::optional<double>, kCovers> covers = {};
        /// @brief Whether its own layer is full of wires further away.
        bool dense = false;
    };

    /// @brief A net that goes up and down between two layers. Two of them for
    /// each via differ only in how many vias they have.
    struct TestChain
    {
        std::string net, lower, cut, upper, via;
        int vias = 0;
        /// @brief How much wire it has on each layer, in microns.
        double lower_um = 0.0, upper_um = 0.0;
    };

    /// @brief What a test layout's list says of its measured nets.
    struct TestList
    {
        std::vector<TestWire> wires;
        std::vector<TestChain> chains;
    };
    /// @brief Reads what TestLayout::write_list wrote. An error starts with the
    /// line it's on.
    std::expected<TestList, std::string> read_list(std::istream &in);

    class TestLayout
    {
    public:
        /// @brief How often a layer has a line, in tracks, where it's partly
        /// covered. A wire's capacitance rises fast with the first lines above
        /// it and slowly with the last.
        static constexpr int kFewLines = 8, kLines = 2;

        static std::expected<TestLayout, std::string> make(const le::Root &root, le::TechnologyId technology, std::string name,
                                                           const TestLayoutOptions &options);

        const std::vector<TestWire> &wires() const { return wires_; }
        const std::vector<TestChain> &chains() const { return chains_; }
        double width_um() const { return double(width_) / dbu_per_um_; }
        double height_um() const { return double(height_) / dbu_per_um_; }
        std::size_t net_count() const;

        /// @brief The drawing, with every net's wires and pins.
        void write_def(std::ostream &out) const;
        /// @brief Its nets and pins, for a tool that needs a netlist.
        void write_verilog(std::ostream &out) const;
        /// @brief What each measured net is: a line for each, which says what
        /// its values in the SPEF are values of.
        void write_list(std::ostream &out) const;

    private:
        struct Layer
        {
            std::string name;
            bool horizontal = false;
            std::int64_t width = 0, max_width = 0, pitch = 0, offset = 0;
            std::int64_t solid = 0;   // the width of the strips that cover all of it
            std::string problem = {}; // why it can't be drawn
        };
        // Lines on another layer, over all of a tile. `every` is from one to
        // the next: `width` if they cover all of it, 0 if there are none.
        struct Lines
        {
            std::int64_t width = 0, every = 0;
        };
        // A wire as it's drawn, in dbu.
        struct Tile
        {
            std::uint32_t layer = 0;
            std::int64_t width = 0, length = 0;
            std::array<std::int64_t, 2> gaps{}; // 0 if there's no wire
            std::int64_t next_gap = 0, beside_width = 0, next_width = 0;
            std::array<Lines, kCovers> covers{};
            bool dense = false;
            // How far the other layers go past the wires, and its own dense
            // wires past those beside it.
            std::int64_t reach = 0, surround = 0, margin = 0;
            le::Point size{}, at{};
        };
        struct Chain
        {
            std::uint32_t lower = 0;
            std::string via;
            int vias = 0;
            std::array<std::int64_t, 2> legs{}; // the length of one on each layer
            std::int64_t margin = 0;
            le::Point size{}, at{};
        };
        struct Net;
        struct Box;

        static std::int64_t extent(const Tile &tile, int side);
        std::int64_t half_height(const Tile &tile) const;
        void arrange();
        std::int64_t on_track(const Layer &layer, std::int64_t width, std::int64_t at) const;
        template <class Each>
        void for_each_line(const Tile &tile, std::size_t cover, Each &&each) const;
        template <class Each>
        void for_each_net(Each &&each) const;
        template <class Each>
        void for_each_strap(Each &&each) const;
        std::string rule_name(std::uint32_t layer, std::int64_t width) const;

        std::string name_;
        double dbu_per_um_ = 0.0;
        std::int64_t grid_ = 1;
        std::vector<Layer> layers_;
        std::vector<Tile> tiles_;   // by index of wires_
        std::vector<Chain> drawn_;  // by index of chains_
        std::vector<TestWire> wires_;
        std::vector<TestChain> chains_;
        std::int64_t width_ = 0, height_ = 0;
    };

    /// @brief Writes a test layout of the session's technology into
    /// `directory`: `name`.def, `name`.v and `name`.tiles.
    std::expected<TestLayout, std::string> write_test_layout(le::ext::ExtensionContext &ctx, const std::string &name, const std::string &directory,
                                                             const TestLayoutOptions &options);
}
