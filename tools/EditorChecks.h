// Shared by the just plug-ins: edit justAudio/shared/tools/EditorChecks.h, then run python3 shared/sync.py.
#pragma once

#include "../src/plugin/PluginProcessor.h"
#include "UiTest.h"

namespace justtest
{
/** Exercise the same buttons in both products, without seeding the main test's undo or A/B history. */
inline void checkEditorControls (std::initializer_list<const char*> pageNames)
{
    auto proc = std::make_unique<justEqProcessor>();
    proc->prepareToPlay (48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> editor (proc->createEditor());
    auto* learn = findButton (*editor, "Learn");
    auto* bypass = findButton (*editor, "Bypass");
    auto* ab = findButton (*editor, "A/B");
    auto* copy = findButton (*editor, "Copy A/B");
    auto* undo = findButton (*editor, "Undo");
    auto* redo = findButton (*editor, "Redo");
    auto* warning = findButton (*editor, "Warning");
    auto* update = findButton (*editor, "Update");
    if (!learn || !bypass || !ab || !copy || !undo || !redo || !warning || !update)
    {
        check (false, "Shared editor controls are direct children of the editor");
        return;
    }

    int previousRight = 0;
    for (const auto* page : pageNames)
    {
        auto* tab = findButton (*editor, "page " + juce::String (page));
        if (!tab || tab->getX() < previousRight || tab->getWidth() <= 0)
        {
            check (false, "Tab missing or out of order: " + juce::String (page));
            return;
        }
        previousRight = tab->getRight();
        tab->triggerClick();
        check (waitFor ([&] { return tab->getToggleState(); }), "Select tab: " + juce::String (page));
    }

    learn->triggerClick();
    check (waitFor ([&] { return proc->isLearning() && learn->getButtonText() == "Cancel"; }),
           "Learn offers Cancel before enough audio is available");
    learn->triggerClick();
    check (waitFor ([&] { return !proc->isLearning() && learn->getButtonText() == "Learn"; }),
           "Cancel returns the header to Learn");

    ab->triggerClick();
    check (waitFor ([&] { return ab->getToggleState() && copy->getButtonText() == "B>A"; }),
           "Switching to B reverses the copy direction");
    const auto bypassed = [&] { return proc->parameters().getRawParameterValue ("bypass")->load() > 0.5f; };
    bypass->triggerClick();
    check (waitFor ([&] { return bypassed() && undo->isEnabled(); }), "Bypass reaches the parameter and enables Undo");
    undo->triggerClick();
    check (waitFor ([&] { return !bypassed() && redo->isEnabled(); }), "Undo restores the signal and enables Redo");
    redo->triggerClick();
    check (waitFor ([&] { return bypassed() && bypass->getToggleState(); }), "Redo restores Bypass");
    copy->triggerClick();
    ab->triggerClick();
    check (waitFor ([&] { return !ab->getToggleState() && copy->getButtonText() == "A>B" && bypassed(); }),
           "Copy B to A preserves the bypass setting when switching back");
    bypass->triggerClick();
    check (waitFor ([&] { return !bypassed(); }), "Bypass can be switched off again");

    // Seed the processor's held warning; the editor timer must surface it, not a release notice.
    auto t = proc->getTelemetry();
    t.inputLufs = -12.0f;
    t.outputPeakDb = 0.4f;
    const auto fix = proc->currentWarning (t);
    check (fix.text.isNotEmpty() && waitFor ([&] { return warning->isVisible() && !update->isVisible(); }),
           "The clipping fix is visible in the readout");
    if (auto* value = proc->parameters().getRawParameterValue (fix.paramId))
    {
        warning->triggerClick();
        check (waitFor ([&] { return !warning->isVisible() && std::abs (value->load() - fix.fixValue) < 0.01f; }),
               "Clicking the warning applies this product's fix and clears the alert");
    }
    else
        check (false, "Clipping fix targets a valid parameter");
}
} // namespace justtest
