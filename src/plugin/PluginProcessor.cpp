#include "StateParameters.h"
#include "PluginProcessor.h"
#include "../io/SupportPaths.h"
#include "PluginEditor.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <optional>

juce::String justEqProcessor::bandParamId (int bandIdx, const char* suffix)
{
    return "b" + juce::String (bandIdx) + "_" + suffix;
}

juce::AudioProcessorValueTreeState::ParameterLayout justEqProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.reserve (justeq::kMaxBands * 13 + 15);

    const juce::StringArray shapes{ "Bell",  "Low Shelf", "High Shelf", "Low Cut", "High Cut",
                                    "Notch", "Band Pass", "Tilt Shelf", "All Pass" };
    const juce::StringArray slopes{ "6 dB/oct", "12 dB/oct", "18 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct" };
    const juce::StringArray stereos{ "Stereo", "Left", "Right", "Mid", "Side" };

    // Default staggered center frequencies so newly activated bands land sensibly if toggled via DAW host
    static constexpr float defaultHz[justeq::kMaxBands]{ 80.0f,   160.0f,  300.0f,  500.0f,  800.0f,   1200.0f,
                                                         2000.0f, 3200.0f, 5000.0f, 8000.0f, 12000.0f, 16000.0f };

    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        const juce::String prefix = "Band " + juce::String (i + 1) + " ";
        params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ bandParamId (i, "active"), 1 },
                                                                      prefix + "Active", false));
        params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ bandParamId (i, "bypass"), 1 },
                                                                      prefix + "Bypass", false));
        params.push_back (std::make_unique<juce::AudioParameterChoice> (
            juce::ParameterID{ bandParamId (i, "shape"), 1 }, prefix + "Shape", shapes, 0));

        {
            juce::NormalisableRange<float> r (20.0f, 20000.0f, 0.1f);
            r.setSkewForCentre (1000.0f);
            params.push_back (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID{ bandParamId (i, "freq"), 1 }, prefix + "Frequency", r, defaultHz[i],
                juce::AudioParameterFloatAttributes().withLabel ("Hz")));
        }

        params.push_back (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID{ bandParamId (i, "gain"), 1 }, prefix + "Gain",
            juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
            juce::AudioParameterFloatAttributes().withLabel ("dB")));

        {
            juce::NormalisableRange<float> r (0.1f, 18.0f, 0.01f);
            r.setSkewForCentre (1.0f);
            params.push_back (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID{ bandParamId (i, "q"), 1 },
                                                                           prefix + "Q", r, 1.0f));
        }

        params.push_back (std::make_unique<juce::AudioParameterChoice> (
            juce::ParameterID{ bandParamId (i, "slope"), 1 }, prefix + "Slope", slopes, 1));
        params.push_back (std::make_unique<juce::AudioParameterChoice> (
            juce::ParameterID{ bandParamId (i, "stereo"), 1 }, prefix + "Stereo", stereos, 0));

        params.push_back (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID{ bandParamId (i, "dyn_range"), 1 }, prefix + "Dynamic Range",
            juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
            juce::AudioParameterFloatAttributes().withLabel ("dB")));

        params.push_back (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID{ bandParamId (i, "dyn_thresh"), 1 }, prefix + "Dynamic Threshold",
            juce::NormalisableRange<float> (-60.0f, 0.0f, 0.1f), -20.0f,
            juce::AudioParameterFloatAttributes().withLabel ("dB")));

        params.push_back (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID{ bandParamId (i, "dyn_auto"), 1 }, prefix + "Dynamic Auto Thresh", true));

        params.push_back (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID{ bandParamId (i, "dyn_ext_sc"), 1 }, prefix + "Dynamic Ext SC", false));

        params.push_back (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID{ bandParamId (i, "dyn_spectral"), 1 }, prefix + "Dynamic Spectral", false));
    }

    // ---- Global controls
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "input_gain", 1 }, "Input Gain", juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "output_gain", 1 }, "Output Gain", juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f),
        0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "gain_scale", 1 }, "Gain Scale", juce::NormalisableRange<float> (0.0f, 200.0f, 1.0f), 100.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID{ "phase_mode", 1 }, "Phase Mode",
        juce::StringArray{ "Zero Latency", "Natural Phase", "Linear Phase" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID{ "linear_res", 1 },
                                                                    "Linear Phase Resolution",
                                                                    juce::StringArray{ "Low", "Medium", "High" }, 1));

    params.push_back (
        std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ "auto_gain", 1 }, "Auto Gain", false));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "tame", 1 }, "Tame", juce::NormalisableRange<float> (0.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID{ "character", 1 }, "Character",
                                                                    juce::StringArray{ "Clean", "Subtle", "Warm" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID{ "listen", 1 }, "Listen", juce::StringArray{ "Output", "Delta", "Sidechain" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ "bypass", 1 }, "Bypass", false));

    params.push_back (
        std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ "invert", 1 }, "Invert EQ", false));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID{ "profile", 1 }, "AI Source",
        juce::StringArray{ "Auto", "Vocal", "Drums", "Bass", "Bus", "Guitar", "Keys", "Synth", "Strings", "Horns" },
        0));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "intensity", 1 }, "AI Intensity", juce::NormalisableRange<float> (50.0f, 150.0f, 1.0f),
        100.0f, juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (
        std::make_unique<juce::AudioParameterChoice> (juce::ParameterID{ "analyzer_tilt", 1 }, "Analyzer Tilt",
                                                      juce::StringArray{ "0 dB/oct", "3 dB/oct", "4.5 dB/oct" }, 2));

    params.push_back (
        std::make_unique<juce::AudioParameterChoice> (juce::ParameterID{ "display_range", 1 }, "Display Range",
                                                      juce::StringArray{ juce::String::fromUTF8 ("\xc2\xb1"
                                                                                                 "6 dB"),
                                                                         juce::String::fromUTF8 ("\xc2\xb1"
                                                                                                 "12 dB"),
                                                                         juce::String::fromUTF8 ("\xc2\xb1"
                                                                                                 "18 dB"),
                                                                         juce::String::fromUTF8 ("\xc2\xb1"
                                                                                                 "30 dB") },
                                                      1));

    return { params.begin(), params.end() };
}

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

