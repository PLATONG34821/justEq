#include "EqCanvas.h"

#include <algorithm>
#include <cmath>

namespace justeq::ui
{
namespace
{
constexpr float kMinHz = 20.0f;
constexpr float kMaxHz = 20000.0f;
constexpr float kSpecFloorDb = -92.0f;
constexpr float kSpecCeilDb = 0.0f;

juce::String fmtHz (float v)
{
    return v >= 1000.0f ? juce::String (v / 1000.0f, v >= 10000.0f ? 1 : 2) + " kHz"
                        : juce::String (juce::roundToInt (v)) + " Hz";
}

juce::String fmtSignedDb (float v) { return (v > 0.05f ? "+" : "") + juce::String (v, 1) + " dB"; }

const char* shortStereoTag (justeq::BandStereo s)
{
    switch (s)
    {
    case justeq::BandStereo::Left:
        return "L";
    case justeq::BandStereo::Right:
        return "R";
    case justeq::BandStereo::Mid:
        return "M";
    case justeq::BandStereo::Side:
        return "S";
    case justeq::BandStereo::Stereo:
        break;
    }
    return "";
}
} // namespace

EqCanvas::EqCanvas() { setRepaintsOnMouseActivity (true); }

void EqCanvas::setSelectedBand (int bandIdx)
{
    if (selectedBand != bandIdx)
    {
        selectedBand = bandIdx;
        repaint();
    }
}

void EqCanvas::updateTelemetry (const justEqProcessor::Telemetry& t)
{
    tel = t;
    repaint();
}

void EqCanvas::computeFftInto (const float* samples, int count, std::vector<float>& smoothedDb, bool clearToFloor,
                               int decimation)
{
    constexpr float kSilentFloor = -140.0f;
    if (clearToFloor)
    {
        for (float& v : smoothedDb)
            v = std::max (kSilentFloor, v - 2.5f);
        return;
    }
    juce::FloatVectorOperations::clear (fftScratch.data(), fftScratch.size());
    if (decimation <= 1)
    {
        const int n = std::min (count, kFftSize);
        juce::FloatVectorOperations::copy (fftScratch.data(), samples + (count - n), n);
    }
    else
    {
        // 7-tap triangle (two cascaded 4-sample boxcars): double zeros at fs/4 and fs/2, which are exactly
        // the frequencies that alias onto 0-300 Hz after 4x decimation. Unity gain at DC.
        static constexpr float tri[7]{ 1.0f, 2.0f, 3.0f, 4.0f, 3.0f, 2.0f, 1.0f };
        const int start = count - kFftSize * decimation;
        for (int j = 0; j < kFftSize; ++j)
        {
            const int c = start + j * decimation;
            float acc = 0.0f;
            for (int t = 0; t < 7; ++t)
                acc += tri[t] * samples[std::clamp (c - t, 0, count - 1)];
            fftScratch[(std::size_t) j] = acc * (1.0f / 16.0f);
        }
    }
    window.multiplyWithWindowingTable (fftScratch.data(), (std::size_t) kFftSize);
    fft.performFrequencyOnlyForwardTransform (fftScratch.data(), true);

    // Hann-windowed full-scale sine peaks at N/4; calm studio falloff (~26 dB/s at 30 fps)
    const float norm = 4.0f / (float) kFftSize;
    for (std::size_t i = 0; i < smoothedDb.size(); ++i)
    {
        const float db = juce::Decibels::gainToDecibels (fftScratch[i] * norm, kSilentFloor);
        smoothedDb[i] =
            db > smoothedDb[i] ? (0.65f * db + 0.35f * smoothedDb[i]) : std::max (db, smoothedDb[i] - 0.88f);
    }
}

void EqCanvas::pushSpectra (const std::array<float, justEqProcessor::kSpecHistory>& pre,
                            const std::array<float, justEqProcessor::kSpecHistory>& post,
                            const std::array<float, justEqProcessor::kSpecHistory>& sc, bool scActive)
{
    static_assert (justEqProcessor::kSpecHistory >= kFftSize * kBassDecimation);
    computeFftInto (pre.data(), (int) pre.size(), preSpecDb, false);
    computeFftInto (post.data(), (int) post.size(), postSpecDb, false);
    computeFftInto (sc.data(), (int) sc.size(), scSpecDb, !scActive);
    computeFftInto (pre.data(), (int) pre.size(), preBassDb, false, kBassDecimation);
    computeFftInto (post.data(), (int) post.size(), postBassDb, false, kBassDecimation);
    computeFftInto (sc.data(), (int) sc.size(), scBassDb, !scActive, kBassDecimation);
    hasScSpec = scActive;
    repaint();
}

juce::Rectangle<float> EqCanvas::plotArea() const
{
    return getLocalBounds()
        .toFloat()
        .reduced (14.0f, 8.0f)
        .withTrimmedTop (18.0f)
        .withTrimmedRight (36.0f)
        .withTrimmedBottom (16.0f);
}

float EqCanvas::displaySpanDb() const
{
    static constexpr float spans[4]{ 6.0f, 12.0f, 18.0f, 30.0f };
    return spans[juce::jlimit (0, 3, tel.displayRangeIdx)];
}

float EqCanvas::tiltDbPerOct() const
{
    static constexpr float tilts[3]{ 0.0f, 3.0f, 4.5f };
    return tilts[juce::jlimit (0, 2, tel.analyzerTiltIdx)];
}

float EqCanvas::xFromHz (float hz) const
{
    const auto p = plotArea();
    const float norm = juce::mapFromLog10 (juce::jlimit (kMinHz, kMaxHz, hz), kMinHz, kMaxHz);
    return juce::jmap (norm, p.getX(), p.getRight());
}

float EqCanvas::hzFromX (float x) const
{
    const auto p = plotArea();
    if (p.getWidth() < 1.0f) return kMinHz;
    const float t = juce::jlimit (0.0f, 1.0f, (x - p.getX()) / p.getWidth());
    return juce::mapToLog10 (t, kMinHz, kMaxHz);
}

float EqCanvas::yFromDb (float db) const
{
    const auto p = plotArea();
    const float span = displaySpanDb();
    return juce::jmap (juce::jlimit (-span, span, db), -span, span, p.getBottom(), p.getY());
}

float EqCanvas::dbFromY (float y) const
{
    const auto p = plotArea();
    if (p.getHeight() < 1.0f) return 0.0f;
    const float span = displaySpanDb();
    return juce::jmap (y, p.getBottom(), p.getY(), -span, span);
}

float EqCanvas::nodeDisplayGainDb (int idx) const
{
    const auto& b = tel.params.bands[(std::size_t) idx];
    if (!justeq::shapeUsesGain (b.shape)) return 0.0f;
    const float sign = tel.params.invert ? -1.0f : 1.0f;
    return b.gainDb * tel.params.gainScale * sign;
}

juce::Point<float> EqCanvas::nodePos (int idx) const
{
    const auto& b = tel.params.bands[(std::size_t) idx];
    return { xFromHz (b.freqHz), yFromDb (nodeDisplayGainDb (idx)) };
}

int EqCanvas::hitNode (juce::Point<float> pos) const
{
    int bestIdx = -1;
    float bestDist = 15.0f;
    // Prefer currently selected band on tie
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int i = 0; i < justeq::kMaxBands; ++i)
        {
            if ((pass == 0) != (i == selectedBand)) continue;
            if (!tel.params.bands[(std::size_t) i].active) continue;
            const float d = pos.getDistanceFrom (nodePos (i));
            if (d < bestDist)
            {
                bestDist = d;
                bestIdx = i;
            }
        }
    }
    return bestIdx;
}

