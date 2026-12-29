#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cmath>

justEqProcessor::justEqProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                          .withInput ("Sidechain", juce::AudioChannelSet::stereo(), false)),
      juce::Thread ("justEq-AI"), apvts (*this, &undoManager, "justEqState", createParameterLayout()),
      fifoMainL ((std::size_t) kFifoCapacity, 0.0f), fifoMainR ((std::size_t) kFifoCapacity, 0.0f),
      fifoScL ((std::size_t) kFifoCapacity, 0.0f), fifoScR ((std::size_t) kFifoCapacity, 0.0f)
{
    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        auto& b = bp[(std::size_t) i];
        b.active = apvts.getRawParameterValue (bandParamId (i, "active"));
        b.bypass = apvts.getRawParameterValue (bandParamId (i, "bypass"));
        b.shape = apvts.getRawParameterValue (bandParamId (i, "shape"));
        b.freq = apvts.getRawParameterValue (bandParamId (i, "freq"));
        b.gain = apvts.getRawParameterValue (bandParamId (i, "gain"));
        b.q = apvts.getRawParameterValue (bandParamId (i, "q"));
        b.slope = apvts.getRawParameterValue (bandParamId (i, "slope"));
        b.stereo = apvts.getRawParameterValue (bandParamId (i, "stereo"));
        b.dynRange = apvts.getRawParameterValue (bandParamId (i, "dyn_range"));
        b.dynThresh = apvts.getRawParameterValue (bandParamId (i, "dyn_thresh"));
        b.dynAuto = apvts.getRawParameterValue (bandParamId (i, "dyn_auto"));
        b.dynExtSc = apvts.getRawParameterValue (bandParamId (i, "dyn_ext_sc"));
        b.dynSpectral = apvts.getRawParameterValue (bandParamId (i, "dyn_spectral"));
        meterBandDynDb[(std::size_t) i].store (0.0f, std::memory_order_relaxed);
    }

    pInputGain = apvts.getRawParameterValue ("input_gain");
    pOutputGain = apvts.getRawParameterValue ("output_gain");
    pGainScale = apvts.getRawParameterValue ("gain_scale");
    pPhaseMode = apvts.getRawParameterValue ("phase_mode");
    pAutoGain = apvts.getRawParameterValue ("auto_gain");
    pListen = apvts.getRawParameterValue ("listen");
    pBypass = apvts.getRawParameterValue ("bypass");
    pInvert = apvts.getRawParameterValue ("invert");
    pCharacter = apvts.getRawParameterValue ("character");
    pTame = apvts.getRawParameterValue ("tame");
    pLinearRes = apvts.getRawParameterValue ("linear_res");
    pProfile = apvts.getRawParameterValue ("profile");
    pIntensity = apvts.getRawParameterValue ("intensity");
    pAnalyzerTilt = apvts.getRawParameterValue ("analyzer_tilt");
    pDisplayRange = apvts.getRawParameterValue ("display_range");

    apvts.addParameterListener ("intensity", this);
    apvts.addParameterListener ("phase_mode", this);
    apvts.addParameterListener ("tame", this);
    apvts.addParameterListener ("linear_res", this);
    for (int i = 0; i < justeq::kMaxBands; ++i)
        for (const char* suffix :
             { "active", "shape",
               "dyn_spectral" }) // these decide whether the Spectral stage (and its latency) is in use
            apvts.addParameterListener (bandParamId (i, suffix), this);

    eq.prepare (48000.0);
    eq.setParams (readParams(), true);
    const int lat = eq.latencySamples();
    reportedLatency.store (lat, std::memory_order_relaxed);
    setLatencySamples (lat);

    analyzer.prepare (48000.0);
    share = std::make_unique<justeq::InstanceShare>();
    undoManager.clearUndoHistory();
    startThread (juce::Thread::Priority::normal);
    messageBridge.startTicking ([this] { handleDispatchTick(); });
}

justEqProcessor::~justEqProcessor()
{
    messageBridge.stop();
    stopWorker.store (true, std::memory_order_release);
    refMatchCancel.store (true, std::memory_order_release);
    apvts.removeParameterListener ("intensity", this);
    apvts.removeParameterListener ("phase_mode", this);
    apvts.removeParameterListener ("tame", this);
    apvts.removeParameterListener ("linear_res", this);
    for (int i = 0; i < justeq::kMaxBands; ++i)
        for (const char* suffix : { "active", "shape", "dyn_spectral" })
            apvts.removeParameterListener (bandParamId (i, suffix), this);
    stopThread (5000);
    if (refMatchThread.joinable()) refMatchThread.join();
}