void justEqProcessor::undo()
{
    (void) apvts.copyState();
    if (undoManager.undo()) sendChangeMessage();
}

void justEqProcessor::redo()
{
    if (undoManager.redo()) sendChangeMessage();
}

void justEqProcessor::applyTreeUndoable (const juce::ValueTree& tree, const juce::String& transactionName,
                                         bool keepLearnAudio)
{
    stateGeneration.fetch_add (1, std::memory_order_acq_rel);
    refMatchCancel.store (true, std::memory_order_release);
    refMatchGeneration.fetch_add (1, std::memory_order_acq_rel);

    auto sanitized = tree.createCopy();
    justeq::sanitizeStateParameters (*this, sanitized);
    undoManager.beginNewTransaction (transactionName);
    suppressIntensityCallback.fetch_add (1, std::memory_order_acq_rel);
    {
        const juce::ScopedLock sl (stateLock);
        restoreLearnedFromTree (sanitized, keepLearnAudio);
    }
    for (auto* param : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
        {
            float raw = rp->convertFrom0to1 (rp->getDefaultValue());
            if (const auto child = sanitized.getChildWithProperty ("id", rp->paramID);
                child.hasType ("PARAM") && child.hasProperty ("value"))
                raw = (float) child.getProperty ("value");
            const float norm = juce::jlimit (0.0f, 1.0f,
                                             rp->convertTo0to1 (rp->getNormalisableRange().snapToLegalValue (raw)));
            if (!(std::abs (rp->getValue() - norm) <= 1.0e-6f))
            {
                rp->beginChangeGesture();
                rp->setValueNotifyingHost (norm);
                rp->endChangeGesture();
            }
        }
    (void) apvts.copyState();
    suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);
}

void justEqProcessor::toggleAbSlot()
{
    abSlots[(std::size_t) activeAbSlot] = createStateXml();
    const int next = 1 - activeAbSlot;
    activeAbSlot = next;
    if (abSlots[(std::size_t) next] == nullptr)
    {
        abSlots[(std::size_t) next] = createStateXml();
        sendChangeMessage();
        return;
    }

    const auto tree = juce::ValueTree::fromXml (*abSlots[(std::size_t) next]);
    if (!tree.isValid()) return;

    bool sameLearned = false;
    {
        const juce::ScopedLock sl (stateLock);
        sameLearned = (bool) tree.getProperty ("hasLearned", false) == hasLearned.load (std::memory_order_relaxed) &&
                      tree.getProperty ("learnedExplanation", juce::String()).toString() == lastExplanation;
    }
    applyTreeUndoable (tree, "Switch A/B", sameLearned);
    sendChangeMessage();
}

