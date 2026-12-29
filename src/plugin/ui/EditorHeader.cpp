// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/EditorHeader.cpp, then run python3 shared/sync.py.
#include "EditorHeader.h"
#include "EditorLayout.h"

namespace justeq::ui
{
namespace
{
constexpr auto productSuffix = &"justEq"[4]; // paintWordmark supplies the "just" prefix.
}

void EditorHeader::attach (juce::Component& editor, Options options)
{
    const auto& refreshEditor = options.refresh;
    setupPill (editor, preset, "Presets", "Factory presets, your presets, and Save Preset...");
    preset.onClick = std::move (options.openPresets);
    if (auto step = options.stepPreset)
    {
        setupPill (editor, previous, "Prev Preset", "Previous preset");
        setupPill (editor, next, "Next Preset", "Next preset");
        previous.onClick = [step, refreshEditor]
        {
            step (-1);
            refreshEditor();
        };
        next.onClick = [step, refreshEditor]
        {
            step (1);
            refreshEditor();
        };
    }

    setupPill (editor, undo, "Undo", options.undoTip);
    setupPill (editor, redo, "Redo", "Redo parameter change");
    setupPill (editor, ab, "A/B", "Toggle between A and B comparison slots", BasePalette::accentTo);
    ab.setClickingTogglesState (false);
    setupPill (editor, copy, "Copy A/B", "Copy the active slot into the other comparison slot");
    undo.onClick = [this, refreshEditor]
    {
        proc.undo();
        refreshEditor();
    };
    redo.onClick = [this, refreshEditor]
    {
        proc.redo();
        refreshEditor();
    };
    ab.onClick = [this, refreshEditor]
    {
        proc.toggleAbSlot();
        refreshEditor();
    };
    copy.onClick = [this, refreshEditor]
    {
        proc.copyAbSlot();
        refreshEditor();
    };

    setupPill (editor, learn, "Learn", options.learnTip);
    learn.setTitle ("AI Learn");
    learn.onClick = [this]
    {
        if (!proc.isLearning())
            proc.startLearn();
        else if (proc.canFinishLearn())
            proc.finishLearn();
        else
            proc.cancelLearn();
    };
    setupPill (editor, bypass, "Bypass", options.bypassTip, BasePalette::warn);
    auto& params = proc.parameters();
    bypassAttachment =
        std::make_unique<juce::ButtonParameterAttachment> (*params.getParameter ("bypass"), bypass, params.undoManager);
}

const char* EditorHeader::learnText() const
{
    return !proc.isLearning() ? "Learn" : proc.canFinishLearn() ? "Finish" : "Cancel";
}

void EditorHeader::updateHistory()
{
    undo.setEnabled (proc.canUndo());
    redo.setEnabled (proc.canRedo());
}

bool EditorHeader::pollForChanges()
{
    updateHistory();
    return learn.getButtonText() != learnText() || preset.getButtonText() != proc.presetName();
}

void EditorHeader::refresh()
{
    const bool learning = proc.isLearning();
    learn.setButtonText (learnText());
    learn.setIcon (learning && !proc.canFinishLearn() ? icons::close() : icons::sparkle());
    learn.setColour (juce::TextButton::buttonColourId,
                     learning ? juce::Colours::white.withAlpha (0.14f) : BasePalette::text);
    learn.setColour (juce::TextButton::textColourOffId, learning ? BasePalette::text : BasePalette::bgBottom);
    preset.setButtonText (proc.presetName());
    updateHistory();
    const bool slotB = proc.getActiveAbSlot() == 1;
    ab.setButtonText (slotB ? "B" : "A");
    ab.setToggleState (slotB, juce::dontSendNotification);
    copy.setButtonText (slotB ? "B>A" : "A>B");
}

void EditorHeader::layout (juce::Rectangle<int> row, PillButton& automatic, PillButton* delta)
{
    wordmark = wordmarkBounds (productSuffix, row, row.getCentreX());
    // Reserve space for the extra controls in the compact, stepped preset strip.
    const bool compact = previous.isVisible();
    const int gap = compact ? 6 : 8;
    const int pillHeight = compact ? 38 : 40;
    auto right = [&] (PillButton& button, int width, int height)
    {
        button.setBounds (row.removeFromRight (width).withSizeKeepingCentre (width, height));
        row.removeFromRight (gap);
    };
    right (bypass, 40, 40);
    if (delta != nullptr) right (*delta, 34, 34);
    right (automatic, automatic.idealWidth (pillHeight), 40);
    right (learn, std::max (compact ? 94 : 98, learn.idealWidth (pillHeight)), 40);

    const int h = compact ? 32 : 34, smallGap = compact ? 3 : 4;
    const int minWidth = compact ? 84 : 106;
    const int abWidth = compact ? 36 : 40, copyWidth = compact ? 46 : 52;
    const int historyWidth = h * 2 + abWidth + copyWidth + 3 * smallGap + 2;
    const int stepWidth = 24, steps = compact ? 2 * (stepWidth + 2) : 0;
    const int wordmarkGap = compact ? 11 : 16;
    const int room = wordmark.getX() - row.getX() - wordmarkGap - historyWidth - steps - gap;
    const int width = juce::jlimit (minWidth, std::max (minWidth, room), preset.idealWidth (compact ? 36 : 40));
    auto left = [&] (PillButton& button, int w, int height, int spacing)
    {
        button.setBounds (row.removeFromLeft (w).withSizeKeepingCentre (w, height));
        row.removeFromLeft (spacing);
    };
    if (compact) left (previous, stepWidth, h, 2);
    left (preset, width, pillHeight, compact ? 2 : gap);
    if (compact) left (next, stepWidth, h, gap);
    left (undo, h, h, smallGap);
    left (redo, h, h, smallGap + 2);
    left (ab, abWidth, h, smallGap);
    left (copy, copyWidth, h, 0);
}

void EditorHeader::paint (juce::Graphics& g) const { paintWordmark (g, productSuffix, wordmark); }

void AlertBar::attach (juce::Component& editor, std::function<void (const justEqProcessor::Warning&)> fix)
{
    setupPill (editor, warningButton, "Warning", "A problem worth fixing; click to apply the suggested fix");
    warningButton.setColour (juce::TextButton::buttonColourId, BasePalette::warn.withAlpha (0.22f));
    warningButton.setColour (juce::TextButton::textColourOffId, BasePalette::text);
    warningButton.setVisible (false);
    warningButton.onClick = [this, fix]
    {
        fix (warning);
        warning = {};
        warningButton.setVisible (false);
        relayout();
    };
    setupPill (editor, updateButton, "Update", "A newer justEq is out: opens the download page");
    updateButton.setVisible (false);
    updateButton.onClick = [this]
    {
        UpdateCheck::dismiss (lastVersion);
        dismissed = true;
        UpdateCheck::releasePage().launchInDefaultBrowser();
        updateButton.setVisible (false);
        relayout();
    };
    proc.startUpdateCheck();
}

void AlertBar::update (const justEqProcessor::Telemetry& telemetry)
{
    const auto current = proc.currentWarning (telemetry);
    const auto newer = proc.newerVersion();
    const bool versionChanged = newer != lastVersion;
    if (versionChanged)
    {
        lastVersion = newer;
        dismissed = newer.isNotEmpty() && UpdateCheck::wasDismissed (newer);
    }
    const bool showUpdate = current.text.isEmpty() && newer.isNotEmpty() && !dismissed;
    const bool changed =
        current.text != warning.text || showUpdate != updateButton.isVisible() || (showUpdate && versionChanged);
    warning = current;
    if (!changed) return;

    warningButton.setButtonText (warning.text);
    warningButton.setVisible (warning.text.isNotEmpty());
    if (showUpdate) updateButton.setButtonText ("justEq " + newer + " is out");
    updateButton.setVisible (showUpdate);
    relayout();
}

void AlertBar::relayout()
{
    auto* editor = warningButton.getParentComponent();
    editor->resized();
    editor->repaint (area);
}

juce::Rectangle<int> AlertBar::layout (juce::Rectangle<int> readout)
{
    area = readout;
    if (warningButton.isVisible())
        warningButton.setBounds (
            readout.removeFromRight (std::min (readout.getWidth() / 2 + 60, warningButton.idealWidth (22))));
    else if (updateButton.isVisible())
        updateButton.setBounds (
            readout.removeFromRight (std::min (readout.getWidth() / 2, updateButton.idealWidth (22))));
    return readout;
}
} // namespace justeq::ui
