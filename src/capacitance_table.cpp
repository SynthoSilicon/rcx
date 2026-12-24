#include "rcx/capacitance_table.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <tuple>
#include <utility>

namespace rcx
{
    namespace
    {
        using Row = CapacitanceTable::Row;

        constexpr std::array<std::string_view, 9> kColumns{"gap", "above", "below", "above_2", "below_2", "ground", "beside", "over", "under"};
        constexpr std::array<double Capacitance::*, 4> kParts{&Capacitance::ground, &Capacitance::beside, &Capacitance::over, &Capacitance::under};

        auto key(const Row &row) { return std::tie(row.gap_um, row.above, row.below, row.above_2, row.below_2); }

        std::optional<double> share(const Row &row, Cover cover)
        {
            switch (cover)
            {
            case Cover::ABOVE: return row.above;
            case Cover::BELOW: return row.below;
            case Cover::ABOVE_2: return row.above_2;
            default: return row.below_2;
            }
        }

        std::string gap_name(double gap_um) { return gap_um == CapacitanceTable::kNone ? "none" : std::format("{:g} um", gap_um); }

        // A row, by what its surroundings are.
        std::string describe(const Row &row)
        {
            std::string text = std::format("gap {}, above {:g}, below {:g}", gap_name(row.gap_um), row.above, row.below);
            if (row.above_2)
                text += std::format(", above_2 {:g}", *row.above_2);
            if (row.below_2)
                text += std::format(", below_2 {:g}", *row.below_2);
            return text;
        }

        // The different values of a column, rising.
        std::vector<double> values(const CapacitanceTable &table, Cover cover)
        {
            std::vector<double> all;
            for (const Row &row : table.rows)
                if (const std::optional<double> value = share(row, cover))
                    all.push_back(*value);
            std::ranges::sort(all);
            all.erase(std::ranges::unique(all).begin(), all.end());
            return all;
        }
        std::vector<double> gaps(const CapacitanceTable &table)
        {
            std::vector<double> all;
            for (const Row &row : table.rows)
                all.push_back(row.gap_um);
            std::ranges::sort(all);
            all.erase(std::ranges::unique(all).begin(), all.end());
            return all;
        }

        // What one row can say by itself.
        std::optional<std::string> wrong(const Row &row, const CapacitanceTable &table)
        {
            if (!(row.gap_um > 0.0))
                return std::format("a gap must be above 0 or none, not {:g}", row.gap_um);
            for (std::size_t i = 0; i < kCovers; ++i)
            {
                const Cover cover{std::uint8_t(i)};
                const std::optional<double> value = share(row, cover);
                if (value && !(*value >= 0.0 && *value <= 1.0))
                    return std::format("{} is a share from 0 to 1, not {:g}", name(cover), *value);
                if (i < 2 || !has(table, cover))
                    continue;
                const bool hidden = *share(row, Cover(i - 2)) == 1.0;
                if (hidden && value)
                    return std::format("{} must be - where {} is 1, as solid metal hides what is beyond it", name(cover), name(Cover(i - 2)));
                if (!hidden && !value)
                    return std::format("{} needs a number, as {} isn't 1", name(cover), name(Cover(i - 2)));
            }
            for (std::size_t i = 0; i < kParts.size(); ++i)
                if (const double value = row.femtofarads.*kParts[i]; !std::isfinite(value) || value < 0.0)
                    return std::format("{} must be a number of 0 or more, not {:g}", kColumns[5 + i], value);
            const auto nothing_to = [](std::string_view part, double value, std::string_view where) {
                return std::format("{} must be 0 where {}, not {:g}: there is nothing for it to go to", part, where, value);
            };
            if (row.gap_um == CapacitanceTable::kNone && row.femtofarads.beside != 0.0)
                return nothing_to("beside", row.femtofarads.beside, "the gap is none");
            if (row.above == 0.0 && row.femtofarads.over != 0.0)
                return nothing_to("over", row.femtofarads.over, "above is 0");
            if (row.below == 0.0 && row.femtofarads.under != 0.0)
                return nothing_to("under", row.femtofarads.under, "below is 0");
            if (const auto possible = check_wire_capacitance(row.femtofarads.total()); !possible)
                return "the capacitance " + possible.error();
            return std::nullopt;
        }

