// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/ParameterWidgets.cpp, then run python3 shared/sync.py.
#include "ParameterWidgets.h"

#include <algorithm>
#include <cmath>

namespace justeq::ui
{
namespace
{
constexpr float disabledAlpha = 0.34f;

juce::Font choiceFont() { return font (Weight::Regular, 13.0f); }
juce::Font labelFont() { return capsFont (10.0f); }
} // namespace

float wheelNotches (const juce::MouseWheelDetails& wheel)
{
    const float up = wheel.isReversed ? -wheel.deltaY : wheel.deltaY; // reversed: natural scrolling
    if (std::fabs (up) < 1.0e-4f) return 0.0f;
    return wheel.isSmooth ? up * 25.0f : up > 0.0f ? 1.0f : -1.0f; // on macOS a trackpad's pixel is 0.5 / 256
}

// ============================================================================ Knob
Knob::Knob (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId, juce::String labelText,
            std::function<juce::String (float)> formatter, bool bipolarFromZero)
    : label (std::move (labelText)), formatValue (std::move (formatter)), bipolar (bipolarFromZero)
{
    setTitle (label);
    setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    setRepaintsOnMouseActivity (true);

    valueLabel.setJustificationType (juce::Justification::centred);
    valueLabel.setFont (font (Weight::Regular, knobMetrics.valueText));
    valueLabel.setColour (juce::Label::textColourId, BasePalette::text);
    valueLabel.setColour (juce::Label::backgroundWhenEditingColourId, juce::Colours::black.withAlpha (0.35f));
    valueLabel.setColour (juce::Label::textWhenEditingColourId, BasePalette::text);
    valueLabel.setColour (juce::Label::outlineWhenEditingColourId, BasePalette::accentTo.withAlpha (0.6f));
    valueLabel.setEditable (true, true, false);
    valueLabel.setMouseCursor (juce::MouseCursor::IBeamCursor);
    valueLabel.setTooltip ("Click to type a value. Enter to apply, Esc to cancel.");
    valueLabel.onEditorShow = [this]
    {
        if (auto* ed = valueLabel.getCurrentTextEditor()) ed->setJustification (juce::Justification::centred);
    };
    valueLabel.onTextChange = [this]
    {
        attachment->setValueAsCompleteGesture (
            param->getNormalisableRange().snapToLegalValue (valueFromText (valueLabel.getText())));
        valueLabel.setText (formatValue (currentPlain), juce::dontSendNotification);
    };
    addAndMakeVisible (valueLabel);

    rebind (apvts, paramId);
}

Knob::~Knob()
{
    valueLabel.hideEditor (true);
    endDrag(); // the window can close in the middle of one
}

void Knob::rebind (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId)
{
    valueLabel.hideEditor (true);
    endDrag();
    param = apvts.getParameter (paramId);
    jassert (param != nullptr);
    setName (paramId);
    attachment = std::make_unique<juce::ParameterAttachment> (
        *param,
        [this] (float v)
        {
            currentPlain = v;
            valueLabel.setText (formatValue (v), juce::dontSendNotification);
            repaint();
        },
        apvts.undoManager);
    attachment->sendInitialUpdate();
    effectivePlain = currentPlain;
}

float Knob::valueFromText (const juce::String& typed) const
{
    static const auto minus = juce::String::fromUTF8 ("\xe2\x88\x92"), infinity = juce::String::fromUTF8 ("\xe2\x88\x9e");
    const auto text = typed.trim().replace (minus, "-");
    const auto& range = param->getNormalisableRange();
    const float standard = param->convertFrom0to1 (param->getDefaultValue());
    // Knobs show words at the ends of their range and at their default.
    for (const float v : { standard, range.start, range.end })
        if (text.equalsIgnoreCase (formatValue (v))) return v;
    if (text.equalsIgnoreCase ("off")) return standard;
    if (text.startsWithIgnoreCase ("inf") || text.contains (infinity)) return range.end;

    const auto start = text.getCharPointer();
    auto end = start;
    const auto number = (float) juce::CharacterFunctions::readDoubleValue (end);
    if (end == start || !std::isfinite (number)) return currentPlain;
    return juce::String (end).trimStart().startsWithIgnoreCase ("k") ? number * 1000.0f : number;
}

void Knob::setEffectiveValue (float eff, bool show)
{
    if (std::fabs (effectivePlain - eff) < 0.02f && effectiveVisible == show) return;
    effectivePlain = eff;
    effectiveVisible = show;
    repaint();
}

void Knob::setAccentColour (juce::Colour c)
{
    if (accent == c) return;
    accent = c;
    repaint();
}

juce::Rectangle<float> Knob::ringBounds() const
{
    const auto r = getLocalBounds()
                       .toFloat()
                       .withTrimmedTop (knobMetrics.ringTop)
                       .withTrimmedBottom ((float) knobMetrics.valueHeight + 2.0f);
    const float d = std::min (r.getWidth(), r.getHeight());
    return r.withSizeKeepingCentre (d, d);
}

void Knob::resized()
{
    const int h = knobMetrics.valueHeight;
    valueLabel.setBounds (
        getLocalBounds().removeFromBottom (h).withSizeKeepingCentre (std::min (getWidth(), 110), h));
}

void Knob::paint (juce::Graphics& g)
{
    const float alpha = isEnabled() ? 1.0f : disabledAlpha;
    valueLabel.setAlpha (alpha);

    const bool hot = isEnabled() && isMouseOverOrDragging();
    g.setFont (font (Weight::SemiBold, 11.0f, 0.08f));
    g.setColour ((hot ? BasePalette::text : BasePalette::dim.brighter (0.18f)).withMultipliedAlpha (alpha));
    g.drawText (label.toUpperCase(), getLocalBounds().removeFromTop (knobMetrics.labelHeight),
                juce::Justification::centred, false);

    const auto ring = ringBounds();
    const float radius = ring.getWidth() * 0.5f - 3.0f;
    if (radius < 6.0f) return;
    const auto c = ring.getCentre();
    const auto strokeArc = [&] (float from, float to)
    {
        juce::Path p;
        p.addCentredArc (c.x, c.y, radius, radius, 0.0f, from, to, true);
        g.strokePath (p, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };

    // Faint disc + track, a small echo of the big gauge.
    const auto disc = ring.reduced (knobMetrics.discInset);
    g.setColour (juce::Colours::black.withAlpha (0.16f * alpha));
    g.fillEllipse (disc);
    g.setColour (BasePalette::hairline.withMultipliedAlpha (alpha));
    g.drawEllipse (disc, 1.0f);
    g.setColour (juce::Colours::white.withAlpha ((hot ? 0.12f : 0.08f) * alpha));
    strokeArc (dialStart, dialEnd);

    const float value = proportionOf (currentPlain), zero = bipolar ? proportionOf (0.0f) : 0.0f;
    if (std::fabs (value - zero) > 0.002f)
    {
        const bool tinted = !accent.isTransparent();
        g.setGradientFill (
            dialGradient (ring, (tinted ? accent.darker (0.45f) : BasePalette::accentFrom).withMultipliedAlpha (alpha),
                          (tinted ? accent : BasePalette::accentTo).withMultipliedAlpha (alpha)));
        strokeArc (dialAngle (std::min (zero, value)), dialAngle (std::max (zero, value)));
    }

    // The pointer, on the disc's edge.
    const float angle = dialAngle (value), tip = radius - knobMetrics.discInset;
    g.setColour (BasePalette::text.withMultipliedAlpha (alpha));
    g.drawLine ({ c.getPointOnCircumference (std::max (2.0f, tip - 6.0f), angle),
                  c.getPointOnCircumference (std::max (4.0f, tip), angle) },
                1.6f);

    if (effectiveVisible && isEnabled())
    {
        g.setColour (BasePalette::live);
        g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f)
                           .withCentre (c.getPointOnCircumference (radius, dialAngle (proportionOf (effectivePlain)))));
    }
}

