#pragma once

#include "../../core/AiEngine.h"

#include "ThemeButtons.h"

/** justEq's colours (per band too), icons, buttons and LookAndFeel, on top of the shared just look (ThemeCore.h). */
namespace justeq::ui
{
struct Palette : BasePalette
{
    static inline const juce::Colour dynGlow{ 0xff7cc4fa }, collision{ 0xffe97b62 }, scLine{ 0xffd98aa8 };

    /** Per-source colours, the same in every just plug-in (CONVENTIONS.md). */
    static juce::Colour forProfile (SourceProfile p);

    /** Harmonious muted studio-glass colour for each EQ band index (0..11). */
    static juce::Colour forBand (int index);
};

namespace icons
{
const juce::Path& scales();     // Auto-Gain
const juce::Path& headphones(); // Band Solo
} // namespace icons

} // namespace justeq::ui
