// Shared by the just plug-ins: edit justAudio/shared/src/core/SourceProfile.h, then run python3 shared/sync.py.
#pragma once

#include <cstdint>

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

/** The source's accent colour (0xAARRGGBB), matching justStem's stems where they overlap. */
constexpr std::uint32_t profileColour (SourceProfile p)
{
    switch (p)
    {
    case SourceProfile::Auto:
        return 0xffa8cbf2; // ice sky (the accent)
    case SourceProfile::Vocal:
        return 0xffd98aa8; // rose (justStem Vocals)
    case SourceProfile::Drums:
        return 0xffd9a07a; // copper (justStem Drums)
    case SourceProfile::Bass:
        return 0xffd8c47c; // warm gold (justStem Bass)
    case SourceProfile::Bus:
        return 0xff86b6d9; // sky blue (justStem Mix)
    case SourceProfile::Guitar:
        return 0xffa6c98a; // sage
    case SourceProfile::Keys:
        return 0xffb59ad9; // lavender
    case SourceProfile::Synth:
        return 0xff7fd1c6; // teal
    case SourceProfile::Strings:
        return 0xffd9b38a; // tan
    case SourceProfile::Horns:
        return 0xffe0c070; // brass
    case SourceProfile::Organ:
        return 0xffc98ab5; // plum
    case SourceProfile::Pad:
        return 0xff8aa6d9; // periwinkle
    case SourceProfile::Woodwinds:
        return 0xffc9c98a; // reed
    }
    return 0xff9a9ca1; // Palette dim
}
} // namespace justeq