bool justEqProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    if (in != out) return false;
    if (in != juce::AudioChannelSet::mono() && in != juce::AudioChannelSet::stereo()) return false;

    if (layouts.inputBuses.size() > 1)
    {
        const auto sc = layouts.getChannelSet (true, 1);
        if (!sc.isDisabled() && sc != juce::AudioChannelSet::mono() && sc != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

void justEqProcessor::prepareToPlay (double sampleRate, int)
{
    const double safeSr = std::isfinite (sampleRate) ? std::clamp (sampleRate, 8000.0, 768000.0) : 48000.0;
    const double prevSr = currentSampleRate.exchange (safeSr, std::memory_order_relaxed);
    if (std::fabs (safeSr - prevSr) > 1.0) cancelLearnInternal();
    scActiveHoldSamples = 0;
    scSignalActive.store (false, std::memory_order_relaxed);
    analyzerNeedsPrepare.store (true, std::memory_order_release);
    eq.prepare (safeSr);
    const auto params = readParams();
    eq.setParams (params, true);
    if (params.phaseMode == justeq::PhaseMode::LinearPhase) eq.finishLinearPhaseDesign();

    const int lat = eq.latencySamples();
    reportedLatency.store (lat, std::memory_order_relaxed);
    if (juce::MessageManager::existsAndIsCurrentThread())
        setLatencySamples (lat);
    else
        latencyUpdatePending.store (true, std::memory_order_release);
}

justeq::EqParams justEqProcessor::readParams() const
{
    justeq::EqParams p{};
    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        const auto& src = bp[(std::size_t) i];
        auto& dst = p.bands[(std::size_t) i];
        dst.active = src.active->load (std::memory_order_relaxed) > 0.5f;
        dst.bypass = src.bypass->load (std::memory_order_relaxed) > 0.5f;
        dst.shape =
            (justeq::BandShape) std::clamp ((int) std::round (src.shape->load (std::memory_order_relaxed)), 0, 8);
        dst.freqHz = src.freq->load (std::memory_order_relaxed);
        dst.gainDb = src.gain->load (std::memory_order_relaxed);
        dst.q = src.q->load (std::memory_order_relaxed);
        dst.slopeIdx = std::clamp ((int) std::round (src.slope->load (std::memory_order_relaxed)), 0, 5);
        dst.stereo =
            (justeq::BandStereo) std::clamp ((int) std::round (src.stereo->load (std::memory_order_relaxed)), 0, 4);
        dst.dynRangeDb = src.dynRange->load (std::memory_order_relaxed);
        dst.dynThreshDb = src.dynThresh->load (std::memory_order_relaxed);
        dst.dynAuto = src.dynAuto->load (std::memory_order_relaxed) > 0.5f;
        dst.dynExtSc = src.dynExtSc->load (std::memory_order_relaxed) > 0.5f;
        dst.dynSpectral = src.dynSpectral->load (std::memory_order_relaxed) > 0.5f;
    }

    p.inputGainDb = pInputGain->load (std::memory_order_relaxed);
    p.outputGainDb = pOutputGain->load (std::memory_order_relaxed);
    p.gainScale = pGainScale->load (std::memory_order_relaxed) * 0.01f;
    p.phaseMode =
        (justeq::PhaseMode) std::clamp ((int) std::round (pPhaseMode->load (std::memory_order_relaxed)), 0, 2);
    p.autoGain = pAutoGain->load (std::memory_order_relaxed) > 0.5f;
    p.listen = (justeq::ListenMode) std::clamp ((int) std::round (pListen->load (std::memory_order_relaxed)), 0, 2);
    p.bypass = pBypass->load (std::memory_order_relaxed) > 0.5f;
    p.invert = pInvert->load (std::memory_order_relaxed) > 0.5f;
    p.tameDb = pTame->load (std::memory_order_relaxed);
    p.linearRes = std::clamp ((int) std::round (pLinearRes->load (std::memory_order_relaxed)), 0, 2);
    p.character =
        (justeq::Character) std::clamp ((int) std::round (pCharacter->load (std::memory_order_relaxed)), 0, 2);
    p.soloBand = soloBandIndex.load (std::memory_order_relaxed);
    return p;
}

void justEqProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    auto mainBuf = getBusBuffer (buffer, false, 0);
    const int mainCh = mainBuf.getNumChannels();
    const int n = mainBuf.getNumSamples();
    if (n <= 0 || mainCh == 0) return;

    float* left = mainBuf.getWritePointer (0);
    float* right = mainCh > 1 ? mainBuf.getWritePointer (1) : nullptr;

    // Optional External Sidechain input bus
    const bool hasScBus = getBusCount (true) > 1 && getBus (true, 1)->isEnabled();
    scBusAvailable.store (hasScBus, std::memory_order_relaxed);
    auto scBuf = hasScBus ? getBusBuffer (buffer, true, 1) : juce::AudioBuffer<float>();
    const float* extScL = (hasScBus && scBuf.getNumChannels() > 0) ? scBuf.getReadPointer (0) : nullptr;
    const float* extScR = (hasScBus && scBuf.getNumChannels() > 1) ? scBuf.getReadPointer (1) : extScL;

    const auto params = readParams();
    const float inGainLin = juce::Decibels::decibelsToGain (params.inputGainDb);

    // 1. Push pre-EQ audio + optional sidechain into lock-free AI FIFO and live pre/SC spectrum rings.
    auto cleanSample = [] (float v) noexcept { return std::isfinite (v) ? v : 0.0f; };
    float scPeak = 0.0f;
    {
        const auto scope = audioFifo.write (n);
        auto writeSeg = [&] (int dst, int srcOff, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                const int k = srcOff + i;
                const float l = cleanSample (left[k]) * inGainLin;
                const float r = cleanSample (right != nullptr ? right[k] : left[k]) * inGainLin;
                const float sl = extScL != nullptr ? cleanSample (extScL[k]) : 0.0f;
                const float sr = extScR != nullptr ? cleanSample (extScR[k]) : sl;
                fifoMainL[(std::size_t) (dst + i)] = l;
                fifoMainR[(std::size_t) (dst + i)] = r;
                fifoScL[(std::size_t) (dst + i)] = sl;
                fifoScR[(std::size_t) (dst + i)] = sr;
                scPeak = std::max ({ scPeak, std::fabs (sl), std::fabs (sr) });
            }
        };
        if (scope.blockSize1 > 0) writeSeg (scope.startIndex1, 0, scope.blockSize1);
        if (scope.blockSize2 > 0) writeSeg (scope.startIndex2, scope.blockSize1, scope.blockSize2);
    }
    const double srNow = currentSampleRate.load (std::memory_order_relaxed);
    if (hasScBus && scPeak > 0.0008f)
        scActiveHoldSamples = (int) std::round (0.35 * srNow);
    else
        scActiveHoldSamples = std::max (0, scActiveHoldSamples - n);
    scSignalActive.store (hasScBus && scActiveHoldSamples > 0, std::memory_order_relaxed);

    const int wStart = specRingWrite.load (std::memory_order_relaxed);
    {
        int w = wStart;
        for (int i = 0; i < n; ++i)
        {
            const float l = cleanSample (left[i]) * inGainLin;
            const float r = cleanSample (right != nullptr ? right[i] : left[i]) * inGainLin;
            preRing[(std::size_t) w].store (0.5f * (l + r), std::memory_order_relaxed);
            const float sl = extScL != nullptr ? cleanSample (extScL[i]) : 0.0f;
            const float sr = extScR != nullptr ? cleanSample (extScR[i]) : sl;
            scRing[(std::size_t) w].store (0.5f * (sl + sr), std::memory_order_relaxed);
            w = (w + 1) & (kSpecHistory - 1);
        }
    }

    // 2. Process real-time double-precision EQ
    const bool snap = snapDspRequested.exchange (false, std::memory_order_acq_rel);
    eq.setParams (params, snap);
    if (isNonRealtime() && params.phaseMode == justeq::PhaseMode::LinearPhase && !eq.isLinearPhaseSettled())
        eq.finishLinearPhaseDesign();
    const auto m = eq.process (left, right, (std::size_t) n, extScL, extScR);

    // 3. Push post-EQ audio into spectrum ring and publish write pointer once
    {
        int w = wStart;
        for (int i = 0; i < n; ++i)
        {
            const float l = cleanSample (left[i]);
            const float r = cleanSample (right != nullptr ? right[i] : left[i]);
            postRing[(std::size_t) w].store (0.5f * (l + r), std::memory_order_relaxed);
            w = (w + 1) & (kSpecHistory - 1);
        }
        specRingWrite.store (w, std::memory_order_release);
    }

    // 4. Publish live meters
    const float decay = std::exp (-(float) n / std::max (1.0f, (float) (0.14 * srNow)));
    meterInPeakDb.store (m.inputPeakDb, std::memory_order_relaxed);
    meterOutPeakDb.store (m.outputPeakDb, std::memory_order_relaxed);
    meterAutoGainDb.store (m.autoGainDb, std::memory_order_relaxed);
    {
        const float prevTame = meterTameDb.load (std::memory_order_relaxed);
        meterTameDb.store (m.tameDb <= prevTame ? m.tameDb : prevTame * decay + m.tameDb * (1.0f - decay),
                           std::memory_order_relaxed);
        for (std::size_t i = 0; i < m.spectralDb.size(); ++i)
        {
            const float prev = meterSpectralDb[i].load (std::memory_order_relaxed);
            meterSpectralDb[i].store (m.spectralDb[i] <= prev ? m.spectralDb[i]
                                                              : prev * decay + m.spectralDb[i] * (1.0f - decay),
                                      std::memory_order_relaxed);
        }
    }
    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        const float cur = m.bandDynDb[(std::size_t) i];
        const float prev = meterBandDynDb[(std::size_t) i].load (std::memory_order_relaxed);
        const float smoothed = std::fabs (cur) >= std::fabs (prev) ? cur : prev * decay + cur * (1.0f - decay);
        meterBandDynDb[(std::size_t) i].store (smoothed, std::memory_order_relaxed);
    }
}

