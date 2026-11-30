#include "PluginEditor.h"

#include <algorithm>
#include <cmath>

using namespace justeq;
using namespace justeq::ui;

namespace
{
constexpr int windowW = 940, windowH = 580, margin = 28;

juce::Font wordmarkLight() { return font (Weight::Light, 23.0f, 0.01f); }
juce::Font wordmarkBold() { return font (Weight::SemiBold, 23.0f, 0.01f); }
int wordmarkWidth()
{
    return (int) std::ceil (juce::GlyphArrangement::getStringWidth (wordmarkLight(), "just") +
                            juce::GlyphArrangement::getStringWidth (wordmarkBold(), "Eq"));
}

const juce::String& dot()
{
    static const auto s = juce::String::fromUTF8 ("  \xc2\xb7  ");
    return s;
}

juce::String fmtDb1 (float v) { return juce::String (v, 1) + " dB"; }
juce::String fmtSignedDb (float v) { return (v > 0.05f ? "+" : "") + juce::String (v, 1) + " dB"; }
juce::String fmtHz (float v)
{
    return v >= 1000.0f ? juce::String (v / 1000.0f, v >= 10000.0f ? 1 : 2) + " kHz"
                        : juce::String (juce::roundToInt (v)) + " Hz";
}
juce::String fmtQ (float v) { return juce::String (v, v >= 10.0f ? 1 : 2); }
juce::String fmtPct (float v) { return juce::String (juce::roundToInt (v)) + " %"; }
} // namespace

