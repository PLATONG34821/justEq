// Shared by the just plug-ins: edit justAudio/shared/src/plugin/PresetSelection.h, then run python3 shared/sync.py.
#pragma once
#include <juce_core/juce_core.h>

namespace justeq
{
struct PresetSelection
{
    int program = 0;             // -1 for a user preset
    juce::String name{ "Init" }; // guarded by the processor's stateLock

    template <typename CreateXml>
    bool save (const juce::File& file, const juce::CriticalSection& stateLock, CreateXml createStateXml)
    {
        // JUCE's Linux file replacement fallback can remove an empty destination directory.
        if (file.isDirectory()) return false;
        if (!file.getParentDirectory().createDirectory()) return false;
        // The snapshot must contain the new name. Don't hold the state lock during serialization or I/O.
        juce::String previousName;
        const int previousProgram = program;
        {
            const juce::ScopedLock sl (stateLock);
            previousName = name;
            name = file.getFileNameWithoutExtension();
        }
        program = -1;
        if (createStateXml()->writeTo (file)) return true;

        program = previousProgram;
        const juce::ScopedLock sl (stateLock);
        name = previousName;
        return false;
    }
};
} // namespace justeq