void Knob::endDrag()
{
    if (!dragging) return;
    dragging = false;
    attachment->endGesture();
    repaint();
}

void Knob::mouseDown (const juce::MouseEvent& e)
{
    if (!isEnabled() || dragging) return;
    dragging = true;
    dragNorm = param->convertTo0to1 (currentPlain);
    lastDragY = e.position.y;
    attachment->beginGesture();
    repaint();
}

void Knob::mouseDrag (const juce::MouseEvent& e)
{
    if (!dragging) return;
    const float pixelsForFullRange = e.mods.isShiftDown() ? 900.0f : 180.0f;
    // Accumulate unsnapped deltas so pressing Shift partway through a drag never jumps the value.
    dragNorm = juce::jlimit (0.0f, 1.0f, dragNorm + (lastDragY - e.position.y) / pixelsForFullRange);
    lastDragY = e.position.y;
    attachment->setValueAsPartOfGesture (plainAt (dragNorm));
}

void Knob::mouseDoubleClick (const juce::MouseEvent&)
{
    endDrag(); // the one this click started
    if (isEnabled()) attachment->setValueAsCompleteGesture (param->convertFrom0to1 (param->getDefaultValue()));
}

void Knob::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const float notches = wheelNotches (wheel);
    if (!isEnabled() || dragging || juce::exactlyEqual (notches, 0.0f)) return;
    const float step = e.mods.isShiftDown() ? 0.01f : 0.05f;
    attachment->setValueAsCompleteGesture (plainAt (param->convertTo0to1 (currentPlain) + notches * step));
}