justEqEditor::justEqEditor (justEqProcessor& p) : AudioProcessorEditor (&p), proc (p)
{
    setLookAndFeel (&lnf);
    auto& apvts = proc.parameters();

    // ---- Top bar
    setupPill (presetButton, "Presets", "Factory presets, your presets, and Save Preset...", {});
    presetButton.onClick = [this] { showPresetMenu(); };

    setupPill (undoButton, "Undo", "Undo last EQ or Smart Learn change", {});
    undoButton.onClick = [this]
    {
        proc.undo();
        refreshControls();
    };
    setupPill (redoButton, "Redo", "Redo parameter change", {});
    redoButton.onClick = [this]
    {
        proc.redo();
        refreshControls();
    };

    setupPill (abButton, "A/B", "Toggle between A and B comparison slots", Palette::accentTo);
    abButton.setClickingTogglesState (false);
    abButton.onClick = [this]
    {
        proc.toggleAbSlot();
        refreshControls();
    };

    setupPill (copyAbButton, "Copy A/B", "Copy the active slot into the other comparison slot", {});
    copyAbButton.onClick = [this]
    {
        proc.copyAbSlot();
        refreshControls();
    };

    learnButton.setName ("Learn");
    learnButton.setTitle ("AI Learn");
    learnButton.setTooltip (
        "Smart Learn: listens to 15 s of audio and shapes your track (or carves Ext-SC collisions automatically). "
        "Press Finish after 3 s to apply early.");
    learnButton.onClick = [this]
    {
        if (!proc.isLearning())
            proc.startLearn();
        else if (proc.canFinishLearn())
            proc.finishLearn();
        else
            proc.cancelLearn();
    };
    addAndMakeVisible (learnButton);

    setupPill (autoGainButton, "Auto-Gain", "Closed-loop BS.1770 loudness compensation", Palette::accentTo);
    autoGainAttachment = std::make_unique<juce::ButtonParameterAttachment> (*apvts.getParameter ("auto_gain"),
                                                                            autoGainButton, apvts.undoManager);

    setupPill (bypassButton, "Bypass", "Unity bypass (click-free, phase-aligned)", Palette::warn);
    bypassAttachment = std::make_unique<juce::ButtonParameterAttachment> (*apvts.getParameter ("bypass"), bypassButton,
                                                                          apvts.undoManager);

    // ---- Readout alert / update pills
    setupPill (warningButton, "Warning", "A problem worth fixing; click to apply the suggested fix", {});
    warningButton.setColour (juce::TextButton::buttonColourId, Palette::warn.withAlpha (0.22f));
    warningButton.setColour (juce::TextButton::textColourOffId, Palette::text);
    warningButton.setVisible (false);
    warningButton.onClick = [this]
    {
        proc.applyWarningFix (warning);
        warning = {};
        warningButton.setVisible (false);
        ensureValidSelection();
        refreshControls();
    };

    setupPill (updateButton, "Update", "A newer justEq is out: opens the download page", {});
    updateButton.setVisible (false);
    updateButton.onClick = [this]
    {
        const auto v = updates->newerVersion();
        justeq::UpdateCheck::dismiss (v);
        justeq::UpdateCheck::releasePage().launchInDefaultBrowser();
        updateButton.setVisible (false);
        resized();
    };
    updates->start();

    // ---- Hero Canvas
    addAndMakeVisible (canvas);
    canvas.onSelectBand = [this] (int idx) { selectBand (idx); };
    canvas.onAddBand = [this] (BandShape sh, float hz, float db)
    {
        const int idx = proc.addBand (sh, hz, db, sh == BandShape::LowCut || sh == BandShape::HighCut ? 0.71f : 1.0f);
        if (idx >= 0)
        {
            selectBand (idx);
            if (page != Page::Band) showPage (Page::Band);
        }
    };
    canvas.onDeleteBand = [this] (int idx)
    {
        proc.deleteBand (idx);
        ensureValidSelection();
        refreshControls();
    };
    canvas.onEditBand = [this] (int idx, const char* suffix, float plain, int phase)
    { proc.setBandParam (idx, suffix, plain, phase); };
    canvas.onToggleSolo = [this] (int idx)
    {
        proc.setSoloBand (proc.getSoloBand() == idx ? -1 : idx);
        refreshControls();
    };

    // ---- Page tabs + active band chips
    // Tab order on screen: Band, AI, Mix, Output (Page enum values stay stable)
    static const char* pageNames[4]{ "Band", "AI", "Output", "Mix" };
    for (int i = 0; i < 4; ++i)
    {
        auto t = std::make_unique<TabButton> (pageNames[i]);
        t->setName (juce::String ("page ") + pageNames[i]);
        t->onClick = [this, i] { showPage ((Page) i); };
        addAndMakeVisible (*t);
        pageTabs[(std::size_t) i] = std::move (t);
    }

    for (int i = 0; i < kMaxBands; ++i)
    {
        auto chip = std::make_unique<PillButton> (juce::String (i + 1));
        chip->setName ("BandChip " + juce::String (i + 1));
        chip->setTooltip ("Select Band " + juce::String (i + 1));
        chip->setColour (juce::TextButton::buttonOnColourId, Palette::forBand (i));
        chip->setColour (juce::TextButton::textColourOnId, Palette::bgBottom);
        chip->onClick = [this, i]
        {
            selectBand (i);
            if (page != Page::Band) showPage (Page::Band);
        };
        addChildComponent (*chip);
        bandChips[(std::size_t) i] = std::move (chip);
    }

    setupPill (addBandChip, "Add Band", "Add a new EQ band (or double-click anywhere on the spectrum)", {});
    addBandChip.iconScale = 0.85f;
    addBandChip.onClick = [this]
    {
        // Place new band in an uncrowded frequency slot
        static constexpr float slots[12]{ 1000.0f, 250.0f, 3200.0f, 80.0f,    8000.0f, 500.0f,
                                          1600.0f, 140.0f, 5500.0f, 12000.0f, 60.0f,   2200.0f };
        int count = 0;
        for (int i = 0; i < kMaxBands; ++i)
            if (lastTel.params.bands[(std::size_t) i].active) ++count;
        const int idx = proc.addBand (BandShape::Bell, slots[count % 12], 0.0f, 1.0f);
        if (idx >= 0)
        {
            selectBand (idx);
            if (page != Page::Band) showPage (Page::Band);
        }
    };

    // ---- Band page controls (bound initially to band 0, rebound dynamically to selectedBand)
    setupPill (emptyAddBandBtn, "Add Band", "Create Band 1 at 1 kHz", {});
    emptyAddBandBtn.setVisible (false);
    emptyAddBandBtn.onClick = [this] { addBandChip.triggerClick(); };

    shapeMenu = std::make_unique<ChoiceMenu> (apvts, justEqProcessor::bandParamId (0, "shape"), "Shape");
    stereoMenu = std::make_unique<ChoiceMenu> (apvts, justEqProcessor::bandParamId (0, "stereo"), "Stereo");
    slopeMenu = std::make_unique<ChoiceMenu> (apvts, justEqProcessor::bandParamId (0, "slope"), "Slope");
    shapeMenu->setTooltip ("Filter shape (Bell, Shelves, Butterworth Cuts, Notch, Band Pass, Tilt, All Pass)");
    stereoMenu->setTooltip ("Process Stereo, Left, Right, Mid, or Side only");
    slopeMenu->setTooltip ("Butterworth cut slope (6 to 48 dB/oct)");
    addChildComponent (*shapeMenu);
    addChildComponent (*stereoMenu);
    addChildComponent (*slopeMenu);

    setupPill (soloBandButton, "Solo Band", "Audition this band's frequency range", Palette::warn);
    soloBandButton.setClickingTogglesState (false);
    soloBandButton.setVisible (false);
    soloBandButton.onClick = [this]
    {
        if (selectedBand >= 0)
        {
            proc.setSoloBand (proc.getSoloBand() == selectedBand ? -1 : selectedBand);
            refreshControls();
        }
    };

    setupPill (deleteBandButton, "Delete Band", "Remove the selected EQ band", {});
    deleteBandButton.setVisible (false);
    deleteBandButton.onClick = [this]
    {
        if (selectedBand >= 0)
        {
            proc.deleteBand (selectedBand);
            ensureValidSelection();
            refreshControls();
        }
    };

    bandExtScToggle.setTooltip ("Trigger this band's dynamic EQ from the DAW's external sidechain input");
    bandDynAutoToggle.setTooltip ("Automatically adapt dynamic threshold to this band's average level");
    bandBypassToggle.setTooltip ("Bypass only this band");
    bandSpectralToggle.setTooltip (
        "Spectral dynamics: instead of turning the whole band down, pull down only the narrow "
        "peaks (resonances, whistles, harsh harmonics) inside it. With Ext SC on, duck only the "
        "frequencies where the sidechain plays. Adds ~32 ms latency while in use.");
    addChildComponent (bandSpectralToggle);
    addChildComponent (bandExtScToggle);
    addChildComponent (bandDynAutoToggle);
    addChildComponent (bandBypassToggle);

    kFreq = std::make_unique<Knob> (apvts, justEqProcessor::bandParamId (0, "freq"), "Freq", fmtHz, false);
    kGain = std::make_unique<Knob> (apvts, justEqProcessor::bandParamId (0, "gain"), "Gain", fmtSignedDb, true);
    kQ = std::make_unique<Knob> (apvts, justEqProcessor::bandParamId (0, "q"), "Q", fmtQ, false);
    kDynRange = std::make_unique<Knob> (
        apvts, justEqProcessor::bandParamId (0, "dyn_range"), "Dyn Range",
        [] (float v) { return std::fabs (v) < 0.05f ? juce::String ("Off") : fmtSignedDb (v); }, true);
    kDynThresh =
        std::make_unique<Knob> (apvts, justEqProcessor::bandParamId (0, "dyn_thresh"), "Dyn Thresh", fmtDb1, false);
    for (auto* k : { kFreq.get(), kGain.get(), kQ.get(), kDynRange.get(), kDynThresh.get() })
    {
        k->setTooltip ("Drag up/down (Shift = fine), double-click to reset, double-click value to type");
        addChildComponent (*k);
    }

    // ---- Mix page
    mixView.setTooltip ("Every justEq track on this computer. Warm = where this track hides the other one, "
                        "pink = where it hides this one. Click a track to target it with Smart Unmask.");
    mixView.onPickTarget = [this] (const juce::String& name)
    {
        proc.setUnmaskPeer (name);
        mixView.update (proc.mixSnapshot(), proc.getUnmaskPeer());
        refreshControls();
    };
    addChildComponent (mixView);

    // ---- AI page controls
    profileMenu = std::make_unique<ChoiceMenu> (apvts, "profile", "Source");
    profileMenu->setTooltip ("What Smart Learn should assume it is hearing (Auto classifies it from audio)");
    addChildComponent (*profileMenu);

    setupPill (matchButton, "Match Reference",
               "Pick a reference track: after Learn, justEq fits editable parametric bands to match its tonal curve",
               {});
    matchButton.setVisible (false);
    matchButton.onClick = [this] { chooseReference(); };

    setupPill (unmaskTargetButton, "Unmask Target",
               "Smart Unmask target: carve against the External Sidechain, or against another justEq instance "
               "(no sidechain routing needed). Then press Learn while both tracks play.",
               {});
    unmaskTargetButton.setVisible (false);
    unmaskTargetButton.onClick = [this] { showUnmaskTargetMenu(); };

    kIntensity = std::make_unique<Knob> (apvts, "intensity", "Intensity", fmtPct, false);
    kIntensity->setTooltip ("Scale Smart Learn / Match Reference EQ strength from 50% (subtle) to 150% (bold)");
    addChildComponent (*kIntensity);

    // ---- Output page controls
    phaseMenu = std::make_unique<ChoiceMenu> (apvts, "phase_mode", "Phase");
    listenMenu = std::make_unique<ChoiceMenu> (apvts, "listen", "Listen");
    tiltMenu = std::make_unique<ChoiceMenu> (apvts, "analyzer_tilt", "Tilt");
    rangeMenu = std::make_unique<ChoiceMenu> (apvts, "display_range", "Scale");
    resolutionMenu = std::make_unique<ChoiceMenu> (apvts, "linear_res", "Res");
    resolutionMenu->setTooltip ("Linear Phase resolution: Low (~96 ms latency, looser low end), Medium (~181 ms) or "
                                "High (~352 ms, sharpest low cuts) at 44.1 / 48 kHz");
    addChildComponent (*resolutionMenu);
    characterMenu = std::make_unique<ChoiceMenu> (apvts, "character", "Character");
    characterMenu->setTooltip ("Analog Character: Clean, Subtle (gentle odd harmonics) or Warm (adds even harmonics). "
                               "Only bands that boost or cut are coloured; 0 dB stays clean.");
    addChildComponent (*characterMenu);
    phaseMenu->setTooltip ("Zero Latency (0 smp, analog-matched curves), Natural Phase (2x oversampling, 23 smp) "
                           "or Linear Phase (no phase shift at all, ~180 ms latency: mastering & multi-mic)");
    listenMenu->setTooltip (
        "Output, Delta (hear only what the EQ adds/removes), or Sidechain (hear the external SC input)");
    tiltMenu->setTooltip ("Spectrum visual tilt around 1 kHz (4.5 dB/oct matches balanced mixes)");
    rangeMenu->setTooltip ("Vertical dB scale of the EQ display");
    addChildComponent (*phaseMenu);
    addChildComponent (*listenMenu);
    addChildComponent (*tiltMenu);
    addChildComponent (*rangeMenu);

    setupToggle (invertToggle, "invert", "Flip every band's boost/cut polarity and dynamic direction",
                 invertAttachment);

    kInputGain = std::make_unique<Knob> (apvts, "input_gain", "Input", fmtSignedDb, true);
    kOutputGain = std::make_unique<Knob> (apvts, "output_gain", "Output", fmtSignedDb, true);
    kGainScale = std::make_unique<Knob> (apvts, "gain_scale", "Gain Scale", fmtPct, false);
    kTame = std::make_unique<Knob> (
        apvts, "tame", "Tame", [] (float v) { return v < 0.05f ? juce::String ("Off") : juce::String (v, 1) + " dB"; },
        false);
    for (auto* k : { kInputGain.get(), kOutputGain.get(), kGainScale.get(), kTame.get() })
    {
        k->setTooltip ("Drag up/down (Shift = fine), double-click to reset, double-click value to type");
        addChildComponent (*k);
    }
    kTame->setTooltip ("Tame: pull down resonances and harsh peaks across the whole track, up to this many dB, "
                       "leaving everything else alone. Adds ~32 ms latency while on.");

    setSize (windowW, windowH);
    proc.addChangeListener (this);
    lastTel = proc.getTelemetry();
    ensureValidSelection();
    showPage (Page::Band);
    refreshControls();
    timerCallback();
    startTimerHz (30);
}

