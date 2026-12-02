// Shared by the just plug-ins: edit justAudio/shared/src/plugin/StateParameters.h, then run python3 shared/sync.py.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>
namespace justeq
{
inline void sanitizeStateParameters (juce::AudioProcessor& processor, juce::ValueTree& tree)
{
    for (auto* param : processor.getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
            if (auto child = tree.getChildWithProperty ("id", rp->paramID); child.hasProperty ("value"))
            {
                const float raw = (float) child.getProperty ("value");
                child.setProperty ("value", std::isfinite (raw) ? rp->getNormalisableRange().snapToLegalValue (raw)
                    : rp->convertFrom0to1 (rp->getDefaultValue()), nullptr);
            }
}
inline void restoreStateParameters (juce::AudioProcessor& processor, const juce::ValueTree& tree)
{
    for (auto* param : processor.getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
            if (const auto child = tree.getChildWithProperty ("id", rp->paramID); child.hasProperty ("value"))
                if (const float norm = rp->convertTo0to1 ((float) child.getProperty ("value"));
                    std::abs (rp->getValue() - norm) > 1.0e-6f)
                    rp->setValue (norm);
}
}
