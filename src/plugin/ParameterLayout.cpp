#include "PluginProcessor.h"

juce::String justEqProcessor::bandParamId (int bandIdx, const char* suffix)
{
    return "b" + juce::String (bandIdx) + "_" + suffix;
}

juce::AudioProcessorValueTreeState::ParameterLayout justEqProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.reserve (justeq::kMaxBands * 13 + 15);

    const juce::StringArray shapes{ "Bell",  "Low Shelf", "High Shelf", "Low Cut", "High Cut",
                                    "Notch", "Band Pass", "Tilt Shelf", "All Pass" };
    const juce::StringArray slopes{ "6 dB/oct", "12 dB/oct", "18 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct" };
    const juce::StringArray stereos{ "Stereo", "Left", "Right", "Mid", "Side" };

    // Default staggered center frequencies so newly activated bands land sensibly if toggled via DAW host
    static constexpr float defaultHz[justeq::kMaxBands]{ 80.0f,   160.0f,  300.0f,  500.0f,  800.0f,   1200.0f,
                                                         2000.0f, 3200.0f, 5000.0f, 8000.0f, 12000.0f, 16000.0f };

    for (int i = 0; i < justeq::kMaxBands; ++i)
    {
        const juce::String prefix = "Band " + juce::String (i + 1) + " ";
        params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ bandParamId (i, "active"), 1 },
                                                                      prefix + "Active", false));
        params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ bandParamId (i, "bypass"), 1 },
                                                                      prefix + "Bypass", false));
        params.push_back (std::make_unique<juce::AudioParameterChoice> (
            juce::ParameterID{ bandParamId (i, "shape"), 1 }, prefix + "Shape", shapes, 0));

        {
            juce::NormalisableRange<float> r (20.0f, 20000.0f, 0.1f);
            r.setSkewForCentre (1000.0f);
            params.push_back (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID{ bandParamId (i, "freq"), 1 }, prefix + "Frequency", r, defaultHz[i],
                juce::AudioParameterFloatAttributes().withLabel ("Hz")));
        }

        params.push_back (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID{ bandParamId (i, "gain"), 1 }, prefix + "Gain",
            juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
            juce::AudioParameterFloatAttributes().withLabel ("dB")));

        {
            juce::NormalisableRange<float> r (0.1f, 18.0f, 0.01f);
            r.setSkewForCentre (1.0f);
            params.push_back (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID{ bandParamId (i, "q"), 1 },
                                                                           prefix + "Q", r, 1.0f));
        }

        params.push_back (std::make_unique<juce::AudioParameterChoice> (
            juce::ParameterID{ bandParamId (i, "slope"), 1 }, prefix + "Slope", slopes, 1));
        params.push_back (std::make_unique<juce::AudioParameterChoice> (
            juce::ParameterID{ bandParamId (i, "stereo"), 1 }, prefix + "Stereo", stereos, 0));

        params.push_back (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID{ bandParamId (i, "dyn_range"), 1 }, prefix + "Dynamic Range",
            juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
            juce::AudioParameterFloatAttributes().withLabel ("dB")));

        params.push_back (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID{ bandParamId (i, "dyn_thresh"), 1 }, prefix + "Dynamic Threshold",
            juce::NormalisableRange<float> (-60.0f, 0.0f, 0.1f), -20.0f,
            juce::AudioParameterFloatAttributes().withLabel ("dB")));

        params.push_back (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID{ bandParamId (i, "dyn_auto"), 1 }, prefix + "Dynamic Auto Thresh", true));

        params.push_back (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID{ bandParamId (i, "dyn_ext_sc"), 1 }, prefix + "Dynamic Ext SC", false));

        params.push_back (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID{ bandParamId (i, "dyn_spectral"), 1 }, prefix + "Dynamic Spectral", false));
    }

    // ---- Global controls
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "input_gain", 1 }, "Input Gain", juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "output_gain", 1 }, "Output Gain", juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f),
        0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "gain_scale", 1 }, "Gain Scale", juce::NormalisableRange<float> (0.0f, 200.0f, 1.0f), 100.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID{ "phase_mode", 1 }, "Phase Mode",
        juce::StringArray{ "Zero Latency", "Natural Phase", "Linear Phase" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID{ "linear_res", 1 },
                                                                    "Linear Phase Resolution",
                                                                    juce::StringArray{ "Low", "Medium", "High" }, 1));

    params.push_back (
        std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ "auto_gain", 1 }, "Auto Gain", false));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "tame", 1 }, "Tame", juce::NormalisableRange<float> (0.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID{ "character", 1 }, "Character",
                                                                    juce::StringArray{ "Clean", "Subtle", "Warm" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID{ "listen", 1 }, "Listen", juce::StringArray{ "Output", "Delta", "Sidechain" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ "bypass", 1 }, "Bypass", false));

    params.push_back (
        std::make_unique<juce::AudioParameterBool> (juce::ParameterID{ "invert", 1 }, "Invert EQ", false));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID{ "profile", 1 }, "AI Source",
        juce::StringArray{ "Auto", "Vocal", "Drums", "Bass", "Bus", "Guitar", "Keys", "Synth", "Strings", "Horns" },
        0));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID{ "intensity", 1 }, "AI Intensity", juce::NormalisableRange<float> (50.0f, 150.0f, 1.0f),
        100.0f, juce::AudioParameterFloatAttributes().withLabel ("%")));

    params.push_back (
        std::make_unique<juce::AudioParameterChoice> (juce::ParameterID{ "analyzer_tilt", 1 }, "Analyzer Tilt",
                                                      juce::StringArray{ "0 dB/oct", "3 dB/oct", "4.5 dB/oct" }, 2));

    params.push_back (
        std::make_unique<juce::AudioParameterChoice> (juce::ParameterID{ "display_range", 1 }, "Display Range",
                                                      juce::StringArray{ juce::String::fromUTF8 ("\xc2\xb1"
                                                                                                 "6 dB"),
                                                                         juce::String::fromUTF8 ("\xc2\xb1"
                                                                                                 "12 dB"),
                                                                         juce::String::fromUTF8 ("\xc2\xb1"
                                                                                                 "18 dB"),
                                                                         juce::String::fromUTF8 ("\xc2\xb1"
                                                                                                 "30 dB") },
                                                      1));

    return { params.begin(), params.end() };
}