justEqEditor::~justEqEditor()
{
    stopTimer();
    proc.setSoloBand (-1);
    proc.removeChangeListener (this);
    setLookAndFeel (nullptr);
}

void justEqEditor::setupPill (PillButton& b, const juce::String& name, const juce::String& tooltip,
                              juce::Colour onColour)
{
    b.setName (name);
    b.setTitle (name);
    b.setTooltip (tooltip);
    if (onColour != juce::Colour())
    {
        b.setClickingTogglesState (true);
        b.setColour (juce::TextButton::buttonOnColourId, onColour);
        b.setColour (juce::TextButton::textColourOnId, Palette::bgBottom);
    }
    addAndMakeVisible (b);
}

void justEqEditor::setupToggle (juce::ToggleButton& t, const char* paramId, const juce::String& tooltip,
                                std::unique_ptr<juce::ButtonParameterAttachment>& att)
{
    t.setName (t.getButtonText());
    t.setTooltip (tooltip);
    addChildComponent (t);
    att = std::make_unique<juce::ButtonParameterAttachment> (*proc.parameters().getParameter (paramId), t,
                                                             proc.parameters().undoManager);
}

juce::String justEqEditor::learnButtonText() const
{
    return !proc.isLearning() ? "Learn" : proc.canFinishLearn() ? "Finish" : "Cancel";
}

void justEqEditor::ensureValidSelection()
{
    const auto t = proc.getTelemetry();
    if (selectedBand >= 0 && selectedBand < kMaxBands && t.params.bands[(std::size_t) selectedBand].active) return;

    selectedBand = -1;
    for (int i = 0; i < kMaxBands; ++i)
    {
        if (t.params.bands[(std::size_t) i].active)
        {
            selectedBand = i;
            break;
        }
    }
    canvas.setSelectedBand (selectedBand);
    if (selectedBand >= 0) rebindBandInspector (selectedBand);
}

