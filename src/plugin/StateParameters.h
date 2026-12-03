// Shared by the just plug-ins: edit justAudio/shared/src/plugin/StateParameters.h, then run python3 shared/sync.py.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>

namespace justeq
{
inline bool parseFiniteFloat (const juce::var& v, float& out)
{
    if (v.isInt() || v.isInt64() || v.isDouble() || v.isBool())
    {
        const double d = static_cast<double> (v);
        if (!std::isfinite (d)) return false;
        out = static_cast<float> (d);
        return std::isfinite (out);
    }
    if (v.isString())
    {
        const auto s = v.toString().trim();
        if (s.isEmpty()) return false;
        const char* raw = s.toRawUTF8();
        char* end = nullptr;
        const double d = std::strtod (raw, &end);
        if (end == raw || end == nullptr || *end != '\0' || !std::isfinite (d)) return false;
        out = static_cast<float> (d);
        return std::isfinite (out);
    }
    return false;
}

inline void sanitizeStateParameters (juce::AudioProcessor& processor, juce::ValueTree& tree)
{
    std::map<juce::String, juce::RangedAudioParameter*> params;
    for (auto* param : processor.getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param)) params[rp->paramID] = rp;

    std::set<juce::String> seen;
    for (int i = 0; i < tree.getNumChildren(); ++i)
    {
        auto child = tree.getChild (i);
        if (!child.hasType ("PARAM")) continue;
        const auto id = child.getProperty ("id").toString();
        const auto it = params.find (id);
        if (it == params.end()) continue;
        if (!seen.insert (id).second)
        {
            tree.removeChild (i, nullptr);
            --i;
            continue;
        }
        auto* rp = it->second;
        float raw = 0.0f;
        const float snapped = parseFiniteFloat (child.getProperty ("value"), raw)
                                  ? rp->getNormalisableRange().snapToLegalValue (raw)
                                  : rp->convertFrom0to1 (rp->getDefaultValue());
        child.setProperty ("value", snapped, nullptr);
    }

    for (const auto& [id, rp] : params)
    {
        if (seen.count (id) != 0) continue;
        juce::ValueTree child ("PARAM");
        child.setProperty ("id", id, nullptr);
        child.setProperty ("value", rp->convertFrom0to1 (rp->getDefaultValue()), nullptr);
        tree.appendChild (child, nullptr);
    }
}

inline void restoreStateParameters (juce::AudioProcessor& processor, const juce::ValueTree& tree)
{
    std::map<juce::String, juce::RangedAudioParameter*> params;
    for (auto* param : processor.getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param)) params[rp->paramID] = rp;

    std::set<juce::String> seen;
    for (int i = 0; i < tree.getNumChildren(); ++i)
    {
        const auto child = tree.getChild (i);
        if (!child.hasType ("PARAM")) continue;
        const auto id = child.getProperty ("id").toString();
        const auto it = params.find (id);
        if (it == params.end() || !seen.insert (id).second) continue;

        auto* rp = it->second;
        float raw = 0.0f;
        const float legal = parseFiniteFloat (child.getProperty ("value"), raw)
                                ? rp->getNormalisableRange().snapToLegalValue (raw)
                                : rp->convertFrom0to1 (rp->getDefaultValue());
        float norm = rp->convertTo0to1 (legal);
        norm = std::isfinite (norm) ? juce::jlimit (0.0f, 1.0f, norm) : rp->getDefaultValue();
        if (!(std::abs (rp->getValue() - norm) <= 1.0e-6f)) rp->setValue (norm);
    }

    for (const auto& [id, rp] : params)
    {
        if (seen.count (id) != 0) continue;
        const float defNorm = juce::jlimit (0.0f, 1.0f, rp->getDefaultValue());
        if (!(std::abs (rp->getValue() - defNorm) <= 1.0e-6f)) rp->setValue (defNorm);
    }
}
} // namespace justeq
