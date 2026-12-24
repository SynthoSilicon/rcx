#pragma once
// What a file that a model was made from is known by, for the model's header.

#include <expected>
#include <string>
#include <string_view>

namespace rcx
{
    struct SourceFile
    {
        /// @brief When it was last changed, as 2026-12-24 14:05, in local time.
        std::string changed;
        /// @brief Its SHA-256 checksum in hex.
        std::string sha256;
        /// @brief The program that a SPEF file says wrote it, and its version.
        /// Empty if it doesn't.
        std::string program;
    };
    std::expected<SourceFile, std::string> source_file(const std::string &path);

    /// @brief The SHA-256 checksum of a text, in hex.
    std::string sha256(std::string_view text);
}