void justEqEditor::selectBand (int bandIdx)
{
    lastTel = proc.getTelemetry();
    if (bandIdx >= 0 && bandIdx < kMaxBands && lastTel.params.bands[(std::size_t) bandIdx].active)
    {
        selectedBand = bandIdx;
        canvas.setSelectedBand (bandIdx);
        rebindBandInspector (bandIdx);
    }
    else
    {
        selectedBand = -1;
        canvas.setSelectedBand (-1);
    }
    for (int i = 0; i < kMaxBands; ++i)
        bandChips[(std::size_t) i]->setToggleState (i == selectedBand, juce::dontSendNotification);
    showPage (page);
}

void justEqEditor::rebindBandInspector (int bandIdx)
{
    if (bandIdx < 0 || bandIdx >= kMaxBands || bandIdx == boundBand) return;
    boundBand = bandIdx;
    auto& apvts = proc.parameters();

    shapeMenu->rebind (apvts, justEqProcessor::bandParamId (bandIdx, "shape"));
    stereoMenu->rebind (apvts, justEqProcessor::bandParamId (bandIdx, "stereo"));
    slopeMenu->rebind (apvts, justEqProcessor::bandParamId (bandIdx, "slope"));

    bandExtScAtt.reset();
    bandDynAutoAtt.reset();
    bandBypassAtt.reset();
    bandSpectralAtt.reset();
    bandExtScAtt = std::make_unique<juce::ButtonParameterAttachment> (
        *apvts.getParameter (justEqProcessor::bandParamId (bandIdx, "dyn_ext_sc")), bandExtScToggle, apvts.undoManager);
    bandDynAutoAtt = std::make_unique<juce::ButtonParameterAttachment> (
        *apvts.getParameter (justEqProcessor::bandParamId (bandIdx, "dyn_auto")), bandDynAutoToggle, apvts.undoManager);
    bandBypassAtt = std::make_unique<juce::ButtonParameterAttachment> (
        *apvts.getParameter (justEqProcessor::bandParamId (bandIdx, "bypass")), bandBypassToggle, apvts.undoManager);
    bandSpectralAtt = std::make_unique<juce::ButtonParameterAttachment> (
        *apvts.getParameter (justEqProcessor::bandParamId (bandIdx, "dyn_spectral")), bandSpectralToggle,
        apvts.undoManager);

    kFreq->rebind (apvts, justEqProcessor::bandParamId (bandIdx, "freq"));
    kGain->rebind (apvts, justEqProcessor::bandParamId (bandIdx, "gain"));
    kQ->rebind (apvts, justEqProcessor::bandParamId (bandIdx, "q"));
    kDynRange->rebind (apvts, justEqProcessor::bandParamId (bandIdx, "dyn_range"));
    kDynThresh->rebind (apvts, justEqProcessor::bandParamId (bandIdx, "dyn_thresh"));

    const auto bandCol = Palette::forBand (bandIdx);
    for (auto* k : { kFreq.get(), kGain.get(), kQ.get(), kDynRange.get(), kDynThresh.get() })
        k->setAccentColour (bandCol);
}

void justEqEditor::showPage (Page pg)
{
    page = pg;
    for (int i = 0; i < 4; ++i)
        pageTabs[(std::size_t) i]->setToggleState ((int) pg == i, juce::dontSendNotification);
    mixView.setVisible (pg == Page::Mix);
    if (pg == Page::Mix) mixView.update (proc.mixSnapshot(), proc.getUnmaskPeer());

    const bool hasBand =
        (selectedBand >= 0 && selectedBand < kMaxBands && lastTel.params.bands[(std::size_t) selectedBand].active);
    const bool showBandControls = (pg == Page::Band && hasBand);
    const bool showCutSlope =
        showBandControls && (lastTel.params.bands[(std::size_t) selectedBand].shape == BandShape::LowCut ||
                             lastTel.params.bands[(std::size_t) selectedBand].shape == BandShape::HighCut);

    emptyAddBandBtn.setVisible (pg == Page::Band && !hasBand);
    shapeMenu->setVisible (showBandControls);
    stereoMenu->setVisible (showBandControls);
    slopeMenu->setVisible (showCutSlope);
    soloBandButton.setVisible (showBandControls);
    deleteBandButton.setVisible (showBandControls);
    bandExtScToggle.setVisible (showBandControls);
    bandDynAutoToggle.setVisible (showBandControls);
    bandBypassToggle.setVisible (showBandControls);
    bandSpectralToggle.setVisible (showBandControls);
    for (auto* k : { kFreq.get(), kGain.get(), kQ.get(), kDynRange.get(), kDynThresh.get() })
        k->setVisible (showBandControls);

    profileMenu->setVisible (pg == Page::Ai);
    matchButton.setVisible (pg == Page::Ai);
    unmaskTargetButton.setVisible (pg == Page::Ai);
    kIntensity->setVisible (pg == Page::Ai);

    phaseMenu->setVisible (pg == Page::Output);
    listenMenu->setVisible (pg == Page::Output);
    tiltMenu->setVisible (pg == Page::Output);
    rangeMenu->setVisible (pg == Page::Output);
    characterMenu->setVisible (pg == Page::Output);
    resolutionMenu->setVisible (pg == Page::Output && lastTel.params.phaseMode == PhaseMode::LinearPhase);
    invertToggle.setVisible (pg == Page::Output);
    for (auto* k : { kInputGain.get(), kOutputGain.get(), kGainScale.get(), kTame.get() })
        k->setVisible (pg == Page::Output);

    resized();
    repaint();
}

void justEqEditor::chooseReference()
{
    juce::Component::SafePointer<justEqEditor> safe (this);
    referenceChooser = std::make_unique<juce::FileChooser> ("Choose a reference audio file", juce::File(),
                                                            "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
    referenceChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                   [safe] (const juce::FileChooser& fc)
                                   {
                                       if (safe == nullptr || !fc.getResult().existsAsFile()) return;
                                       const auto msg = safe->proc.matchReference (fc.getResult());
                                       safe->ensureValidSelection();
                                       safe->refreshControls();
                                       if (!msg.startsWith ("Matched "))
                                           juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
                                                                                   "Match Reference", msg);
                                   });
}

