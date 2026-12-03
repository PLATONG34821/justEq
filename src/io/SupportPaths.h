// Shared by the just plug-ins: edit justAudio/shared/src/io/SupportPaths.h, then run python3 shared/sync.py.
#pragma once

#include <juce_core/juce_core.h>

#include <cstring>

namespace justeq
{
/** Keeps the plug-in's shared library mapped in the host process when a detached/abandoned background
    task outlives the last processor instance, so dlclose / FreeLibrary can't unmap code still running. */
void pinPluginBinary() noexcept;

/** Where justEq keeps its files. */
namespace paths
{
/** JUSTEQ_DATA_DIR (for tests and screenshots): keep everything in that folder instead, so a run
        doesn't touch the user's files or caches. Empty in normal use. */
inline juce::File dataOverride()
{
    const auto v = juce::SystemStats::getEnvironmentVariable ("JUSTEQ_DATA_DIR", {});
    return v.isNotEmpty() && juce::File::isAbsolutePath (v) ? juce::File (v) : juce::File();
}

/** True when automatic update checks are disabled via JUSTEQ_NO_UPDATE_CHECK or JUSTEQ_DATA_DIR. */
inline bool updateCheckDisabled()
{
    if (dataOverride() != juce::File()) return true;
    const auto v = juce::SystemStats::getEnvironmentVariable ("JUSTEQ_NO_UPDATE_CHECK", {}).trim();
    return v.isNotEmpty() && v != "0";
}

/** User presets retain their shipped location, or use <JUSTEQ_DATA_DIR>/presets for isolated runs. */
inline juce::File presets()
{
    if (const auto o = dataOverride(); o != juce::File()) return o.getChildFile ("presets");
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Audio/Presets/justEq");
}

/** The app's data folder, created on demand:
          macOS    ~/Library/Application Support/justEq
          Windows  %APPDATA%\justEq
          Linux    ~/.config/justEq
        or <JUSTEQ_DATA_DIR>/support. */
inline juce::File supportRoot()
{
    if (const auto o = dataOverride(); o != juce::File())
    {
        const auto dir = o.getChildFile ("support");
        if (!dir.isDirectory()) (void) dir.createDirectory();
        return dir;
    }
    auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
#if JUCE_MAC
    dir = dir.getChildFile ("Application Support");
#endif
    dir = dir.getChildFile ("justEq");
    if (!dir.isDirectory()) (void) dir.createDirectory();
    return dir;
}

/** A sub-folder of supportRoot(), created on demand. */
inline juce::File support (const char* name)
{
    const auto root = supportRoot();
    if (name == nullptr || name[0] == '\0')
    {
        jassertfalse;
        return root;
    }
    const juce::String segment (name);
    if (segment == "." || segment == ".." || segment.containsAnyOf ("/\\:"))
    {
        jassertfalse;
        return root;
    }
    auto dir = root.getChildFile (segment);
    if (!dir.isAChildOf (root)) return root;
    if (!dir.isDirectory()) (void) dir.createDirectory();
    return dir;
}
} // namespace paths
} // namespace justeq
