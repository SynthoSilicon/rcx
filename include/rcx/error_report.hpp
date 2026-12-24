#pragma once
// Error figures alone, to take away from where a process's data has to stay.
// These texts have no R or C, no value of a model, no size in microns and no
// name of a layer, design, net, corner or file: layers, corners and designs have
// numbers, and lengths are in tracks.

#include "rcx/read_test_layout.hpp"
#include "rcx/route_factors.hpp"

#include <string>

namespace rcx
{
    /// @brief How far the estimates of finished designs are from what was
    /// extracted, with route factors and without, by length and by layer.
    std::string error_report(const RouteFit &fit);

    /// @brief How far a test layout's checks are off, at each corner. Those
    /// beyond `limit`, a share, have a mark.
    std::string error_report(const TestLayoutModel &made, double limit);

    /// @brief The same for a user who may see it all: with the layers' names, and
    /// the worst corner alone.
    std::string check_table(const TestLayoutModel &made, double limit);
}
