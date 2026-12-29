#include "PluginProcessor.h"
#include <algorithm>
#include <cmath>

justEqProcessor::Telemetry justEqProcessor::getTelemetry() const
{
    Telemetry t{};
    t.inputPeakDb = meterInPeakDb.load (std::memory_order_relaxed);
    t.outputPeakDb = meterOutPeakDb.load (std::memory_order_relaxed);
    t.autoGainDb = meterAutoGainDb.load (std::memory_order_relaxed);
    t.tameDb = meterTameDb.load (std::memory_order_relaxed);
    for (std::size_t i = 0; i < t.spectralDb.size(); ++i)
        t.spectralDb[i] = meterSpectralDb[i].load (std::memory_order_relaxed);
    t.inputLufs = meterInLufs.load (std::memory_order_relaxed);
    t.crestDb = meterCrestDb.load (std::memory_order_relaxed);
    t.subRatio = meterSubRatio.load (std::memory_order_relaxed);
    t.latencySamples = reportedLatency.load (std::memory_order_relaxed);
    t.sampleRate = currentSampleRate.load (std::memory_order_relaxed);
    t.sidechainBusConnected = scBusAvailable.load (std::memory_order_relaxed);
    t.sidechainActive = scSignalActive.load (std::memory_order_relaxed);
    t.soloBand = soloBandIndex.load (std::memory_order_relaxed);
    t.detectedProfile = (justeq::SourceProfile) meterDetectedProfile.load (std::memory_order_relaxed);
    t.detectedConfidence = meterDetectedConf.load (std::memory_order_relaxed);
    t.learning = isLearning();
    t.waitingForAudio = waitingAudioState.load (std::memory_order_relaxed);
    t.learnProgress = learnProgressState.load (std::memory_order_relaxed);
    t.params = readParams();
    t.analyzerTiltIdx = std::clamp ((int) std::round (pAnalyzerTilt->load (std::memory_order_relaxed)), 0, 2);
    t.displayRangeIdx = std::clamp ((int) std::round (pDisplayRange->load (std::memory_order_relaxed)), 0, 3);
    for (int i = 0; i < justeq::kMaxBands; ++i)
        t.bandDynDb[(std::size_t) i] = meterBandDynDb[(std::size_t) i].load (std::memory_order_relaxed);

    if (const auto peerName = getUnmaskPeer(); peerName.isNotEmpty() && share != nullptr)
    {
        justeq::InstanceShare::Peer peer;
        if (share->findPeer (peerName, peer))
        {
            t.peerActive = peer.active;
            t.peerBandDb = peer.bandDb;
        }
    }

    // Estimate output LUFS from input LUFS + midband EQ average + auto-gain + output trim
    if (t.inputLufs > -68.0f)
    {
        if (t.params.bypass)
        {
            t.outputLufsEst = t.inputLufs - t.params.inputGainDb;
        }
        else
        {
            float midSum = 0.0f;
            static constexpr double probeHz[5]{ 200.0, 500.0, 1000.0, 2500.0, 6000.0 };
            for (double f : probeHz)
                midSum += justeq::EqEngine::totalResponseDb (t.params, t.bandDynDb, f, t.sampleRate);
            const float avgEqDb = midSum / 5.0f;
            t.outputLufsEst = t.inputLufs + avgEqDb + t.params.outputGainDb + (t.params.autoGain ? t.autoGainDb : 0.0f);
        }
    }
    return t;
}

void justEqProcessor::copySpectrumHistory (std::array<float, kSpecHistory>& preDest,
                                           std::array<float, kSpecHistory>& postDest,
                                           std::array<float, kSpecHistory>& scDest) const
{
    const int w = specRingWrite.load (std::memory_order_acquire);
    for (int i = 0; i < kSpecHistory; ++i)
    {
        const std::size_t idx = (std::size_t) ((w + i) & (kSpecHistory - 1));
        preDest[(std::size_t) i] = preRing[idx].load (std::memory_order_relaxed);
        postDest[(std::size_t) i] = postRing[idx].load (std::memory_order_relaxed);
        scDest[(std::size_t) i] = scRing[idx].load (std::memory_order_relaxed);
    }
}

justEqProcessor::MixSnapshot justEqProcessor::mixSnapshot() const
{
    MixSnapshot m;
    m.selfName = instanceName();
    m.selfActive = ownActive.load (std::memory_order_relaxed);
    for (int b = 0; b < justeq::InstanceShare::kBands; ++b)
        m.selfBandDb[(std::size_t) b] = ownBandDb[(std::size_t) b].load (std::memory_order_relaxed);
    if (share != nullptr) m.peers = share->peers();
    std::sort (m.peers.begin(), m.peers.end(),
               [] (const auto& a, const auto& b) { return a.name.compareNatural (b.name) < 0; });
    return m;
}