void justEqProcessor::copyAbSlot()
{
    abSlots[(std::size_t) (1 - activeAbSlot)] = createStateXml();
    sendChangeMessage();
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

void justEqProcessor::startUpdateCheck() { updates->start(); }

juce::String justEqProcessor::newerVersion() const { return updates->newerVersion(); }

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

juce::String justEqProcessor::analyzeReferenceFile (const juce::File& file, const std::atomic<bool>* cancel,
                                                justeq::SpectralProfile& outSpec) const
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr || reader->lengthInSamples <= 0 || !std::isfinite (reader->sampleRate) ||
        reader->sampleRate < 8000.0 || reader->sampleRate > 384000.0)
        return "Couldn't read " + file.getFileName() + ".";

    const auto total = reader->lengthInSamples;
    const auto start = total > (juce::int64) (reader->sampleRate * 40.0) ? total / 5 : 0;
    const int len = (int) std::min<juce::int64> (total - start, (juce::int64) (reader->sampleRate * 60.0));
    if (len < 4096) return "The reference audio is too short.";

    juce::AudioBuffer<float> refBuf (2, len);
    refBuf.clear();
    constexpr int kChunk = 65536;
    for (int done = 0; done < len;)
    {
        if (cancel != nullptr && cancel->load (std::memory_order_acquire)) return {};
        const int n = std::min (kChunk, len - done);
        if (!reader->read (&refBuf, done, n, start + done, true, true))
            return "Couldn't read " + file.getFileName() + ".";
        done += n;
    }

    if (cancel != nullptr && cancel->load (std::memory_order_acquire)) return {};
    outSpec = justeq::analyzeSpectrum (refBuf.getReadPointer (0), refBuf.getReadPointer (1), (std::size_t) len,
                                       reader->sampleRate, cancel);
    if (!outSpec.valid) return "The reference audio is silent.";
    return {};
}

juce::String justEqProcessor::matchReference (const juce::File& file)
{
    refMatchCancel.store (true, std::memory_order_release);
    refMatchGeneration.fetch_add (1, std::memory_order_acq_rel);
    if (refMatchThread.joinable()) refMatchThread.join();
    cancelLearnInternal();

    std::vector<float> l, r;
    double learnedSr = 48000.0;
    {
        const juce::ScopedLock sl (stateLock);
        if (!hasLearned.load() || learnAudioL.empty())
            return "Press Learn on your track first, then match a reference.";
        l = learnAudioL;
        r = learnAudioR;
        learnedSr = learnAudioRate;
    }

    justeq::SpectralProfile refSpec;
    if (const auto err = analyzeReferenceFile (file, nullptr, refSpec); err.isNotEmpty()) return err;

    const auto trackSpec = justeq::analyzeSpectrum (l.data(), r.data(), l.size(), learnedSr);
    if (!trackSpec.valid) return "The learned track audio is silent.";

    const float intensity = pIntensity->load (std::memory_order_relaxed) * 0.01f;
    auto pred = justeq::AiEngine::matchReference (trackSpec, refSpec, file.getFileNameWithoutExtension().toStdString());
    const auto scaledBands = justeq::AiEngine::applyIntensity (pred, intensity);

    const auto sep = juce::String::fromUTF8 ("  \xc2\xb7  ");
    juce::String text;
    {
        const juce::ScopedLock sl (stateLock);
        learnedPrediction = pred;
        lastExplanation = juce::String (justeq::AiEngine::explain (pred, intensity));
        lastSummary =
            "Match" + sep + file.getFileNameWithoutExtension() + sep + juce::String (pred.numBands) + " bands";
        text = lastExplanation;
    }
    hasLearned.store (true, std::memory_order_release);
    applyBandsToHost (scaledBands, true, "Match Reference EQ");
    sendChangeMessage();
    return text;
}