juce::String justEqEditor::unmaskTargetText() const
{
    const auto peer = proc.getUnmaskPeer();
    return "Unmask vs  " + (peer.isNotEmpty() ? peer : juce::String ("Sidechain"));
}

void justEqEditor::showUnmaskTargetMenu()
{
    const auto current = proc.getUnmaskPeer();
    auto names = proc.peerNames();
    if (current.isNotEmpty() && !names.contains (current))
        names.add (current); // keep a saved target visible even while that track is closed

    juce::PopupMenu menu;
    menu.addItem (1, "External Sidechain", true, current.isEmpty());
    menu.addSectionHeader ("Other justEq instances");
    if (names.isEmpty()) menu.addItem (2, "None open right now", false, false);
    for (int i = 0; i < names.size(); ++i)
        menu.addItem (100 + i, names[i], true, names[i] == current);

    juce::Component::SafePointer<justEqEditor> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&unmaskTargetButton),
                        [safe, names] (int result)
                        {
                            if (safe == nullptr || result == 0) return;
                            safe->proc.setUnmaskPeer (result == 1 ? juce::String() : names[result - 100]);
                            safe->refreshControls();
                        });
}

void justEqEditor::showPresetMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("Factory");
    for (int i = 0; i < proc.getNumPrograms(); ++i)
        menu.addItem (1 + i, proc.getProgramName (i), true, proc.getProgramName (i) == proc.presetName());

    const auto folder = justEqProcessor::userPresetFolder();
    auto userFiles = folder.findChildFiles (juce::File::findFiles, false, "*.jeqpreset");
    userFiles.sort();
    menu.addSeparator();
    menu.addSectionHeader ("Yours");
    for (int i = 0; i < userFiles.size(); ++i)
        menu.addItem (1000 + i, userFiles[i].getFileNameWithoutExtension(), true,
                      userFiles[i].getFileNameWithoutExtension() == proc.presetName());
    menu.addItem (900, "Save Preset...");
    menu.addItem (901, "Show Preset Folder", folder.isDirectory());

    juce::Component::SafePointer<justEqEditor> safe (this);
    menu.showMenuAsync (
        juce::PopupMenu::Options().withTargetComponent (&presetButton),
        [safe, userFiles, folder] (int result)
        {
            if (safe == nullptr) return;
            if (result >= 1 && result <= safe->proc.getNumPrograms())
            {
                safe->proc.selectFactoryPreset (result - 1);
            }
            else if (result >= 1000 && result - 1000 < userFiles.size())
            {
                if (!safe->proc.loadUserPreset (userFiles[result - 1000]))
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "justEq",
                                                            "Could not load that preset file.");
            }
            else if (result == 900)
            {
                folder.createDirectory();
                safe->presetChooser = std::make_unique<juce::FileChooser> (
                    "Save justEq preset", folder.getChildFile ("My EQ.jeqpreset"), "*.jeqpreset");
                safe->presetChooser->launchAsync (
                    juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                    [safe] (const juce::FileChooser& fc)
                    {
                        if (safe == nullptr) return;
                        const auto file = fc.getResult();
                        if (file != juce::File() && !safe->proc.saveUserPreset (file.withFileExtension ("jeqpreset")))
                            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "justEq",
                                                                    "Could not save the preset file.");
                        safe->refreshControls();
                    });
            }
            else if (result == 901)
            {
                folder.revealToUser();
            }
            safe->ensureValidSelection();
            safe->refreshControls();
        });
}

