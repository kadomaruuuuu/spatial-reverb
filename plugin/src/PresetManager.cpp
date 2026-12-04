#include "PresetManager.h"

#include <FactoryPresetData.h>

#include <algorithm>

namespace spatial::plugin
{

namespace
{
juce::String utf8 (const char* text)
{
    return juce::String::fromUTF8 (text);
}

// Presets larger than this are not space presets (a preset is about 3 KB).
constexpr juce::int64 maxPresetFileBytes = 1024 * 1024;

std::vector<SpacePreset> readFactoryPresets()
{
    // In the order of their file names (01-... to 09-...).
    std::vector<std::pair<juce::String, int>> files;
    for (auto index = 0; index < FactoryPresetData::namedResourceListSize; ++index)
        files.emplace_back (juce::String (FactoryPresetData::originalFilenames[index]), index);
    std::sort (files.begin(), files.end());

    std::vector<SpacePreset> presets;
    for (const auto& [fileName, index] : files)
    {
        auto size = 0;
        const auto* data = FactoryPresetData::getNamedResource (FactoryPresetData::namedResourceList[index], size);
        const auto read = readPresetJson (juce::String::fromUTF8 (data, size));
        // The factory presets are tested (PresetTests.cpp).
        jassert (read.preset.has_value());
        if (read.preset)
            presets.push_back (*read.preset);
    }
    return presets;
}
} // namespace

juce::File PresetManager::defaultUserDirectory()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpatialReverb").getChildFile ("presets");
}

PresetManager::PresetManager (juce::File userDirectory)
    : userFolder (std::move (userDirectory))
{
}

const std::vector<SpacePreset>& PresetManager::factoryPresets()
{
    static const auto presets = readFactoryPresets();
    return presets;
}

std::vector<PresetManager::UserPreset> PresetManager::userPresets() const
{
    std::vector<UserPreset> presets;
    if (! userFolder.isDirectory())
        return presets;
    for (const auto& file : userFolder.findChildFiles (juce::File::findFiles, false, "*.json"))
        if (auto read = PresetManager::read (file); read.preset)
            presets.push_back ({ std::move (*read.preset), file });
    std::sort (presets.begin(), presets.end(), [] (const UserPreset& a, const UserPreset& b) {
        return a.preset.name.compareNatural (b.preset.name) < 0;
    });
    return presets;
}

juce::File PresetManager::fileFor (const juce::String& name) const
{
    // No control characters, no hidden files, not too long for the file
    // system (a Japanese character is three bytes in UTF-8).
    juce::String printable;
    for (const auto character : juce::File::createLegalFileName (name))
        if (character >= 0x20 && character != 0x7f)
            printable += character;
    auto fileName = printable.trim().trimCharactersAtStart (". ").substring (0, maxFileNameLength).trim();
    if (fileName.isEmpty())
        fileName = "preset";
    return userFolder.getChildFile (fileName + ".json");
}

juce::String PresetManager::save (const SpacePreset& preset) const
{
    if (preset.name.trim().isEmpty())
        return utf8 ("名前がありません");
    if (! userFolder.isDirectory())
    {
        if (const auto made = userFolder.createDirectory(); made.failed())
            return utf8 ("ユーザーのプリセットのフォルダを作れません（") + userFolder.getFullPathName() + utf8 ("）: ") + made.getErrorMessage();
    }
    const auto file = fileFor (preset.name);
    if (! file.replaceWithText (writePresetJson (preset)))
        return utf8 ("プリセットを書けません（") + file.getFullPathName() + utf8 ("）");
    return {};
}

juce::String PresetManager::remove (const juce::File& file) const
{
    if (file.getParentDirectory() != userFolder || ! file.existsAsFile())
        return utf8 ("そのプリセットはありません");
    if (! file.deleteFile())
        return utf8 ("プリセットを削除できません（") + file.getFullPathName() + utf8 ("）");
    return {};
}

juce::String PresetManager::exportTo (const juce::File& file, const SpacePreset& preset)
{
    if (! file.replaceWithText (writePresetJson (preset)))
        return utf8 ("ファイルを書けません（") + file.getFullPathName() + utf8 ("）");
    return {};
}

PresetReadResult PresetManager::read (const juce::File& file)
{
    if (! file.existsAsFile())
        return { std::nullopt, utf8 ("ファイルがありません（") + file.getFullPathName() + utf8 ("）") };
    if (file.getSize() > maxPresetFileBytes)
        return { std::nullopt, utf8 ("ファイルが大きすぎます（空間プリセットではありません）") };
    return readPresetJson (file.loadFileAsString());
}

} // namespace spatial::plugin
