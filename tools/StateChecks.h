// Shared by the just plug-ins: edit justAudio/shared/tools/StateChecks.h, then run python3 shared/sync.py.
#pragma once
#include "Check.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>
#include <limits>

template <typename Processor>
void checkStateSanitation (Processor& proc, const juce::String& id)
{
    juce::MemoryBlock saved;
    proc.getStateInformation (saved);
    auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
    check (xml != nullptr, "State decodes before corruption test");
    if (!xml) return;

    auto* param = proc.parameters().getParameter (id);
    check (param != nullptr, "Parameter exists for sanitation test");
    if (param == nullptr) return;

    auto reloadTree = [&] (const juce::ValueTree& t)
    {
        juce::MemoryBlock corrupt;
        auto dirty = t.createXml();
        juce::AudioProcessor::copyXmlToBinary (*dirty, corrupt);
        proc.setStateInformation (corrupt.getData(), (int) corrupt.getSize());
    };

    auto validParam = [&]
    { return std::isfinite (param->getValue()) && param->getValue() >= 0.0f && param->getValue() <= 1.0f; };

    auto tree = juce::ValueTree::fromXml (*xml);
    auto child = tree.getChildWithProperty ("id", id);
    check (child.isValid(), "State contains parameter for sanitation test");
    if (!child.isValid()) return;

    // 1. Out-of-range numeric float
    child.setProperty ("value", 1.0e20f, nullptr);
    reloadTree (tree);
    bool ok = validParam();

    // 2. Non-numeric / NaN / Inf strings
    for (const char* badVal : { "NaN", "Inf", "abc", "" })
    {
        auto badTree = juce::ValueTree::fromXml (*xml);
        badTree.getChildWithProperty ("id", id).setProperty ("value", badVal, nullptr);
        reloadTree (badTree);
        ok = ok && validParam() && std::abs (param->getValue() - param->getDefaultValue()) <= 1.0e-5f;
    }

    // 3. Duplicate <PARAM> node after a valid first node
    {
        auto dupTree = juce::ValueTree::fromXml (*xml);
        juce::ValueTree dup ("PARAM");
        dup.setProperty ("id", id, nullptr);
        dup.setProperty ("value", "NaN", nullptr);
        dupTree.appendChild (dup, nullptr);
        reloadTree (dupTree);
        ok = ok && validParam();
    }

    // 4. Missing parameter in an older preset/session resets to default instead of keeping a stale value
    {
        const float shifted = param->getDefaultValue() < 0.5f ? 1.0f : 0.0f;
        param->setValueNotifyingHost (shifted);
        auto missingTree = juce::ValueTree::fromXml (*xml);
        for (int i = missingTree.getNumChildren() - 1; i >= 0; --i)
            if (missingTree.getChild (i).getProperty ("id").toString() == id) missingTree.removeChild (i, nullptr);
        reloadTree (missingTree);
        ok = ok && validParam() && std::abs (param->getValue() - param->getDefaultValue()) <= 1.0e-5f;
    }

    check (ok, "State restore clamps, rejects NaN/duplicate/non-numeric, and defaults missing parameters");
    proc.setStateInformation (saved.getData(), (int) saved.getSize());
}