void justEqProcessor::matchReferenceAsync (const juce::File& file, std::function<void (juce::String)> onDone)
{
    refMatchCancel.store (true, std::memory_order_release);
    const uint64_t myGen = refMatchGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;
    if (refMatchThread.joinable()) refMatchThread.join();
    cancelLearnInternal();

    std::vector<float> l, r;
    double learnedSr = 48000.0;
    {
        const juce::ScopedLock sl (stateLock);
        if (!hasLearned.load() || learnAudioL.empty())
        {
            if (onDone) onDone ("Press Learn on your track first, then match a reference.");
            return;
        }
        l = learnAudioL;
        r = learnAudioR;
        learnedSr = learnAudioRate;
    }

    refMatchCancel.store (false, std::memory_order_release);
    const uint64_t startStateGen = stateGeneration.load (std::memory_order_acquire);
    const float intensity = pIntensity->load (std::memory_order_relaxed) * 0.01f;

    refMatchThread = std::thread (
        [this, file, refL = std::move (l), refR = std::move (r), learnedSr, intensity, myGen, startStateGen,
         doneCb = std::move (onDone)]() mutable
        {
            juce::ScopedNoDenormals noDenormals;
            justeq::SpectralProfile refSpec;
            juce::String err = analyzeReferenceFile (file, &refMatchCancel, refSpec);
            justeq::AiPrediction pred{};
            std::array<justeq::BandParams, justeq::kMaxBands> scaledBands{};
            if (err.isEmpty() && !refMatchCancel.load (std::memory_order_acquire))
            {
                const auto trackSpec =
                    justeq::analyzeSpectrum (refL.data(), refR.data(), refL.size(), learnedSr, &refMatchCancel);
                if (!refMatchCancel.load (std::memory_order_acquire))
                {
                    if (!trackSpec.valid)
                        err = "The learned track audio is silent.";
                    else
                    {
                        pred = justeq::AiEngine::matchReference (trackSpec, refSpec,
                                                                 file.getFileNameWithoutExtension().toStdString());
                        scaledBands = justeq::AiEngine::applyIntensity (pred, intensity);
                    }
                }
            }

            if (refMatchCancel.load (std::memory_order_acquire)) return;

            auto replyCb = std::make_shared<std::function<void (juce::String)>> (std::move (doneCb));
            messageBridge.post (
                [this, myGen, startStateGen, file, pred, scaledBands, intensity, err, replyCb]
                {
                    if (myGen != refMatchGeneration.load (std::memory_order_acquire) ||
                        startStateGen != stateGeneration.load (std::memory_order_acquire))
                        return;

                    if (err.isNotEmpty())
                    {
                        if (*replyCb) (*replyCb) (err);
                        return;
                    }

                    const auto sep = juce::String::fromUTF8 ("  \xc2\xb7  ");
                    juce::String text;
                    {
                        const juce::ScopedLock sl (stateLock);
                        learnedPrediction = pred;
                        lastExplanation = juce::String (justeq::AiEngine::explain (pred, intensity));
                        lastSummary = "Match" + sep + file.getFileNameWithoutExtension() + sep +
                                      juce::String (pred.numBands) + " bands";
                        text = lastExplanation;
                    }
                    hasLearned.store (true, std::memory_order_release);
                    applyBandsToHost (scaledBands, true, "Match Reference EQ");
                    sendChangeMessage();
                    if (*replyCb) (*replyCb) (text);
                });
        });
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

void justEqProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    copyXmlToBinary (*createStateXml(), destData);
}

std::unique_ptr<juce::XmlElement> justEqProcessor::createStateXml()
{
    auto tree = apvts.copyState();
    for (auto* param : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
            if (auto child = tree.getChildWithProperty ("id", rp->paramID); child.isValid())
                child.setProperty ("value", rp->convertFrom0to1 (rp->getValue()), nullptr);

    {
        const juce::ScopedLock sl (stateLock);
        tree.setProperty ("stateVersion", kStateVersion, nullptr);
        tree.setProperty ("hasLearned", hasLearned.load (std::memory_order_relaxed), nullptr);
        tree.setProperty ("learnedSummary", lastSummary, nullptr);
        tree.setProperty ("learnedExplanation", lastExplanation, nullptr);
        tree.setProperty ("presetName", currentPresetName, nullptr);
        tree.setProperty ("unmaskPeer", unmaskPeer, nullptr);
        if (hasLearned.load (std::memory_order_relaxed))
        {
            tree.setProperty ("ai_numBands", learnedPrediction.numBands, nullptr);
            tree.setProperty ("ai_profile", (int) learnedPrediction.detectedProfile, nullptr);
            tree.setProperty ("ai_conf", learnedPrediction.confidence, nullptr);
            tree.setProperty ("ai_unmask", learnedPrediction.smartUnmask, nullptr);
            tree.setProperty ("ai_refMatch", learnedPrediction.referenceMatch, nullptr);
            tree.setProperty ("ai_tested", learnedPrediction.testedOnAudio, nullptr);
            tree.setProperty ("ai_before", learnedPrediction.beforeErrDb, nullptr);
            tree.setProperty ("ai_after", learnedPrediction.afterErrDb, nullptr);
            tree.setProperty ("ai_refName", juce::String (learnedPrediction.refName), nullptr);
            for (int i = 0; i < justeq::kMaxBands; ++i)
            {
                const auto& b = learnedPrediction.baseBands[(std::size_t) i];
                const juce::String p = "ai_b" + juce::String (i) + "_";
                tree.setProperty (p + "act", b.active, nullptr);
                if (!b.active) continue;
                tree.setProperty (p + "sh", (int) b.shape, nullptr);
                tree.setProperty (p + "hz", b.freqHz, nullptr);
                tree.setProperty (p + "db", b.gainDb, nullptr);
                tree.setProperty (p + "q", b.q, nullptr);
                tree.setProperty (p + "sl", b.slopeIdx, nullptr);
                tree.setProperty (p + "st", (int) b.stereo, nullptr);
                tree.setProperty (p + "dr", b.dynRangeDb, nullptr);
                tree.setProperty (p + "dt", b.dynThreshDb, nullptr);
                tree.setProperty (p + "da", b.dynAuto, nullptr);
                tree.setProperty (p + "ds", b.dynExtSc, nullptr);
                tree.setProperty (p + "dx", b.dynSpectral, nullptr);
            }
        }
    }
    return tree.createXml();
}

void justEqProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml != nullptr) applyStateXml (*xml, true);
}

