#include "Widgets.h"

#include <algorithm>
#include <cmath>

namespace justeq::ui
{
namespace
{
constexpr float pi = juce::MathConstants<float>::pi;
constexpr float knobStart = -0.75f * pi, knobEnd = 0.75f * pi;
} // namespace

// ============================================================================ TabButton
void TabButton::paintButton (juce::Graphics& g, bool over, bool)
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
    const auto textCol = on ? Palette::text : over ? Palette::dim.brighter (0.3f) : Palette::dim;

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

// ============================================================================ Knob
Knob::Knob (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId, juce::String labelText,
            std::function<juce::String (float)> formatter, bool bipolarFromZero)
    : label (std::move (labelText)), formatValue (std::move (formatter)), bipolar (bipolarFromZero)
{
    setTitle (label);
    setRepaintsOnMouseActivity (true);

    valueLabel.setJustificationType (juce::Justification::centred);
    valueLabel.setFont (font (Weight::Regular, 13.5f));
    valueLabel.setColour (juce::Label::textColourId, Palette::text);
    valueLabel.setColour (juce::Label::backgroundWhenEditingColourId, juce::Colours::black.withAlpha (0.35f));
    valueLabel.setColour (juce::Label::textWhenEditingColourId, Palette::text);
    valueLabel.setColour (juce::Label::outlineWhenEditingColourId, Palette::accentTo.withAlpha (0.6f));
    valueLabel.setEditable (false, true, false);
    valueLabel.setTooltip ("Double-click to type a value");
    valueLabel.onEditorShow = [this]
    {
        if (auto* ed = valueLabel.getCurrentTextEditor()) ed->setJustification (juce::Justification::centred);
    };
    valueLabel.onTextChange = [this]
    {
        if (param == nullptr || attachment == nullptr) return;
        const float v = parseText (valueLabel.getText());
        attachment->setValueAsCompleteGesture (param->getNormalisableRange().snapToLegalValue (v));
        valueLabel.setText (formatValue (currentPlain), juce::dontSendNotification);
    };
    addAndMakeVisible (valueLabel);

    rebind (apvts, paramId);
}

Knob::~Knob()
{
    valueLabel.hideEditor (true);
    if (dragging && attachment != nullptr)
    {
        dragging = false;
        attachment->endGesture();
    }
    attachment.reset();
}

void Knob::rebind (juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId)
{
    valueLabel.hideEditor (true);
    if (dragging && attachment != nullptr)
    {
        dragging = false;
        attachment->endGesture();
    }
    attachment.reset();
    param = apvts.getParameter (paramId);
    setName (paramId);
    if (param == nullptr) return;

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
    repaint();
}

float Knob::parseText (const juce::String& text) const
{
    if (param == nullptr) return 0.0f;
    const auto t = text.trim().toLowerCase();
    if (t.startsWith ("off")) return param->convertFrom0to1 (param->getDefaultValue());
    float v = t.retainCharacters ("0123456789.-+").getFloatValue();
    if (t.containsChar ('k')) v *= 1000.0f;
    return v;
}

void Knob::setEffectiveValue (float eff, bool show)
{
    if (std::fabs (effectivePlain - eff) < 0.02f && effectiveVisible == show) return;
    effectivePlain = eff;
    effectiveVisible = show;
    repaint();
}

juce::Rectangle<float> Knob::ringBounds() const
{
    const auto r = getLocalBounds().toFloat().withTrimmedTop (18.0f).withTrimmedBottom (22.0f);
    const float d = std::min (r.getWidth(), r.getHeight());
    return r.withSizeKeepingCentre (d, d);
}

void Knob::resized()
{
    valueLabel.setBounds (
        getLocalBounds().removeFromBottom (20).withSizeKeepingCentre (std::min (getWidth(), 110), 20));
}

void Knob::paint (juce::Graphics& g)
{
    if (param == nullptr) return;
    const float alpha = isEnabled() ? 1.0f : 0.34f;
    valueLabel.setAlpha (alpha);

    const bool hot = isEnabled() && isMouseOverOrDragging();
    g.setFont (capsFont (10.0f));
    g.setColour ((hot ? Palette::text : Palette::dim).withMultipliedAlpha (alpha));
    g.drawText (label.toUpperCase(), getLocalBounds().removeFromTop (15), juce::Justification::centred, false);

    const auto ring = ringBounds();
    const float radius = ring.getWidth() * 0.5f - 3.0f;
    if (radius < 6.0f) return;
    const auto c = ring.getCentre();
    auto arc = [&] (float a0, float a1)
    {
        juce::Path p;
        p.addCentredArc (c.x, c.y, radius, radius, 0.0f, a0, a1, true);
        return p;
    };
    const juce::PathStrokeType stroke (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    g.setColour (juce::Colours::black.withAlpha (0.16f * alpha));
    g.fillEllipse (ring.reduced (8.0f));
    g.setColour (Palette::hairline.withMultipliedAlpha (alpha));
    g.drawEllipse (ring.reduced (8.0f), 1.0f);
    g.setColour (juce::Colours::white.withAlpha ((hot ? 0.12f : 0.08f) * alpha));
    g.strokePath (arc (knobStart, knobEnd), stroke);

    const float norm = juce::jlimit (0.0f, 1.0f, param->convertTo0to1 (currentPlain));
    const float zero = bipolar ? juce::jlimit (0.0f, 1.0f, param->convertTo0to1 (0.0f)) : 0.0f;
    auto angleOf = [] (float n) { return knobStart + n * (knobEnd - knobStart); };
    const auto arcTo = accentOverride.getAlpha() > 0 ? accentOverride : Palette::accentTo;
    const auto arcFrom = accentOverride.getAlpha() > 0 ? accentOverride.darker (0.45f) : Palette::accentFrom;

    if (std::fabs (norm - zero) > 0.002f)
    {
        g.setGradientFill (juce::ColourGradient (arcFrom.withMultipliedAlpha (alpha), ring.getX(), ring.getBottom(),
                                                 arcTo.withMultipliedAlpha (alpha), ring.getRight(), ring.getY(),
                                                 false));
        g.strokePath (arc (angleOf (std::min (zero, norm)), angleOf (std::max (zero, norm))), stroke);
    }

    const float a = angleOf (norm);
    const auto dir = juce::Point<float> (std::sin (a), -std::cos (a));
    g.setColour (Palette::text.withMultipliedAlpha (alpha));
    g.drawLine ({ c + dir * std::max (2.0f, radius - 14.0f), c + dir * std::max (4.0f, radius - 8.0f) }, 1.6f);

    if (effectiveVisible && isEnabled())
    {
        const float ae = angleOf (juce::jlimit (0.0f, 1.0f, param->convertTo0to1 (effectivePlain)));
        const auto pe = c + juce::Point<float> (std::sin (ae), -std::cos (ae)) * radius;
        g.setColour (Palette::dynGlow);
        g.fillEllipse (pe.x - 3.5f, pe.y - 3.5f, 7.0f, 7.0f);
    }
}

void Knob::setNormalised (float norm, bool asGesture)
{
    if (param == nullptr || attachment == nullptr) return;
    const float plain = param->convertFrom0to1 (juce::jlimit (0.0f, 1.0f, norm));
    if (asGesture)
        attachment->setValueAsPartOfGesture (plain);
    else
        attachment->setValueAsCompleteGesture (plain);
}

void Knob::mouseDown (const juce::MouseEvent& e)
{
    if (!isEnabled() || param == nullptr || attachment == nullptr) return;
    dragging = true;
    dragStartNorm = param->convertTo0to1 (currentPlain);
    dragStartY = e.position.y;
    attachment->beginGesture();
    repaint();
}

void Knob::mouseDrag (const juce::MouseEvent& e)
{
    if (!dragging) return;
    const float pixelsForFullRange = e.mods.isShiftDown() ? 900.0f : 180.0f;
    setNormalised (dragStartNorm + (dragStartY - e.position.y) / pixelsForFullRange, true);
}

void Knob::mouseUp (const juce::MouseEvent&)
{
    if (!dragging) return;
    dragging = false;
    if (attachment != nullptr) attachment->endGesture();
    repaint();
}

void Knob::mouseDoubleClick (const juce::MouseEvent&)
{
    if (!isEnabled() || param == nullptr || attachment == nullptr) return;
    attachment->setValueAsCompleteGesture (param->convertFrom0to1 (param->getDefaultValue()));
}

void Knob::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (!isEnabled() || param == nullptr || std::fabs (wheel.deltaY) < 1.0e-4f) return;
    const float step = e.mods.isShiftDown() ? 0.01f : 0.05f;
    setNormalised (param->convertTo0to1 (currentPlain) + (wheel.deltaY > 0.0f ? step : -step), false);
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
    attachment.reset();
    param = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (paramId));
    setName (paramId);
    if (param == nullptr) return;
    attachment = std::make_unique<juce::ParameterAttachment> (
        *param,
        [this] (float v)
        {
            index = juce::jlimit (0, param->choices.size() - 1, juce::roundToInt (v));
            repaint();
        },
        apvts.undoManager);
    attachment->sendInitialUpdate();
    repaint();
}

