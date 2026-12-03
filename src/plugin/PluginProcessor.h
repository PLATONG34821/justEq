#pragma once

#include "../core/AiEngine.h"
#include "../core/Analyzer.h"
#include "../core/EqEngine.h"
#include "../io/InstanceShare.h"
#include "../io/UpdateCheck.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class justEqProcessor final : public juce::AudioProcessor,
                              public juce::ChangeBroadcaster,
                              private juce::AudioProcessorValueTreeState::Listener,
                              private juce::Thread
{
public:
    static constexpr int kLearnFramesNeeded = 1500; // 15 s of active (> -58 dBFS) audio; silence doesn't count
    static constexpr int kLearnFramesMin = 300;     // Finish is allowed after 3 s
    static constexpr int kSpecHistory =
        16384; // mono audio history for live pre/post/SC FFT (4096 fast + 4x decimated bass FFT)

    struct Telemetry
    {
        float inputPeakDb = -100.0f;
        float outputPeakDb = -100.0f;
        float autoGainDb = 0.0f;
        float tameDb = 0.0f; // live whole-track Tame reduction (dB, <= 0)
        std::array<float, justeq::SpectralDynamics::kDisplayPoints>
            spectralDb{}; // live Spectral / Tame reduction curve
        float inputLufs = -70.0f;
        float outputLufsEst = -70.0f;
        float crestDb = 0.0f;
        float subRatio = 0.0f;
        int latencySamples = 0;
        double sampleRate = 48000.0;
        bool sidechainBusConnected = false;
        bool sidechainActive = false;
        int soloBand = -1;

        justeq::SourceProfile detectedProfile = justeq::SourceProfile::Auto;
        float detectedConfidence = 0.0f;

        bool learning = false;
        bool waitingForAudio = false;
        float learnProgress = 0.0f;

        std::array<float, justeq::kMaxBands> bandDynDb{};
        justeq::EqParams params{};
        // Smart Unmask target in another justEq instance (live 1/3-octave band energies, dBFS)
        bool peerActive = false;
        std::array<float, justeq::InstanceShare::kBands> peerBandDb{};

        int analyzerTiltIdx = 2; // 0 = 0 dB/oct, 1 = 3 dB/oct, 2 = 4.5 dB/oct
        int displayRangeIdx = 1; // 0 = +/-6, 1 = +/-12, 2 = +/-18, 3 = +/-30 dB
    };

    justEqProcessor();
    ~justEqProcessor() override;

    juce::AudioProcessorValueTreeState& parameters() { return apvts; }
    const juce::AudioProcessorValueTreeState& parameters() const { return apvts; }
    juce::UndoManager& getUndoManager() { return undoManager; }

    // ---- Undo / Redo & A/B Compare (message thread)
    bool canUndo() const { return undoManager.canUndo(); }
    bool canRedo() const { return undoManager.canRedo(); }
    void undo();
    void redo();
    int getActiveAbSlot() const { return activeAbSlot; }
    void toggleAbSlot();
    void copyAbSlot();

    // ---- Interactive band helpers (message thread)
    static juce::String bandParamId (int bandIdx, const char* suffix);
    int addBand (justeq::BandShape shape, float freqHz, float gainDb, float q = 1.0f, int slopeIdx = 1,
                 justeq::BandStereo stereo = justeq::BandStereo::Stereo);
    void deleteBand (int bandIdx);
    void setBandParam (int bandIdx, const char* suffix, float plainValue, int phase);
    void setSoloBand (int bandIdx);
    int getSoloBand() const { return soloBandIndex.load (std::memory_order_relaxed); }

    // ---- AI controls (message thread)
    void startLearn();
    void cancelLearn();
    void finishLearn();
    bool canFinishLearn() const
    {
        return learnProgressState.load (std::memory_order_relaxed) * kLearnFramesNeeded >= kLearnFramesMin;
    }
    bool isLearning() const
    {
        return learningState.load (std::memory_order_relaxed) || learnApplying.load (std::memory_order_relaxed);
    }
    bool hasLearnedModel() const { return hasLearned.load (std::memory_order_relaxed); }
    juce::String statusLine() const;
    juce::String explanation() const;

    /** Other justEq instances on this computer, and which one Smart Unmask carves against
        (empty = the External Sidechain). Learn with a target set carves wherever this track masks it. */
    juce::StringArray peerNames() const;
    struct MixSnapshot
    {
        juce::String selfName;
        bool selfActive = false;
        std::array<float, justeq::InstanceShare::kBands> selfBandDb{};
        std::vector<justeq::InstanceShare::Peer> peers;
    };
    /** This track's and every other justEq track's live 1/3-octave spectrum (for the Mix page). */
    MixSnapshot mixSnapshot() const;
    juce::String getUnmaskPeer() const
    {
        const juce::ScopedLock sl (stateLock);
        return unmaskPeer;
    }
    void setUnmaskPeer (const juce::String& name);
    juce::String instanceName() const;
    void updateTrackProperties (const TrackProperties&) override;

    /** Parametric Match Reference: fits 6-8 editable bands to match a reference file.
        `matchReferenceAsync` runs decoding and fitting off the message thread. */
    juce::String matchReference (const juce::File& referenceAudio);
    void matchReferenceAsync (const juce::File& referenceAudio, std::function<void (juce::String)> onDone);

    void startUpdateCheck();
    juce::String newerVersion() const;

    /** One actionable problem worth fixing right now, with a one-click fix (message thread). */
    struct Warning
    {
        juce::String text;
        juce::String paramId;
        float fixValue = 0.0f;
        bool addLowCut = false;
        float lowCutHz = 80.0f;
    };
    Warning currentWarning (const Telemetry&);
    void applyWarningFix (const Warning&);

    Telemetry getTelemetry() const;
    void copySpectrumHistory (std::array<float, kSpecHistory>& preDest, std::array<float, kSpecHistory>& postDest,
                              std::array<float, kSpecHistory>& scDest) const;

    // ---- AudioProcessor
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    using juce::AudioProcessor::processBlock;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    // Factory presets exposed as host programs; program 0 is "Init".
    int getNumPrograms() override;
    int getCurrentProgram() override { return std::max (0, currentProgram); }
    void setCurrentProgram (int index) override;
    void selectFactoryPreset (int index);
    const juce::String getProgramName (int index) override;
    void changeProgramName (int, const juce::String&) override {}

    // User presets (.jeqpreset XML files in userPresetFolder())
    static juce::File userPresetFolder();
    bool saveUserPreset (const juce::File& file);
    bool loadUserPreset (const juce::File& file);
    juce::String presetName() const
    {
        const juce::ScopedLock sl (stateLock);
        return currentPresetName;
    }

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    struct BandParamPtrs
    {
        std::atomic<float>* active = nullptr;
        std::atomic<float>* bypass = nullptr;
        std::atomic<float>* shape = nullptr;
        std::atomic<float>* freq = nullptr;
        std::atomic<float>* gain = nullptr;
        std::atomic<float>* q = nullptr;
        std::atomic<float>* slope = nullptr;
        std::atomic<float>* stereo = nullptr;
        std::atomic<float>* dynRange = nullptr;
        std::atomic<float>* dynThresh = nullptr;
        std::atomic<float>* dynAuto = nullptr;
        std::atomic<float>* dynExtSc = nullptr;
        std::atomic<float>* dynSpectral = nullptr;
    };

    void run() override;
    void handleDispatchTick();
    void parameterChanged (const juce::String& parameterID, float newValue) override;
    void cancelLearnInternal();
    void updateLatency (bool always);
    void applyIntensityUpdate();
    juce::String analyzeReferenceFile (const juce::File& referenceAudio, const std::atomic<bool>* cancel,
                                       justeq::SpectralProfile& outSpec) const;
    void selectFactoryPreset (int index, bool notifyHostProgram);
    void applyTreeUndoable (const juce::ValueTree& tree, const juce::String& transactionName, bool keepLearnAudio);
    justeq::EqParams readParams() const;
    void applyBandsToHost (const std::array<justeq::BandParams, justeq::kMaxBands>& bands, bool resetGlobals,
                           const juce::String& transactionName);
    /** Saved with every session and preset ("stateVersion"); raise it, and migrate in applyStateXml, when the
        meaning of a saved property changes. Sessions saved before it existed have none (read as 0). */
    static constexpr int kStateVersion = 1;
    std::unique_ptr<juce::XmlElement> createStateXml();
    void applyStateXml (const juce::XmlElement& xml, bool snapDsp);
    void restoreLearnedFromTree (const juce::ValueTree& tree, bool keepLearnAudio);

    int currentProgram = 0;
    int activeAbSlot = 0;
    std::array<std::unique_ptr<juce::XmlElement>, 2> abSlots{};

    juce::UndoManager undoManager{ 30000, 30 };
    juce::AudioProcessorValueTreeState apvts;

    // Raw atomic parameter pointers (real-time safe)
    std::array<BandParamPtrs, justeq::kMaxBands> bp{};
    std::atomic<float>* pInputGain = nullptr;
    std::atomic<float>* pOutputGain = nullptr;
    std::atomic<float>* pGainScale = nullptr;
    std::atomic<float>* pPhaseMode = nullptr;
    std::atomic<float>* pAutoGain = nullptr;
    std::atomic<float>* pListen = nullptr;
    std::atomic<float>* pBypass = nullptr;
    std::atomic<float>* pInvert = nullptr;
    std::atomic<float>* pCharacter = nullptr;
    std::atomic<float>* pTame = nullptr;
    std::atomic<float>* pLinearRes = nullptr;
    std::atomic<float>* pProfile = nullptr;
    std::atomic<float>* pIntensity = nullptr;
    std::atomic<float>* pAnalyzerTilt = nullptr;
    std::atomic<float>* pDisplayRange = nullptr;

    // Real-time DSP (audio thread only)
    justeq::EqEngine eq;
    std::atomic<int> reportedLatency{ 0 };
    std::atomic<bool> snapDspRequested{ false };
    std::atomic<bool> scBusAvailable{ false };
    std::atomic<bool> scSignalActive{ false };
    std::atomic<int> soloBandIndex{ -1 };

    // Lock-free SPSC audio FIFO -> analyzer/AI thread (Main + optional Ext SC)
    static constexpr int kFifoCapacity = 65536;
    juce::AbstractFifo audioFifo{ kFifoCapacity };
    std::vector<float> fifoMainL, fifoMainR, fifoScL, fifoScR;
    std::atomic<double> currentSampleRate{ 48000.0 };
    std::atomic<bool> analyzerNeedsPrepare{ true };

    // Analyzer & AI state (owned by background thread)
    justeq::FeatureAnalyzer analyzer;
    std::atomic<uint64_t> learnGeneration{ 0 };
    std::atomic<uint64_t> stateGeneration{ 0 };
    std::atomic<bool> stopWorker{ false };
    std::atomic<bool> latencyUpdatePending{ false };
    std::atomic<bool> intensityUpdatePending{ false };
    std::atomic<bool> refMatchCancel{ false };
    std::atomic<uint64_t> refMatchGeneration{ 0 };
    std::thread refMatchThread;
    std::atomic<bool> learnResetRequested{ false };
    std::atomic<bool> learnFinishRequested{ false };
    std::atomic<bool> learningState{ false };
    std::atomic<bool> learnApplying{ false };
    std::atomic<bool> waitingAudioState{ false };
    std::atomic<float> learnProgressState{ 0.0f };

    // Live metering atomics
    std::atomic<float> meterInPeakDb{ -100.0f };
    std::atomic<float> meterOutPeakDb{ -100.0f };
    std::atomic<float> meterAutoGainDb{ 0.0f };
    std::atomic<float> meterTameDb{ 0.0f };
    std::array<std::atomic<float>, justeq::SpectralDynamics::kDisplayPoints> meterSpectralDb{};
    std::atomic<float> meterInLufs{ -70.0f };
    std::atomic<float> meterOutLufsEst{ -70.0f };
    std::atomic<float> meterCrestDb{ 0.0f };
    std::atomic<float> meterSubRatio{ 0.0f };
    std::atomic<int> meterDetectedProfile{ 0 };
    std::atomic<float> meterDetectedConf{ 0.0f };
    std::array<std::atomic<float>, justeq::kMaxBands> meterBandDynDb{};

    // Live spectrum ring buffers (relaxed atomics, display only)
    std::array<std::atomic<float>, kSpecHistory> preRing{};
    std::array<std::atomic<float>, kSpecHistory> postRing{};
    std::array<std::atomic<float>, kSpecHistory> scRing{};
    std::atomic<int> specRingWrite{ 0 };

    // Learned prediction & captured audio (guarded by stateLock)
    mutable juce::CriticalSection stateLock;
    justeq::AiPrediction learnedPrediction{};
    std::atomic<bool> hasLearned{ false };
    juce::String lastSummary, lastExplanation;
    std::vector<float> learnAudioL, learnAudioR;
    std::vector<float> learnAudioPendingL, learnAudioPendingR, learnScPendingL, learnScPendingR;
    double learnAudioRate = 48000.0;
    bool learnSawExtSc = false;

    // Multi-instance spectrum sharing (published by the AI thread; peers read from any thread)
    std::unique_ptr<justeq::InstanceShare> share;
    std::array<std::atomic<float>, justeq::InstanceShare::kBands> ownBandDb{};
    std::atomic<bool> ownActive{ false };
    juce::String trackName, unmaskPeer;                               // guarded by stateLock
    std::array<double, justeq::InstanceShare::kBands> learnPeerPow{}; // AI thread only
    int learnPeerCount = 0;
    juce::String learnPeerName;

    // Warning hysteresis (message thread)
    int warnHoldTicks = 0;
    Warning heldWarning;
    juce::String currentPresetName{ "Init" };
    std::atomic<int> suppressIntensityCallback{ 0 };
    juce::SharedResourcePointer<justeq::UpdateCheck> updates;

    struct CallbackGuard
    {
        std::mutex mutex;
        bool alive = true;
    };
    struct DispatchTimer final : private juce::Timer
    {
        DispatchTimer (std::shared_ptr<CallbackGuard> g, std::function<void()> onTick)
            : guard (std::move (g)), tick (std::move (onTick))
        {
            startTimer (15);
        }
        ~DispatchTimer() override { stopTimer(); }
        void timerCallback() override
        {
            const std::lock_guard<std::mutex> lock (guard->mutex);
            if (!guard->alive)
            {
                stopTimer();
                return;
            }
            tick();
        }
        std::shared_ptr<CallbackGuard> guard;
        std::function<void()> tick;
    };
    std::shared_ptr<CallbackGuard> callbackGuard = std::make_shared<CallbackGuard>();
    std::unique_ptr<DispatchTimer> dispatchTimer;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (justEqProcessor)
};