void justEqProcessor::restoreLearnedFromTree (const juce::ValueTree& tree, bool keepLearnAudio)
{
    auto finiteLimit = [] (float lo, float hi, float v, float fallback)
    { return std::isfinite (v) ? juce::jlimit (lo, hi, v) : fallback; };

    const bool learned = (bool) tree.getProperty ("hasLearned", false);
    lastSummary = tree.getProperty ("learnedSummary", juce::String()).toString();
    lastExplanation = tree.getProperty ("learnedExplanation", juce::String()).toString();
    if (!keepLearnAudio)
    {
        learnAudioL.clear();
        learnAudioR.clear();
    }
    if (tree.hasProperty ("presetName")) currentPresetName = tree.getProperty ("presetName").toString();
    unmaskPeer = tree.hasProperty ("unmaskPeer") ? tree.getProperty ("unmaskPeer").toString() : juce::String();

    if (learned)
    {
        learnedPrediction = {};
        learnedPrediction.numBands = juce::jlimit (0, justeq::kMaxBands, (int) tree.getProperty ("ai_numBands", 0));
        learnedPrediction.detectedProfile =
            (justeq::SourceProfile) juce::jlimit (0, justeq::kNumProfiles, (int) tree.getProperty ("ai_profile", 1));
        learnedPrediction.confidence = finiteLimit (0.0f, 1.0f, (float) tree.getProperty ("ai_conf", 0.9), 0.9f);
        learnedPrediction.smartUnmask = (bool) tree.getProperty ("ai_unmask", false);
        learnedPrediction.referenceMatch = (bool) tree.getProperty ("ai_refMatch", false);
        learnedPrediction.testedOnAudio = (bool) tree.getProperty ("ai_tested", false);
        learnedPrediction.beforeErrDb = finiteLimit (-120.0f, 120.0f, (float) tree.getProperty ("ai_before", 0.0), 0.0f);
        learnedPrediction.afterErrDb = finiteLimit (-120.0f, 120.0f, (float) tree.getProperty ("ai_after", 0.0), 0.0f);
        learnedPrediction.refName = tree.getProperty ("ai_refName", juce::String()).toString().toStdString();
        for (int i = 0; i < justeq::kMaxBands; ++i)
        {
            const juce::String p = "ai_b" + juce::String (i) + "_";
            auto& b = learnedPrediction.baseBands[(std::size_t) i];
            b.active = (bool) tree.getProperty (p + "act", false);
            if (!b.active) continue;
            b.shape = (justeq::BandShape) juce::jlimit (0, 8, (int) tree.getProperty (p + "sh", 0));
            b.freqHz = finiteLimit (20.0f, 20000.0f, (float) tree.getProperty (p + "hz", 1000.0), 1000.0f);
            b.gainDb = finiteLimit (-24.0f, 24.0f, (float) tree.getProperty (p + "db", 0.0), 0.0f);
            b.q = finiteLimit (0.1f, 18.0f, (float) tree.getProperty (p + "q", 1.0), 1.0f);
            b.slopeIdx = juce::jlimit (0, 5, (int) tree.getProperty (p + "sl", 1));
            b.stereo = (justeq::BandStereo) juce::jlimit (0, 4, (int) tree.getProperty (p + "st", 0));
            b.dynRangeDb = finiteLimit (-24.0f, 24.0f, (float) tree.getProperty (p + "dr", 0.0), 0.0f);
            b.dynThreshDb = finiteLimit (-60.0f, 0.0f, (float) tree.getProperty (p + "dt", -20.0), -20.0f);
            b.dynAuto = (bool) tree.getProperty (p + "da", true);
            b.dynExtSc = (bool) tree.getProperty (p + "ds", false);
            b.dynSpectral = (bool) tree.getProperty (p + "dx", false);
        }
    }
    hasLearned.store (learned, std::memory_order_release);
}

