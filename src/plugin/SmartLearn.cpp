#include "PluginProcessor.h"
#include <algorithm>
#include <cmath>
#include <utility>

void justEqProcessor::cancelLearnInternal()
{
    learnGeneration.fetch_add (1, std::memory_order_acq_rel);
    learningState.store (false, std::memory_order_release);
    learnApplying.store (false, std::memory_order_release);
    learnFinishRequested.store (false, std::memory_order_relaxed);
    learnResetRequested.store (false, std::memory_order_release);
    waitingAudioState.store (false, std::memory_order_relaxed);
    learnProgressState.store (0.0f, std::memory_order_relaxed);
}

void justEqProcessor::startLearn()
{
    learnGeneration.fetch_add (1, std::memory_order_acq_rel);
    learnProgressState.store (0.0f, std::memory_order_relaxed);
    waitingAudioState.store (true, std::memory_order_relaxed);
    learnFinishRequested.store (false, std::memory_order_relaxed);
    learnApplying.store (false, std::memory_order_release);
    learnResetRequested.store (true, std::memory_order_release);
    learningState.store (true, std::memory_order_release);
    notify();
    sendChangeMessage();
}

void justEqProcessor::cancelLearn()
{
    cancelLearnInternal();
    sendChangeMessage();
}

void justEqProcessor::finishLearn()
{
    learnFinishRequested.store (true, std::memory_order_release);
    notify();
}

void justEqProcessor::applyBandsToHost (const std::array<justeq::BandParams, justeq::kMaxBands>& bands,
                                        bool resetGlobals, const juce::String& transactionName)
{
    undoManager.beginNewTransaction (transactionName);

    auto setParam = [this] (const juce::String& id, float plainValue)
    {
        if (auto* param = apvts.getParameter (id))
        {
            const float norm = param->convertTo0to1 (param->getNormalisableRange().snapToLegalValue (plainValue));
            if (std::abs (param->getValue() - norm) > 1.0e-6f)
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost (norm);
                param->endChangeGesture();
            }
        }
    };

    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        const auto& b = bands[(std::size_t) i];
        setParam (bandParamId (i, "active"), b.active ? 1.0f : 0.0f);
        setParam (bandParamId (i, "bypass"), b.bypass ? 1.0f : 0.0f);
        setParam (bandParamId (i, "shape"), (float) (int) b.shape);
        setParam (bandParamId (i, "freq"), b.freqHz);
        setParam (bandParamId (i, "gain"), b.gainDb);
        setParam (bandParamId (i, "q"), b.q);
        setParam (bandParamId (i, "slope"), (float) b.slopeIdx);
        setParam (bandParamId (i, "stereo"), (float) (int) b.stereo);
        setParam (bandParamId (i, "dyn_range"), b.dynRangeDb);
        setParam (bandParamId (i, "dyn_thresh"), b.dynThreshDb);
        setParam (bandParamId (i, "dyn_auto"), b.dynAuto ? 1.0f : 0.0f);
        setParam (bandParamId (i, "dyn_ext_sc"), b.dynExtSc ? 1.0f : 0.0f);
        setParam (bandParamId (i, "dyn_spectral"), b.dynSpectral ? 1.0f : 0.0f);
    }

    if (resetGlobals)
    {
        setParam ("gain_scale", 100.0f);
        setParam ("invert", 0.0f);
        setParam ("listen", 0.0f);
        if (pBypass->load (std::memory_order_relaxed) > 0.5f) setParam ("bypass", 0.0f);
    }
    (void) apvts.copyState();
}

void justEqProcessor::parameterChanged (const juce::String& parameterID, float)
{
    if (parameterID == "phase_mode" || parameterID == "tame" || parameterID == "linear_res" ||
        parameterID.endsWith ("_dyn_spectral") || parameterID.endsWith ("_active") || parameterID.endsWith ("_shape"))
    {
        if (parameterID == "phase_mode" && juce::MessageManager::existsAndIsCurrentThread()) eq.wakeLinearPhase();
        updateLatency (false);
        return;
    }

    if (suppressIntensityCallback.load (std::memory_order_relaxed) > 0) return;

    if (!hasLearned.load (std::memory_order_acquire)) return;

    // Real-time safe: defer lock, explanation formatting, and host parameter writes off audio thread.
    if (juce::MessageManager::existsAndIsCurrentThread())
        applyIntensityUpdate();
    else
        intensityUpdatePending.store (true, std::memory_order_release);
}