// ============================================================================ ChoiceMenu
ChoiceMenu::ChoiceMenu (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId,
                        juce::String captionText)
    : caption (std::move (captionText))
{
    setTitle (caption);
    setRepaintsOnMouseActivity (true);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    rebind (apvts, paramId);
}

void ChoiceMenu::rebind (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId)
{
    param = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (paramId));
    jassert (param != nullptr);
    setName (paramId);
    attachment = std::make_unique<juce::ParameterAttachment> (
        *param,
        [this] (float v)
        {
            index = juce::jlimit (0, param->choices.size() - 1, juce::roundToInt (v));
            repaint();
        },
        apvts.undoManager);
    attachment->sendInitialUpdate();
}

void ChoiceMenu::select (int i)
{
    attachment->setValueAsCompleteGesture ((float) juce::jlimit (0, param->choices.size() - 1, i));
}

static float captionWidth (const juce::String& caption)
{
    return juce::GlyphArrangement::getStringWidth (labelFont(), caption.toUpperCase());
}

int ChoiceMenu::idealWidth() const
{
    float widest = 0.0f;
    for (const auto& c : param->choices)
        widest = std::max (widest, juce::GlyphArrangement::getStringWidth (choiceFont(), c));
    return (int) std::ceil (captionWidth (caption) + widest) + 46;
}

void ChoiceMenu::paint (juce::Graphics& g)
{
    // Flat: it sits in a card's header, so only hover gets a soft fill.
    const float alpha = isEnabled() ? 1.0f : disabledAlpha;
    const bool over = isEnabled() && isMouseOver();
    if (over)
    {
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (juce::Colours::white.withAlpha (0.05f));
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
    }

    auto t = getLocalBounds().reduced (10, 0);
    g.setFont (labelFont());
    g.setColour (BasePalette::dim.withMultipliedAlpha (alpha));
    g.drawText (caption.toUpperCase(), t.removeFromLeft ((int) std::ceil (captionWidth (caption)) + 10),
                juce::Justification::centredLeft, false);

    const auto chevron = t.removeFromRight (10).toFloat().withSizeKeepingCentre (8.0f, 5.0f);
    juce::Path p;
    p.startNewSubPath (chevron.getTopLeft());
    p.lineTo (chevron.getCentreX(), chevron.getBottom());
    p.lineTo (chevron.getTopRight());
    g.setColour ((over ? BasePalette::text : BasePalette::dim).withMultipliedAlpha (alpha));
    g.strokePath (p, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    g.setFont (choiceFont());
    g.setColour (BasePalette::text.withMultipliedAlpha (alpha));
    g.drawText (param->choices[index], t, juce::Justification::centredLeft, false);
}

void ChoiceMenu::mouseDown (const juce::MouseEvent&)
{
    if (!isEnabled()) return;
    juce::PopupMenu menu;
    for (int i = 0; i < param->choices.size(); ++i)
        menu.addItem (i + 1, param->choices[i], true, i == index);
    juce::Component::SafePointer<ChoiceMenu> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMinimumWidth (getWidth()),
                        [safe] (int result)
                        {
                            if (safe != nullptr && result > 0) safe->select (result - 1);
                        });
}
} // namespace justeq::ui