void justEqProcessor::applyStateXml (const juce::XmlElement& xml, bool snapDsp)
{
    if (!xml.hasTagName (apvts.state.getType())) return;

    refMatchCancel.store (true, std::memory_order_release);
    refMatchGeneration.fetch_add (1, std::memory_order_acq_rel);
    cancelLearnInternal();
    soloBandIndex.store (-1, std::memory_order_relaxed);

    auto tree = juce::ValueTree::fromXml (xml);
    justeq::sanitizeStateParameters (*this, tree);

    const bool onMessageThread = juce::MessageManager::existsAndIsCurrentThread();
    suppressIntensityCallback.fetch_add (1, std::memory_order_acq_rel);
    uint64_t myStateGen = 0;
    {
        const juce::ScopedLock sl (stateLock);
        myStateGen = stateGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;
        restoreLearnedFromTree (tree, false);
        if (!onMessageThread) justeq::restoreStateParameters (*this, tree);
    }

    if (onMessageThread)
    {
        apvts.replaceState (tree);
        justeq::restoreStateParameters (*this, apvts.state);
        suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);

        if (snapDsp)
        {
            snapDspRequested.store (true, std::memory_order_release);
            undoManager.clearUndoHistory();
            abSlots[0].reset();
            abSlots[1].reset();
            activeAbSlot = 0;
        }
        updateLatency (true);
        sendChangeMessage();
        return;
    }

    suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);
    if (snapDsp) snapDspRequested.store (true, std::memory_order_release);
    const int lat = justeq::EqEngine::latencyFor (readParams(), currentSampleRate.load (std::memory_order_relaxed));
    reportedLatency.store (lat, std::memory_order_relaxed);
    latencyUpdatePending.store (true, std::memory_order_release);

    messageBridge.post (
        [this, myStateGen, tree, snapDsp]
        {
            if (myStateGen != stateGeneration.load (std::memory_order_acquire)) return;
            suppressIntensityCallback.fetch_add (1, std::memory_order_acq_rel);
            apvts.replaceState (tree);
            justeq::restoreStateParameters (*this, apvts.state);
            suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);
            if (snapDsp)
            {
                undoManager.clearUndoHistory();
                abSlots[0].reset();
                abSlots[1].reset();
                activeAbSlot = 0;
            }
            updateLatency (true);
            sendChangeMessage();
        });
}

void justEqProcessor::updateLatency (bool always)
{
    const int lat = justeq::EqEngine::latencyFor (readParams(), currentSampleRate.load (std::memory_order_relaxed));
    if (reportedLatency.exchange (lat, std::memory_order_relaxed) == lat && !always) return;
    if (juce::MessageManager::existsAndIsCurrentThread())
        setLatencySamples (lat);
    else
        latencyUpdatePending.store (true, std::memory_order_release);
}