void EqCanvas::paint (juce::Graphics& g)
{
    const auto outer = getLocalBounds().toFloat();
    g.setColour (Palette::panelFill);
    g.fillRoundedRectangle (outer, 12.0f);
    g.setColour (Palette::panelBorder);
    g.drawRoundedRectangle (outer.reduced (0.5f), 12.0f, 1.0f);

    const auto headerArea = outer.reduced (14.0f, 6.0f).withHeight (16.0f);
    const auto plot = plotArea();
    const double sr = std::max (8000.0, tel.sampleRate);
    const float binHz = (float) (sr / (double) kFftSize);
    const float span = displaySpanDb();
    const float tilt = tiltDbPerOct();
    const bool bypassed = tel.params.bypass;

    // 1. Frequency & dB grid
    g.setFont (font (Weight::Regular, 10.0f));
    for (float hz : { 30.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f, 16000.0f })
    {
        const float x = xFromHz (hz);
        g.setColour (juce::Colours::white.withAlpha (hz == 100.0f || hz == 1000.0f || hz == 10000.0f ? 0.07f : 0.038f));
        g.drawVerticalLine (juce::roundToInt (x), plot.getY(), plot.getBottom());
        if (hz >= 50.0f && hz <= 10000.0f)
        {
            g.setColour (Palette::faint);
            const auto lbl = hz >= 1000.0f ? juce::String ((int) (hz / 1000.0f)) + "k" : juce::String ((int) hz);
            g.drawText (lbl, juce::Rectangle<float> (x - 16.0f, plot.getBottom() + 3.0f, 32.0f, 12.0f),
                        juce::Justification::centred, false);
        }
    }

    const float step = span <= 6.5f ? 3.0f : (span <= 12.5f ? 6.0f : (span <= 18.5f ? 6.0f : 10.0f));
    for (float db = -span; db <= span + 0.01f; db += step)
    {
        if (std::fabs (db) > span + 0.01f) continue;
        const float y = yFromDb (db);
        g.setColour (juce::Colours::white.withAlpha (std::fabs (db) < 0.01f ? 0.13f : 0.042f));
        g.drawHorizontalLine (juce::roundToInt (y), plot.getX(), plot.getRight());
        if (std::fabs (db) < span - 0.5f || std::fabs (db) < 0.01f)
        {
            g.setColour (std::fabs (db) < 0.01f ? Palette::dim : Palette::faint);
            const auto lbl = db > 0.5f ? ("+" + juce::String ((int) db)) : juce::String ((int) db);
            g.drawText (lbl, juce::Rectangle<float> (plot.getRight() + 4.0f, y - 6.0f, 30.0f, 12.0f),
                        juce::Justification::centredRight, false);
        }
    }

    // 2. Live dual-FFT Pre / Post / External Sidechain Spectra + Collision Haze
    {
        juce::Graphics::ScopedSaveState clipState (g);
        g.reduceClipRegion (plot.toNearestInt());

        const int cols = std::clamp ((int) (plot.getWidth() / 3.0f), 96, kMaxSpecCols);
        auto peakIn = [&] (const std::vector<float>& spec, float x, float bin) -> float
        {
            const float halfW = plot.getWidth() / (float) cols * 0.65f;
            const int b0 = juce::jlimit (1, (int) spec.size() - 1, (int) std::floor (hzFromX (x - halfW) / bin));
            const int b1 = juce::jlimit (b0, (int) spec.size() - 1, (int) std::ceil (hzFromX (x + halfW) / bin));
            return juce::FloatVectorOperations::findMaximum (spec.data() + b0, b1 - b0 + 1);
        };
        // Bass FFT below 250 Hz, full-rate FFT above 350 Hz, log-frequency crossfade in between
        auto sampleSpec = [&] (const std::vector<float>& spec, const std::vector<float>& bass, float x) -> float
        {
            const float fc = hzFromX (x);
            const float t = juce::jlimit (0.0f, 1.0f, std::log2 (fc / 250.0f) / std::log2 (350.0f / 250.0f));
            const float pk = t >= 1.0f   ? peakIn (spec, x, binHz)
                             : t <= 0.0f ? peakIn (bass, x, binHz / (float) kBassDecimation)
                                         : (1.0f - t) * peakIn (bass, x, binHz / (float) kBassDecimation) +
                                               t * peakIn (spec, x, binHz);
            if (pk <= -135.0f) return -140.0f;
            return pk + tilt * std::log2 (std::max (20.0f, fc) / 1000.0f);
        };

        auto specY = [&plot] (float db)
        {
            return juce::jmap (juce::jlimit (kSpecFloorDb, kSpecCeilDb, db), kSpecFloorDb, kSpecCeilDb, plot.getBottom(),
                               plot.getY());
        };

        // Another justEq instance as the Smart Unmask target: draw its shared 1/3-octave spectrum like a
        // sidechain. Band energy -> per-FFT-bin display level: -10 log10(bins per band / 3) plus peak headroom.
        const bool showPeer = !hasScSpec && tel.peerActive;
        const bool showSc = hasScSpec || showPeer;
        auto peerDisplayDb = [&] (float hz)
        {
            const float pos =
                juce::jlimit (0.0f, (float) justeq::kThirdOctBands - 1.001f, 3.0f * std::log2 (hz / 20.0f));
            const int i0 = (int) pos;
            const float t = pos - (float) i0;
            const float db = (1.0f - t) * tel.peerBandDb[(std::size_t) i0] + t * tel.peerBandDb[(std::size_t) i0 + 1];
            const float binsPerBand = std::max (1.0f, 0.2316f * hz / binHz);
            return db - 10.0f * std::log10 (binsPerBand / 3.0f) + 2.0f +
                   tilt * std::log2 (std::max (20.0f, hz) / 1000.0f);
        };

        for (int i = 0; i <= cols; ++i)
        {
            const float x = plot.getX() + plot.getWidth() * (float) i / (float) cols;
            colX[(std::size_t) i] = x;
            preD[(std::size_t) i] = sampleSpec (preSpecDb, preBassDb, x);
            const float pd = sampleSpec (postSpecDb, postBassDb, x);
            scD[(std::size_t) i] = hasScSpec  ? sampleSpec (scSpecDb, scBassDb, x)
                                   : showPeer ? peerDisplayDb (hzFromX (x))
                                              : (kSpecFloorDb - 12.0f);
            preY[(std::size_t) i] = specY (preD[(std::size_t) i]);
            postY[(std::size_t) i] = specY (pd);
            scY[(std::size_t) i] = specY (scD[(std::size_t) i]);
        }

        // Light 3-tap visual smoothing so low-frequency bins look smooth like a mastering analyzer
        auto smooth3 = [this, cols] (std::array<float, kMaxSpecCols + 1>& arr)
        {
            std::copy_n (arr.data(), cols + 1, smoothScratch.data());
            for (int i = 1; i < cols; ++i)
                arr[(std::size_t) i] = 0.25f * smoothScratch[(std::size_t) (i - 1)] +
                                       0.50f * smoothScratch[(std::size_t) i] +
                                       0.25f * smoothScratch[(std::size_t) (i + 1)];
        };
        smooth3 (preY);
        smooth3 (postY);
        if (showSc) smooth3 (scY);

        // Masking collision vertical haze (when Ext SC or the target instance overlaps Main strongly)
        if (showSc)
        {
            const float colW = plot.getWidth() / (float) cols + 1.0f;
            for (int i = 0; i <= cols; ++i)
            {
                const float dMain = preD[(std::size_t) i];
                const float dSc = scD[(std::size_t) i];
                const float minD = std::min (dMain, dSc);
                const float diff = std::fabs (dMain - dSc);
                if (minD > -56.0f && diff < 10.0f)
                {
                    const float strength = juce::jlimit (0.0f, 1.0f, (minD + 56.0f) / 34.0f) *
                                           juce::jlimit (0.0f, 1.0f, 1.0f - diff / 10.0f);
                    const float topY = std::min (preY[(std::size_t) i], scY[(std::size_t) i]);
                    const float h = plot.getBottom() - topY;
                    if (h > 0.0f)
                    {
                        const float x0 = colX[(std::size_t) i] - colW * 0.5f;
                        const float h1 = h * 0.35f;
                        const float h2 = h * 0.35f;
                        const float h3 = h - h1 - h2;
                        g.setColour (Palette::collision.withAlpha (0.26f * strength));
                        g.fillRect (x0, topY, colW, h1);
                        g.setColour (Palette::collision.withAlpha (0.14f * strength));
                        g.fillRect (x0, topY + h1, colW, h2);
                        g.setColour (Palette::collision.withAlpha (0.05f * strength));
                        g.fillRect (x0, topY + h1 + h2, colW, h3);
                    }
                }
            }
        }

        // Pre-EQ translucent fill
        juce::Path prePath, postFill, postStroke, scStroke;
        prePath.startNewSubPath (colX[0], plot.getBottom());
        postFill.startNewSubPath (colX[0], plot.getBottom());
        for (int i = 0; i <= cols; ++i)
        {
            const auto idx = (std::size_t) i;
            prePath.lineTo (colX[idx], preY[idx]);
            postFill.lineTo (colX[idx], postY[idx]);
            if (i == 0)
            {
                postStroke.startNewSubPath (colX[idx], postY[idx]);
                scStroke.startNewSubPath (colX[idx], scY[idx]);
            }
            else
            {
                postStroke.lineTo (colX[idx], postY[idx]);
                scStroke.lineTo (colX[idx], scY[idx]);
            }
        }
        prePath.lineTo (colX[(std::size_t) cols], plot.getBottom());
        prePath.closeSubPath();
        postFill.lineTo (colX[(std::size_t) cols], plot.getBottom());
        postFill.closeSubPath();

        g.setColour (juce::Colours::white.withAlpha (0.045f));
        g.fillPath (prePath);

        g.setGradientFill (juce::ColourGradient (Palette::text.withAlpha (0.11f), plot.getX(), plot.getY(),
                                                 Palette::text.withAlpha (0.01f), plot.getX(), plot.getBottom(),
                                                 false));
        g.fillPath (postFill);
        g.setColour (Palette::text.withAlpha (0.34f));
        g.strokePath (postStroke, juce::PathStrokeType (1.0f));

        if (showSc)
        {
            g.setColour (Palette::scLine.withAlpha (0.58f));
            if (showPeer)
            {
                juce::Path dashed;
                const float dashes[]{ 5.0f, 3.0f };
                juce::PathStrokeType (1.15f).createDashedStroke (dashed, scStroke, dashes, 2);
                g.fillPath (dashed);
            }
            else
            {
                g.strokePath (scStroke, juce::PathStrokeType (1.15f));
            }
        }

        // 3. Selected band translucent fill + Combined static & dynamic EQ curves
        const float yZero = yFromDb (0.0f);
        const std::array<float, justeq::kMaxBands> zeroDyn{};
        // Spectral bands (and Tame) act per frequency, so the live curve uses the engine's measured reduction
        // curve for them instead of a band-shaped dip.
        auto curveDyn = tel.bandDynDb;
        for (int b = 0; b < justeq::kMaxBands; ++b)
            if (tel.params.bands[(std::size_t) b].dynSpectral) curveDyn[(std::size_t) b] = 0.0f;
        const bool spectralLive =
            std::any_of (tel.spectralDb.begin(), tel.spectralDb.end(), [] (float v) { return v < -0.08f; });
        auto spectralAt = [&] (double hz)
        {
            constexpr int pts = justeq::SpectralDynamics::kDisplayPoints;
            const double pos = juce::jlimit (0.0, (double) pts - 1.001,
                                             juce::mapFromLog10 (std::clamp (hz, 20.0, 20000.0), 20.0, 20000.0) *
                                                 (pts - 1));
            const int i0 = (int) pos;
            const double t = pos - i0;
            return (float) ((1.0 - t) * tel.spectralDb[(std::size_t) i0] + t * tel.spectralDb[(std::size_t) i0 + 1]);
        };
        bool anyLiveDyn = spectralLive;
        for (int b = 0; b < justeq::kMaxBands; ++b)
            if (tel.params.bands[(std::size_t) b].active && !tel.params.bands[(std::size_t) b].bypass &&
                std::fabs (curveDyn[(std::size_t) b]) > 0.08f)
                anyLiveDyn = true;

        if (selectedBand >= 0 && selectedBand < justeq::kMaxBands &&
            tel.params.bands[(std::size_t) selectedBand].active)
        {
            const auto& sb = tel.params.bands[(std::size_t) selectedBand];
            const auto bandCol = Palette::forBand (selectedBand);
            juce::Path bandFill, bandLine;
            bandFill.startNewSubPath (colX[0], yZero);
            for (int i = 0; i <= cols; ++i)
            {
                const float x = colX[(std::size_t) i];
                const float resp =
                    justeq::EqEngine::bandResponseDb (sb, curveDyn[(std::size_t) selectedBand], tel.params.gainScale,
                                                      tel.params.invert, hzFromX (x), sr, tel.params.phaseMode);
                const float y = yFromDb (resp);
                bandFill.lineTo (x, y);
                if (i == 0)
                    bandLine.startNewSubPath (x, y);
                else
                    bandLine.lineTo (x, y);
            }
            bandFill.lineTo (colX[(std::size_t) cols], yZero);
            bandFill.closeSubPath();
            const float alphaMul = (bypassed || sb.bypass) ? 0.35f : 1.0f;
            g.setColour (bandCol.withAlpha (0.14f * alphaMul));
            g.fillPath (bandFill);
            g.setColour (bandCol.withAlpha (0.55f * alphaMul));
            g.strokePath (bandLine, juce::PathStrokeType (1.2f));
        }

        // Combined static & live dynamic EQ curves
        juce::Path staticCurve, dynCurve, dynRibbon;
        for (int i = 0; i <= cols; ++i)
        {
            const float x = colX[(std::size_t) i];
            const double hz = hzFromX (x);
            const float stDb = justeq::EqEngine::totalResponseDb (tel.params, zeroDyn, hz, sr);
            const float dyDb = anyLiveDyn ? justeq::EqEngine::totalResponseDb (tel.params, curveDyn, hz, sr) +
                                                (spectralLive ? spectralAt (hz) : 0.0f)
                                          : stDb;
            statCurveY[(std::size_t) i] = yFromDb (stDb);
            liveCurveY[(std::size_t) i] = yFromDb (dyDb);
            if (i == 0)
            {
                staticCurve.startNewSubPath (x, statCurveY[0]);
                dynCurve.startNewSubPath (x, liveCurveY[0]);
            }
            else
            {
                staticCurve.lineTo (x, statCurveY[(std::size_t) i]);
                dynCurve.lineTo (x, liveCurveY[(std::size_t) i]);
            }
        }

        if (anyLiveDyn && !bypassed)
        {
            dynRibbon.startNewSubPath (colX[0], statCurveY[0]);
            for (int i = 1; i <= cols; ++i)
                dynRibbon.lineTo (colX[(std::size_t) i], statCurveY[(std::size_t) i]);
            for (int i = cols; i >= 0; --i)
                dynRibbon.lineTo (colX[(std::size_t) i], liveCurveY[(std::size_t) i]);
            dynRibbon.closeSubPath();
            g.setColour (Palette::dynGlow.withAlpha (0.19f));
            g.fillPath (dynRibbon);

            g.setColour (Palette::accentTo.withAlpha (0.45f));
            g.strokePath (staticCurve,
                          juce::PathStrokeType (1.35f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (Palette::dynGlow);
            g.strokePath (dynCurve,
                          juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else
        {
            // Subtle glow beneath combined curve
            g.setColour ((bypassed ? Palette::faint : Palette::accentTo).withAlpha (bypassed ? 0.55f : 0.18f));
            if (!bypassed)
                g.strokePath (staticCurve,
                              juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (bypassed ? Palette::faint : Palette::accentTo);
            g.strokePath (staticCurve,
                          juce::PathStrokeType (2.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    }

    // 4. Interactive Band Handles (outside plot clip so top/bottom handles never clip awkwardly)
    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        const auto& b = tel.params.bands[(std::size_t) i];
        if (!b.active) continue;

        const auto pt = nodePos (i);
        const auto col = Palette::forBand (i);
        const bool isSel = (i == selectedBand);
        const bool isHot = (i == hoverBand || i == dragBand);
        const bool isSolo = (i == tel.soloBand);
        const float alpha = (bypassed || b.bypass) ? 0.42f : 1.0f;

        // Vertical Dynamic Range whisker & live moving indicator
        if (justeq::shapeUsesGain (b.shape) && std::fabs (b.dynRangeDb) > 0.05f)
        {
            const float sign = tel.params.invert ? -1.0f : 1.0f;
            const float baseG = nodeDisplayGainDb (i);
            const float rangeY = b.dynSpectral ? yFromDb (baseG - std::fabs (b.dynRangeDb) * tel.params.gainScale)
                                               : yFromDb (baseG + b.dynRangeDb * tel.params.gainScale * sign);
            const float liveY = yFromDb (baseG + tel.bandDynDb[(std::size_t) i]);

            g.setColour (col.withAlpha (0.36f * alpha));
            g.drawLine (pt.x, pt.y, pt.x, rangeY, 1.5f);
            g.drawLine (pt.x - 4.0f, rangeY, pt.x + 4.0f, rangeY, 1.4f);

            if (std::fabs (tel.bandDynDb[(std::size_t) i]) > 0.06f && !bypassed && !b.bypass)
            {
                g.setColour (Palette::dynGlow);
                g.drawLine (pt.x, pt.y, pt.x, liveY, 2.4f);
                g.fillEllipse (pt.x - 3.2f, liveY - 3.2f, 6.4f, 6.4f);
            }
        }

        const float r = isSel ? 9.5f : (isHot ? 8.5f : 7.5f);
        if (isSel || isHot || isSolo)
        {
            g.setColour ((isSolo ? Palette::warn : col).withAlpha (isSel ? 0.28f : 0.20f));
            g.fillEllipse (pt.x - r - 5.0f, pt.y - r - 5.0f, (r + 5.0f) * 2.0f, (r + 5.0f) * 2.0f);
        }

        if (b.bypass)
        {
            g.setColour (Palette::bgBottom);
            g.fillEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
            g.setColour (col.withAlpha (0.55f));
            g.drawEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f, 1.5f);
        }
        else
        {
            g.setColour (col.withAlpha (alpha));
            g.fillEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
            if (isSel)
            {
                g.setColour (Palette::text);
                g.drawEllipse (pt.x - r - 0.8f, pt.y - r - 0.8f, (r + 0.8f) * 2.0f, (r + 0.8f) * 2.0f, 1.4f);
            }
        }

        g.setFont (font (Weight::SemiBold, isSel ? 10.5f : 9.5f));
        g.setColour (b.bypass ? col.withAlpha (0.7f) : Palette::bgBottom);
        g.drawText (juce::String (i + 1), juce::Rectangle<float> (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f),
                    juce::Justification::centred, false);

        const char* stTag = shortStereoTag (b.stereo);
        if (stTag[0] != '\0')
        {
            g.setFont (capsFont (8.2f));
            g.setColour (col.withAlpha (0.9f * alpha));
            const float tagY = pt.y - plot.getY() < 22.0f ? pt.y + r + 2.0f : pt.y - r - 12.0f;
            g.drawText (stTag, juce::Rectangle<float> (pt.x - 10.0f, tagY, 20.0f, 10.0f), juce::Justification::centred,
                        false);
        }
    }

    // 5. Top Canvas Readout Strip (selected/hovered band details OR interaction hint)
    const int shown = dragBand >= 0 ? dragBand : (hoverBand >= 0 ? hoverBand : selectedBand);
    const auto sep = juce::String::fromUTF8 ("  \xc2\xb7  ");
    if (shown >= 0 && shown < justeq::kMaxBands && tel.params.bands[(std::size_t) shown].active)
    {
        const auto& b = tel.params.bands[(std::size_t) shown];
        static const char* slopes[6]{ "6 dB/oct", "12 dB/oct", "18 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct" };
        juce::String info = "BAND " + juce::String (shown + 1) + sep +
                            juce::String (justeq::shapeName (b.shape)).toUpperCase() + sep + fmtHz (b.freqHz);
        if (justeq::shapeUsesGain (b.shape))
            info += sep + fmtSignedDb (b.gainDb);
        else if (b.shape == justeq::BandShape::LowCut || b.shape == justeq::BandShape::HighCut)
            info += sep + slopes[b.slopeIdx];
        info += sep + "Q " + juce::String (b.q, 2);
        if (justeq::shapeUsesGain (b.shape) && std::fabs (b.dynRangeDb) > 0.05f)
            info += sep + "DYN " + fmtSignedDb (b.dynRangeDb) + (b.dynExtSc ? " (EXT SC)" : "");
        if (b.stereo != justeq::BandStereo::Stereo)
            info += sep + juce::String (justeq::stereoName (b.stereo)).toUpperCase();
        if (b.bypass) info += sep + "BYPASSED";

        g.setFont (font (Weight::Regular, 11.2f));
        g.setColour (Palette::text);
        g.drawText (info, headerArea.withTrimmedRight (160.0f), juce::Justification::centredLeft, true);
    }
    else
    {
        g.setFont (font (Weight::Regular, 11.0f));
        g.setColour (Palette::faint);
        g.drawText (juce::String::fromUTF8 ("Double-click to add band  \xc2\xb7  drag Freq / Gain  \xc2\xb7  Alt+drag "
                                            "Dyn  \xc2\xb7  wheel Q / Slope"),
                    headerArea.withTrimmedRight (150.0f), juce::Justification::centredLeft, true);
    }

    // Top-right status badge inside canvas
    {
        juce::String rightTag;
        juce::Colour tagCol = Palette::dim;
        if (tel.soloBand >= 0 && tel.soloBand < justeq::kMaxBands &&
            tel.params.bands[(std::size_t) tel.soloBand].active)
        {
            rightTag = "SOLO BAND " + juce::String (tel.soloBand + 1);
            tagCol = Palette::warn;
        }
        else if (bypassed)
        {
            rightTag = "BYPASSED";
            tagCol = Palette::warn;
        }
        else if (tel.params.listen == justeq::ListenMode::Delta)
        {
            rightTag = "LISTEN  DELTA";
            tagCol = Palette::accentTo;
        }
        else if (tel.params.listen == justeq::ListenMode::Sidechain)
        {
            rightTag = "LISTEN  SIDECHAIN";
            tagCol = Palette::scLine;
        }
        else if (hasScSpec)
        {
            rightTag = "EXT SC  COLLISION";
            tagCol = Palette::collision;
        }
        else if (tel.peerActive)
        {
            rightTag = "UNMASK TARGET  COLLISION";
            tagCol = Palette::collision;
        }
        if (rightTag.isNotEmpty())
        {
            g.setFont (capsFont (9.5f));
            g.setColour (tagCol);
            g.drawText (rightTag, headerArea, juce::Justification::centredRight, false);
        }
    }

    // 6. Smart Learn Frosted Overlay Pill (centered cleanly while listening)
    if (tel.learning)
    {
        const float heardSec = tel.learnProgress * (float) justEqProcessor::kLearnFramesNeeded * 0.01f;
        const bool canFinish = heardSec >= 3.0f;
        const auto pill = plot.withSizeKeepingCentre (360.0f, 54.0f);

        g.setColour (juce::Colour (0xe218191d));
        g.fillRoundedRectangle (pill, 12.0f);
        g.setColour (Palette::accentTo.withAlpha (0.45f));
        g.drawRoundedRectangle (pill, 12.0f, 1.0f);

        auto textR = pill.reduced (16.0f, 8.0f);
        const juce::String title = tel.waitingForAudio
                                       ? "PLAY AUDIO TO LEARN"
                                       : (tel.sidechainActive ? "LISTENING FOR COLLISIONS" : "LISTENING TO TRACK");
        const juce::String sub = tel.waitingForAudio
                                     ? juce::String::fromUTF8 ("Paused \xe2\x80\x94 waiting for audio above -58 dBFS")
                                     : (juce::String (heardSec, 1) + " / 15.0 s" +
                                        (canFinish ? (sep + "Press Finish when ready") : juce::String()));

        g.setFont (capsFont (9.5f));
        g.setColour (Palette::accentTo);
        g.drawText (title, textR.withHeight (13.0f), juce::Justification::centred, false);

        g.setFont (font (Weight::Regular, 12.0f));
        g.setColour (Palette::text);
        g.drawText (sub, textR.withTrimmedTop (14.0f).withHeight (16.0f), juce::Justification::centred, false);

        auto bar = textR.removeFromBottom (4.0f);
        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.fillRoundedRectangle (bar, 2.0f);
        const float w = bar.getWidth() * juce::jlimit (0.02f, 1.0f, tel.learnProgress);
        g.setGradientFill (juce::ColourGradient (Palette::accentFrom, bar.getX(), bar.getY(), Palette::accentTo,
                                                 bar.getRight(), bar.getY(), false));
        g.fillRoundedRectangle (bar.withWidth (w), 2.0f);
    }
}

void EqCanvas::endActiveDrag()
{
    if (dragBand < 0 || dragMode == DragMode::None || !onEditBand)
    {
        dragBand = -1;
        dragMode = DragMode::None;
        dragHasGain = false;
        return;
    }
    if (dragMode == DragMode::DynRange)
    {
        onEditBand (dragBand, "dyn_range", 0.0f, 2);
    }
    else
    {
        onEditBand (dragBand, "freq", 0.0f, 2);
        if (dragHasGain) onEditBand (dragBand, "gain", 0.0f, 2);
    }
    dragBand = -1;
    dragMode = DragMode::None;
    dragHasGain = false;
}

void EqCanvas::mouseDown (const juce::MouseEvent& e)
{
    endActiveDrag();
    const int hit = hitNode (e.position);

    if (e.mods.isPopupMenu())
    {
        if (hit >= 0)
        {
            selectedBand = hit;
            if (onSelectBand) onSelectBand (hit);
            showNodeMenu (hit);
        }
        return;
    }

    if (hit < 0) return;

    selectedBand = hit;
    if (onSelectBand) onSelectBand (hit);

    if (!onEditBand) return;

    const auto& b = tel.params.bands[(std::size_t) hit];
    dragBand = hit;
    dragStartPos = e.position;
    lastDragPos = e.position;
    dragStartFreq = b.freqHz;
    dragStartGain = b.gainDb;
    dragStartDyn = b.dynRangeDb;
    dragCurrFreq = b.freqHz;
    dragCurrGain = b.gainDb;
    dragCurrDyn = b.dynRangeDb;
    dragHasGain = justeq::shapeUsesGain (b.shape);

    if (e.mods.isAltDown() && dragHasGain)
    {
        dragMode = DragMode::DynRange;
        onEditBand (hit, "dyn_range", b.dynRangeDb, 0);
    }
    else
    {
        dragMode = DragMode::FreqGain;
        onEditBand (hit, "freq", b.freqHz, 0);
        if (dragHasGain) onEditBand (hit, "gain", b.gainDb, 0);
    }
    repaint();
}

void EqCanvas::mouseDrag (const juce::MouseEvent& e)
{
    if (dragBand < 0 || dragBand >= justeq::kMaxBands || dragMode == DragMode::None || !onEditBand) return;
    if (!tel.params.bands[(std::size_t) dragBand].active)
    {
        endActiveDrag();
        return;
    }

    const auto p = plotArea();
    const float fine = e.mods.isShiftDown() ? 0.2f : 1.0f;
    const float inv = tel.params.invert ? -1.0f : 1.0f;
    const bool allowGainEdit = tel.params.gainScale >= 0.01f;
    const float scale = std::max (0.01f, tel.params.gainScale);
    const float stepDx = (e.position.x - lastDragPos.x) * fine;
    const float stepDy = (lastDragPos.y - e.position.y) * fine;
    lastDragPos = e.position;

    if (dragMode == DragMode::DynRange)
    {
        if (!allowGainEdit) return;
        const float deltaDb = stepDy / std::max (1.0f, p.getHeight() * 0.5f) * displaySpanDb() / scale * inv;
        dragCurrDyn = juce::jlimit (-24.0f, 24.0f, dragCurrDyn + deltaDb);
        onEditBand (dragBand, "dyn_range", dragCurrDyn, 1);
        return;
    }

    if (e.mods.isShiftDown())
    {
        dragCurrFreq = hzFromX (xFromHz (dragCurrFreq) + stepDx);
        onEditBand (dragBand, "freq", dragCurrFreq, 1);
        if (dragHasGain && allowGainEdit)
        {
            const float deltaDb = stepDy / std::max (1.0f, p.getHeight() * 0.5f) * displaySpanDb() / scale * inv;
            dragCurrGain = juce::jlimit (-24.0f, 24.0f, dragCurrGain + deltaDb);
            onEditBand (dragBand, "gain", dragCurrGain, 1);
        }
    }
    else
    {
        dragCurrFreq = hzFromX (e.position.x);
        onEditBand (dragBand, "freq", dragCurrFreq, 1);
        if (dragHasGain && allowGainEdit)
        {
            const float rawDb = dbFromY (e.position.y);
            dragCurrGain = juce::jlimit (-24.0f, 24.0f, rawDb / scale * inv);
            onEditBand (dragBand, "gain", dragCurrGain, 1);
        }
    }
}

void EqCanvas::mouseUp (const juce::MouseEvent&)
{
    endActiveDrag();
    repaint();
}

void EqCanvas::mouseDoubleClick (const juce::MouseEvent& e)
{
    endActiveDrag();
    const int hit = hitNode (e.position);
    if (hit >= 0)
    {
        // Double-click existing node = toggle band bypass
        if (onEditBand)
        {
            const float nextByp = tel.params.bands[(std::size_t) hit].bypass ? 0.0f : 1.0f;
            onEditBand (hit, "bypass", nextByp, 0);
            onEditBand (hit, "bypass", nextByp, 1);
            onEditBand (hit, "bypass", nextByp, 2);
        }
        return;
    }

    // Double-click empty spectrum = add smart-shaped band at cursor
    if (!plotArea().contains (e.position) || !onAddBand) return;

    const float hz = hzFromX (e.position.x);
    const float db = juce::jlimit (-18.0f, 18.0f, dbFromY (e.position.y));
    justeq::BandShape shape = justeq::BandShape::Bell;
    if (hz < 45.0f && std::fabs (db) < 3.5f)
        shape = justeq::BandShape::LowCut;
    else if (hz > 15500.0f && std::fabs (db) < 3.5f)
        shape = justeq::BandShape::HighCut;
    else if (hz < 95.0f)
        shape = justeq::BandShape::LowShelf;
    else if (hz > 10500.0f)
        shape = justeq::BandShape::HighShelf;

    onAddBand (shape, hz, justeq::shapeUsesGain (shape) ? db : 0.0f);
}

void EqCanvas::mouseMove (const juce::MouseEvent& e)
{
    const int h = hitNode (e.position);
    if (h != hoverBand)
    {
        hoverBand = h;
        setMouseCursor (h >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void EqCanvas::mouseExit (const juce::MouseEvent&)
{
    if (hoverBand >= 0)
    {
        hoverBand = -1;
        setMouseCursor (juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void EqCanvas::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (std::fabs (wheel.deltaY) < 1.0e-4f || !onEditBand) return;
    int idx = hitNode (e.position);
    if (idx < 0) idx = selectedBand;
    if (idx < 0 || idx >= justeq::kMaxBands || !tel.params.bands[(std::size_t) idx].active) return;

    const auto& b = tel.params.bands[(std::size_t) idx];
    const bool up = wheel.deltaY > 0.0f;
    if ((b.shape == justeq::BandShape::LowCut || b.shape == justeq::BandShape::HighCut) && !e.mods.isShiftDown())
    {
        const float nextSlope = (float) juce::jlimit (0, 5, b.slopeIdx + (up ? 1 : -1));
        onEditBand (idx, "slope", nextSlope, 0);
        onEditBand (idx, "slope", nextSlope, 1);
        onEditBand (idx, "slope", nextSlope, 2);
    }
    else
    {
        const float factor = e.mods.isShiftDown() ? 1.04f : 1.14f;
        const float nextQ = juce::jlimit (0.1f, 18.0f, b.q * (up ? factor : 1.0f / factor));
        onEditBand (idx, "q", nextQ, 0);
        onEditBand (idx, "q", nextQ, 1);
        onEditBand (idx, "q", nextQ, 2);
    }
}

void EqCanvas::showNodeMenu (int bandIdx)
{
    if (bandIdx < 0 || bandIdx >= justeq::kMaxBands) return;
    const auto b = tel.params.bands[(std::size_t) bandIdx];

    juce::PopupMenu shapeSub;
    for (int s = 0; s < 9; ++s)
        shapeSub.addItem (100 + s, justeq::shapeName ((justeq::BandShape) s), true, (int) b.shape == s);

    juce::PopupMenu stereoSub;
    for (int st = 0; st < 5; ++st)
        stereoSub.addItem (200 + st, justeq::stereoName ((justeq::BandStereo) st), true, (int) b.stereo == st);

    juce::PopupMenu menu;
    menu.addSectionHeader ("Band " + juce::String (bandIdx + 1));
    menu.addSubMenu ("Shape", shapeSub);
    menu.addSubMenu ("Stereo Placement", stereoSub);
    menu.addSeparator();
    menu.addItem (10, tel.soloBand == bandIdx ? "Stop Solo" : "Solo Band", true, tel.soloBand == bandIdx);
    menu.addItem (11, b.bypass ? "Enable Band" : "Bypass Band", true, b.bypass);
    menu.addItem (12, "Clear Dynamic Range", std::fabs (b.dynRangeDb) > 0.05f);
    menu.addSeparator();
    menu.addItem (20, "Delete Band");

    juce::Component::SafePointer<EqCanvas> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                        [safe, bandIdx, curBypass = b.bypass] (int r)
                        {
                            if (safe == nullptr || r == 0) return;
                            if (r >= 100 && r < 109 && safe->onEditBand)
                            {
                                safe->onEditBand (bandIdx, "shape", (float) (r - 100), 0);
                                safe->onEditBand (bandIdx, "shape", (float) (r - 100), 1);
                                safe->onEditBand (bandIdx, "shape", (float) (r - 100), 2);
                            }
                            else if (r >= 200 && r < 205 && safe->onEditBand)
                            {
                                safe->onEditBand (bandIdx, "stereo", (float) (r - 200), 0);
                                safe->onEditBand (bandIdx, "stereo", (float) (r - 200), 1);
                                safe->onEditBand (bandIdx, "stereo", (float) (r - 200), 2);
                            }
                            else if (r == 10 && safe->onToggleSolo)
                                safe->onToggleSolo (bandIdx);
                            else if (r == 11 && safe->onEditBand)
                            {
                                const float next = curBypass ? 0.0f : 1.0f;
                                safe->onEditBand (bandIdx, "bypass", next, 0);
                                safe->onEditBand (bandIdx, "bypass", next, 1);
                                safe->onEditBand (bandIdx, "bypass", next, 2);
                            }
                            else if (r == 12 && safe->onEditBand)
                            {
                                safe->onEditBand (bandIdx, "dyn_range", 0.0f, 0);
                                safe->onEditBand (bandIdx, "dyn_range", 0.0f, 1);
                                safe->onEditBand (bandIdx, "dyn_range", 0.0f, 2);
                            }
                            else if (r == 20 && safe->onDeleteBand)
                                safe->onDeleteBand (bandIdx);
                        });
}
} // namespace justeq::ui