void justEqEditor::resized()
{
    auto r = getLocalBounds().reduced (margin, 0).withTrimmedTop (12).withTrimmedBottom (16);

    // 1. Top bar
    auto top = r.removeFromTop (40);
    topRow = top;
    wordmarkArea =
        juce::Rectangle<int> (wordmarkWidth() + 4, top.getHeight()).withCentre ({ getWidth() / 2, top.getCentreY() });

    bypassButton.setBounds (top.removeFromRight (40).withSizeKeepingCentre (40, 40));
    top.removeFromRight (8);
    const int autoW = autoGainButton.idealWidth (40);
    autoGainButton.setBounds (top.removeFromRight (autoW).withSizeKeepingCentre (autoW, 40));
    top.removeFromRight (8);
    const int learnW = std::max (98, learnButton.idealWidth (40));
    learnButton.setBounds (top.removeFromRight (learnW).withSizeKeepingCentre (learnW, 40));

    const int leftAvail = wordmarkArea.getX() - top.getX() - 12;
    constexpr int utilH = 34;
    const int presetW = juce::jlimit (106, std::max (106, leftAvail - 186), presetButton.idealWidth (40));
    presetButton.setBounds (top.removeFromLeft (presetW).withSizeKeepingCentre (presetW, 40));
    top.removeFromLeft (8);
    undoButton.setBounds (top.removeFromLeft (utilH).withSizeKeepingCentre (utilH, utilH));
    top.removeFromLeft (4);
    redoButton.setBounds (top.removeFromLeft (utilH).withSizeKeepingCentre (utilH, utilH));
    top.removeFromLeft (6);
    abButton.setBounds (top.removeFromLeft (40).withSizeKeepingCentre (40, utilH));
    top.removeFromLeft (4);
    copyAbButton.setBounds (top.removeFromLeft (52).withSizeKeepingCentre (52, utilH));

    // 2. Readout strip
    r.removeFromTop (12);
    readoutArea = r.removeFromTop (22);
    if (warningButton.isVisible())
        warningButton.setBounds (
            readoutArea.removeFromRight (std::min (readoutArea.getWidth() / 2 + 60, warningButton.idealWidth (22))));
    else if (updateButton.isVisible())
        updateButton.setBounds (
            readoutArea.removeFromRight (std::min (readoutArea.getWidth() / 2, updateButton.idealWidth (22))));

    // 3. Full-width Hero EQ Canvas
    r.removeFromTop (8);
    canvas.setBounds (r.removeFromTop (264));

    // 4. Tabs + Active Band Chips row
    r.removeFromTop (14);
    auto tabRow = r.removeFromTop (30);
    tabsBox = tabRow.removeFromLeft (360);
    {
        auto t = tabsBox;
        const int w = t.getWidth() / 4;
        for (int pg : { 0, 1, 3, 2 }) // Band, AI, Mix, Output
            pageTabs[(std::size_t) pg]->setBounds (pg == 2 ? t : t.removeFromLeft (w));
    }
    tabRow.removeFromLeft (14);
    for (int i = 0; i < kMaxBands; ++i)
    {
        if (bandChips[(std::size_t) i]->isVisible())
        {
            bandChips[(std::size_t) i]->setBounds (tabRow.removeFromLeft (28).withSizeKeepingCentre (28, 26));
            tabRow.removeFromLeft (5);
        }
    }
    addBandChip.setBounds (tabRow.removeFromLeft (28).withSizeKeepingCentre (28, 26));

    // 5. Bottom Glass Card
    r.removeFromTop (12);
    cardArea = r;
    auto card = r.reduced (18, 0);
    auto header = card.removeFromTop (42).withSizeKeepingCentre (card.getWidth(), 30);
    cardDividerY = cardArea.getY() + 42;

    auto left = [&header] (juce::Component& c, int w)
    {
        c.setBounds (header.removeFromLeft (w));
        header.removeFromLeft (8);
    };
    auto rightToggle = [&header] (juce::ToggleButton& t)
    {
        t.setBounds (header.removeFromRight (DashboardLookAndFeel::toggleWidth (t)));
        header.removeFromRight (16);
    };

    if (page == Page::Band)
    {
        if (emptyAddBandBtn.isVisible())
        {
            left (emptyAddBandBtn, emptyAddBandBtn.idealWidth (30));
        }
        else
        {
            left (*shapeMenu, shapeMenu->idealWidth());
            left (*stereoMenu, stereoMenu->idealWidth());
            if (slopeMenu->isVisible()) left (*slopeMenu, slopeMenu->idealWidth());

            deleteBandButton.setBounds (header.removeFromRight (30).withSizeKeepingCentre (30, 30));
            header.removeFromRight (8);
            const int soloW = soloBandButton.idealWidth (30);
            soloBandButton.setBounds (header.removeFromRight (soloW).withSizeKeepingCentre (soloW, 30));
            header.removeFromRight (14);
            rightToggle (bandBypassToggle);
            rightToggle (bandDynAutoToggle);
            rightToggle (bandExtScToggle);
            rightToggle (bandSpectralToggle);
        }

        auto knobRow = card.withTrimmedTop (8).withTrimmedBottom (8);
        constexpr int cols = 5, gap = 18;
        const int knobW = (knobRow.getWidth() - gap * (cols - 1)) / cols;
        for (auto* k : { kFreq.get(), kGain.get(), kQ.get(), kDynRange.get(), kDynThresh.get() })
        {
            k->setBounds (knobRow.removeFromLeft (knobW));
            knobRow.removeFromLeft (gap);
        }
    }
    else if (page == Page::Mix)
    {
        mixView.setBounds (card.withTrimmedTop (6).withTrimmedBottom (6));
    }
    else if (page == Page::Ai)
    {
        left (*profileMenu, profileMenu->idealWidth());
        matchButton.setBounds (header.removeFromRight (matchButton.idealWidth (30)));
        header.removeFromRight (8);
        unmaskTargetButton.setBounds (
            header.removeFromRight (std::min (header.getWidth(), unmaskTargetButton.idealWidth (30))));

        auto body = card.withTrimmedTop (8).withTrimmedBottom (8);
        kIntensity->setBounds (body.removeFromLeft (132));
        body.removeFromLeft (18);
        aiStatusArea = body;
    }
    else
    {
        left (*phaseMenu, phaseMenu->idealWidth());
        if (resolutionMenu->isVisible()) left (*resolutionMenu, resolutionMenu->idealWidth());
        left (*listenMenu, listenMenu->idealWidth());
        left (*tiltMenu, tiltMenu->idealWidth());
        left (*rangeMenu, rangeMenu->idealWidth());
        left (*characterMenu, characterMenu->idealWidth());
        rightToggle (invertToggle);

        auto body = card.withTrimmedTop (8).withTrimmedBottom (8);
        constexpr int knobW = 120, gap = 12;
        for (auto* k : { kInputGain.get(), kOutputGain.get(), kGainScale.get(), kTame.get() })
        {
            k->setBounds (body.removeFromLeft (knobW));
            body.removeFromLeft (gap);
        }
        outputInfoArea = body.withTrimmedLeft (8);
    }
}

void justEqEditor::refreshControls()
{
    lastTel = proc.getTelemetry();
    ensureValidSelection();

    const bool learning = proc.isLearning();
    learnButton.setButtonText (learnButtonText());
    learnButton.setIcon (learning && !proc.canFinishLearn() ? icons::close() : icons::sparkle());
    learnButton.setColour (juce::TextButton::buttonColourId,
                           learning ? juce::Colours::white.withAlpha (0.14f) : Palette::text);
    learnButton.setColour (juce::TextButton::textColourOffId, learning ? Palette::text : Palette::bgBottom);

    presetButton.setButtonText (proc.presetName());
    unmaskTargetButton.setButtonText (unmaskTargetText());
    undoButton.setEnabled (proc.canUndo());
    redoButton.setEnabled (proc.canRedo());
    const bool slotB = proc.getActiveAbSlot() == 1;
    abButton.setButtonText (slotB ? "B" : "A");
    abButton.setToggleState (slotB, juce::dontSendNotification);
    copyAbButton.setButtonText (slotB ? "B>A" : "A>B");

    int activeCount = 0;
    for (int i = 0; i < kMaxBands; ++i)
    {
        const bool act = lastTel.params.bands[(std::size_t) i].active;
        if (act) ++activeCount;
        bandChips[(std::size_t) i]->setVisible (act);
        bandChips[(std::size_t) i]->setToggleState (i == selectedBand, juce::dontSendNotification);
    }
    addBandChip.setEnabled (activeCount < kMaxBands);
    soloBandButton.setToggleState (selectedBand >= 0 && lastTel.soloBand == selectedBand, juce::dontSendNotification);

    showPage (page);
}

