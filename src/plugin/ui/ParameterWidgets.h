// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/ParameterWidgets.h, then run python3 shared/sync.py.
#pragma once

#include "ThemeCore.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>
#include <memory>

namespace justeq::ui
{
/** Sizes a plug-in can set for its window: its Theme.cpp defines `knobMetrics`. */
struct KnobMetrics
{
    float valueText = 14.0f;
    int labelHeight = 16, valueHeight = 22;
    float ringTop = 20.0f, discInset = 9.0f; // where the ring starts, and how far inside it the disc stays
};
extern const KnobMetrics knobMetrics;

/** How far a wheel event turns a control, in notches (up is positive): one per event of a mouse wheel, a part of
    one per event of a trackpad, which sends many small moves. */
float wheelNotches (const juce::MouseWheelDetails&);

/** Adds up wheel notches for a setting that moves in whole steps. */
class WheelStepper
{
public:
    /** How many steps this event completes. */
    int add (const juce::MouseWheelDetails& wheel)
    {
        sum += wheelNotches (wheel);
        const int steps = (int) sum;
        sum -= (float) steps;
        return steps;
    }

private:
    float sum = 0.0f;
};

/** A continuous parameter as a small ring in the style of the gauge. Drag up / down (Shift = fine), wheel to nudge,
    double-click the ring to reset, double-click the value to type one. Bipolar values fill from 12 o'clock. */
class Knob final : public juce::Component, public juce::SettableTooltipClient
{
public:
    Knob (juce::AudioProcessorValueTreeState&, const juce::String& paramId, juce::String labelText,
          std::function<juce::String (float)> formatter, bool bipolarFromZero = false);
    ~Knob() override;

    /** Moves the knob to another parameter, e.g. the same setting of another band. */
    void rebind (juce::AudioProcessorValueTreeState&, const juce::String& paramId);

    /** A dot on the ring where the plug-in itself (Auto-Ride, a dynamic band) has moved the value to. */
    void setEffectiveValue (float effectivePlain, bool show);

    /** Tints the arc, e.g. in the selected band's colour (transparent: the usual blue). */
    void setAccentColour (juce::Colour);

    /** The value typed text stands for: a word the knob shows ("Off", "Full", "Peak"), or a number, with "k" for
        thousands. The current value for anything else. */
    float valueFromText (const juce::String&) const;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override { endDrag(); }
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    juce::Rectangle<float> ringBounds() const;
    float proportionOf (float plain) const { return juce::jlimit (0.0f, 1.0f, param->convertTo0to1 (plain)); }
    float plainAt (float proportion) const { return param->convertFrom0to1 (juce::jlimit (0.0f, 1.0f, proportion)); }
    /** Ends the drag's host gesture, if one is running. */
    void endDrag();

    juce::RangedAudioParameter* param = nullptr; // set by rebind(), which the constructor calls
    const juce::String label;
    const std::function<juce::String (float)> formatValue;
    const bool bipolar;
    juce::Colour accent;
    juce::Label valueLabel;

    float currentPlain = 0.0f, effectivePlain = 0.0f;
    bool effectiveVisible = false, dragging = false;
    float dragStartNorm = 0.0f, dragStartY = 0.0f;
    std::unique_ptr<juce::ParameterAttachment> attachment; // last: its callback uses the members above
};

/** A choice parameter as one button showing "CAPTION  Value" that opens a menu of the options. */
class ChoiceMenu final : public juce::Component, public juce::SettableTooltipClient
{
public:
    ChoiceMenu (juce::AudioProcessorValueTreeState&, const juce::String& paramId, juce::String captionText);

    /** Moves the menu to another parameter, e.g. the same setting of another band. */
    void rebind (juce::AudioProcessorValueTreeState&, const juce::String& paramId);

    /** Selects option `i` as one undoable host gesture (what picking from the menu does). */
    void select (int i);
    int getSelectedIndex() const { return index; }
    int idealWidth() const;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    juce::AudioParameterChoice* param = nullptr; // set by rebind(), which the constructor calls
    const juce::String caption;
    int index = 0;
    std::unique_ptr<juce::ParameterAttachment> attachment; // last: its callback uses the members above
};
} // namespace justeq::ui
