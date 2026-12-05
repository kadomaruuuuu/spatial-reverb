#pragma once

// A temporary folder of one test, removed again at the end.
//
// ctest runs several tests at once (CMakePresets.json), each in a process of
// its own. A fixed name, or a name from juce::File::getNonexistentChildFile
// (which only looks whether the name is free and makes nothing), can then be
// given to two tests at the same time, and the test that ends first removes
// the other's files. Here the parent folder gets a random name and is made in
// one step: std::filesystem::create_directory makes nothing and reports no
// error when the name is taken, and another name is tried. `folder` is a name
// inside it that is not made yet, as a name from getNonexistentChildFile was.

#include <juce_core/juce_core.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <system_error>

namespace spatial::test
{

struct TemporaryFolder
{
    explicit TemporaryFolder (const char* name)
        : parent (makeParent (name)), folder (parent.getChildFile (name))
    {
    }

    ~TemporaryFolder() { parent.deleteRecursively(); }

    TemporaryFolder (const TemporaryFolder&) = delete;
    TemporaryFolder& operator= (const TemporaryFolder&) = delete;

    juce::File parent;
    juce::File folder;

private:
    static juce::File makeParent (const char* name)
    {
        const auto temporary = juce::File::getSpecialLocation (juce::File::tempDirectory);
        for (;;)
        {
            const auto candidate = temporary.getChildFile (juce::String (name) + "-" + juce::Uuid().toString());
            const auto* utf8 = reinterpret_cast<const char8_t*> (candidate.getFullPathName().toRawUTF8());
            std::error_code error;
            if (std::filesystem::create_directory (std::filesystem::path (std::u8string (utf8)), error))
                return candidate;
            REQUIRE_FALSE (error);
        }
    }
};

} // namespace spatial::test
