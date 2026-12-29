// Shared by the just plug-ins: edit justAudio/shared/tools/StateChecks.h, then run python3 shared/sync.py.
#pragma once
#include "Check.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <clocale>
#include <cmath>
#include <limits>
#include <string>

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

    // 2. Non-numeric / NaN / Inf / malformed strings
    for (const char* badVal : { "NaN", "Inf", "abc", "", "-", ".", "0.5abc" })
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

    // 5. Dot-decimal saved values still parse under comma-decimal LC_NUMERIC host locales.
    if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
    {
        struct LocaleGuard
        {
            std::string saved;
            explicit LocaleGuard()
            {
                if (const char* cur = std::setlocale (LC_NUMERIC, nullptr)) saved = cur;
            }
            ~LocaleGuard()
            {
                if (!saved.empty()) std::setlocale (LC_NUMERIC, saved.c_str());
            }
        } guard;

        const bool switched =
            std::setlocale (LC_NUMERIC, "de_DE.UTF-8") != nullptr || std::setlocale (LC_NUMERIC, "fr_FR.UTF-8") != nullptr;
        if (switched)
        {
            const float targetNorm = std::abs (rp->getDefaultValue() - 0.37f) > 0.1f ? 0.37f : 0.63f;
            const float plain = rp->getNormalisableRange().snapToLegalValue (rp->convertFrom0to1 (targetNorm));
            const float expectedNorm = rp->convertTo0to1 (plain);
            auto locTree = juce::ValueTree::fromXml (*xml);
            locTree.getChildWithProperty ("id", id).setProperty ("value", juce::String (plain, 4), nullptr);
            reloadTree (locTree);
            ok = ok && validParam() && std::abs (param->getValue() - expectedNorm) <= 1.0e-3f;
        }
    }

    check (ok, "State restore clamps, rejects NaN/duplicate/non-numeric, and defaults missing parameters");
    proc.setStateInformation (saved.getData(), (int) saved.getSize());
}

template <typename Processor>
void checkPresetSave (Processor& proc, const juce::File& file)
{
    // A directory is not a writable preset file, even when its parent is writable.
    const auto directory = file.getParentDirectory().getNonexistentChildFile ("blocked-preset", "");
    const auto previousName = proc.presetName();
    const auto previousProgram = proc.getCurrentProgram();
    if (directory.createDirectory())
    {
        check (!proc.saveUserPreset (directory) && proc.presetName() == previousName &&
                   proc.getCurrentProgram() == previousProgram,
               "Failed preset write preserves the selected name and host program");
        check (directory.isDirectory(), "Saving a preset never replaces the destination directory");
        directory.deleteFile();
    }
    else
        check (false, "Create a directory for the preset write failure check");

    check (proc.saveUserPreset (file), "User preset saved to " + file.getFileName());
    const auto xml = juce::XmlDocument::parse (file);
    check (xml != nullptr && xml->getStringAttribute ("presetName") == file.getFileNameWithoutExtension() &&
               proc.presetName() == file.getFileNameWithoutExtension(),
           "Saved XML and current selection use the new preset name");
}
