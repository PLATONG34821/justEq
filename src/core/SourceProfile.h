// Shared by the just plug-ins: edit justAudio/shared/src/core/SourceProfile.h, then run python3 shared/sync.py.
#pragma once

namespace justeq
{
/** The kind of source a track holds. Saved in sessions as its number, so values are append-only and mean the
    same in every just plug-in; each plug-in's model detects a leading subset of them (its kNumProfiles). */
enum class SourceProfile : int
{
    Auto = 0,
    Vocal = 1,
    Drums = 2,
    Bass = 3,
    Bus = 4,
    Guitar = 5,
    Keys = 6,  // piano, mallets
    Synth = 7, // synth leads
    Strings = 8,
    Horns = 9, // brass
    Organ = 10,
    Pad = 11,      // synth pads
    Woodwinds = 12 // sax, flute, clarinet
};

inline const char* profileName (SourceProfile p)
{
    switch (p)
    {
    case SourceProfile::Auto:
        return "Auto";
    case SourceProfile::Vocal:
        return "Vocal";
    case SourceProfile::Drums:
        return "Drums";
    case SourceProfile::Bass:
        return "Bass";
    case SourceProfile::Bus:
        return "Bus";
    case SourceProfile::Guitar:
        return "Guitar";
    case SourceProfile::Keys:
        return "Keys";
    case SourceProfile::Synth:
        return "Synth";
    case SourceProfile::Strings:
        return "Strings";
    case SourceProfile::Horns:
        return "Horns";
    case SourceProfile::Organ:
        return "Organ";
    case SourceProfile::Pad:
        return "Pad";
    case SourceProfile::Woodwinds:
        return "Woodwinds";
    }
    return "Auto";
}
} // namespace justeq
