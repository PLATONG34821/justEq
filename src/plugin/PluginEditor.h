#pragma once

#include "PluginProcessor.h"
#include "ui/EqCanvas.h"
#include "ui/MixView.h"
#include "ui/ParameterWidgets.h"
#include "ui/QuickBandButton.h"
#include "ui/Theme.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <memory>

/** The plug-in window (940 x 580). Shared dark-glass visual language across the just suite:
      top bar   Presets, Undo/Redo, A/B, A>B | "justEq" | Learn, Auto-Gain, Bypass
      readout   INPUT / OUTPUT LUFS, PHASE mode | one-click Warning fix or Update notice
      hero      Full-width interactive EQ + dual-FFT Pre/Post/Ext-SC spectrum & collision canvas
      tabs      Band | AI | Output   +   active band selector chips & + Add Band
      card      Band inspector / AI Smart Learn & Match Reference / Output & Display controls */
class justEqEditor final : public juce::AudioProcessorEditor, private juce::ChangeListener, private juce::Timer
{
public:
    explicit justEqEditor (justEqProcessor&);
    ~justEqEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Programmatic tab/band selection (also used by uitest for deterministic screenshots). */
    enum class Page
    {
        Band,
        Ai,
        Output,
        Mix
    };
    void showPage (Page);
    void selectBand (int bandIdx);

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { refreshControls(); }
    void timerCallback() override;
    void refreshControls();
    void ensureValidSelection();
    void addBand (justeq::BandShape, float hz, float gain, float q);
    void rebindBandInspector (int bandIdx);
    juce::String learnButtonText() const;
    void showPresetMenu();
    void chooseReference();
    void showUnmaskTargetMenu();
    juce::String unmaskTargetText() const;
    void setupPill (justeq::ui::PillButton&, const juce::String& name, const juce::String& tooltip,
                    juce::Colour onColour);
    void setupToggle (juce::ToggleButton&, const char* paramId, const juce::String& tooltip,
                      std::unique_ptr<juce::ButtonParameterAttachment>&);

    justEqProcessor& proc;
    justeq::ui::DashboardLookAndFeel lnf;

    Page page = Page::Band;
    int selectedBand = -1;
    int boundBand = -1;

    juce::Rectangle<int> wordmarkArea, readoutArea, tabsBox, cardArea, aiStatusArea, outputInfoArea;
    int cardDividerY = 0;

    // Top bar
    justeq::ui::PillButton presetButton;
    justeq::ui::PillButton undoButton{ {}, justeq::ui::icons::reset() };
    justeq::ui::PillButton redoButton{ {}, justeq::ui::icons::redo() };
    justeq::ui::PillButton abButton{ "A" };
    justeq::ui::PillButton copyAbButton{ "A>B" };
    justeq::ui::PillButton learnButton{ "Learn", justeq::ui::icons::sparkle() };
    justeq::ui::PillButton autoGainButton{ "Auto-Gain", justeq::ui::icons::scales() };
    justeq::ui::PillButton bypassButton{ {}, justeq::ui::icons::power() };
    std::unique_ptr<juce::ButtonParameterAttachment> autoGainAttachment, bypassAttachment;
    std::unique_ptr<juce::FileChooser> presetChooser, referenceChooser;

    // Readout alerts
    justeq::ui::PillButton warningButton;
    justeq::ui::PillButton updateButton;
    justEqProcessor::Warning warning{};

    // Hero
    justeq::ui::EqCanvas canvas;
    std::array<float, justEqProcessor::kSpecHistory> preHist{}, postHist{}, scHist{};

    // Page tabs + active band strip
    std::array<std::unique_ptr<justeq::ui::TabButton>, 4> pageTabs;
    std::array<std::unique_ptr<justeq::ui::PillButton>, justeq::kMaxBands> bandChips;
    justeq::ui::PillButton addBandChip{ {}, justeq::ui::icons::plus() };

    // Band page controls (rebound to selectedBand)
    justeq::ui::PillButton quickAddButton{ "Quick add" };
    juce::OwnedArray<justeq::ui::QuickBandButton> quickButtons;
    std::unique_ptr<justeq::ui::ChoiceMenu> shapeMenu, stereoMenu, slopeMenu;
    justeq::ui::PillButton soloBandButton{ "Solo", justeq::ui::icons::headphones() };
    justeq::ui::PillButton deleteBandButton{ {}, justeq::ui::icons::trash() };
    juce::ToggleButton bandExtScToggle{ "Ext SC" }, bandDynAutoToggle{ "Auto" }, bandBypassToggle{ "Bypass" },
        bandSpectralToggle{ "Spectral" };
    std::unique_ptr<juce::ButtonParameterAttachment> bandExtScAtt, bandDynAutoAtt, bandBypassAtt, bandSpectralAtt;
    std::unique_ptr<justeq::ui::Knob> kFreq, kGain, kQ, kDynRange, kDynThresh;

    // Mix page
    justeq::ui::MixView mixView;
    int mixTick = 0;

    // AI page controls
    std::unique_ptr<justeq::ui::ChoiceMenu> profileMenu;
    justeq::ui::PillButton matchButton{ "Match Reference" };
    justeq::ui::PillButton unmaskTargetButton;
    std::unique_ptr<justeq::ui::Knob> kIntensity;

    // Output page controls
    std::unique_ptr<justeq::ui::ChoiceMenu> phaseMenu, listenMenu, tiltMenu, rangeMenu, characterMenu, resolutionMenu;
    juce::ToggleButton invertToggle{ "Invert" };
    std::unique_ptr<juce::ButtonParameterAttachment> invertAttachment;
    std::unique_ptr<justeq::ui::Knob> kInputGain, kOutputGain, kGainScale, kTame;

    justEqProcessor::Telemetry lastTel{};
    juce::String lastCheckedUpdateVersion;
    bool cachedUpdateDismissed = false;
    juce::TooltipWindow tooltips{ this, 650 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (justEqEditor)
};