void justEqEditor::timerCallback()
{
    lastTel = proc.getTelemetry();
    undoButton.setEnabled (proc.canUndo());
    redoButton.setEnabled (proc.canRedo());

    // Detect external preset / learn / band add-remove transitions cleanly
    int activeMask = 0;
    for (int i = 0; i < kMaxBands; ++i)
        if (lastTel.params.bands[(std::size_t) i].active) activeMask |= (1 << i);
    bool chipsOutOfSync = false;
    for (int i = 0; i < kMaxBands; ++i)
        if (bandChips[(std::size_t) i]->isVisible() != ((activeMask & (1 << i)) != 0)) chipsOutOfSync = true;

    const bool shapeCutChanged =
        (page == Page::Band && selectedBand >= 0 && selectedBand < kMaxBands &&
         lastTel.params.bands[(std::size_t) selectedBand].active &&
         slopeMenu->isVisible() != (lastTel.params.bands[(std::size_t) selectedBand].shape == BandShape::LowCut ||
                                    lastTel.params.bands[(std::size_t) selectedBand].shape == BandShape::HighCut));

    if (learnButton.getButtonText() != learnButtonText() || presetButton.getButtonText() != proc.presetName() ||
        chipsOutOfSync || shapeCutChanged ||
        (page == Page::Output && resolutionMenu->isVisible() != (lastTel.params.phaseMode == PhaseMode::LinearPhase)))
    {
        refreshControls();
    }

    // Update live Band inspector enabled states & dynamic effective dot
    if (selectedBand >= 0 && selectedBand < kMaxBands && lastTel.params.bands[(std::size_t) selectedBand].active)
    {
        const auto& b = lastTel.params.bands[(std::size_t) selectedBand];
        const bool usesG = shapeUsesGain (b.shape);
        const bool hasDyn = usesG && std::fabs (b.dynRangeDb) > 0.05f;
        kGain->setEnabled (usesG);
        kDynRange->setEnabled (usesG);
        kDynThresh->setEnabled (hasDyn && !b.dynAuto);
        bandDynAutoToggle.setEnabled (hasDyn);
        bandExtScToggle.setEnabled (hasDyn);
        bandSpectralToggle.setEnabled (usesG);

        const float liveDyn = lastTel.bandDynDb[(std::size_t) selectedBand];
        const float inv = lastTel.params.invert ? -1.0f : 1.0f;
        const float scale = std::max (0.1f, lastTel.params.gainScale);
        kGain->setEffectiveValue (juce::jlimit (-24.0f, 24.0f, b.gainDb + liveDyn / scale * inv),
                                  usesG && !b.bypass && !lastTel.params.bypass && std::fabs (liveDyn) > 0.08f);
        soloBandButton.setToggleState (lastTel.soloBand == selectedBand, juce::dontSendNotification);
    }

    if (page == Page::Output)
        kTame->setEffectiveValue (juce::jlimit (0.0f, 12.0f, -lastTel.tameDb),
                                  lastTel.params.tameDb > 0.05f && lastTel.tameDb < -0.1f && !lastTel.params.bypass);

    // Feed live dual-FFT spectra & telemetry to hero canvas
    canvas.updateTelemetry (lastTel);
    proc.copySpectrumHistory (preHist, postHist, scHist);
    canvas.pushSpectra (preHist, postHist, scHist, lastTel.sidechainActive);

    // Evaluate warning BEFORE updateButton so they never overlap for 1 frame
    const auto w = proc.currentWarning (lastTel);
    if (w.text != warning.text)
    {
        warning = w;
        warningButton.setButtonText (w.text);
        warningButton.setVisible (w.text.isNotEmpty());
        resized();
        repaint (readoutArea);
    }

    const auto newer = updates->newerVersion();
    const bool showUpdate = warning.text.isEmpty() && newer.isNotEmpty() && !justeq::UpdateCheck::wasDismissed (newer);
    if (showUpdate != updateButton.isVisible())
    {
        updateButton.setButtonText ("justEq " + newer + " is out");
        updateButton.setVisible (showUpdate);
        resized();
    }

    repaint (readoutArea);
    if (page == Page::Ai) repaint (aiStatusArea);
    if (page == Page::Mix && ++mixTick % 6 == 0) // 5 Hz is plenty for slow-moving mix spectra
        mixView.update (proc.mixSnapshot(), proc.getUnmaskPeer());
}

