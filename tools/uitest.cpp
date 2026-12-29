#include "UiTest.h"
#include "StateChecks.h"
using namespace justtest;
// justeq_uitest <output_folder>: drives the real justEq processor & editor without a DAW.
// Renders Retina PNG screenshots and verifies:
// - Editor geometry (940 x 580), Zero Latency (0 smp) & Natural Phase (23 smp) PDC
// - Smart Learn (silence gating, Finish early, 15 s full auto-learn, resonance dynamic cut, Intensity)
// - External Sidechain Smart Unmask & live collision spectrum
// - Interactive band creation/deletion, Dynamic EQ animation, Band Solo, Auto-Gain
// - Factory presets, .jeqpreset user presets, DAW state save/reload, Undo/Redo, A/B compare, Warnings
// - Linear Phase & Spectral-band PDC, Analog Character, multi-instance spectrum sharing & Smart Unmask vs an instance
#include "../src/plugin/PluginEditor.h"
#include "../src/plugin/PluginProcessor.h"
#include "../src/io/SupportPaths.h"

#include "Check.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <numbers>
#include <thread>
#include <vector>

namespace
{





// UI state follows the editor's timers; slow CI runners need longer than a fixed pump






justeq::ui::ChoiceMenu* findMenu (juce::Component& parent, const juce::String& paramId)
{
    return findChild<justeq::ui::ChoiceMenu> (parent,
                                              [&] (justeq::ui::ChoiceMenu& m) { return m.getName() == paramId; });
}

struct TrackSynth
{
    std::uint32_t seed = 1337;
    double phase = 0.0, scPhase = 0.0;
    double sr = 48000.0;
    double lpState = 0.0;

    double rnd()
    {
        seed = (seed * 1103515245u + 12345u) & 0x7fffffffu;
        return (double) seed / 0x7fffffff * 2.0 - 1.0;
    }

    // Rich harmonic vocal/guitar-like phrase with subtle sub rumble and a resonant upper-mid spike at 3.2 kHz
    void fillBlock (float* l, float* r, int n, float gain = 0.45f, bool addHarshResonance = true)
    {
        for (int i = 0; i < n; ++i)
        {
            const double t = phase / sr;
            phase += 1.0;
            const double env = 0.65 + 0.35 * std::sin (2.0 * std::numbers::pi * 1.4 * t);
            const double f0 = 220.0 * (1.0 + 0.008 * std::sin (2.0 * std::numbers::pi * 5.2 * t));

            // Pink-ish broadband bed + harmonic voice body
            lpState = 0.88 * lpState + 0.12 * rnd();
            double v = 0.35 * lpState + 0.32 * std::sin (2.0 * std::numbers::pi * f0 * t) +
                       0.24 * std::sin (2.0 * std::numbers::pi * 2.0 * f0 * t) +
                       0.18 * std::sin (2.0 * std::numbers::pi * 3.0 * f0 * t) +
                       0.14 * std::sin (2.0 * std::numbers::pi * 5.0 * f0 * t) +
                       0.09 * std::sin (2.0 * std::numbers::pi * 8.0 * f0 * t) + 0.05 * rnd();

            // Subtle 42 Hz rumble + resonant 3.2 kHz ring
            v += 0.18 * std::sin (2.0 * std::numbers::pi * 42.0 * t);
            if (addHarshResonance)
                v += 0.34 * std::sin (2.0 * std::numbers::pi * 3200.0 * t) *
                     (0.5 + 0.5 * std::sin (2.0 * std::numbers::pi * 2.7 * t));

            const float sL = (float) (v * env * gain);
            const float sR = (float) ((v * 0.94 + 0.06 * lpState) * env * gain);
            l[i] = sL;
            if (r != nullptr) r[i] = sR;
        }
    }

    // Colliding lead vocal / snare-mid sidechain signal concentrated at 1.25 kHz and 3.0 kHz
    void fillCollisionSc (float* l, float* r, int n, float gain = 0.55f)
    {
        for (int i = 0; i < n; ++i)
        {
            const double t = scPhase / sr;
            scPhase += 1.0;
            const double gate = (std::fmod (t, 0.8) < 0.55) ? 1.0 : 0.05;
            const double v = (0.45 * std::sin (2.0 * std::numbers::pi * 1250.0 * t) +
                              0.38 * std::sin (2.0 * std::numbers::pi * 2800.0 * t) +
                              0.25 * std::sin (2.0 * std::numbers::pi * 500.0 * t) + 0.10 * rnd()) *
                             gate * gain;
            l[i] = (float) v;
            if (r != nullptr) r[i] = (float) (v * 0.96);
        }
    }
};
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf (stderr, "usage: justeq_uitest <output_folder>\n");
        return 2;
    }

#if defined(_WIN32)
    _putenv_s ("JUSTEQ_NO_UPDATE_CHECK", "1");
