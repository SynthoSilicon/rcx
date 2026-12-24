#pragma once
// A model from what an extractor found in a test layout, and how far its tables
// are from the wires that check them.

#include "rcx/model.hpp"
#include "rcx/test_layout.hpp"

#include <le/extension.hpp>

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

namespace rcx
{
    /// @brief What an extractor found for a wire or chain.
    struct Extracted
    {
        double ohms = 0.0; // from one pin to the other
        /// @brief `beside`, `over` and `under` to the nets that are drawn there,
        /// and the rest to ground.
        Capacitance femtofarads = {};
    };
    /// @brief By index of the list's wires and chains.
    struct ExtractedLayout
    {
        std::vector<Extracted> wires, chains;
    };
    /// @brief Finds a test layout's measured nets in its SPEF. It's an error if
    /// one isn't there, has no resistance from pin to pin, or is reduced.
    std::expected<ExtractedLayout, std::string> read_extracted(const TestList &list, const std::string &spef_path);

    /// @brief How far a value that a model gives is from what the extractor
    /// found, as a share of that.
    struct CheckError
    {
        std::string corner;
        std::string layer;
        /// @brief TestWire::check, with what was varied if it's checked more
        /// than once: `beside_width x3`. `resistance` is for the wires that the
        /// tables are made from, by the one whose resistance is furthest from
        /// their average.
        std::string check;
        double error = 0.0;
    };

    /// @brief Capacitances to a part of a wire's surroundings that came out below
    /// 0, by a little, and are 0 in the model: an extractor's own error, not that
    /// of rounding.
    struct BelowZero
    {
        std::size_t count = 0;
        double most = 0.0; // as a share of the wire's whole capacitance
    };

    /// @brief The layers and vias that the measured wires and chains give, for
    /// a corner or a model.
    struct ExtractedValues
    {
        std::vector<ModelLayer> layers;
        std::vector<ModelVia> vias;
        std::vector<CheckError> errors;
        BelowZero below_zero;
        /// @brief Wires of another width than their layer's, which a model has
        /// no place for.
        std::size_t unused_wires = 0;
    };
    std::expected<ExtractedValues, std::string> values_of(const TestList &list, const ExtractedLayout &extracted, const std::string &corner = {});

    /// @brief One extraction of a test layout.
    struct Extraction
    {
        std::string corner; // may be empty if it's the only one
        std::string spef_path;
    };
    struct TestLayoutModel
    {
        Model model;
        std::vector<CheckError> errors; // at every corner
        BelowZero below_zero;
        std::size_t wires = 0, chains = 0, unused_wires = 0;
    };
    /// @brief A model from a test layout's list and the SPEF of each corner. The
    /// first corner's values are the model's, and the others have their own.
    std::expected<TestLayoutModel, std::string> read_test_layout(const std::string &name, const std::string &list_path,
                                                                 const std::vector<Extraction> &extractions);
}
