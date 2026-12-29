#pragma once

#include "../../core/EqEngine.h"
#include "Theme.h"

#include <cmath>

namespace justeq::ui
{
struct QuickBand
{
    const char* name;
    BandShape shape;
    float hz, db, q;
};

inline constexpr QuickBand quickBands[]{ { "Cut rumble", BandShape::LowCut, 75.0f, 0.0f, 0.71f },
                                         { "Add warmth", BandShape::LowShelf, 150.0f, 2.0f, 0.71f },
                                         { "Reduce mud", BandShape::Bell, 300.0f, -2.5f, 1.2f },
                                         { "Add presence", BandShape::Bell, 3000.0f, 2.0f, 1.0f },
                                         { "Add air", BandShape::HighShelf, 12000.0f, 2.0f, 0.71f } };

/** One editable band, not a preset. Preview the filter around its centre frequency. */
class QuickBandButton final : public juce::Button
{
public:
    QuickBandButton (QuickBand band, juce::Colour colour) : juce::Button (band.name), accent (colour)
    {
        const auto freq =
            band.hz >= 1000.0f ? juce::String ((int) (band.hz / 1000)) + " kHz" : juce::String ((int) band.hz) + " Hz";
        detail = freq + dot() +
                 (shapeUsesSlope (band.shape) ? juce::String ("12 dB/oct")
                                              : (band.db > 0.0f ? "+" : "") + juce::String (band.db, 1) + " dB");
        const auto description = juce::String (band.name) + ": " + shapeName (band.shape) + dot() + detail;
        setTitle (description);
        setTooltip (description);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);

        BandParams b;
        b.active = true;
        b.shape = band.shape;
        b.freqHz = band.hz;
        b.gainDb = band.db;
        b.q = band.q;
        for (int i = 0; i <= 80; ++i)
        {
            const auto hz = band.hz * std::exp2 ((i - 40) / 16.0);
            const float db = EqEngine::bandResponseDb (b, 0, 1, false, hz, 192000, PhaseMode::ZeroLatency);
            const float y = -juce::jlimit (-12.0f, 12.0f, db * (shapeUsesSlope (b.shape) ? 0.8f : 5.0f));
            if (i == 0)
                curve.startNewSubPath (0, y);
            else
                curve.lineTo ((float) i, y);
        }
    }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (3.0f, 4.0f);
        const bool hot = over || hasKeyboardFocus (true);
        g.setColour (hot ? accent.withAlpha (down ? 0.21f : 0.11f) : juce::Colours::white.withAlpha (0.025f));
        g.fillRoundedRectangle (r, 8.0f);
        g.setColour (hot ? accent : Palette::hairline);
        g.drawRoundedRectangle (r, 8.0f, 1.0f);
        const auto centre = r.removeFromTop (42.0f).getCentre();
        g.setColour (Palette::dim.withAlpha (0.38f));
        g.drawLine (centre.x - 40, centre.y, centre.x + 40, centre.y);
        g.setColour (accent);
        g.strokePath (curve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                      juce::AffineTransform::translation (centre.x - 40, centre.y));
        g.setColour (Palette::text);
        g.setFont (font (Weight::SemiBold, 14.5f));
        g.drawText (getButtonText(), r.removeFromTop (20), juce::Justification::centred, false);
        g.setColour (hot ? accent : Palette::dim);
        g.setFont (font (Weight::Regular, 12.5f));
        g.drawText (detail, r.removeFromTop (19), juce::Justification::centred, false);
    }

private:
    juce::Colour accent;
    juce::String detail;
    juce::Path curve;
};
} // namespace justeq::ui
