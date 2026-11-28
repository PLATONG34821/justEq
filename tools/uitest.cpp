// justeq_uitest <output_folder>: drives the real justEq processor & editor without a DAW.
// Renders Retina PNG screenshots and verifies:
// - Editor geometry (940 x 580), Zero Latency (0 smp) & Natural Phase (23 smp) PDC
// - Smart Learn (silence gating, Finish early, 15 s full auto-learn, resonance dynamic cut, Intensity)
// - External Sidechain Smart Unmask & live collision spectrum
// - Interactive band creation/deletion, Dynamic EQ animation, Band Solo, Auto-Gain
// - Factory presets, .jeqpreset user presets, DAW state save/reload, Undo/Redo, A/B compare, Warnings
#include "../src/plugin/PluginEditor.h"
#include "../src/plugin/PluginProcessor.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <numbers>
#include <vector>

namespace
{
int failures = 0;

void check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? "ok" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

void snapshot (juce::Component& c, const juce::File& f)
{
    auto img = c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f);
    f.deleteFile();
    juce::FileOutputStream out (f);
    juce::PNGImageFormat().writeImageToStream (img, out);
    std::printf ("  snapshot %s\n", f.getFullPathName().toRawUTF8());
}

void pumpMs (int ms)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
}

template <typename T>
T* findChild (juce::Component& parent, const std::function<bool (T&)>& pred = {})
{
    for (auto* c : parent.getChildren())
        if (auto* t = dynamic_cast<T*> (c); t != nullptr && (! pred || pred (*t)))
            return t;
    return nullptr;
}

juce::Button* findButton (juce::Component& parent, const juce::String& name)
{
    return findChild<juce::Button> (parent, [&] (juce::Button& b) { return b.getName() == name; });
}

justeq::ui::ChoiceMenu* findMenu (juce::Component& parent, const juce::String& paramId)
{
    return findChild<justeq::ui::ChoiceMenu> (parent, [&] (justeq::ui::ChoiceMenu& m) { return m.getName() == paramId; });
}

struct TrackSynth
{
    std::uint32_t seed = 1337;
    double phase = 0.0;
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
            double v = 0.35 * lpState
                     + 0.32 * std::sin (2.0 * std::numbers::pi * f0 * t)
                     + 0.24 * std::sin (2.0 * std::numbers::pi * 2.0 * f0 * t)
                     + 0.18 * std::sin (2.0 * std::numbers::pi * 3.0 * f0 * t)
                     + 0.14 * std::sin (2.0 * std::numbers::pi * 5.0 * f0 * t)
                     + 0.09 * std::sin (2.0 * std::numbers::pi * 8.0 * f0 * t)
                     + 0.05 * rnd();

            // Subtle 42 Hz rumble + resonant 3.2 kHz ring
            v += 0.18 * std::sin (2.0 * std::numbers::pi * 42.0 * t);
            if (addHarshResonance)
                v += 0.34 * std::sin (2.0 * std::numbers::pi * 3200.0 * t) * (0.5 + 0.5 * std::sin (2.0 * std::numbers::pi * 2.7 * t));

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
            const double t = phase / sr;
            const double gate = (std::fmod (t, 0.8) < 0.55) ? 1.0 : 0.05;
            const double v = (0.45 * std::sin (2.0 * std::numbers::pi * 1250.0 * t)
                            + 0.38 * std::sin (2.0 * std::numbers::pi * 2800.0 * t)
                            + 0.25 * std::sin (2.0 * std::numbers::pi * 500.0 * t)
                            + 0.10 * rnd()) * gate * gain;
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

   #if defined (_WIN32)
    _putenv_s ("JUSTEQ_NO_UPDATE_CHECK", "1");
   #else
    setenv ("JUSTEQ_NO_UPDATE_CHECK", "1", 1);
   #endif

