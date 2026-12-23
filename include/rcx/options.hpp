#pragma once
// What rcx_estimate takes: which layers wires go on, and where the result goes.

#include <string>
#include <vector>

namespace rcx
{
    struct Options
    {
        /// @brief The RcCorner to write to, by name, made if there is none.
        /// Empty: the only one, or a new one called "rcx".
        std::string corner;
        /// @brief The lowest and highest routing layers to put wires on.
        /// Empty: the second, and the third from the top (the top two are
        /// taken to be for power), or the top one of four or fewer.
        std::string min_layer, max_layer;
        /// @brief Wires go on pairs of layers, one for each direction. A
        /// branch of the tree this long (microns) or longer goes on the next
        /// pair up: the second from the first length on, the third from the
        /// second, and so on. Rising.
        std::vector<double> pair_lengths_um = {15.0, 120.0};
        /// @brief A wire is split into resistors no longer than this
        /// (microns, 1 or more), with its capacitance spread between them.
        double max_segment_um = 50.0;
        /// @brief The model that R and C come from, by name; the LEF if empty.
        std::string model;
        /// @brief The model's corner. Empty: the one called as the RcCorner
        /// written to, or the only one.
        std::string model_corner;
        /// @brief Replace networks that something else made (such as SPEF),
        /// which are left alone otherwise.
        bool replace = false;

        friend bool operator==(const Options &, const Options &) = default;
    };
}