// ---------------------------------------------------------------- Factory Presets
namespace
{
struct PresetBand
{
    justeq::BandShape shape;
    float freqHz;
    float gainDb;
    float q;
    int slopeIdx = 1;
    justeq::BandStereo stereo = justeq::BandStereo::Stereo;
    float dynRangeDb = 0.0f;
    bool dynExtSc = false;
    bool dynSpectral = false;
};

struct FactoryPreset
{
    const char* name;
    bool naturalPhase;
    std::vector<PresetBand> bands;
};

const std::vector<FactoryPreset>& factoryPresets()
{
    using S = justeq::BandShape;
    using St = justeq::BandStereo;
    static const std::vector<FactoryPreset> presets{
        { "Init", false, {} },
        { "Vocal Presence",
          false,
          {
              { S::LowCut, 90.0f, 0.0f, 0.71f, 2 },
              { S::Bell, 280.0f, -1.5f, 2.0f, 1, St::Stereo, -2.5f },
              { S::Bell, 3200.0f, 2.5f, 1.1f, 1 },
              { S::Bell, 6800.0f, 0.0f, 3.5f, 1, St::Stereo, -3.5f },
              { S::HighShelf, 10000.0f, 2.0f, 0.71f, 1 },
          } },
        { "Vocal De-Harsh",
          false,
          {
              { S::LowCut, 85.0f, 0.0f, 0.71f, 1 },
              { S::Bell, 2800.0f, -0.5f, 3.5f, 1, St::Stereo, -4.0f },
              { S::Bell, 6500.0f, 0.0f, 4.0f, 1, St::Stereo, -4.5f },
          } },
        { "Bass Tight",
          false,
          {
              { S::LowCut, 32.0f, 0.0f, 0.71f, 3 },
              { S::LowCut, 120.0f, 0.0f, 0.71f, 1, St::Side },
              { S::LowShelf, 65.0f, 2.0f, 0.71f, 1 },
              { S::Bell, 220.0f, -1.5f, 1.8f, 1, St::Stereo, -2.5f },
              { S::Bell, 900.0f, 2.0f, 1.4f, 1 },
          } },
        { "Drum Punch",
          false,
          {
              { S::LowCut, 30.0f, 0.0f, 0.71f, 1 },
              { S::LowShelf, 60.0f, 2.0f, 0.71f, 1 },
              { S::Bell, 380.0f, -2.5f, 2.0f, 1 },
              { S::Bell, 3500.0f, 2.0f, 1.2f, 1 },
              { S::HighShelf, 10000.0f, 1.5f, 0.71f, 1 },
          } },
        { "Acoustic Clarity",
          false,
          {
              { S::LowCut, 80.0f, 0.0f, 0.71f, 2 },
              { S::Bell, 180.0f, -1.5f, 2.2f, 1, St::Stereo, -3.0f },
              { S::Bell, 450.0f, -1.5f, 1.5f, 1 },
              { S::HighShelf, 8000.0f, 2.5f, 0.71f, 1 },
          } },
        { "Mastering Smile",
          true,
          {
              { S::LowCut, 26.0f, 0.0f, 0.71f, 2 },
              { S::LowCut, 100.0f, 0.0f, 0.71f, 1, St::Side },
              { S::LowShelf, 70.0f, 1.2f, 0.71f, 1 },
              { S::Bell, 280.0f, -0.8f, 1.4f, 1 },
              { S::HighShelf, 9000.0f, 1.4f, 0.71f, 1, St::Side },
          } },
        { "Mid/Side Air",
          true,
          {
              { S::LowCut, 130.0f, 0.0f, 0.71f, 1, St::Side },
              { S::Bell, 100.0f, 1.5f, 1.2f, 1, St::Mid },
              { S::Bell, 2500.0f, 1.2f, 1.5f, 1, St::Mid },
              { S::HighShelf, 7500.0f, 2.5f, 0.71f, 1, St::Side },
          } },
        { "Mud Cleaner",
          false,
          {
              { S::LowCut, 60.0f, 0.0f, 0.71f, 1 },
              { S::Bell, 220.0f, -1.0f, 2.2f, 1, St::Stereo, -3.5f },
              { S::Bell, 420.0f, -0.5f, 2.5f, 1, St::Stereo, -2.5f },
          } },
        { "De-Esser Band",
          false,
          {
              { S::Bell, 6500.0f, 0.0f, 4.0f, 1, St::Stereo, -6.0f },
          } },
        { "Radio Voice",
          false,
          {
              { S::LowCut, 110.0f, 0.0f, 0.71f, 3 },
              { S::Bell, 160.0f, 2.5f, 1.2f, 1 },
              { S::Bell, 500.0f, -2.5f, 1.8f, 1 },
              { S::Bell, 3500.0f, 3.5f, 1.3f, 1 },
              { S::HighCut, 12000.0f, 0.0f, 0.71f, 1 },
          } },
        { "Sidechain Unmask",
          false,
          {
              { S::Bell, 300.0f, 0.0f, 1.6f, 1, St::Stereo, -3.5f, true },
              { S::Bell, 1500.0f, 0.0f, 2.0f, 1, St::Stereo, -4.5f, true },
              { S::Bell, 3500.0f, 0.0f, 2.2f, 1, St::Stereo, -4.0f, true },
          } },
        { "Spectral Resonance Tamer",
          false,
          {
              { S::LowCut, 70.0f, 0.0f, 0.71f, 1 },
              { S::Bell, 2500.0f, 0.0f, 0.5f, 1, St::Stereo, -6.0f, false, true },
          } },
    };
    return presets;
}
} // namespace

int justEqProcessor::getNumPrograms() { return (int) factoryPresets().size(); }

const juce::String justEqProcessor::getProgramName (int index)
{
    const auto& ps = factoryPresets();
    return juce::isPositiveAndBelow (index, (int) ps.size()) ? juce::String (ps[(std::size_t) index].name)
                                                             : juce::String();
}