        // Every row there should be, in order: `each` is called with its
        // surroundings.
        void for_each_combination(const CapacitanceTable &table, auto each)
        {
            const std::vector<double> above = values(table, Cover::ABOVE), below = values(table, Cover::BELOW);
            const auto beyond = [&](Cover cover) {
                std::vector<std::optional<double>> all;
                for (const double value : values(table, cover))
                    all.push_back(value);
                return all;
            };
            const std::vector<std::optional<double>> above_2 = beyond(Cover::ABOVE_2), below_2 = beyond(Cover::BELOW_2), hidden{std::nullopt};
            for (const double gap : gaps(table))
                for (const double a : above)
                    for (const double b : below)
                        for (const std::optional<double> &a2 : a == 1.0 || above_2.empty() ? hidden : above_2)
                            for (const std::optional<double> &b2 : b == 1.0 || below_2.empty() ? hidden : below_2)
                                each(Row{.gap_um = gap, .above = a, .below = b, .above_2 = a2, .below_2 = b2});
        }

        std::vector<std::string_view> words(std::string_view line)
        {
            constexpr std::string_view kSpace = " \t\r\v\f";
            std::vector<std::string_view> words;
            for (std::size_t at = line.find_first_not_of(kSpace); at != line.npos; at = line.find_first_not_of(kSpace, at))
            {
                const std::size_t end = std::min(line.find_first_of(kSpace, at), line.size());
                words.push_back(line.substr(at, end - at));
                at = end;
            }
            return words;
        }

        std::optional<double> number(std::string_view word)
        {
            double value = 0.0;
            const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value);
            if (error != std::errc{} || end != word.data() + word.size() || !std::isfinite(value))
                return std::nullopt;
            return value;
        }