void justEqProcessor::setSoloBand (int bandIdx)
{
    const int clamped = (bandIdx >= 0 && bandIdx < justeq::kMaxBands) ? bandIdx : -1;
    soloBandIndex.store (clamped, std::memory_order_relaxed);
}

int justEqProcessor::addBand (justeq::BandShape shape, float freqHz, float gainDb, float q, int slopeIdx,
                              justeq::BandStereo stereo)
{
    int freeIdx = -1;
    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        if (bp[(std::size_t) i].active->load (std::memory_order_relaxed) < 0.5f)
        {
            freeIdx = i;
            break;
        }
    }
    if (freeIdx < 0) return -1;

    undoManager.beginNewTransaction ("Add EQ Band");
    auto set = [this, freeIdx] (const char* suffix, float v)
    {
        if (auto* p = apvts.getParameter (bandParamId (freeIdx, suffix)))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 (p->getNormalisableRange().snapToLegalValue (v)));
            p->endChangeGesture();
        }
    };
    set ("shape", (float) (int) shape);
    set ("freq", freqHz);
    set ("gain", justeq::shapeUsesGain (shape) ? gainDb : 0.0f);
    set ("q", q);
    set ("slope", (float) slopeIdx);
    set ("stereo", (float) (int) stereo);
    set ("dyn_range", 0.0f);
    set ("dyn_thresh", -20.0f);
    set ("dyn_auto", 1.0f);
    set ("dyn_ext_sc", 0.0f);
    set ("dyn_spectral", 0.0f);
    set ("bypass", 0.0f);
    set ("active", 1.0f);
    (void) apvts.copyState();
    sendChangeMessage();
    return freeIdx;
}

