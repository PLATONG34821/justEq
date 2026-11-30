#pragma once

#include "Theme.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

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

/** Continuous parameter ring knob (rebindable so Band controls follow the selected EQ band).
    Drag up/down (Shift = fine), wheel to nudge, double-click ring to reset, double-click value to type. */
class Knob final : public juce::Component, public juce::SettableTooltipClient
{
public:
    Knob (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId, juce::String labelText,
          std::function<juce::String (float)> formatter, bool bipolarFromZero = false);
    ~Knob() override;

    /** Rebind this knob to another parameter (e.g. when selecting another EQ band). */
    void rebind (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId);

    /** Live modulation dot on the ring (e.g. Dynamic EQ offset on Gain). */
    void setEffectiveValue (float effectivePlain, bool show);

    /** Tint the arc accent to match the selected EQ band colour (or default accent when transparent). */
    void setAccentColour (juce::Colour c)
    {
        if (accentOverride != c)
        {
            accentOverride = c;
            repaint();
        }
    }

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    juce::Rectangle<float> ringBounds() const;
    void setNormalised (float norm, bool asGesture);
    float parseText (const juce::String&) const;

    juce::RangedAudioParameter* param = nullptr;
    juce::String label;
    std::function<juce::String (float)> formatValue;
    bool bipolar = false;
    juce::Colour accentOverride;
    juce::Label valueLabel;

    float currentPlain = 0.0f, effectivePlain = 0.0f;
    bool effectiveVisible = false, dragging = false;
    float dragStartNorm = 0.0f, dragStartY = 0.0f;
    std::unique_ptr<juce::ParameterAttachment> attachment; // declared last so destroyed before valueLabel / formatValue
};

/** Choice parameter as a clean header menu button ("CAPTION  Value v"), rebindable across EQ bands. */
class ChoiceMenu final : public juce::Component, public juce::SettableTooltipClient
{
public:
    ChoiceMenu (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId, juce::String captionText);

    void rebind (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId);
    void select (int index);
    int getSelectedIndex() const { return index; }
    int idealWidth() const;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    juce::AudioParameterChoice* param = nullptr;
    juce::String caption;
    int index = 0;
    std::unique_ptr<juce::ParameterAttachment> attachment; // declared last
};
} // namespace justeq::ui