void justEqProcessor::applyIntensityUpdate()
{
    if (suppressIntensityCallback.load (std::memory_order_relaxed) != 0 ||
        !hasLearned.load (std::memory_order_acquire))
        return;

    justeq::AiPrediction copy;
    {
        const juce::ScopedLock sl (stateLock);
        copy = learnedPrediction;
    }
    const float intensity = pIntensity->load (std::memory_order_relaxed) * 0.01f;
    const auto scaled = justeq::AiEngine::applyIntensity (copy, intensity);
    const auto newExpl = juce::String (justeq::AiEngine::explain (copy, intensity));
    {
        const juce::ScopedLock sl (stateLock);
        lastExplanation = newExpl;
    }
    applyBandsToHost (scaled, false, "Adjust AI Intensity");
    sendChangeMessage();
}

void justEqProcessor::handleDispatchTick()
{
    if (latencyUpdatePending.exchange (false, std::memory_order_acq_rel))
        setLatencySamples (reportedLatency.load (std::memory_order_relaxed));

    if (intensityUpdatePending.exchange (false, std::memory_order_acq_rel)) applyIntensityUpdate();
}

void justEqProcessor::run()
{
    juce::ScopedNoDenormals noDenormals;
    std::vector<float> tempL (4096), tempR (4096), tempScL (4096), tempScR (4096);
    int framesSinceClassify = 0;
    uint64_t localLearnGen = 0;
    uint64_t localStateGen = 0;
    double localLearnRate = 48000.0;

    // Recent mono audio -> 1/3-octave spectrum published ~10x per second for other justEq instances
    constexpr int kPubLen = 8192;
    std::vector<float> pubRing ((std::size_t) kPubLen, 0.0f), pubLinear ((std::size_t) kPubLen, 0.0f);
    int pubWrite = 0, samplesSincePub = 0;
    juce::int64 lastPubMs = 0;
    std::array<double, justeq::InstanceShare::kBands> pubPow{};
    auto publishSpectrum = [&] (bool force)
    {
        const auto nowMs = juce::Time::currentTimeMillis();
        if (share == nullptr || !share->isAvailable() ||
            (!(force && nowMs - lastPubMs > 500) && samplesSincePub < (int) (0.1 * localLearnRate)))
            return;
        samplesSincePub = 0;
        lastPubMs = nowMs;
        for (int i = 0; i < kPubLen; ++i)
            pubLinear[(std::size_t) i] = pubRing[(std::size_t) ((pubWrite + i) % kPubLen)];
        const auto spec = force ? justeq::SpectralProfile{}
                                : justeq::analyzeSpectrum (pubLinear.data(), nullptr, pubLinear.size(), localLearnRate);
        std::array<float, justeq::InstanceShare::kBands> bands{};
        bool active = false;
        for (int b = 0; b < justeq::InstanceShare::kBands; ++b)
        {
            const double p = spec.valid ? std::pow (10.0, 0.1 * spec.bandAbsDb[(std::size_t) b]) : 0.0;
            pubPow[(std::size_t) b] = 0.5 * pubPow[(std::size_t) b] + 0.5 * p; // ~200 ms smoothing
            bands[(std::size_t) b] = (float) (10.0 * std::log10 (pubPow[(std::size_t) b] + 1.0e-12));
            active = active || bands[(std::size_t) b] > -80.0f;
        }
        share->publish (instanceName(), bands, active);
        for (int b = 0; b < justeq::InstanceShare::kBands; ++b)
            ownBandDb[(std::size_t) b].store (bands[(std::size_t) b], std::memory_order_relaxed);
        ownActive.store (active, std::memory_order_relaxed);

        // While learning against another instance, average its published spectrum over the take
        if (learnPeerName.isNotEmpty() && learningState.load (std::memory_order_acquire) && spec.valid)
        {
            justeq::InstanceShare::Peer peer;
            if (share->findPeer (learnPeerName, peer) && peer.active)
            {
                for (int b = 0; b < justeq::InstanceShare::kBands; ++b)
                    learnPeerPow[(std::size_t) b] += std::pow (10.0, 0.1 * peer.bandDb[(std::size_t) b]);
                ++learnPeerCount;
            }
        }
    };

    while (!threadShouldExit() && !stopWorker.load (std::memory_order_relaxed))
    {
        if (analyzerNeedsPrepare.exchange (false, std::memory_order_acq_rel))
        {
            if (const int stale = audioFifo.getNumReady(); stale > 0) (void) audioFifo.read (stale);
            localLearnRate = currentSampleRate.load (std::memory_order_relaxed);
            analyzer.prepare (localLearnRate);
            learnAudioPendingL.clear();
            learnAudioPendingR.clear();
            learnScPendingL.clear();
            learnScPendingR.clear();
            learnSawExtSc = false;
            learnPeerPow.fill (0.0);
            learnPeerCount = 0;
        }

        if (learnResetRequested.exchange (false, std::memory_order_acq_rel))
        {
            localLearnGen = learnGeneration.load (std::memory_order_acquire);
            localStateGen = stateGeneration.load (std::memory_order_acquire);
            localLearnRate = currentSampleRate.load (std::memory_order_relaxed);
            analyzer.resetLearn();
            learnAudioPendingL.clear();
            learnAudioPendingR.clear();
            learnScPendingL.clear();
            learnScPendingR.clear();
            learnSawExtSc = false;
            learnPeerPow.fill (0.0);
            learnPeerCount = 0;
            learnPeerName = getUnmaskPeer();
            const auto reserveN = (std::size_t) (15.5 * localLearnRate);
            learnAudioPendingL.reserve (reserveN);
            learnAudioPendingR.reserve (reserveN);
            learnScPendingL.reserve (reserveN);
            learnScPendingR.reserve (reserveN);
        }

        const bool validLearnSession = learningState.load (std::memory_order_acquire) &&
                                       !learnResetRequested.load (std::memory_order_acquire) &&
                                       localLearnGen == learnGeneration.load (std::memory_order_acquire);
        const bool finishNow = validLearnSession && learnFinishRequested.load (std::memory_order_acquire) &&
                               analyzer.activeLearnFrames() >= kLearnFramesMin;

        int ready = audioFifo.getNumReady();
        if (ready <= 0 && !finishNow)
        {
            publishSpectrum (true); // keep our heartbeat alive while the host is not processing
            wait (25);
            continue;
        }

        int completedFrames = 0;
        while (ready > 0 && !threadShouldExit() && !stopWorker.load (std::memory_order_relaxed))
        {
            const int chunk = std::min (ready, (int) tempL.size());
            int count = 0;
            {
                const auto scope = audioFifo.read (chunk);
                if (scope.blockSize1 > 0)
                {
                    std::copy_n (fifoMainL.data() + scope.startIndex1, scope.blockSize1, tempL.data());
                    std::copy_n (fifoMainR.data() + scope.startIndex1, scope.blockSize1, tempR.data());
                    std::copy_n (fifoScL.data() + scope.startIndex1, scope.blockSize1, tempScL.data());
                    std::copy_n (fifoScR.data() + scope.startIndex1, scope.blockSize1, tempScR.data());
                }
                if (scope.blockSize2 > 0)
                {
                    std::copy_n (fifoMainL.data() + scope.startIndex2, scope.blockSize2,
                                 tempL.data() + scope.blockSize1);
                    std::copy_n (fifoMainR.data() + scope.startIndex2, scope.blockSize2,
                                 tempR.data() + scope.blockSize1);
                    std::copy_n (fifoScL.data() + scope.startIndex2, scope.blockSize2,
                                 tempScL.data() + scope.blockSize1);
                    std::copy_n (fifoScR.data() + scope.startIndex2, scope.blockSize2,
                                 tempScR.data() + scope.blockSize1);
                }
                count = scope.blockSize1 + scope.blockSize2;
            }
            for (int i = 0; i < count; ++i)
            {
                pubRing[(std::size_t) pubWrite] = 0.5f * (tempL[(std::size_t) i] + tempR[(std::size_t) i]);
                pubWrite = (pubWrite + 1) % kPubLen;
            }
            samplesSincePub += count;
            completedFrames += analyzer.pushSamples (tempL.data(), tempR.data(), (std::size_t) count);
            ready = audioFifo.getNumReady();

            if (learningState.load (std::memory_order_relaxed) &&
                !learnResetRequested.load (std::memory_order_acquire) &&
                localLearnGen == learnGeneration.load (std::memory_order_acquire) &&
                learnAudioPendingL.size() < (std::size_t) (15.0 * localLearnRate) && count > 0)
            {
                auto absPeak = [count] (const float* a, const float* b)
                {
                    const auto mmA = juce::FloatVectorOperations::findMinAndMax (a, count);
                    const auto mmB = juce::FloatVectorOperations::findMinAndMax (b, count);
                    return std::max ({ std::fabs (mmA.getStart()), std::fabs (mmA.getEnd()),
                                       std::fabs (mmB.getStart()), std::fabs (mmB.getEnd()) });
                };
                const float gateLin = juce::Decibels::decibelsToGain (-58.0f);
                if (absPeak (tempL.data(), tempR.data()) > gateLin)
                {
                    learnAudioPendingL.insert (learnAudioPendingL.end(), tempL.begin(), tempL.begin() + count);
                    learnAudioPendingR.insert (learnAudioPendingR.end(), tempR.begin(), tempR.begin() + count);
                    learnScPendingL.insert (learnScPendingL.end(), tempScL.begin(), tempScL.begin() + count);
                    learnScPendingR.insert (learnScPendingR.end(), tempScR.begin(), tempScR.begin() + count);
                    if (absPeak (tempScL.data(), tempScR.data()) > gateLin &&
                        scBusAvailable.load (std::memory_order_relaxed))
                        learnSawExtSc = true;
                }
            }
        }

        publishSpectrum (false);

        if (completedFrames <= 0 && !finishNow) continue;

        const float inLufs = analyzer.recentLufs (60);
        meterInLufs.store (inLufs, std::memory_order_relaxed);
        const bool silentNow = analyzer.recentPeakDb (20) < -58.0f;

        framesSinceClassify += completedFrames;
        if (framesSinceClassify >= 25)
        {
            framesSinceClassify = 0;
            const auto recent = analyzer.computeRecentFeatures (200);
            if (recent.valid)
            {
                justeq::SourceProfile top = justeq::SourceProfile::Auto;
                float conf = 0.0f;
                justeq::AiEngine::classify (recent, top, conf);
                meterCrestDb.store (recent.crestDb, std::memory_order_relaxed);
                meterSubRatio.store (recent.subEnergyRatio, std::memory_order_relaxed);
                meterDetectedProfile.store ((int) top, std::memory_order_relaxed);
                meterDetectedConf.store (conf, std::memory_order_relaxed);
            }
        }

        // Smart Learn / Smart Unmask state machine (15 s active audio, or Finish after 3 s)
        if (learningState.load (std::memory_order_acquire) && !learnResetRequested.load (std::memory_order_acquire) &&
            localLearnGen == learnGeneration.load (std::memory_order_acquire))
        {
            const int activeFrames = analyzer.activeLearnFrames();
            waitingAudioState.store (silentNow && activeFrames < kLearnFramesNeeded, std::memory_order_relaxed);
            const float prog = std::clamp ((float) activeFrames / (float) kLearnFramesNeeded, 0.0f, 1.0f);
            learnProgressState.store (prog, std::memory_order_relaxed);

            if (activeFrames >= kLearnFramesNeeded ||
                (activeFrames >= kLearnFramesMin && learnFinishRequested.load (std::memory_order_acquire)))
            {
                if (localLearnGen != learnGeneration.load (std::memory_order_acquire) ||
                    stopWorker.load (std::memory_order_relaxed))
                    continue;

                learnApplying.store (true, std::memory_order_release);
                learningState.store (false, std::memory_order_release);
                learnFinishRequested.store (false, std::memory_order_relaxed);
                learnProgressState.store (1.0f, std::memory_order_relaxed);

                const auto feat = analyzer.computeLearnFeatures();
                const auto mainSpec = justeq::analyzeSpectrum (learnAudioPendingL.data(), learnAudioPendingR.data(),
                                                               learnAudioPendingL.size(), localLearnRate, &stopWorker);
                if (localLearnGen != learnGeneration.load (std::memory_order_acquire) ||
                    stopWorker.load (std::memory_order_relaxed))
                    continue;

                const auto selProfile =
                    (justeq::SourceProfile) std::clamp ((int) std::round (pProfile->load()), 0, justeq::kNumProfiles);
                const float intensity = pIntensity->load (std::memory_order_relaxed) * 0.01f;

                justeq::AiPrediction pred{};
                juce::String unmaskedAgainst;
                if (learnPeerName.isNotEmpty() && learnPeerCount >= 10)
                {
                    // Smart Unmask against another justEq instance's averaged spectrum (explicitly chosen target)
                    std::array<float, justeq::kThirdOctBands> peerDb{};
                    for (std::size_t b = 0; b < justeq::kThirdOctBands; ++b)
                        peerDb[b] = (float) (10.0 * std::log10 (learnPeerPow[b] / (double) learnPeerCount + 1.0e-12));
                    const auto peerSpec = justeq::AiEngine::profileFromBandDb (peerDb);
                    pred = justeq::AiEngine::predictSmartUnmask (mainSpec, peerSpec, false);
                    if (pred.numBands > 0)
                        unmaskedAgainst = learnPeerName;
                    else
                        pred = justeq::AiEngine::predictSmartLearn (feat, mainSpec, selProfile);
                }
                else if (learnSawExtSc && !learnScPendingL.empty())
                {
                    const auto scSpec = justeq::analyzeSpectrum (learnScPendingL.data(), learnScPendingR.data(),
                                                                 learnScPendingL.size(), localLearnRate, &stopWorker);
                    if (localLearnGen != learnGeneration.load (std::memory_order_acquire) ||
                        stopWorker.load (std::memory_order_relaxed))
                        continue;
                    pred = justeq::AiEngine::predictSmartUnmask (mainSpec, scSpec);
                    if (pred.numBands == 0) pred = justeq::AiEngine::predictSmartLearn (feat, mainSpec, selProfile);
                }
                else
                {
                    pred = justeq::AiEngine::predictSmartLearn (feat, mainSpec, selProfile);
                    justeq::AiEngine::refineOnAudio (pred, intensity, learnAudioPendingL.data(),
                                                     learnAudioPendingR.data(), learnAudioPendingL.size(),
                                                     localLearnRate, &stopWorker);
                }

                if (localLearnGen != learnGeneration.load (std::memory_order_acquire) ||
                    stopWorker.load (std::memory_order_relaxed))
                    continue;

                const auto sep = juce::String::fromUTF8 ("  \xc2\xb7  ");
                const auto summary =
                    (pred.smartUnmask
                         ? juce::String ("Smart Unmask") +
                               (unmaskedAgainst.isNotEmpty() ? " vs " + unmaskedAgainst : juce::String())
                         : juce::String (justeq::profileName (pred.detectedProfile))) +
                    sep + juce::String (pred.numBands) + (pred.numBands == 1 ? " band" : " bands") + sep +
                    juce::String (feat.lufsIntegrated, 1) + " LUFS";

                auto audioL = std::make_shared<std::vector<float>> (std::move (learnAudioPendingL));
                auto audioR = std::make_shared<std::vector<float>> (std::move (learnAudioPendingR));
                const uint64_t applyGen = localLearnGen;
                const uint64_t applyStateGen = localStateGen;
                const double applyRate = localLearnRate;
                messageBridge.post (
                    [this, applyGen, applyStateGen, pred, summary, applyRate, audioL, audioR]
                    {
                        if (!learnApplying.load (std::memory_order_acquire) ||
                            applyGen != learnGeneration.load (std::memory_order_acquire) ||
                            applyStateGen != stateGeneration.load (std::memory_order_acquire))
                            return;
                        const float curIntensity = pIntensity->load (std::memory_order_relaxed) * 0.01f;
                        const auto curBands = justeq::AiEngine::applyIntensity (pred, curIntensity);
                        const auto expl = juce::String (justeq::AiEngine::explain (pred, curIntensity));
                        {
                            const juce::ScopedLock sl (stateLock);
                            learnedPrediction = pred;
                            learnAudioRate = applyRate;
                            learnAudioL.swap (*audioL);
                            learnAudioR.swap (*audioR);
                            lastExplanation = expl;
                            lastSummary = summary;
                        }
                        hasLearned.store (true, std::memory_order_release);
                        meterDetectedProfile.store ((int) pred.detectedProfile, std::memory_order_relaxed);
                        meterDetectedConf.store (pred.confidence, std::memory_order_relaxed);
                        applyBandsToHost (curBands, true, "Smart Learn EQ");
                        learnApplying.store (false, std::memory_order_release);
                        learningState.store (false, std::memory_order_release);
                        waitingAudioState.store (false, std::memory_order_relaxed);
                        sendChangeMessage();
                    });
            }
        }
    }
}

juce::String justEqProcessor::statusLine() const
{
    const juce::ScopedLock sl (stateLock);
    return lastSummary;
}

juce::String justEqProcessor::explanation() const
{
    const juce::ScopedLock sl (stateLock);
    return lastExplanation;
}
