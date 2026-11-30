#include "MixView.h"

#include <algorithm>
#include <cmath>

namespace justeq::ui
{
namespace
{
constexpr int kRowH = 26, kNameW = 150, kSummaryW = 190, kGap = 14;

juce::String fmtHz (float hz)
{
    return hz >= 1000.0f ? juce::String (hz / 1000.0f, hz >= 10000.0f ? 0 : 1) + " kHz"
                         : juce::String (juce::roundToInt (hz)) + " Hz";
}
} // namespace

void MixView::update (const justEqProcessor::MixSnapshot& snap, const juce::String& currentTarget)
{
    selfName = snap.selfName;
    selfActive = snap.selfActive;
    target = currentTarget;

    const auto self = justeq::AiEngine::profileFromBandDb (snap.selfBandDb);
    rows.clear();
    for (const auto& p : snap.peers)
    {
        Row r;
        r.name = p.name;
        r.active = p.active;
        if (selfActive && p.active)
        {
            const auto other = justeq::AiEngine::profileFromBandDb (p.bandDb);
            r.hidesThem = justeq::AiEngine::maskingCarve (self, other);
            r.hidesUs = justeq::AiEngine::maskingCarve (other, self);
            for (int b = kFirstBand; b <= kLastBand; ++b)
                if (r.hidesThem[(std::size_t) b] > r.worstScore)
                {
                    r.worstScore = r.hidesThem[(std::size_t) b];
                    r.worstBand = b;
                }
        }
        rows.push_back (std::move (r));
    }
    // A saved target whose track is closed still gets a (greyed) row
    if (target.isNotEmpty() &&
        std::none_of (rows.begin(), rows.end(), [this] (const Row& r) { return r.name == target; }))
    {
        Row r;
        r.name = target;
        rows.push_back (r);
    }
    // Target first, then the worst collisions, then silent / closed tracks
    std::stable_sort (rows.begin(), rows.end(),
                      [this] (const Row& a, const Row& b)
                      {
                          const auto rank = [this] (const Row& r)
                          { return r.name == target ? 2.0e6f : (r.active ? 1.0e6f + r.worstScore : 0.0f); };
                          return rank (a) > rank (b);
                      });
    repaint();
}

int MixView::visibleRows() const { return std::max (1, (getHeight() - 18) / kRowH); }

juce::Rectangle<int> MixView::rowBounds (int index) const { return { 0, 18 + index * kRowH, getWidth(), kRowH }; }

int MixView::rowAt (juce::Point<int> p) const
{
    for (int i = 0; i < std::min ((int) rows.size(), visibleRows()); ++i)
        if (rowBounds (i).contains (p)) return i;
    return -1;
}

void MixView::paint (juce::Graphics& g)
{
    const auto stripX = kNameW + kGap;
    const auto stripW = getWidth() - stripX - kGap - kSummaryW;

    // Axis labels above the strips
    g.setFont (font (Weight::Regular, 10.0f));
    g.setColour (Palette::faint);
    auto xOfBand = [&] (float bandPos)
    {
        return (float) stripX +
               (float) stripW * (bandPos - (float) kFirstBand + 0.5f) / (float) (kLastBand - kFirstBand + 1);
    };
    for (const auto& [b, label] :
         { std::pair{ 7, "100" }, { 14, "500" }, { 17, "1k" }, { 20, "2k" }, { 24, "5k" }, { 27, "10k" } })
        g.drawText (label, juce::Rectangle<float> (xOfBand ((float) b) - 16.0f, 2.0f, 32.0f, 14.0f),
                    juce::Justification::centred, false);

    if (rows.empty())
    {
        g.setFont (font (Weight::Regular, 13.5f));
        g.setColour (Palette::dim);
        g.drawFittedText (
            "Open justEq on your other tracks: each one shows up here with where it collides with this one. "
            "Click a track to make it the Smart Unmask target, then press Learn.",
            getLocalBounds().reduced (24, 20), juce::Justification::centred, 3);
        return;
    }

    const int shown = std::min ((int) rows.size(), visibleRows());
    for (int i = 0; i < shown; ++i)
    {
        const auto& r = rows[(std::size_t) i];
        const auto rb = rowBounds (i);
        const bool isTarget = r.name == target;

        if (isTarget || i == hoverRow)
        {
            g.setColour (juce::Colours::white.withAlpha (isTarget ? 0.07f : 0.035f));
            g.fillRoundedRectangle (rb.toFloat().reduced (0.0f, 2.0f), 6.0f);
        }

        // Name (+ target dot)
        auto nameArea = rb.withWidth (kNameW).reduced (10, 0);
        if (isTarget)
        {
            g.setColour (Palette::collision);
            g.fillEllipse (nameArea.removeFromLeft (7).withSizeKeepingCentre (7, 7).toFloat());
            nameArea.removeFromLeft (7);
        }
        g.setFont (font (Weight::Regular, 13.0f));
        g.setColour (r.active ? Palette::text : Palette::faint);
        g.drawText (r.name, nameArea, juce::Justification::centredLeft, true);

        // Collision strip: upper half = this track hides them, lower half = they hide this track
        const auto strip = juce::Rectangle<float> ((float) stripX, (float) rb.getY() + 4.0f, (float) stripW,
                                                   (float) rb.getHeight() - 8.0f);
        g.setColour (juce::Colours::black.withAlpha (0.22f));
        g.fillRoundedRectangle (strip, 3.0f);
        if (r.active && selfActive)
        {
            const float cellW = strip.getWidth() / (float) (kLastBand - kFirstBand + 1);
            for (int b = kFirstBand; b <= kLastBand; ++b)
            {
                const float x = strip.getX() + cellW * (float) (b - kFirstBand);
                const float a = juce::jlimit (0.0f, 1.0f, r.hidesThem[(std::size_t) b] / 12.0f);
                const float u = juce::jlimit (0.0f, 1.0f, r.hidesUs[(std::size_t) b] / 12.0f);
                if (a > 0.02f)
                {
                    g.setColour (Palette::collision.withAlpha (0.15f + 0.8f * a));
                    g.fillRect (x + 0.5f, strip.getY(), cellW - 1.0f, strip.getHeight() * 0.5f - 0.5f);
                }
                if (u > 0.02f)
                {
                    g.setColour (Palette::scLine.withAlpha (0.10f + 0.6f * u));
                    g.fillRect (x + 0.5f, strip.getCentreY() + 0.5f, cellW - 1.0f, strip.getHeight() * 0.5f - 0.5f);
                }
            }
        }

        // Summary
        const auto summary = rb.withTrimmedLeft (rb.getWidth() - kSummaryW).reduced (4, 0);
        g.setFont (font (Weight::Regular, 12.0f));
        juce::String text;
        if (!r.active)
        {
            g.setColour (Palette::faint);
            text = "silent or closed";
        }
        else if (!selfActive)
        {
            g.setColour (Palette::faint);
            text = "play this track to compare";
        }
        else if (r.worstScore < 3.0f)
        {
            g.setColour (Palette::dim);
            text = "no real clash";
        }
        else
        {
            g.setColour (Palette::text.withAlpha (0.85f));
            text = "hides it most at " + fmtHz (justeq::kThirdOctHz[(std::size_t) r.worstBand]);
        }
        g.drawText (text, summary, juce::Justification::centredLeft, true);
    }

    if ((int) rows.size() > shown)
    {
        g.setFont (font (Weight::Regular, 11.0f));
        g.setColour (Palette::faint);
        g.drawText ("+" + juce::String ((int) rows.size() - shown) + " more", getLocalBounds().removeFromBottom (14),
                    juce::Justification::centredRight, false);
    }
}

void MixView::mouseDown (const juce::MouseEvent& e)
{
    const int i = rowAt (e.getPosition());
    if (i >= 0 && onPickTarget)
        onPickTarget (rows[(std::size_t) i].name == target ? juce::String() : rows[(std::size_t) i].name);
}

void MixView::mouseMove (const juce::MouseEvent& e)
{
    const int i = rowAt (e.getPosition());
    if (i != hoverRow)
    {
        hoverRow = i;
        repaint();
    }
}

void MixView::mouseExit (const juce::MouseEvent&)
{
    hoverRow = -1;
    repaint();
}
} // namespace justeq::ui
