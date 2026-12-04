// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/ParameterText.h, then run python3 shared/sync.py.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>
#include <limits>

namespace justeq::ui
{
struct ParameterParseOptions
{
    bool peakMeansDefault = false;
    float offValue = std::numeric_limits<float>::quiet_NaN();
    float fullValue = std::numeric_limits<float>::quiet_NaN();
};

inline float parseParameterText (const juce::RangedAudioParameter& param, const juce::String& text,
                                 const ParameterParseOptions& opt)
{
    const auto unicodeMinus = juce::String::fromUTF8 ("\xe2\x88\x92");
    const auto infinitySym = juce::String::fromUTF8 ("\xe2\x88\x9e");
    const auto t = text.trim().replace (unicodeMinus, "-").toLowerCase();
    if (t.isEmpty()) return param.convertFrom0to1 (param.getValue());
    if (t.startsWith ("off"))
        return std::isfinite (opt.offValue) ? opt.offValue : param.convertFrom0to1 (param.getDefaultValue());
    if (opt.peakMeansDefault && t.startsWith ("peak")) return param.convertFrom0to1 (param.getDefaultValue());
    if (t.startsWith ("inf") || t.contains (infinitySym)) return param.getNormalisableRange().end;
    if (t.startsWith ("full"))
        return std::isfinite (opt.fullValue) ? opt.fullValue : param.getNormalisableRange().end;

    const auto start = t.getCharPointer();
    auto ptr = start;
    const double parsed = juce::CharacterFunctions::readDoubleValue (ptr);
    if (ptr == start || !std::isfinite (parsed)) return param.convertFrom0to1 (param.getValue());

    float v = static_cast<float> (parsed);
    const auto suffix = juce::String (ptr).trimStart();
    if (suffix.startsWithChar ('k')) v *= 1000.0f;
    return v;
}

inline float parseParameterText (const juce::RangedAudioParameter& param, const juce::String& text,
                                 bool peakMeansDefault = false)
{
    return parseParameterText (param, text, ParameterParseOptions{ peakMeansDefault });
}
} // namespace justeq::ui
