// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/EditorHeader.h, then run python3 shared/sync.py.
#pragma once

#include "../PluginProcessor.h"
#include "ThemeButtons.h"

namespace justeq::ui
{
/** Controls stay direct children of the editor, including for keyboard navigation and host accessibility. */
class EditorHeader
{
public:
    explicit EditorHeader (justEqProcessor& processor) : proc (processor) {}

    struct Options
    {
        juce::String undoTip, learnTip, bypassTip;
        std::function<void()> openPresets, refresh;
        std::function<void (int)> stepPreset;
    };
    void attach (juce::Component&, Options);
    void layout (juce::Rectangle<int> row, PillButton& automatic, PillButton* delta = nullptr);
    void paint (juce::Graphics&) const;
    void refresh();
    bool pollForChanges(); // Poll undo availability even between processor change notifications.
    PillButton& presetAnchor() { return preset; }

private:
    const char* learnText() const;
    void updateHistory();

    justEqProcessor& proc;
    juce::Rectangle<int> wordmark;
    PillButton previous{ "<" }, preset, next{ ">" };
    PillButton undo{ {}, icons::reset() }, redo{ {}, icons::redo() }, ab{ "A" }, copy{ "A>B" };
    PillButton learn{ "Learn", icons::sparkle() }, bypass{ {}, icons::power() };
    std::unique_ptr<juce::ButtonParameterAttachment> bypassAttachment;
};

/** A warning takes precedence over a release notice in the same readout slot. */
class AlertBar
{
public:
    explicit AlertBar (justEqProcessor& processor) : proc (processor) {}
    void attach (juce::Component&, std::function<void (const justEqProcessor::Warning&)> fix);
    void update (const justEqProcessor::Telemetry&);
    juce::Rectangle<int> layout (juce::Rectangle<int> readout);
    bool visible() const { return warningButton.isVisible() || updateButton.isVisible(); }

private:
    void relayout();
    justEqProcessor& proc;
    justEqProcessor::Warning warning{};
    PillButton warningButton, updateButton;
    juce::Rectangle<int> area;
    juce::String lastVersion;
    bool dismissed = false;
};
} // namespace justeq::ui
