#pragma once

#include "ThemeButtons.h"

/** justEq's colours (per band too) and icons, on top of the shared just look (ThemeCore.h). */
namespace justeq::ui
{
struct Palette : BasePalette
{
    static inline const juce::Colour collision{ 0xffe97b62 }, scLine{ 0xffd98aa8 };

    /** Harmonious muted studio-glass colour for each EQ band index (0..11). */
    static juce::Colour forBand (int index);
};

namespace icons
{
const juce::Path& scales();     // Auto-Gain
const juce::Path& headphones(); // Band Solo
} // namespace icons
} // namespace justeq::ui
