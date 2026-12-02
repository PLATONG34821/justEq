#pragma once
#include "Check.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>
template <typename Processor>
void checkStateSanitation (Processor& proc, const juce::String& id)
{
    juce::MemoryBlock saved;
    proc.getStateInformation (saved);
    auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
    check (xml != nullptr, "State decodes before corruption test");
    if (!xml) return;
    auto tree = juce::ValueTree::fromXml (*xml);
    auto child = tree.getChildWithProperty ("id", id);
    check (child.isValid(), "State contains parameter for sanitation test");
    if (!child.isValid()) return;
    child.setProperty ("value", 1.0e20f, nullptr);
    juce::MemoryBlock corrupt;
    auto dirty = tree.createXml();
    juce::AudioProcessor::copyXmlToBinary (*dirty, corrupt);
    proc.setStateInformation (corrupt.getData(), (int) corrupt.getSize());
    auto* param = proc.parameters().getParameter (id);
    check (param != nullptr && std::isfinite (param->getValue()) && param->getValue() >= 0.0f && param->getValue() <= 1.0f,
           "State restore clamps corrupted parameter values to the legal range");
    proc.setStateInformation (saved.getData(), (int) saved.getSize());
}
