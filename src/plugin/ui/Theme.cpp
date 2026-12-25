#include "Theme.h"

#include "ParameterWidgets.h"

namespace justeq::ui
{
const ButtonMetrics buttonMetrics;
const KnobMetrics knobMetrics{
    .valueText = 13.5f, .labelHeight = 15, .valueHeight = 20, .ringTop = 18.0f, .discInset = 8.0f
};

juce::Colour Palette::forBand (int index)
{
    static const juce::Colour colors[12]{
        juce::Colour (0xffa8cbf2), // 1: ice sky
        juce::Colour (0xffd98aa8), // 2: rose
        juce::Colour (0xffd8c47c), // 3: warm gold
        juce::Colour (0xff7fd1c6), // 4: teal
        juce::Colour (0xffd9a07a), // 5: copper
        juce::Colour (0xffb59ad9), // 6: lavender
        juce::Colour (0xffa6c98a), // 7: sage
        juce::Colour (0xffe0b284), // 8: amber sand
        juce::Colour (0xff8ab4e8), // 9: steel blue
        juce::Colour (0xffe39696), // 10: coral
        juce::Colour (0xff9ad6b0), // 11: mint
        juce::Colour (0xffc9b2e0), // 12: lilac
    };
    return colors[juce::negativeAwareModulo (index, 12)];
}

namespace icons
{
// Phosphor Icons (MIT, 256x256 Light weight)
const juce::Path& scales()
{
    // faders / equalizer balance (light)
    static const auto p = phosphor (
        "M134,120v96a6,6,0,0,1-12,0V120a6,6,0,0,1,12,0Zm-6-26a6,6,0,0,0,6-6V40a6,6,0,0,0-12,0V88A6,6,0,0,0,128,94Zm72,"
        "70a6,6,0,0,0-6,6v46a6,6,0,0,0,12,0V170A6,6,0,0,0,200,164Zm24-30H206V40a6,6,0,0,0-12,0v94H176a6,6,0,0,0,0,"
        "12h48a6,6,0,0,0,0-12ZM56,162a6,6,0,0,0-6,6v48a6,6,0,0,0,12,0V168A6,6,0,0,0,56,162Zm24-30H62V40a6,6,0,0,0-12,"
        "0v92H32a6,6,0,0,0,0,12H80a6,6,0,0,0,0-12Zm72-44H104a6,6,0,0,0,0,12h48a6,6,0,0,0,0-12Z");
    return p;
}

const juce::Path& headphones()
{
    static const auto p = phosphor (
        "M201.89,54.66A103.43,103.43,0,0,0,128.79,24H128A104,104,0,0,0,24,128v56a22,22,0,0,0,22,22H64a22,22,0,0,0,22-"
        "22V144a22,22,0,0,0-22-22H36.2A92,92,0,0,1,128,36h.7a91.81,91.81,0,0,1,91.1,86H192a22,22,0,0,0-22,22v40a22,22,"
        "0,0,0,22,22h18a22,22,0,0,0,22-22V128A103.32,103.32,0,0,0,201.89,54.66ZM64,134a10,10,0,0,1,10,10v40a10,10,0,0,"
        "1-10,10H46a10,10,0,0,1-10-10V134Zm156,50a10,10,0,0,1-10,10H192a10,10,0,0,1-10-10V144a10,10,0,0,1,10-10h28Z");
    return p;
}
} // namespace icons
} // namespace justeq::ui
