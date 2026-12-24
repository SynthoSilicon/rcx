// What a model's header says of the files it's from.

#include "../../src/source_file.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

using namespace rcx;

// The examples of FIPS 180-4, and texts that end near a block's.
TEST(SourceFile, Sha256)
{
    EXPECT_EQ(sha256(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(sha256("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    EXPECT_EQ(sha256(std::string(1000000, 'a')), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    EXPECT_EQ(sha256(std::string(55, 'a')), "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
    EXPECT_EQ(sha256(std::string(64, 'a')), "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
}

TEST(SourceFile, OfAFile)
{
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / ("rcx_source_file_" + std::to_string(getpid()));
    std::filesystem::create_directories(directory);
    const std::string path = directory / "a.spef";
    // Larger than the parts it's read in.
    const std::string text = "*SPEF \"IEEE 1481-1998\"\n*PROGRAM \"An extractor\"\n*VERSION \"2.1\"\n" + std::string(3 << 20, 'x');
    std::ofstream(path) << text;
    const auto found = source_file(path);
    ASSERT_TRUE(found.has_value()) << found.error();
    EXPECT_EQ(found->sha256, sha256(text));
    EXPECT_EQ(found->program, "An extractor 2.1");
    ASSERT_EQ(found->changed.size(), 16u) << found->changed;
    EXPECT_TRUE(found->changed.starts_with("20")) << found->changed;

    std::ofstream(path) << "*PROGRAM \"\n";
    EXPECT_EQ(source_file(path)->program, "");
    std::ofstream(path) << "*VERSION \"3\"\n";
    EXPECT_EQ(source_file(path)->program, "");
    std::ofstream(path) << "";
    EXPECT_EQ(source_file(path)->sha256, sha256(""));

    EXPECT_EQ(source_file(directory / "none").error(), "can't read " + (directory / "none").string() + ": No such file or directory");
    EXPECT_EQ(source_file(directory).error(), "can't read " + directory.string() + ": Is a directory");
    std::filesystem::remove_all(directory);
}