void justEqProcessor::setCurrentProgram (int index)
{
    const auto& ps = factoryPresets();
    if (!juce::isPositiveAndBelow (index, (int) ps.size()) || index == currentProgram) return;
    if (juce::MessageManager::existsAndIsCurrentThread())
        selectFactoryPreset (index, false);
    else
        messageBridge.post ([this, index] { selectFactoryPreset (index, false); });
}

void justEqProcessor::selectFactoryPreset (int index) { selectFactoryPreset (index, true); }

void justEqProcessor::selectFactoryPreset (int index, bool notifyHostProgram)
{
    const auto& ps = factoryPresets();
    if (!juce::isPositiveAndBelow (index, (int) ps.size())) return;
    stateGeneration.fetch_add (1, std::memory_order_acq_rel);
    refMatchCancel.store (true, std::memory_order_release);
    refMatchGeneration.fetch_add (1, std::memory_order_acq_rel);
    cancelLearnInternal();
    currentProgram = index;
    soloBandIndex.store (-1, std::memory_order_relaxed);

    const auto& pr = ps[(std::size_t) index];
    std::array<justeq::BandParams, justeq::kMaxBands> bands{};
    for (std::size_t i = 0; i < pr.bands.size() && i < justeq::kMaxBands; ++i)
    {
        auto& d = bands[i];
        const auto& s = pr.bands[i];
        d.active = true;
        d.shape = s.shape;
        d.freqHz = s.freqHz;
        d.gainDb = s.gainDb;
        d.q = s.q;
        d.slopeIdx = s.slopeIdx;
        d.stereo = s.stereo;
        d.dynRangeDb = s.dynRangeDb;
        d.dynAuto = true;
        d.dynExtSc = s.dynExtSc;
        d.dynSpectral = s.dynSpectral;
    }

    hasLearned.store (false, std::memory_order_release);
    suppressIntensityCallback.fetch_add (1, std::memory_order_acq_rel);
    applyBandsToHost (bands, true, "Load Preset");
    auto setGlobal = [this] (const char* id, float plain)
    {
        if (auto* p = apvts.getParameter (id))
        {
            const float norm = p->convertTo0to1 (p->getNormalisableRange().snapToLegalValue (plain));
            if (std::abs (p->getValue() - norm) > 1.0e-6f)
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (norm);
                p->endChangeGesture();
            }
        }
    };
    setGlobal ("input_gain", 0.0f);
    setGlobal ("output_gain", 0.0f);
    setGlobal ("phase_mode", pr.naturalPhase ? 1.0f : 0.0f);
    setGlobal ("linear_res", 1.0f);
    setGlobal ("auto_gain", 0.0f);
    setGlobal ("character", 0.0f);
    setGlobal ("tame", 0.0f);
    (void) apvts.copyState();
    suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);

    {
        const juce::ScopedLock sl (stateLock);
        currentPresetName = pr.name;
        unmaskPeer.clear();
        lastSummary.clear();
        lastExplanation.clear();
    }
    if (notifyHostProgram) updateHostDisplay (ChangeDetails().withProgramChanged (true));
    sendChangeMessage();
}

juce::File justEqProcessor::userPresetFolder()
{
    return justeq::paths::presets();
}

bool justEqProcessor::saveUserPreset (const juce::File& file)
{
    if (!file.getParentDirectory().createDirectory()) return false;
    juce::String prevName;
    const int prevProgram = currentProgram;
    {
        const juce::ScopedLock sl (stateLock);
        prevName = currentPresetName;
        currentPresetName = file.getFileNameWithoutExtension();
    }
    currentProgram = -1;
    if (!createStateXml()->writeTo (file))
    {
        currentProgram = prevProgram;
        const juce::ScopedLock sl (stateLock);
        currentPresetName = prevName;
        return false;
    }
    sendChangeMessage();
    return true;
}

bool justEqProcessor::loadUserPreset (const juce::File& file)
{
    const auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr || !xml->hasTagName (apvts.state.getType())) return false;
    const auto tree = juce::ValueTree::fromXml (*xml);
    if (!tree.isValid()) return false;
    cancelLearnInternal();
    soloBandIndex.store (-1, std::memory_order_relaxed);
    applyTreeUndoable (tree, "Load User Preset", false);
    currentProgram = -1;
    {
        const juce::ScopedLock sl (stateLock);
        currentPresetName = file.getFileNameWithoutExtension();
    }
    sendChangeMessage();
    return true;
}

juce::AudioProcessorEditor* justEqProcessor::createEditor() { return new justEqEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new justEqProcessor(); }
