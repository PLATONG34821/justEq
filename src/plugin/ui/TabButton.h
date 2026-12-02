// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/TabButton.h, then run python3 shared/sync.py.
#pragma once
#include "ThemeCore.h"
namespace justeq::ui
{
class TabButton final : public juce::Button
{
public:
    explicit TabButton (const juce::String& name, juce::Colour dot = juce::Colours::transparentBlack)
        : juce::Button (name), dotColour (dot)
    {
    }

    void setDotColour (juce::Colour c)
    {
        if (dotColour != c)
        {
            dotColour = c;
            repaint();
        }
    }
    void paintButton (juce::Graphics&, bool over, bool down) override;

private:
    juce::Colour dotColour;
};
inline void TabButton::paintButton (juce::Graphics& g, bool over, bool)
{
    const bool on = getToggleState();

    const auto r = getLocalBounds().toFloat().reduced (2.5f);
    if (on)
    {
        g.setColour (juce::Colours::white.withAlpha (0.14f));
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
    }
    else if (over)
    {
        g.setColour (juce::Colours::white.withAlpha (0.04f));
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
    }

    const auto f = capsFont (10.3f);
    g.setFont (f);
    const auto text = getButtonText().toUpperCase();
    const auto textCol = on ? BasePalette::text : over ? BasePalette::dim.brighter (0.3f) : BasePalette::dim;

    if (dotColour.getAlpha() > 0)
    {
        const float tw = juce::GlyphArrangement::getStringWidth (f, text);
        const float dotS = 5.5f, gap = 5.0f;
        const float totalW = dotS + gap + tw;
        const float x0 = ((float) getWidth() - totalW) * 0.5f;
        const float cy = (float) getHeight() * 0.5f;
        g.setColour (dotColour.withAlpha (on ? 1.0f : 0.65f));
        g.fillEllipse (x0, cy - dotS * 0.5f, dotS, dotS);
        g.setColour (textCol);
        g.drawText (text, juce::Rectangle<float> (x0 + dotS + gap, 0.0f, tw + 6.0f, (float) getHeight()),
                    juce::Justification::centredLeft, false);
    }
    else
    {
        g.setColour (textCol);
        g.drawText (text, getLocalBounds(), juce::Justification::centred, false);
    }
}
}