void ChoiceMenu::select (int i)
{
    if (param == nullptr || attachment == nullptr) return;
    attachment->setValueAsCompleteGesture ((float) juce::jlimit (0, param->choices.size() - 1, i));
}

int ChoiceMenu::idealWidth() const
{
    if (param == nullptr) return 110;
    float widest = 0.0f;
    for (const auto& c : param->choices)
        widest = std::max (widest, juce::GlyphArrangement::getStringWidth (font (Weight::Regular, 13.0f), c));
    return (int) std::ceil (juce::GlyphArrangement::getStringWidth (capsFont (10.0f), caption.toUpperCase()) + widest) +
           46;
}

void ChoiceMenu::paint (juce::Graphics& g)
{
    if (param == nullptr) return;
    const float alpha = isEnabled() ? 1.0f : 0.34f;
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    const bool over = isEnabled() && isMouseOver();
    if (over)
    {
        g.setColour (juce::Colours::white.withAlpha (0.05f));
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
    }

    auto t = getLocalBounds().reduced (10, 0);
    g.setFont (capsFont (10.0f));
    g.setColour (Palette::dim.withMultipliedAlpha (alpha));
    const int cw =
        (int) std::ceil (juce::GlyphArrangement::getStringWidth (capsFont (10.0f), caption.toUpperCase())) + 10;
    g.drawText (caption.toUpperCase(), t.removeFromLeft (cw), juce::Justification::centredLeft, false);

    auto chev = t.removeFromRight (10).toFloat().withSizeKeepingCentre (8.0f, 5.0f);
    juce::Path p;
    p.startNewSubPath (chev.getX(), chev.getY());
    p.lineTo (chev.getCentreX(), chev.getBottom());
    p.lineTo (chev.getRight(), chev.getY());
    g.setColour ((over ? Palette::text : Palette::dim).withMultipliedAlpha (alpha));
    g.strokePath (p, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    g.setFont (font (Weight::Regular, 13.0f));
    g.setColour (Palette::text.withMultipliedAlpha (alpha));
    g.drawText (param->choices[index], t, juce::Justification::centredLeft, false);
}

void ChoiceMenu::mouseDown (const juce::MouseEvent&)
{
    if (!isEnabled() || param == nullptr) return;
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
