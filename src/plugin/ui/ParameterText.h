// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/ParameterText.h, then run python3 shared/sync.py.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
namespace justeq::ui
{
inline float parseParameterText (const juce::RangedAudioParameter& param, const juce::String& text, bool peakMeansDefault = false)
{
    const auto t = text.trim().toLowerCase();
    if (t.startsWith ("off") || (peakMeansDefault && t.startsWith ("peak"))) return param.convertFrom0to1 (param.getDefaultValue());
    float v = t.retainCharacters ("0123456789.-+").getFloatValue();
    if (t.containsChar ('k')) v *= 1000.0f;
    return v;
}
}
