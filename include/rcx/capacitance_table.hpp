#pragma once
// A wire's capacitance per micron by the metal around it: how far the wires
// beside it are, and how much of the layers above and below is covered.

#include <array>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rcx
{
    /// @brief A wire's capacitance, by what it goes to: ground, such as the
    /// substrate, the wires beside it, and those on the layers above and below.
    struct Capacitance
    {
        double ground = 0.0, beside = 0.0, over = 0.0, under = 0.0;

        double total() const { return ground + beside + over + under; }

        friend bool operator==(const Capacitance &, const Capacitance &) = default;
    };

    /// @brief Whether a wire can have that much per micron: far from the 0.05 to
    /// 0.5 fF that they have in any process, the unit is wrong.
    std::expected<void, std::string> check_wire_capacitance(double femtofarads);

    /// @brief One layer's wires of one width in known surroundings.
    struct CapacitanceTable
    {
        /// @brief The gap of a wire with nothing beside it.
        static constexpr double kNone = std::numeric_limits<double>::infinity();

        struct Row
        {
            /// @brief To the nearest wire on both sides.
            double gap_um = kNone;
            /// @brief How much of the next layers is covered, from 0 to 1.
            double above = 0.0, below = 0.0;
            /// @brief And of those after them, or in every row nothing: then
            /// they count as covered. Solid metal hides what is beyond it, so
            /// a row has none where `above` or `below` is 1.
            std::optional<double> above_2 = {}, below_2 = {};
            /// @brief Per micron, in fF.
            Capacitance femtofarads = {};

            friend bool operator==(const Row &, const Row &) = default;
        };
        /// @brief Every combination of the values that a column has.
        std::vector<Row> rows = {};

        friend bool operator==(const CapacitanceTable &, const CapacitanceTable &) = default;
    };

    /// @brief The layers around a wire that a table can tell apart.
    enum class Cover : std::uint8_t
    {
        ABOVE,
        BELOW,
        ABOVE_2,
        BELOW_2
    };
    inline constexpr std::size_t kCovers = 4;
    /// @brief The name of its column.
    std::string_view name(Cover cover);

    /// @brief Whether the table has rows for a layer that isn't empty. If not,
    /// it's only for a wire that has no such layer.
    bool varies(const CapacitanceTable &table, Cover cover);
    /// @brief Whether the table has a column for the layer.
    bool has(const CapacitanceTable &table, Cover cover);
    double smallest_gap(const CapacitanceTable &table);

    /// @brief The table with its rows in order, or what's wrong with it: a value
    /// that can't be, a row that is missing or there twice.
    std::expected<CapacitanceTable, std::string> checked(CapacitanceTable table);

    /// @brief What a checked table says of a wire in known surroundings.
    /// Between two gaps that it has, in a straight line against 1 / gap, and
    /// between two shares in a straight line. A gap below its smallest one
    /// counts as that, and a share of a layer that solid metal hides, or that
    /// the table has no column for, counts for nothing.
    Capacitance capacitance(const CapacitanceTable &table, double gap_um, const std::array<double, kCovers> &covers);

    /// @brief A table from text: a line of column names, then one for each row.
    /// A gap is times `um`, a capacitance times `femtofarads`.
    std::expected<CapacitanceTable, std::string> parse_table(std::string_view text, double um, double femtofarads);
    /// @brief The text that gives the same table, to the last digit, in microns
    /// and fF. Each line starts with `indent`.
    std::string to_text(const CapacitanceTable &table, std::string_view indent);

    /// @brief A table for wires whose surroundings are only known on average:
    /// the share of the tracks in use, which are taken to be used at random,
    /// and the share of each layer that is covered.
    class AveragedTable
    {
    public:
        /// @brief Shares are in hundredths.
        static constexpr int kSteps = 100;
        /// @brief Wires further than this many tracks away don't count.
        static constexpr int kTracks = 4;

        /// @brief For a checked table, on tracks that are `pitch_um` apart: the
        /// next one must be no nearer than the table's smallest gap.
        AveragedTable(const CapacitanceTable &table, double width_um, double pitch_um);

        struct Shares
        {
            int beside = 0;
            std::array<int, kCovers> covers = {};
        };
        /// @brief Per micron, in fF.
        Capacitance at(const Shares &shares) const;
        /// @brief Whether the share of that layer changes anything.
        bool varies(Cover cover) const { return covers_[std::size_t(cover)].count > 1; }

    private:
        // Where a share is among the values that the table has.
        struct Place
        {
            std::uint32_t low = 0;
            double high = 0.0; // the weight of the value after it
        };
        struct Column
        {
            std::uint32_t count = 1;
            std::array<Place, kSteps + 1> places = {};
        };

        std::array<Column, kCovers> covers_;
        std::size_t combinations_ = 1;
        // By the share beside, then the value of each cover.
        std::vector<Capacitance> averages_;
    };
}
