// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/ThemeButtons.h, then run python3 shared/sync.py.
#pragma once

#include "ThemeCore.h"
#include <utility>

// Common controls for justComp and justEq; justStem uses its own sizing and extra LookAndFeel overrides.
namespace justeq::ui
{
class PillButton final : public juce::TextButton
{
public:
    explicit PillButton (const juce::String& text = {}, juce::Path iconPath = {})
        : juce::TextButton (text), icon (std::move (iconPath))
    {
    }

    void setIcon (juce::Path p)
    {
        icon = std::move (p);
        repaint();
    }
    const juce::Path& getIcon() const { return icon; }
    int idealWidth (int height) const;
    float iconScale = 1.0f;

private:
    juce::Path icon;
};

class DashboardLookAndFeel final : private FontCacheOwner, public juce::LookAndFeel_V4
{
public:
    DashboardLookAndFeel();
    juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    juce::Font getTextButtonFont (juce::TextButton&, int height) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool over, bool down) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool over, bool down) override;

    static int toggleWidth (const juce::ToggleButton&);
};
} // namespace justeq::ui