void justEqProcessor::deleteBand (int bandIdx)
{
    if (bandIdx < 0 || bandIdx >= justeq::kMaxBands) return;
    if (soloBandIndex.load (std::memory_order_relaxed) == bandIdx) soloBandIndex.store (-1, std::memory_order_relaxed);

    undoManager.beginNewTransaction ("Delete EQ Band");
    auto resetP = [this, bandIdx] (const char* suffix)
    {
        if (auto* p = apvts.getParameter (bandParamId (bandIdx, suffix)))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->getDefaultValue());
            p->endChangeGesture();
        }
    };
    for (const char* s : { "active", "bypass", "shape", "gain", "q", "slope", "stereo", "dyn_range", "dyn_thresh",
                           "dyn_auto", "dyn_ext_sc", "dyn_spectral" })
        resetP (s);
    (void) apvts.copyState();
    sendChangeMessage();
}

void justEqProcessor::setBandParam (int bandIdx, const char* suffix, float plainValue, int phase)
{
    if (bandIdx < 0 || bandIdx >= justeq::kMaxBands) return;
    auto* p = apvts.getParameter (bandParamId (bandIdx, suffix));
    if (p == nullptr) return;
    if (phase == 0)
    {
        undoManager.beginNewTransaction ("Edit EQ Band");
        p->beginChangeGesture();
    }
    else if (phase == 1)
    {
        p->setValueNotifyingHost (p->convertTo0to1 (p->getNormalisableRange().snapToLegalValue (plainValue)));
    }
    else if (phase == 2)
    {
        p->endChangeGesture();
        (void) apvts.copyState();
    }
}

void justEqProcessor::startUpdateCheck() { updates->start(); }

juce::String justEqProcessor::newerVersion() const { return updates->newerVersion(); }

void justEqProcessor::updateLatency (bool always)
{
    const int lat = justeq::EqEngine::latencyFor (readParams(), currentSampleRate.load (std::memory_order_relaxed));
    if (reportedLatency.exchange (lat, std::memory_order_relaxed) == lat && !always) return;
    if (juce::MessageManager::existsAndIsCurrentThread())
        setLatencySamples (lat);
    else
        latencyUpdatePending.store (true, std::memory_order_release);
}

juce::AudioProcessorEditor* justEqProcessor::createEditor() { return new justEqEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new justEqProcessor(); }