#else
    setenv ("JUSTEQ_NO_UPDATE_CHECK", "1", 1);
#endif

    juce::ScopedJuceInitialiser_GUI gui;
    checkWaitHelpers();
    const juce::File outDir = juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[1]));
    outDir.createDirectory();

    auto proc = std::make_unique<justEqProcessor>();
    proc->prepareToPlay (48000.0, 512);
    checkStateSanitation (*proc, "output_gain");

    std::unique_ptr<justEqEditor> editor (dynamic_cast<justEqEditor*> (proc->createEditor()));

    std::printf ("1. Editor Geometry, Pages & Natural Phase PDC\n");
    check (editor != nullptr && editor->getWidth() == 940 && editor->getHeight() == 580, "window is 940 x 580");
    check (proc->getLatencySamples() == 0, "initial Zero Latency mode reports 0-sample PDC");
    pumpMs (100);
    snapshot (*editor, outDir.getChildFile ("1-idle.png"));

    // Quick add uses the same undoable band insertion as the graph, never a whole preset.
    {
        auto* cut = findButton (*editor, "Cut rumble");
        auto* mud = findButton (*editor, "Reduce mud");
        auto* quick = findButton (*editor, "Quick add");
        auto* canvas = findChild<justeq::ui::EqCanvas> (*editor);
        auto* gain = findChild<justeq::ui::Knob> (*editor, [] (auto& k)
                                                  { return k.getName() == justEqProcessor::bandParamId (0, "gain"); });
        check (cut && mud && quick && canvas && gain && cut->isVisible() && !quick->isVisible(),
               "Empty Band page offers quick starting curves");
        if (cut && mud && quick && canvas && gain)
        {
            cut->triggerClick();
            check (waitFor ([&] { return quick->isVisible() && canvas->getSelectedBand() == 0; }),
                   "Quick add selects the new band");
            const auto first = proc->getTelemetry().params.bands[0];
            auto* slope = findMenu (*editor, justEqProcessor::bandParamId (0, "slope"));
            check (first.active && first.shape == justeq::BandShape::LowCut && std::abs (first.freqHz - 75.0f) < 0.1f &&
                       !gain->isVisible() && slope && slope->isVisible(),
                   "Low Cut shows Slope instead of unsupported gain controls");
            snapshot (*editor, outDir.getChildFile ("1b-low-cut.png"));
            quick->triggerClick();
            check (waitFor ([&] { return mud->isVisible(); }), "Quick add reopens without replacing the first band");
            mud->triggerClick();
            check (waitFor ([&] { return canvas->getSelectedBand() == 1 && gain->isVisible(); }),
                   "Adding a Bell restores gain controls");
            const auto bands = proc->getTelemetry().params.bands;
            check (bands[0].active && bands[1].active && std::abs (bands[1].gainDb + 2.5f) < 0.01f &&
                       std::abs (bands[1].freqHz - 300.0f) < 0.1f,
                   "Reduce mud adds a 300 Hz cut alongside the first filter");
            proc->undo();
            check (waitFor ([&]
                            { return canvas->getSelectedBand() == 0 && !proc->getTelemetry().params.bands[1].active; }),
                   "Undo removes only the second shortcut");
            proc->undo();
            check (waitFor ([&] { return cut->isVisible() && !proc->getTelemetry().params.bands[0].active; }),
                   "Undo restores the empty Band page");
        }
    }

    // Output page -> switch to Natural Phase and check exact 23-sample PDC
    findButton (*editor, "page Output")->triggerClick();
    pumpMs (40);
    auto* phaseMenu = findMenu (*editor, "phase_mode");
    waitFor ([&] { return phaseMenu != nullptr && phaseMenu->isVisible(); });
    check (phaseMenu != nullptr && phaseMenu->isVisible(), "Phase menu visible on Output page");
    phaseMenu->select (1); // Natural Phase
    pumpMs (50);
    check (proc->getLatencySamples() == justeq::HalfbandStage2x::kLatencySamples,
           "Natural Phase reports exact " + juce::String (justeq::HalfbandStage2x::kLatencySamples) + "-sample PDC");
    phaseMenu->select (2); // Linear Phase
    pumpMs (50);
    check (proc->getLatencySamples() == justeq::LinearPhaseFir::latencyFor (48000.0),
           "Linear Phase reports " + juce::String (proc->getLatencySamples()) + "-sample PDC");
    auto* resMenu = findMenu (*editor, "linear_res");
    waitFor ([&] { return resMenu != nullptr && resMenu->isVisible(); });
    check (resMenu != nullptr && resMenu->isVisible(), "Resolution menu appears in Linear Phase");
    resMenu->select (0);
    pumpMs (60);
    check (proc->getLatencySamples() == justeq::LinearPhaseFir::latencyFor (48000.0, 0),
           "Low resolution reports " + juce::String (proc->getLatencySamples()) + "-sample PDC");
    resMenu->select (1);
    pumpMs (60);
    auto* characterMenu = findMenu (*editor, "character");
    waitFor ([&] { return characterMenu != nullptr && characterMenu->isVisible(); });
    check (characterMenu != nullptr && characterMenu->isVisible(), "Character menu visible on Output page");
    characterMenu->select (2);
    pumpMs (40);
    check (proc->getTelemetry().params.character == justeq::Character::Warm, "Character menu selects Warm");
    if (auto* tame = proc->parameters().getParameter ("tame"))
    {
        tame->setValueNotifyingHost (tame->convertTo0to1 (6.0f));
        pumpMs (60);
        const int withTame = proc->getLatencySamples();
        auto* invert = dynamic_cast<juce::ToggleButton*> (findButton (*editor, "Invert"));
        check (invert && invert->isVisible() &&
                   invert->getWidth() >= justeq::ui::DashboardLookAndFeel::toggleWidth (*invert),
               "Invert label fits when Linear Phase and Resolution are visible");
        snapshot (*editor, outDir.getChildFile ("7-output-page.png"));
        tame->setValueNotifyingHost (0.0f);
        pumpMs (60);
        check (withTame ==
                       justeq::LinearPhaseFir::latencyFor (48000.0) + justeq::SpectralDynamics::latencyFor (48000.0) &&
                   proc->getLatencySamples() == justeq::LinearPhaseFir::latencyFor (48000.0),
               "Tame adds the Spectral stage's PDC on top of Linear Phase (" + juce::String (withTame) +
                   " smp) and removes it at Off");
    }
    characterMenu->select (0);
    phaseMenu->select (0); // back to Zero Latency
    pumpMs (40);
    check (proc->getLatencySamples() == 0, "Zero Latency restores 0-sample PDC");
    findButton (*editor, "page Band")->triggerClick();

    std::printf ("2. Smart Learn (Silence Gate, Early Finish, 15 s Auto-Complete & Resonance Cut)\n");
    auto* learnBtn = findButton (*editor, "Learn");
    learnBtn->triggerClick();
    pumpMs (60);
    check (proc->isLearning(), "clicking Learn starts Smart Learn");

    TrackSynth synth;
    juce::AudioBuffer<float> block (2, 512);
    juce::MidiBuffer midi;

    // Feed ~1.5 s of audio so progress bar is visible -> capture 2-learning.png
    for (int b = 0; b < 140; ++b)
    {
        synth.fillBlock (block.getWritePointer (0), block.getWritePointer (1), 512);
        proc->processBlock (block, midi);
        if (b % 16 == 0) pumpMs (20);
    }
    pumpMs (80);
    snapshot (*editor, outDir.getChildFile ("2-learning.png"));

    // Pauses must not count: 2 s silence keeps progress flat
    const float progBeforeSilence = proc->getTelemetry().learnProgress;
    for (int b = 0; b < 190; ++b)
    {
        block.clear();
        proc->processBlock (block, midi);
        if (b % 16 == 0) pumpMs (20);
    }
    pumpMs (80);
    check (proc->isLearning() && std::abs (proc->getTelemetry().learnProgress - progBeforeSilence) < 0.005f,
           "2 s of silence does not advance Smart Learn (progress stays " + juce::String (progBeforeSilence, 3) + ")");

    // Feed another ~2.3 s -> Finish becomes available; press Finish while paused (no more audio blocks needed!)
    for (int b = 0; b < 220; ++b)
    {
        synth.fillBlock (block.getWritePointer (0), block.getWritePointer (1), 512);
        proc->processBlock (block, midi);
        if (b % 16 == 0) pumpMs (20);
    }
    pumpMs (120);
    check (proc->isLearning() && learnBtn->getButtonText() == "Finish", "after >3 s Learn offers Finish");
    learnBtn->triggerClick();
    int waitMs = 0;
    for (; (proc->isLearning() || !proc->hasLearnedModel()) && waitMs < 5000; waitMs += 40)
        pumpMs (40);
    check (!proc->isLearning() && proc->hasLearnedModel(),
           "Finish completes immediately even while DAW transport is paused (" + juce::String (waitMs) + " ms)");

    // Full 15 s auto-complete Smart Learn
    learnBtn->triggerClick();
    pumpMs (60);
    int blocksFed = 0;
    for (int stallMs = 0;
         proc->isLearning() && proc->getTelemetry().learnProgress < 1.0f && blocksFed < 2000 && stallMs < 10000;)
    {
        // Feeding is faster than real time; let the learn worker catch up so slow CI runners don't overshoot 15 s
        if (blocksFed * 512.0 / 48000.0 - proc->getTelemetry().learnProgress * 15.0 > 0.3)
        {
            pumpMs (10);
            stallMs += 10;
            continue;
        }
        stallMs = 0;
        synth.fillBlock (block.getWritePointer (0), block.getWritePointer (1), 512);
        proc->processBlock (block, midi);
        if (++blocksFed % 16 == 0) pumpMs (10);
    }
    for (int w = 0; proc->isLearning() && w < 5000; w += 50)
        pumpMs (50);
    const double heardSec = blocksFed * 512.0 / 48000.0;
    check (!proc->isLearning() && heardSec > 14.5 && heardSec < 16.5,
           "Smart Learn auto-completes after " + juce::String (heardSec, 1) + " s of active audio");

    // Verify Smart Learn created editable bands + dynamic resonance cut + plain-English explanation
    const auto learnedTel = proc->getTelemetry();
    int activeBands = 0;
    bool hasDynCut = false;
    int dynBandIdx = -1;
    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        const auto& b = learnedTel.params.bands[(std::size_t) i];
        if (!b.active) continue;
        ++activeBands;
        if (b.dynRangeDb < -1.0f)
        {
            hasDynCut = true;
            dynBandIdx = i;
        }
    }
    check (activeBands >= 2 && hasDynCut && proc->explanation().isNotEmpty(),
           "Smart Learn built " + juce::String (activeBands) + " bands incl. dynamic cut: \"" + proc->explanation() +
               "\"");

    // Feed live audio so spectrum + dynamic curve settle cleanly for screenshots
    if (dynBandIdx >= 0) editor->selectBand (dynBandIdx);
    for (int b = 0; b < 60; ++b)
    {
        synth.fillBlock (block.getWritePointer (0), block.getWritePointer (1), 512);
        proc->processBlock (block, midi);
        if (b % 10 == 0) pumpMs (20);
    }
    pumpMs (80);
    snapshot (*editor, outDir.getChildFile ("3-learned-eq.png"));

    findButton (*editor, "page AI")->triggerClick();
    pumpMs (60);
    snapshot (*editor, outDir.getChildFile ("6-ai-page.png"));
    findButton (*editor, "page Band")->triggerClick();

    // Test AI Intensity scaling (100% -> 140%)
    const float dynBefore =
        dynBandIdx >= 0 ? proc->getTelemetry().params.bands[(std::size_t) dynBandIdx].dynRangeDb : 0.0f;
    if (auto* inten = proc->parameters().getParameter ("intensity"))
        inten->setValueNotifyingHost (inten->convertTo0to1 (140.0f));
    pumpMs (120);
    const float dynAfter =
        dynBandIdx >= 0 ? proc->getTelemetry().params.bands[(std::size_t) dynBandIdx].dynRangeDb : 0.0f;
    check (dynBandIdx >= 0 && std::fabs (dynAfter) > std::fabs (dynBefore) + 0.3f,
           "140% AI Intensity scales learned dynamic range (" + juce::String (dynBefore, 1) + " -> " +
               juce::String (dynAfter, 1) + " dB)");

    std::printf ("3. Dynamic EQ Animation, Factory Presets, User Presets & DAW State Round-Trip\n");
    int vpIdx = -1;
    for (int i = 0; i < proc->getNumPrograms(); ++i)
        if (proc->getProgramName (i) == "Vocal Presence") vpIdx = i;
    proc->selectFactoryPreset (vpIdx);
    pumpMs (60);
    editor->selectBand (1); // 280 Hz dynamic band
    for (int b = 0; b < 60; ++b)
    {
        synth.fillBlock (block.getWritePointer (0), block.getWritePointer (1), 512, 0.75f);
        proc->processBlock (block, midi);
        if (b % 10 == 0) pumpMs (20);
    }
    pumpMs (80);
    check (vpIdx > 0 && proc->presetName() == "Vocal Presence" && !proc->hasLearnedModel(),
           "Factory preset Vocal Presence loads cleanly and clears stale learned flag");
    snapshot (*editor, outDir.getChildFile ("4-dynamic-eq.png"));

    // DAW state save / reload + user preset round-trip
    juce::MemoryBlock state;
    proc->getStateInformation (state);
    auto proc2 = std::make_unique<justEqProcessor>();
    proc2->prepareToPlay (44100.0, 256);
    proc2->setStateInformation (state.getData(), (int) state.getSize());
    pumpMs (60);
    check (proc2->presetName() == "Vocal Presence" && proc2->getTelemetry().params.bands[0].active &&
               proc2->getTelemetry().params.bands[0].shape == justeq::BandShape::LowCut,
           "DAW state save/reload restores bands, shapes, and preset name");

    const auto isolatedRoot = justeq::paths::dataOverride();
    const auto userPreset = (isolatedRoot == juce::File() ? outDir : proc->userPresetFolder())
                                .getChildFile ("uitest.jeqpreset");
    if (isolatedRoot != juce::File())
        check (userPreset.isAChildOf (isolatedRoot), "Default user presets stay inside JUSTEQ_DATA_DIR");
    checkPresetSave (*proc, userPreset);
    proc->selectFactoryPreset (0); // Init
    pumpMs (40);
    check (!proc->getTelemetry().params.bands[0].active, "Init preset resets all bands to inactive");
    check (proc->loadUserPreset (userPreset) && proc->getTelemetry().params.bands[0].active,
           "Loading .jeqpreset restores saved bands");
    userPreset.deleteFile();

    std::printf ("3b. Spectral Band (latency follows the toggle)\n");
    {
        const int sb = proc->addBand (justeq::BandShape::Bell, 3000.0f, 0.0f, 0.7f);
        pumpMs (40);
        proc->setBandParam (sb, "dyn_range", -6.0f, 0);
        proc->setBandParam (sb, "dyn_range", -6.0f, 1);
        proc->setBandParam (sb, "dyn_range", -6.0f, 2);
        editor->selectBand (sb);
        editor->showPage (justEqEditor::Page::Band);
        pumpMs (40);
        juce::Button* spectralToggle = nullptr;
        waitFor (
            [&]
            {
                spectralToggle = findButton (*editor, "Spectral");
                return spectralToggle != nullptr && spectralToggle->isVisible() && spectralToggle->isEnabled();
            });
        check (spectralToggle != nullptr && spectralToggle->isVisible() && spectralToggle->isEnabled(),
               "Spectral toggle on the Band page");
        spectralToggle->triggerClick();
        pumpMs (60);
        const int withSpectral = proc->getLatencySamples();
        juce::AudioBuffer<float> blk (2, 512);
        for (int b = 0; b < 120; ++b)
        {
            synth.fillBlock (blk.getWritePointer (0), blk.getWritePointer (1), 512, 0.5f, true);
            proc->processBlock (blk, midi);
            if (b % 12 == 0) pumpMs (12);
        }
        pumpMs (60);
        const float liveSpectral = proc->getTelemetry().bandDynDb[(std::size_t) sb];
        snapshot (*editor, outDir.getChildFile ("9-spectral-band.png"));
        spectralToggle->triggerClick();
        pumpMs (60);
        check (withSpectral == justeq::SpectralDynamics::latencyFor (48000.0) && proc->getLatencySamples() == 0 &&
                   liveSpectral < -0.5f,
               "Spectral band adds " + juce::String (withSpectral) + " smp PDC while on (live reduction " +
                   juce::String (liveSpectral, 1) + " dB), 0 when off");
        proc->deleteBand (sb);
        pumpMs (40);
    }

    std::printf ("4. External Sidechain Smart Unmask & Collision Spectrum\n");
    {
        // Enable external sidechain bus on a dedicated processor+editor instance
        auto scProc = std::make_unique<justEqProcessor>();
        auto layout = scProc->getBusesLayout();
        layout.inputBuses.getReference (1) = juce::AudioChannelSet::stereo();
        const bool layoutOk = scProc->setBusesLayout (layout);
        scProc->prepareToPlay (48000.0, 512);
        std::unique_ptr<justEqEditor> scEd (dynamic_cast<justEqEditor*> (scProc->createEditor()));

        juce::AudioBuffer<float> scBlock (4, 512);
        scProc->startLearn();
        pumpMs (40);
        auto addRegister = [] (juce::AudioBuffer<float>& buf, double& ph)
        {
            for (int i = 0; i < buf.getNumSamples(); ++i, ph += 1.0)
            {
                const float v = (float) (0.16 * std::sin (2.0 * std::numbers::pi * 1250.0 * ph / 48000.0) +
                                         0.10 * std::sin (2.0 * std::numbers::pi * 2650.0 * ph / 48000.0));
                buf.getWritePointer (0)[i] += v;
                buf.getWritePointer (1)[i] += v;
            }
        };
        double regPhase = 0.0;
        for (int b = 0; b < 380; ++b) // ~4 s of colliding Main + Sidechain
        {
            synth.fillBlock (scBlock.getWritePointer (0), scBlock.getWritePointer (1), 512, 0.5f, false);
            addRegister (scBlock, regPhase);
            synth.fillCollisionSc (scBlock.getWritePointer (2), scBlock.getWritePointer (3), 512, 0.65f);
            scProc->processBlock (scBlock, midi);
            if (b % 16 == 0) pumpMs (12);
        }
        scProc->finishLearn();
        for (int w = 0; (scProc->isLearning() || !scProc->hasLearnedModel()) && w < 5000; w += 40)
            pumpMs (40);

        // Pump live colliding audio so collision haze + dynamic unmasking ribbon render cleanly
        for (int b = 0; b < 55; ++b)
        {
            synth.fillBlock (scBlock.getWritePointer (0), scBlock.getWritePointer (1), 512, 0.55f, false);
            addRegister (scBlock, regPhase);
            synth.fillCollisionSc (scBlock.getWritePointer (2), scBlock.getWritePointer (3), 512, 0.72f);
            scProc->processBlock (scBlock, midi);
            if (b % 10 == 0) pumpMs (20);
        }
        pumpMs (80);
        const auto scTel = scProc->getTelemetry();
        bool hasExtScDynBand = false;
        for (const auto& b : scTel.params.bands)
            if (b.active && b.dynExtSc && b.dynRangeDb < -1.0f) hasExtScDynBand = true;

        check (layoutOk && scTel.sidechainBusConnected && scTel.sidechainActive && hasExtScDynBand,
               "Smart Unmask auto-carved Ext-SC dynamic bands: \"" + scProc->explanation() + "\"");
        snapshot (*scEd, outDir.getChildFile ("5-unmask-sc.png"));
    }

    std::printf ("4b. Multi-Instance Spectrum Sharing & Smart Unmask vs another justEq\n");
    {
        // Raw shared-memory slots: a peer sees the other's name/spectrum but never itself
        const auto shm = juce::File::createTempFile ("shm");
        {
            justeq::InstanceShare a (shm), b (shm);
            std::array<float, justeq::InstanceShare::kBands> bands{};
            bands.fill (-40.0f);
            bands[17] = -12.0f;
            a.publish ("Lead Vox", bands, true);
            b.publish ("Pads", bands, false);
            justeq::InstanceShare::Peer seen;
            const auto bPeers = b.peers();
            check (a.isAvailable() && bPeers.size() == 1 && b.findPeer ("Lead Vox", seen) &&
                       std::abs (seen.bandDb[17] + 12.0f) < 1.0e-4f && seen.active && a.peers().size() == 1 &&
                       !a.peers()[0].active,
                   "Memory-mapped slots: each instance sees the other's live spectrum, never itself");
        }
        {
            justeq::InstanceShare c (shm);
            check (c.peers().empty(), "Closed instances release their slots");
        }
        shm.deleteFile();

        // Two real processors: "Pads" learns against "Lead Vox" with no sidechain routing
        auto lead = std::make_unique<justEqProcessor>();
        auto pads = std::make_unique<justEqProcessor>();
        juce::AudioProcessor::TrackProperties tpLead, tpPads;
        tpLead.name = juce::String ("Lead Vox");
        tpPads.name = juce::String ("Pads");
        lead->updateTrackProperties (tpLead);
        pads->updateTrackProperties (tpPads);
        lead->prepareToPlay (48000.0, 512);
        pads->prepareToPlay (48000.0, 512);
        std::unique_ptr<justEqEditor> padsEd (dynamic_cast<justEqEditor*> (pads->createEditor()));

        juce::AudioBuffer<float> leadBuf (2, 512), padBuf (2, 512);
        TrackSynth leadSynth, padSynth;
        double padRegPhase = 0.0;
        auto padsWithRegister = [&]
        {
            padSynth.fillBlock (padBuf.getWritePointer (0), padBuf.getWritePointer (1), 512, 0.5f, false);
            for (int i = 0; i < 512; ++i, padRegPhase += 1.0) // pads sit right in the lead's 1.25 / 2.65 kHz register
            {
                const float v = (float) (0.16 * std::sin (2.0 * std::numbers::pi * 1250.0 * padRegPhase / 48000.0) +
                                         0.10 * std::sin (2.0 * std::numbers::pi * 2650.0 * padRegPhase / 48000.0));
                padBuf.getWritePointer (0)[i] += v;
                padBuf.getWritePointer (1)[i] += v;
            }
        };
        bool peerListed = false;
        for (int b = 0; b < 60; ++b)
        {
            leadSynth.fillCollisionSc (leadBuf.getWritePointer (0), leadBuf.getWritePointer (1), 512, 0.6f);
            lead->processBlock (leadBuf, midi);
            pumpMs (10);
            peerListed = peerListed || pads->peerNames().contains ("Lead Vox");
        }
        pads->setUnmaskPeer ("Lead Vox");
        pads->startLearn();
        pumpMs (40);
        for (int b = 0; b < 420; ++b) // ~4.5 s of both tracks playing
        {
            leadSynth.fillCollisionSc (leadBuf.getWritePointer (0), leadBuf.getWritePointer (1), 512, 0.6f);
            padsWithRegister();
            lead->processBlock (leadBuf, midi);
            pads->processBlock (padBuf, midi);
            if (b % 8 == 0) pumpMs (10);
        }
        pads->finishLearn();
        for (int w = 0; (pads->isLearning() || !pads->hasLearnedModel()) && w < 5000; w += 40)
            pumpMs (40);
        for (int b = 0; b < 40; ++b)
        {
            leadSynth.fillCollisionSc (leadBuf.getWritePointer (0), leadBuf.getWritePointer (1), 512, 0.6f);
            padsWithRegister();
            lead->processBlock (leadBuf, midi);
            pads->processBlock (padBuf, midi);
            if (b % 6 == 0) pumpMs (20);
        }
        pumpMs (150);

        const auto tel = pads->getTelemetry();
        bool selfTriggeredCut = false;
        for (const auto& b : tel.params.bands)
            if (b.active && !b.dynExtSc && b.dynRangeDb < -1.0f && std::abs (b.gainDb) < 0.05f) selfTriggeredCut = true;
        check (peerListed && tel.peerActive && selfTriggeredCut && pads->statusLine().contains ("vs Lead Vox"),
               "Smart Unmask vs another instance: \"" + pads->statusLine() + "\" -> \"" + pads->explanation() + "\"");
        padsEd->showPage (justEqEditor::Page::Ai);
        pumpMs (80);
        snapshot (*padsEd, outDir.getChildFile ("8-unmask-instance.png"));

        // Mix page: the lead shows up with its collision band, and clicking it toggles the Unmask target
        findButton (*padsEd, "page Mix")->triggerClick();
        for (int b = 0; b < 30; ++b)
        {
            leadSynth.fillCollisionSc (leadBuf.getWritePointer (0), leadBuf.getWritePointer (1), 512, 0.6f);
            padsWithRegister();
            lead->processBlock (leadBuf, midi);
            pads->processBlock (padBuf, midi);
            if (b % 5 == 0) pumpMs (25);
        }
        pumpMs (250);
        const auto mix = pads->mixSnapshot();
        float clash1250 = 0.0f;
        for (const auto& peer : mix.peers)
            if (peer.name == "Lead Vox")
                clash1250 = justeq::AiEngine::maskingCarve (justeq::AiEngine::profileFromBandDb (mix.selfBandDb),
                                                            justeq::AiEngine::profileFromBandDb (peer.bandDb))[18];
        auto* mixView = findChild<justeq::ui::MixView> (*padsEd);
        waitFor ([&] { return mixView != nullptr && mixView->isVisible(); });
        check (mixView != nullptr && mixView->isVisible() && mix.selfActive && clash1250 > 3.0f,
               "Mix page lists Lead Vox with a 1.25 kHz collision (score " + juce::String (clash1250, 1) + ")");
        snapshot (*padsEd, outDir.getChildFile ("10-mix-page.png"));
        mixView->mouseDown (juce::MouseEvent (
            juce::Desktop::getInstance().getMainMouseSource(), { 60.0f, 36.0f }, {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
            mixView, mixView, juce::Time::getCurrentTime(), { 60.0f, 36.0f }, juce::Time::getCurrentTime(), 1, false));
        pumpMs (40);
        check (pads->getUnmaskPeer().isEmpty(),
               "Clicking the targeted row on the Mix page returns Unmask to the External Sidechain");
        padsEd.reset();
        pads.reset();
        lead.reset();

        // InstanceShare safety: NaN/Inf clamping, multi-byte UTF-8 boundary truncation & clean expiry
        justeq::InstanceShare s1, s2;
        if (s1.isAvailable() && s2.isAvailable())
        {
            std::array<float, justeq::InstanceShare::kBands> dirty{};
            dirty.fill (std::numeric_limits<float>::quiet_NaN());
            dirty[0] = std::numeric_limits<float>::infinity();
            dirty[1] = -std::numeric_limits<float>::infinity();
            dirty[2] = -18.0f;
            const juce::String longUtf8 = juce::String::repeatedString (
                juce::String::fromUTF8 ("\xe0\xb9\x80\xe0\xb8\x9e\xe0\xb8\xa5\xe0\xb8\x87"), 20);
            s1.publish (longUtf8, dirty, true);
            const auto peers = s2.peers();
            bool foundClean = false;
            for (const auto& peer : peers)
            {
                if (peer.name.isNotEmpty())
                {
                    bool allFin = true;
                    for (float v : peer.bandDb)
                        allFin = allFin && std::isfinite (v) && v >= -120.0f && v <= 24.0f;
                    foundClean = allFin && peer.name.toRawUTF8() != nullptr &&
                                 juce::CharPointer_UTF8::isValidString (peer.name.toRawUTF8(),
                                                                        (int) peer.name.getNumBytesAsUTF8());
                }
            }
            check (foundClean, "InstanceShare clamps non-finite bands and preserves valid UTF-8 truncation");
        }
    }

    std::printf ("5. Interactive Band Add/Delete, Undo/Redo, A/B Slots, Warnings & UpdateCheck\n");
    const int added = proc->addBand (justeq::BandShape::Bell, 1500.0f, 4.5f, 2.0f);
    waitFor ([&] { return proc->canUndo(); }, 2000);
    check (added >= 0 && proc->getTelemetry().params.bands[(std::size_t) added].active && proc->canUndo(),
           "addBand() creates Band " + juce::String (added + 1) + " and records Undo transaction");

    findButton (*editor, "A/B")->triggerClick(); // save Slot A, switch to Slot B
    pumpMs (40);
    proc->setBandParam (added, "gain", -6.0f, 0);
    proc->setBandParam (added, "gain", -6.0f, 1);
    proc->setBandParam (added, "gain", -6.0f, 2);
    pumpMs (120);
    check (proc->getActiveAbSlot() == 1 &&
               std::abs (proc->getTelemetry().params.bands[(std::size_t) added].gainDb + 6.0f) < 0.15f,
           "Slot B holds independent -6.0 dB gain");
    proc->undo();
    pumpMs (40);
    check (std::abs (proc->getTelemetry().params.bands[(std::size_t) added].gainDb - 4.5f) < 0.15f,
           "Undo reverts Band gain back to +4.5 dB");
    proc->redo();
    pumpMs (40);
    check (std::abs (proc->getTelemetry().params.bands[(std::size_t) added].gainDb + 6.0f) < 0.15f,
           "Redo reapplies -6.0 dB gain");
    findButton (*editor, "A/B")->triggerClick(); // back to Slot A (+4.5 dB)
    pumpMs (60);
    check (proc->getActiveAbSlot() == 0 &&
               std::abs (proc->getTelemetry().params.bands[(std::size_t) added].gainDb - 4.5f) < 0.15f,
           "A/B toggle switches cleanly back to Slot A (+4.5 dB)");

    // Warning & one-click fix
    {
        auto t = proc->getTelemetry();
        t.learning = false;
        t.inputLufs = -12.0f;
        t.outputPeakDb = 0.4f;
        t.params.bypass = false;
        const auto w = proc->currentWarning (t);
        proc->applyWarningFix (w);
        check (w.paramId == "output_gain" && proc->parameters().getRawParameterValue ("output_gain")->load() < -2.5f,
               "Clipping warning (\"" + w.text + "\") lowers Output trim via one-click fix");
    }

    check (justeq::UpdateCheck::isNewer ("v0.1.0", "0.0.1") && !justeq::UpdateCheck::isNewer ("v0.0.1", "0.0.1") &&
               justeq::UpdateCheck::isNewer ("v0.10.0", "0.9.1") && !justeq::UpdateCheck::isNewer ("nightly", "0.0.1"),
           "UpdateCheck version comparison works cleanly");

    // Concurrent off-thread setStateInformation + off-thread processor destruction while DispatchTimer ticks.
    {
        auto p1 = std::make_unique<justEqProcessor>();
        auto p2 = std::make_unique<justEqProcessor>();
        p1->prepareToPlay (48000.0, 512);
        p2->prepareToPlay (48000.0, 512);
        for (int ph : { 0, 1, 2 })
        {
            p1->setBandParam (0, "active", 1.0f, ph);
            p1->setBandParam (0, "gain", 3.5f, ph);
            p2->setBandParam (0, "active", 1.0f, ph);
            p2->setBandParam (0, "gain", -4.5f, ph);
        }
        juce::MemoryBlock s1, s2;
        p1->getStateInformation (s1);
        p2->getStateInformation (s2);

        std::thread tA ([&]
        {
            for (int i = 0; i < 10; ++i)
                p1->setStateInformation (s1.getData(), (int) s1.getSize());
        });
        std::thread tB ([&]
        {
            for (int i = 0; i < 10; ++i)
                p1->setStateInformation (s2.getData(), (int) s2.getSize());
        });
        tA.join();
        tB.join();
        pumpMs (100);
        juce::AudioBuffer<float> buf (2, 512);
        buf.clear();
        juce::MidiBuffer midi;
        p1->processBlock (buf, midi);
        bool finite = true;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 512; ++i)
                finite = finite && std::isfinite (buf.getSample (c, i));

        for (int iter = 0; iter < 5; ++iter)
        {
            auto offProc = std::make_unique<justEqProcessor>();
            offProc->prepareToPlay (48000.0, 512);
            pumpMs (35);
            std::atomic<bool> killed{ false };
            std::thread killer ([dead = std::move (offProc), &killed]() mutable
            {
                dead.reset();
                killed.store (true, std::memory_order_release);
            });
            justtest::waitFor ([&] { return killed.load (std::memory_order_acquire); }, 5000);
            killer.join();
        }
        pumpMs (60);
        check (finite, "concurrent off-thread setStateInformation and DispatchTimer teardown survive cleanly");
    }

    editor.reset();
    proc2.reset();
    proc.reset();

    return finishChecks();
}