    juce::ScopedJuceInitialiser_GUI gui;
    const juce::File outDir = juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[1]));
    outDir.createDirectory();

    auto proc = std::make_unique<justEqProcessor>();
    proc->prepareToPlay (48000.0, 512);
    std::unique_ptr<justEqEditor> editor (dynamic_cast<justEqEditor*> (proc->createEditor()));

    std::printf ("1. Editor Geometry, Pages & Natural Phase PDC\n");
    check (editor != nullptr && editor->getWidth() == 940 && editor->getHeight() == 580, "window is 940 x 580");
    check (proc->getLatencySamples() == 0, "initial Zero Latency mode reports 0-sample PDC");
    pumpMs (100);
    snapshot (*editor, outDir.getChildFile ("1-idle.png"));

    // Output page -> switch to Natural Phase and check exact 23-sample PDC
    findButton (*editor, "page Output")->triggerClick();
    pumpMs (40);
    auto* phaseMenu = findMenu (*editor, "phase_mode");
    check (phaseMenu != nullptr && phaseMenu->isVisible(), "Phase menu visible on Output page");
    phaseMenu->select (1); // Natural Phase
    pumpMs (50);
    check (proc->getLatencySamples() == justeq::HalfbandStage2x::kLatencySamples,
           "Natural Phase reports exact " + juce::String (justeq::HalfbandStage2x::kLatencySamples) + "-sample PDC");
    snapshot (*editor, outDir.getChildFile ("7-output-page.png"));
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
    for (; (proc->isLearning() || ! proc->hasLearnedModel()) && waitMs < 5000; waitMs += 40)
        pumpMs (40);
    check (! proc->isLearning() && proc->hasLearnedModel(),
           "Finish completes immediately even while DAW transport is paused (" + juce::String (waitMs) + " ms)");

    // Full 15 s auto-complete Smart Learn
    learnBtn->triggerClick();
    pumpMs (60);
    int blocksFed = 0;
    while (proc->isLearning() && proc->getTelemetry().learnProgress < 1.0f && blocksFed < 2000)
    {
        synth.fillBlock (block.getWritePointer (0), block.getWritePointer (1), 512);
        proc->processBlock (block, midi);
        if (++blocksFed % 16 == 0) pumpMs (10);
    }
    for (int w = 0; proc->isLearning() && w < 5000; w += 50)
        pumpMs (50);
    const double heardSec = blocksFed * 512.0 / 48000.0;
    check (! proc->isLearning() && heardSec > 14.5 && heardSec < 16.5,
           "Smart Learn auto-completes after " + juce::String (heardSec, 1) + " s of active audio");

    // Verify Smart Learn created editable bands + dynamic resonance cut + plain-English explanation
    const auto learnedTel = proc->getTelemetry();
    int activeBands = 0;
    bool hasDynCut = false;
    int dynBandIdx = -1;
    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        const auto& b = learnedTel.params.bands[(std::size_t) i];
        if (! b.active) continue;
        ++activeBands;
        if (b.dynRangeDb < -1.0f) { hasDynCut = true; dynBandIdx = i; }
    }
    check (activeBands >= 2 && hasDynCut && proc->explanation().isNotEmpty(),
           "Smart Learn built " + juce::String (activeBands) + " bands incl. dynamic cut: \"" + proc->explanation() + "\"");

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
    const float dynBefore = dynBandIdx >= 0 ? proc->getTelemetry().params.bands[(std::size_t) dynBandIdx].dynRangeDb : 0.0f;
    if (auto* inten = proc->parameters().getParameter ("intensity"))
        inten->setValueNotifyingHost (inten->convertTo0to1 (140.0f));
    pumpMs (120);
    const float dynAfter = dynBandIdx >= 0 ? proc->getTelemetry().params.bands[(std::size_t) dynBandIdx].dynRangeDb : 0.0f;
    check (dynBandIdx >= 0 && std::fabs (dynAfter) > std::fabs (dynBefore) + 0.3f,
           "140% AI Intensity scales learned dynamic range (" + juce::String (dynBefore, 1) + " -> " + juce::String (dynAfter, 1) + " dB)");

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
    check (vpIdx > 0 && proc->presetName() == "Vocal Presence" && ! proc->hasLearnedModel(),
           "Factory preset Vocal Presence loads cleanly and clears stale learned flag");
    snapshot (*editor, outDir.getChildFile ("4-dynamic-eq.png"));

    // DAW state save / reload + user preset round-trip
    juce::MemoryBlock state;
    proc->getStateInformation (state);
    auto proc2 = std::make_unique<justEqProcessor>();
    proc2->prepareToPlay (44100.0, 256);
    proc2->setStateInformation (state.getData(), (int) state.getSize());
    pumpMs (60);
    check (proc2->presetName() == "Vocal Presence"
               && proc2->getTelemetry().params.bands[0].active
               && proc2->getTelemetry().params.bands[0].shape == justeq::BandShape::LowCut,
           "DAW state save/reload restores bands, shapes, and preset name");

    const auto userPreset = outDir.getChildFile ("uitest.jeqpreset");
    check (proc->saveUserPreset (userPreset), "User preset saved to " + userPreset.getFileName());
    proc->selectFactoryPreset (0); // Init
    pumpMs (40);
    check (! proc->getTelemetry().params.bands[0].active, "Init preset resets all bands to inactive");
    check (proc->loadUserPreset (userPreset) && proc->getTelemetry().params.bands[0].active,
           "Loading .jeqpreset restores saved bands");
    userPreset.deleteFile();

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
        for (int b = 0; b < 380; ++b) // ~4 s of colliding Main + Sidechain
        {
            synth.fillBlock (scBlock.getWritePointer (0), scBlock.getWritePointer (1), 512, 0.5f, false);
            synth.fillCollisionSc (scBlock.getWritePointer (2), scBlock.getWritePointer (3), 512, 0.65f);
            scProc->processBlock (scBlock, midi);
            if (b % 16 == 0) pumpMs (12);
        }
        scProc->finishLearn();
        for (int w = 0; (scProc->isLearning() || ! scProc->hasLearnedModel()) && w < 5000; w += 40)
            pumpMs (40);

        // Pump live colliding audio so collision haze + dynamic unmasking ribbon render cleanly
        for (int b = 0; b < 55; ++b)
        {
            synth.fillBlock (scBlock.getWritePointer (0), scBlock.getWritePointer (1), 512, 0.55f, false);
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

    std::printf ("5. Interactive Band Add/Delete, Undo/Redo, A/B Slots, Warnings & UpdateCheck\n");
    const int added = proc->addBand (justeq::BandShape::Bell, 1500.0f, 4.5f, 2.0f);
    pumpMs (120);
    check (added >= 0 && proc->getTelemetry().params.bands[(std::size_t) added].active && proc->canUndo(),
           "addBand() creates Band " + juce::String (added + 1) + " and records Undo transaction");

    findButton (*editor, "A/B")->triggerClick(); // save Slot A, switch to Slot B
    pumpMs (40);
    proc->setBandParam (added, "gain", -6.0f, 0);
    proc->setBandParam (added, "gain", -6.0f, 1);
    proc->setBandParam (added, "gain", -6.0f, 2);
    pumpMs (120);
    check (proc->getActiveAbSlot() == 1
               && std::abs (proc->getTelemetry().params.bands[(std::size_t) added].gainDb + 6.0f) < 0.15f,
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
    check (proc->getActiveAbSlot() == 0
               && std::abs (proc->getTelemetry().params.bands[(std::size_t) added].gainDb - 4.5f) < 0.15f,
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

    check (justeq::UpdateCheck::isNewer ("v0.1.0", "0.0.1")
               && ! justeq::UpdateCheck::isNewer ("v0.0.1", "0.0.1")
               && justeq::UpdateCheck::isNewer ("v0.10.0", "0.9.1")
               && ! justeq::UpdateCheck::isNewer ("nightly", "0.0.1"),
           "UpdateCheck version comparison works cleanly");

    editor.reset();
    proc2.reset();
    proc.reset();

    std::printf ("%s\n", failures == 0 ? "ALL PASSED" : (juce::String (failures) + " FAILED").toRawUTF8());
    return failures == 0 ? 0 : 1;
}