void justEqEditor::paint (juce::Graphics& g)
{
    paintBackground (g, getLocalBounds());

    // Wordmark ("justEq")
    const int baseline = baselineFor (wordmarkBold(), topRow);
    const int wx = wordmarkArea.getX() + 2;
    g.setColour (Palette::text.withAlpha (0.88f));
    g.setFont (wordmarkLight());
    g.drawSingleLineText ("just", wx, baseline);
    g.setFont (wordmarkBold());
    g.drawSingleLineText (
        "Eq", wx + juce::roundToInt (juce::GlyphArrangement::getStringWidth (wordmarkLight(), "just")), baseline);

    // Pill container behind tabs
    {
        const auto pill = tabsBox.toFloat().reduced (0.5f);
        g.setColour (juce::Colours::black.withAlpha (0.24f));
        g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
        g.setColour (Palette::panelBorder.withMultipliedAlpha (1.6f));
        g.drawRoundedRectangle (pill, pill.getHeight() * 0.5f, 1.0f);
    }

    // Bottom glass card
    {
        const auto card = cardArea.toFloat();
        g.setColour (Palette::panelFill);
        g.fillRoundedRectangle (card, 12.0f);
        g.setColour (Palette::panelBorder);
        g.drawRoundedRectangle (card.reduced (0.5f), 12.0f, 1.0f);
        g.setColour (Palette::hairline);
        g.drawHorizontalLine (cardDividerY, card.getX() + 1.0f, card.getRight() - 1.0f);
    }

    // Readout strip: INPUT / OUTPUT LUFS, PHASE, AUTO-GAIN, SC status
    {
        auto a = readoutArea;
        const bool hasSignal = lastTel.inputLufs > -68.0f;
        auto item = [&] (const juce::String& caption, const juce::String& value, juce::Colour valCol)
        {
            g.setFont (capsFont (10.0f));
            g.setColour (Palette::dim);
            const int cw = (int) std::ceil (juce::GlyphArrangement::getStringWidth (capsFont (10.0f), caption)) + 9;
            g.drawText (caption, a.removeFromLeft (cw), juce::Justification::centredLeft, false);
            g.setFont (font (Weight::Regular, 13.5f));
            g.setColour (valCol);
            const int vw =
                (int) std::ceil (juce::GlyphArrangement::getStringWidth (font (Weight::Regular, 13.5f), value)) + 24;
            g.drawText (value, a.removeFromLeft (vw), juce::Justification::centredLeft, false);
        };

        item ("INPUT", hasSignal ? juce::String (lastTel.inputLufs, 1) + " LUFS" : "--",
              hasSignal ? Palette::text : Palette::faint);
        item ("OUTPUT", hasSignal ? juce::String (lastTel.outputLufsEst, 1) + " LUFS" : "--",
              hasSignal ? Palette::text : Palette::faint);
        if (lastTel.params.autoGain && hasSignal) item ("AUTO", fmtSignedDb (lastTel.autoGainDb), Palette::accentTo);
        if (lastTel.sidechainActive) item ("SIDECHAIN", "ACTIVE", Palette::scLine);

        if (!warningButton.isVisible() && !updateButton.isVisible())
        {
            const juce::String ph = juce::String (phaseModeName (lastTel.params.phaseMode)).toUpperCase() +
                                    (justeq::SpectralDynamics::isUsed (lastTel.params) ? " + SPECTRAL" : "") + "  (" +
                                    juce::String (lastTel.latencySamples) + " SMP)";
            g.setFont (capsFont (10.0f));
            g.setColour (Palette::faint);
            g.drawText (ph, readoutArea, juce::Justification::centredRight, false);
        }
    }

    // Empty Band card state
    if (page == Page::Band && emptyAddBandBtn.isVisible())
    {
        auto body = cardArea.withTop (cardDividerY + 1).reduced (24, 10);
        g.setFont (font (Weight::Regular, 13.5f));
        g.setColour (Palette::dim);
        g.drawText ("No active EQ bands yet. Double-click the spectrum above, click + Add Band, or press Learn.", body,
                    juce::Justification::centred, true);
    }

    // Mix page header
    if (page == Page::Mix)
    {
        auto h = cardArea.withHeight (42).reduced (24, 0);
        g.setFont (capsFont (10.0f));
        g.setColour (Palette::dim);
        g.drawText ("MIX  " + dot() + "  " + proc.instanceName().toUpperCase() + "  VS EVERY JUSTEQ ON THIS COMPUTER",
                    h, juce::Justification::centredLeft, true);
        g.setColour (Palette::scLine);
        g.drawText ("LOWER: IT HIDES THIS", h.removeFromRight (150), juce::Justification::centredRight, false);
        g.setColour (Palette::collision);
        g.drawText ("UPPER: THIS HIDES IT", h.removeFromRight (170), juce::Justification::centredRight, false);
    }

    // AI page summary & explanation
    if (page == Page::Ai)
    {
        auto a = aiStatusArea;
        g.setFont (capsFont (10.0f));
        g.setColour (Palette::dim);
        g.drawText ("LAST SMART LEARN", a.removeFromTop (24), juce::Justification::centredLeft, false);

        const auto summary = proc.statusLine();
        g.setFont (font (Weight::Regular, 14.0f));
        g.setColour (summary.isNotEmpty() ? Palette::text : Palette::faint);
        g.drawFittedText (summary.isNotEmpty()
                              ? summary
                              : "Play audio and press Learn (or route an External Sidechain to Smart Unmask).",
                          a.removeFromTop (22), juce::Justification::centredLeft, 1);

        const auto why = proc.explanation();
        if (why.isNotEmpty())
        {
            g.setFont (font (Weight::Regular, 12.2f));
            g.setColour (Palette::dim);
            g.drawFittedText (why, a.removeFromTop (44), juce::Justification::topLeft, 3, 1.0f);
        }
        else if (lastTel.detectedConfidence > 0.35f)
        {
            g.setFont (font (Weight::Regular, 12.2f));
            g.setColour (Palette::dim);
            g.drawText ("Hearing: " + juce::String (profileName (lastTel.detectedProfile)) + dot() + "crest " +
                            juce::String (lastTel.crestDb, 1) + " dB",
                        a.removeFromTop (28), juce::Justification::centredLeft, false);
        }
    }

    // Output page DSP summary
    if (page == Page::Output)
    {
        auto a = outputInfoArea;
        g.setFont (capsFont (10.0f));
        g.setColour (Palette::dim);
        g.drawText ("SIGNAL ENGINE", a.removeFromTop (24), juce::Justification::centredLeft, false);

        g.setFont (font (Weight::Regular, 12.5f));
        g.setColour (Palette::text.withAlpha (0.85f));
        const juce::String line1 =
            lastTel.params.phaseMode == PhaseMode::LinearPhase
                ? ("Linear-phase FIR of the exact analog curves" + dot() + juce::String (lastTel.latencySamples) +
                   " samples PDC" + dot() + "dynamics on zero-latency SVFs")
            : lastTel.params.phaseMode == PhaseMode::NaturalPhase
                ? ("64-bit TPT SVF" + dot() + "2x linear-phase oversampling (23 samples PDC, zero Nyquist cramping)")
                : ("64-bit TPT SVF" + dot() +
                   "analog-matched, cramp-free curves (0 samples PDC, click-free dynamic EQ)");
        g.drawFittedText (line1, a.removeFromTop (24), juce::Justification::centredLeft, 2);

        g.setFont (font (Weight::Regular, 11.8f));
        g.setColour (Palette::dim);
        g.drawFittedText ("Use Gain Scale to dial back or exaggerate all active bands together, or Listen > Delta to "
                          "audition your EQ moves in isolation.",
                          a.removeFromTop (38), juce::Justification::topLeft, 3, 1.0f);
    }
}