        // The columns of the first line, as indices into kColumns.
        std::expected<std::vector<std::size_t>, std::string> read_header(const std::vector<std::string_view> &names)
        {
            std::vector<std::size_t> columns;
            for (const std::string_view name : names)
            {
                const std::size_t column = std::size_t(std::ranges::find(kColumns, name) - kColumns.begin());
                if (column == kColumns.size())
                    return std::unexpected(std::format("the table starts with the names of its columns, and {} isn't one: they are gap, above, below, "
                                                       "ground, beside, over and under, and above_2 and below_2 if they are needed",
                                                       name));
                if (std::ranges::contains(columns, column))
                    return std::unexpected(std::format("the table has two columns {}", name));
                columns.push_back(column);
            }
            for (std::size_t i = 0; i < kColumns.size(); ++i)
                if (kColumns[i] != "above_2" && kColumns[i] != "below_2" && !std::ranges::contains(columns, i))
                    return std::unexpected(std::format("the table has no column {}", kColumns[i]));
            return columns;
        }
    }

    std::expected<void, std::string> check_wire_capacitance(double femtofarads)
    {
        if (femtofarads < 0.001 || femtofarads > 10.0)
            return std::unexpected(std::format("is {:g} fF per micron in all, where wires have about 0.05 to 0.5: check the unit", femtofarads));
        return {};
    }

    std::string_view name(Cover cover) { return kColumns[1 + std::size_t(cover)]; }

    bool has(const CapacitanceTable &table, Cover cover)
    {
        return std::ranges::any_of(table.rows, [&](const Row &row) { return share(row, cover).has_value(); });
    }

    bool varies(const CapacitanceTable &table, Cover cover)
    {
        return std::ranges::any_of(table.rows, [&](const Row &row) { return share(row, cover).value_or(0.0) > 0.0; });
    }

    double smallest_gap(const CapacitanceTable &table)
    {
        return std::ranges::min(table.rows, {}, &Row::gap_um).gap_um;
    }

    std::expected<CapacitanceTable, std::string> checked(CapacitanceTable table)
    {
        if (table.rows.empty())
            return std::unexpected("its table has no rows");
        for (const Row &row : table.rows)
            if (const auto error = wrong(row, table))
                return std::unexpected(std::format("in its table's row for {}: {}", describe(row), *error));
        std::ranges::sort(table.rows, {}, key);
        if (const auto twice = std::ranges::adjacent_find(table.rows, {}, key); twice != table.rows.end())
            return std::unexpected(std::format("its table has two rows for {}", describe(*twice)));

        const std::vector<double> all_gaps = gaps(table);
        if (all_gaps.back() != CapacitanceTable::kNone)
            return std::unexpected("its table has no rows for a gap of none, a wire with nothing beside it");
        if (all_gaps.size() == 1)
            return std::unexpected("its table has no rows for a wire with others beside it, only for a gap of none");
        for (std::size_t i = 0; i < kCovers; ++i)
        {
            const std::vector<double> shares = values(table, Cover(i));
            if (shares.empty() || (shares.size() == 1 && shares.front() == 0.0))
                continue;
            for (const double end : {0.0, 1.0})
                if (!std::ranges::contains(shares, end))
                    return std::unexpected(std::format("its table has rows for {} {:g}, but none for {:g}: it needs 0 and 1, and those between, or 0 alone if "
                                                       "there is no such layer",
                                                       name(Cover(i)), shares.front(), end));
        }
        std::optional<std::string> missing;
        for_each_combination(table, [&](const Row &wanted) {
            if (!missing && !std::ranges::binary_search(table.rows, key(wanted), {}, key))
                missing = describe(wanted);
        });
        if (missing)
            return std::unexpected(std::format("its table has no row for {}, though it has each of these with others", *missing));
        return table;
    }

    std::expected<CapacitanceTable, std::string> parse_table(std::string_view text, double um, double femtofarads)
    {
        CapacitanceTable table;
        std::vector<std::size_t> columns;
        for (std::size_t start = 0; start <= text.size();)
        {
            const std::size_t end = std::min(text.find('\n', start), text.size());
            const std::vector<std::string_view> line = words(text.substr(start, end - start));
            start = end + 1;
            if (line.empty())
                continue;
            if (columns.empty())
            {
                auto header = read_header(line);
                if (!header)
                    return std::unexpected(header.error());
                columns = std::move(*header);
                continue;
            }
            const std::size_t count = table.rows.size() + 1;
            if (line.size() != columns.size())
                return std::unexpected(std::format("row {} of the table has {} value{} for {} columns", count, line.size(), line.size() == 1 ? "" : "s", columns.size()));
            Row row;
            for (std::size_t i = 0; i < line.size(); ++i)
            {
                const std::string_view column = kColumns[columns[i]];
                const bool gap = column == "gap", beyond = column == "above_2" || column == "below_2";
                const std::optional<double> value = number(line[i]);
                if (!value && !(gap && line[i] == "none") && !(beyond && line[i] == "-"))
                    return std::unexpected(std::format("row {} of the table: {} is a number{}, not {}", count, column, gap ? " or none" : beyond ? " or -" : "", line[i]));
                switch (columns[i])
                {
                case 0: row.gap_um = value ? *value * um : CapacitanceTable::kNone; break;
                case 1: row.above = *value; break;
                case 2: row.below = *value; break;
                case 3: row.above_2 = value; break;
                case 4: row.below_2 = value; break;
                default: row.femtofarads.*kParts[columns[i] - 5] = *value * femtofarads; break;
                }
            }
            table.rows.push_back(row);
        }
        if (columns.empty())
            return std::unexpected("the table is empty");
        return table;
    }

    std::string to_text(const CapacitanceTable &table, std::string_view indent)
    {
        std::vector<std::vector<std::string>> lines(1);
        std::vector<std::size_t> columns;
        for (std::size_t i = 0; i < kColumns.size(); ++i)
            if ((i != 3 || has(table, Cover::ABOVE_2)) && (i != 4 || has(table, Cover::BELOW_2)))
            {
                columns.push_back(i);
                lines[0].emplace_back(kColumns[i]);
            }
        for (const Row &row : table.rows)
        {
            std::vector<std::string> &line = lines.emplace_back();
            for (const std::size_t column : columns)
                if (column == 0)
                    line.push_back(row.gap_um == CapacitanceTable::kNone ? "none" : std::format("{}", row.gap_um));
                else if (column < 5)
                {
                    const std::optional<double> value = share(row, Cover(column - 1));
                    line.push_back(value ? std::format("{}", *value) : "-");
                }
                else
                    line.push_back(std::format("{}", row.femtofarads.*kParts[column - 5]));
        }
        std::string text;
        for (const std::vector<std::string> &line : lines)
        {
            text += indent;
            for (std::size_t i = 0; i < line.size(); ++i)
            {
                std::size_t width = 0;
                for (const std::vector<std::string> &other : lines)
                    width = std::max(width, other[i].size());
                text += i + 1 == line.size() ? line[i] : std::format("{:<{}}  ", line[i], width);
            }
            text += '\n';
        }
        return text;
    }

    AveragedTable::AveragedTable(const CapacitanceTable &table, double width_um, double pitch_um)
    {
        std::array<std::vector<double>, kCovers> shares;
        for (std::size_t i = 0; i < kCovers; ++i)
        {
            shares[i] = values(table, Cover(i));
            if (shares[i].empty())
                shares[i] = {0.0};
            Column &column = covers_[i];
            column.count = std::uint32_t(shares[i].size());
            combinations_ *= column.count;
            for (int step = 0; step <= kSteps && column.count > 1; ++step)
            {
                const double share = double(step) / kSteps;
                const std::size_t high = std::clamp<std::size_t>(std::size_t(std::ranges::upper_bound(shares[i], share) - shares[i].begin()), 1, column.count - 1);
                const double low_share = shares[i][high - 1];
                column.places[std::size_t(step)] = {.low = std::uint32_t(high - 1), .high = (share - low_share) / (shares[i][high] - low_share)};
            }
        }

        const std::vector<double> all_gaps = gaps(table);
        const bool has_above_2 = has(table, Cover::ABOVE_2), has_below_2 = has(table, Cover::BELOW_2);
        averages_.resize((kSteps + 1) * combinations_);
        std::size_t combination = 0;
        for (const double above : shares[0])
            for (const double below : shares[1])
                for (const double above_2 : shares[2])
                    for (const double below_2 : shares[3])
                    {
                        const auto at_gap = [&](double gap) {
                            const Row wanted{.gap_um = gap,
                                             .above = above,
                                             .below = below,
                                             .above_2 = has_above_2 && above < 1.0 ? std::optional(above_2) : std::nullopt,
                                             .below_2 = has_below_2 && below < 1.0 ? std::optional(below_2) : std::nullopt};
                            return std::ranges::lower_bound(table.rows, key(wanted), {}, key)->femtofarads;
                        };
                        // With the nearest wire on track 1 to kTracks, then
                        // with none: in a straight line against 1 / gap.
                        std::array<Capacitance, kTracks + 1> tracks;
                        for (int track = 1; track <= kTracks; ++track)
                        {
                            const double gap = std::max(track * pitch_um - width_um, all_gaps.front());
                            const std::size_t high =
                                std::min(std::size_t(std::ranges::upper_bound(all_gaps, gap) - all_gaps.begin()), all_gaps.size() - 1);
                            const double weight = (1.0 / all_gaps[high - 1] - 1.0 / gap) / (1.0 / all_gaps[high - 1] - 1.0 / all_gaps[high]);
                            const Capacitance near = at_gap(all_gaps[high - 1]), far = at_gap(all_gaps[high]);
                            for (const auto part : kParts)
                                tracks[std::size_t(track - 1)].*part = near.*part * (1.0 - weight) + far.*part * weight;
                        }
                        tracks[kTracks] = at_gap(CapacitanceTable::kNone);
                        for (int step = 0; step <= kSteps; ++step)
                        {
                            const double used = double(step) / kSteps;
                            Capacitance &average = averages_[std::size_t(step) * combinations_ + combination];
                            double none_yet = 1.0;
                            for (int track = 0; track <= kTracks; ++track)
                            {
                                const double chance = track == kTracks ? none_yet : none_yet * used;
                                none_yet -= chance;
                                for (const auto part : kParts)
                                    average.*part += chance * tracks[std::size_t(track)].*part;
                            }
                        }
                        ++combination;
                    }
    }

    Capacitance AveragedTable::at(const Shares &shares) const
    {
        const Capacitance *averages = &averages_[std::size_t(shares.beside) * combinations_];
        Capacitance sum;
        for (unsigned corner = 0; corner < 1u << kCovers; ++corner)
        {
            double weight = 1.0;
            std::size_t at = 0;
            for (std::size_t i = 0; i < kCovers && weight > 0.0; ++i)
            {
                const Place &place = covers_[i].places[std::size_t(shares.covers[i])];
                const bool high = corner >> i & 1u;
                weight *= high ? place.high : 1.0 - place.high;
                at = at * covers_[i].count + place.low + high;
            }
            if (weight > 0.0)
                for (const auto part : kParts)
                    sum.*part += weight * averages[at].*part;
        }
        return sum;
    }
}