juce::StringArray justEqProcessor::peerNames() const
{
    juce::StringArray names;
    if (share != nullptr)
        for (const auto& p : share->peers())
            names.addIfNotAlreadyThere (p.name);
    names.sortNatural();
    return names;
}

void justEqProcessor::setUnmaskPeer (const juce::String& name)
{
    {
        const juce::ScopedLock sl (stateLock);
        unmaskPeer = name;
    }
    sendChangeMessage();
}

juce::String justEqProcessor::instanceName() const
{
    const juce::ScopedLock sl (stateLock);
    if (trackName.isNotEmpty()) return trackName;
    return "justEq " + juce::String::toHexString ((int) (reinterpret_cast<std::uintptr_t> (this) >> 4) & 0xffff)
                           .paddedLeft ('0', 4)
                           .toUpperCase();
}

void justEqProcessor::updateTrackProperties (const TrackProperties& props)
{
    const juce::ScopedLock sl (stateLock);
    trackName = props.name.has_value() ? props.name->trim() : juce::String();
}

justEqProcessor::Warning justEqProcessor::currentWarning (const Telemetry& t)
{
    const bool playing = t.inputLufs > -60.0f && !t.params.bypass && !t.learning;
    Warning w{};

    if (playing)
    {
        // 1. Output clipping check (only in normal Output monitoring when trim has headroom left)
        if (t.outputPeakDb > -0.3f && t.soloBand < 0 && t.params.listen == justeq::ListenMode::Output &&
            t.params.outputGainDb > -23.5f)
        {
            const float targetOut = juce::jmax (-24.0f, t.params.outputGainDb - 3.0f);
            w = { "Output is clipping. Fix: Output -3 dB", "output_gain", targetOut, false, 0.0f };
        }
        else
        {
            // 2. Unfiltered sub rumble on non-bass instruments
            const auto p = t.detectedProfile;
            const bool nonBass = (p == justeq::SourceProfile::Vocal || p == justeq::SourceProfile::Guitar ||
                                  p == justeq::SourceProfile::Keys || p == justeq::SourceProfile::Strings ||
                                  p == justeq::SourceProfile::Horns);
            const float inv = t.params.invert ? -1.0f : 1.0f;
            bool hasLowCut = false;
            int activeCount = 0;
            float maxBoost = 0.0f;
            for (const auto& b : t.params.bands)
            {
                if (!b.active) continue;
                ++activeCount;
                if (b.bypass) continue;
                if (b.shape == justeq::BandShape::LowCut && b.freqHz >= 40.0f) hasLowCut = true;
                if (justeq::shapeUsesGain (b.shape))
                    maxBoost = std::max (maxBoost, b.gainDb * t.params.gainScale * inv);
            }

            if (nonBass && t.detectedConfidence > 0.55f && t.subRatio > 0.42f && !hasLowCut &&
                activeCount < justeq::kMaxBands)
            {
                w = { "Sub rumble detected. Fix: add 80 Hz Low Cut", "lowcut_fix", 0.0f, true, 80.0f };
            }
            else if (maxBoost > 10.0f && !t.params.autoGain)
            {
                w = { "Heavy EQ boost (+" + juce::String (maxBoost, 0) + " dB). Fix: enable Auto-Gain", "auto_gain",
                      1.0f, false, 0.0f };
            }
        }
    }

    if (w.text.isNotEmpty())
    {
        heldWarning = w;
        warnHoldTicks = 90;
    } // ~3 s hold, zero flicker
    else if (warnHoldTicks > 0 && --warnHoldTicks == 0)
        heldWarning = {};
    return heldWarning;
}

void justEqProcessor::applyWarningFix (const Warning& w)
{
    if (w.addLowCut)
    {
        addBand (justeq::BandShape::LowCut, w.lowCutHz, 0.0f, 0.71f, 2, justeq::BandStereo::Stereo);
    }
    else if (auto* param = apvts.getParameter (w.paramId))
    {
        undoManager.beginNewTransaction ("Fix warning");
        param->beginChangeGesture();
        param->setValueNotifyingHost (
            param->convertTo0to1 (param->getNormalisableRange().snapToLegalValue (w.fixValue)));
        param->endChangeGesture();
    }
    heldWarning = {};
    warnHoldTicks = 0;
}
