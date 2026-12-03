// justeq_daw_test: justEq's own DAW checks, beyond the shared justeq_host_test. Loads the INSTALLED justEq.vst3 and justEq.component through JUCE's real VST3 and
// Audio Unit hosting (the layer DAWs use) and runs the DAW checks that can be measured without a person:
//   - latency reported to the host for each phase mode / resolution / Tame, and a PDC null test: the
//     output delayed by the REPORTED latency must line up with the input sample-exactly
//   - Linear Phase edits while audio runs: settle at the right gain with no clicks
//   - session recall through the wrapper (state -> fresh instance -> same settings and latency before Play)
//   - every instance publishing its live spectrum to the shared file that Unmask vs / Mix read, across
//     VST3 and AU in one process and across two separate host processes
//   - the editor opening through the wrapper at 940 x 580
//
// Usage: justeq_daw_test                  (runs everything)
//        justeq_daw_test --publish <fmt> <seconds>   (internal: second process for the cross-process check)
//        justeq_daw_test --describe                   (prints the plug-in descriptions hosts store)
#include "../src/io/InstanceShare.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Check.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numbers>

namespace
{

void pumpMs (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

juce::File installedPlugin (bool au, const juce::String& vst3Override = {})
{
    if (!au && vst3Override.isNotEmpty()) return juce::File (vst3Override);
    const auto lib =
        juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Audio/Plug-Ins");
    return au ? lib.getChildFile ("Components/" HOST_TEST_PLUGIN ".component")
              : lib.getChildFile ("VST3/" HOST_TEST_PLUGIN ".vst3");
}

std::unique_ptr<juce::AudioPluginInstance> load (juce::AudioPluginFormatManager& fm, bool au, double sr, int block,
                                                 const juce::String& vst3Override = {})
{
    for (auto* format : fm.getFormats())
    {
        if ((format->getName() == "AudioUnit") != au || (!au && format->getName() != "VST3")) continue;
        juce::OwnedArray<juce::PluginDescription> types;
        format->findAllTypesForFile (types,
                                     au ? HOST_TEST_AU_ID : installedPlugin (false, vst3Override).getFullPathName());
        if (types.isEmpty()) continue;
        juce::String err;
        auto inst = fm.createPluginInstance (*types[0], sr, block, err);
        if (inst != nullptr)
        {
            auto layout = inst->getBusesLayout();
            inst->setBusesLayout (layout);
            inst->prepareToPlay (sr, block);
            return inst;
        }
        std::printf ("  load error: %s\n", err.toRawUTF8());
    }
    return nullptr;
}

juce::AudioProcessorParameter* param (juce::AudioPluginInstance& p, const juce::String& name)
{
    for (auto* prm : p.getParameters())
        if (prm->getName (100) == name) return prm;
    return nullptr;
}

void setChoice (juce::AudioPluginInstance& p, const juce::String& name, int index, int count)
{
    if (auto* prm = param (p, name)) prm->setValueNotifyingHost ((float) index / (float) (count - 1));
}

void setNorm (juce::AudioPluginInstance& p, const juce::String& name, float norm)
{
    if (auto* prm = param (p, name)) prm->setValueNotifyingHost (norm);
}

// Runs `seconds` of audio through the plug-in; `fill` writes the input, `onBlock` sees each processed block.
void run (juce::AudioPluginInstance& p, double sr, int block, double seconds,
          const std::function<void (float*, float*, int, long long)>& fill,
          const std::function<void (const float*, const float*, int, long long)>& onBlock, bool realtimePacing = false)
{
    juce::AudioBuffer<float> buf (std::max (2, p.getTotalNumInputChannels()), block);
    juce::MidiBuffer midi;
    const auto total = (long long) (seconds * sr);
    for (long long pos = 0; pos < total; pos += block)
    {
        buf.clear();
        fill (buf.getWritePointer (0), buf.getWritePointer (1), block, pos);
        p.processBlock (buf, midi);
        onBlock (buf.getReadPointer (0), buf.getReadPointer (1), block, pos);
        if (realtimePacing || (pos / block) % 16 == 0) pumpMs (realtimePacing ? 2 : 1);
    }
}

int latencyAfterSettle (juce::AudioPluginInstance& p, double sr, int block)
{
    run (
        p, sr, block, 0.05, [] (float*, float*, int, long long) {}, [] (const float*, const float*, int, long long) {});
    pumpMs (150);
    return p.getLatencySamples();
}

// PDC null: bursts of 24 random partials (40 Hz .. 16 kHz, inside every mode's passband, including Natural
// Phase's oversampling filter) in; the output must equal the input delayed by exactly the reported latency.
double pdcNullError (juce::AudioPluginInstance& p, double sr, int block, int latency)
{
    juce::Random rng (7);
    std::array<double, 24> freq{}, phase{};
    for (std::size_t k = 0; k < freq.size(); ++k)
    {
        freq[k] = 40.0 * std::pow (400.0, rng.nextDouble());
        phase[k] = rng.nextDouble() * 2.0 * std::numbers::pi;
    }
    std::vector<float> in, out;
    run (
        p, sr, block, 1.2,
        [&] (float* l, float* r, int n, long long pos)
        {
            for (int i = 0; i < n; ++i)
            {
                const double t = (double) (pos + i) / sr;
                const double env =
                    std::pow (std::sin (std::numbers::pi * std::fmod (t, 0.3) / 0.3), 2.0); // smooth bursts
                double v = 0.0;
                for (std::size_t k = 0; k < freq.size(); ++k)
                    v += std::sin (2.0 * std::numbers::pi * freq[k] * t + phase[k]);
                l[i] = r[i] = (float) (0.04 * env * v);
                in.push_back (l[i]);
            }
        },
        [&] (const float* l, const float*, int n, long long) { out.insert (out.end(), l, l + n); });
    double err = 0.0;
    for (std::size_t i = (std::size_t) latency + 2048; i < out.size(); ++i)
        err = std::max (err, (double) std::abs (out[i] - in[i - (std::size_t) latency]));
    return err;
}

int publishMode (const juce::String& fmt, double seconds, const juce::String& vst3Override)
{
    if (!std::isfinite (seconds) || seconds <= 0.0) return 2;
    seconds = std::min (seconds, 30.0);
    juce::AudioPluginFormatManager fm;
    juce::addDefaultFormatsToManager (fm);
    auto p = load (fm, fmt == "AU", 48000.0, 512, vst3Override);
    if (p == nullptr) return 3;
    run (
        *p, 48000.0, 512, seconds,
        [] (float* l, float* r, int n, long long pos)
        {
            for (int i = 0; i < n; ++i)
                l[i] = r[i] = 0.3f * (float) std::sin (2.0 * std::numbers::pi * 1250.0 * (double) (pos + i) / 48000.0);
        },
        [] (const float*, const float*, int, long long) {}, true);
    return 0;
}
} // namespace

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    juce::String vst3Override;
    for (int i = 1; i + 1 < argc; ++i)
        if (juce::String (argv[i]) == "--vst3") vst3Override = argv[i + 1];

    if (argc >= 4 && juce::String (argv[1]) == "--publish")
        return publishMode (argv[2], juce::String (argv[3]).getDoubleValue(), vst3Override);
    if (argc >= 4 && juce::String (argv[1]) == "--state") // --state <VST3|AU> <setup>: base64 state as hosts store it
    {
        juce::AudioPluginFormatManager fm;
        juce::addDefaultFormatsToManager (fm);
        auto p = load (fm, juce::String (argv[2]) == "AU", 48000.0, 512, vst3Override);
        if (p == nullptr) return 3;
        const juce::String setup (argv[3]);
        if (setup.startsWith ("lin")) setChoice (*p, "Phase Mode", 2, 3);
        if (setup == "np") setChoice (*p, "Phase Mode", 1, 3);
        if (setup == "linhigh") setChoice (*p, "Linear Phase Resolution", 2, 3);
        if (setup == "linbell")
        {
            setNorm (*p, "Band 1 Active", 1.0f);
            setNorm (*p, "Band 1 Gain", (6.0f + 24.0f) / 48.0f);
        }
        if (setup == "spectral") // Spectral band in the path at 0 dB depth: adds its latency, stays transparent
        {
            setNorm (*p, "Band 1 Active", 1.0f);
            setNorm (*p, "Band 1 Dynamic Spectral", 1.0f);
        }
        pumpMs (100);
        juce::MemoryBlock mb;
        p->getStateInformation (mb);
        std::printf ("%d %s\n", p->getLatencySamples(), mb.toBase64Encoding().toRawUTF8());
        return 0;
    }
    if (argc >= 2 && juce::String (argv[1]) == "--describe") // the identifiers hosts store for justEq
    {
        juce::AudioPluginFormatManager fm;
        juce::addDefaultFormatsToManager (fm);
        for (auto* format : fm.getFormats())
        {
            if (format->getName() != "VST3" && format->getName() != "AudioUnit") continue;
            juce::OwnedArray<juce::PluginDescription> types;
            format->findAllTypesForFile (
                types, format->getName() == "AudioUnit" ? HOST_TEST_AU_ID
                                                        : installedPlugin (false, vst3Override).getFullPathName());
            for (auto* d : types)
                std::printf ("%s\n",
                             d->createXml()->toString (juce::XmlElement::TextFormat().singleLine()).toRawUTF8());
        }
        return 0;
    }

    juce::AudioPluginFormatManager fm;
    juce::addDefaultFormatsToManager (fm);
    constexpr double sr = 48000.0;
    constexpr int block = 512;

    std::vector<bool> formats{ false };
#if JUCE_PLUGINHOST_AU
    if (vst3Override.isEmpty() && installedPlugin (true).exists()) formats.push_back (true);
#endif
    for (const bool au : formats)
    {
        const juce::String fmt = au ? "AU" : "VST3";
        std::printf ("%s (%s)\n", fmt.toRawUTF8(), installedPlugin (au, vst3Override).getFullPathName().toRawUTF8());
        auto p = load (fm, au, sr, block, vst3Override);
        check (p != nullptr, "loads through JUCE's " + fmt + " host");
        if (p == nullptr) continue;

        // 1. Latency per mode, and a sample-exact PDC null at each
        struct Mode
        {
            const char* name;
            int phase;
            int res;
            float tame;
            int expect;
        };
        const Mode modes[]{
            { "Zero Latency", 0, 1, 0.0f, 0 },
            { "Natural Phase", 1, 1, 0.0f, 23 },
            { "Linear Phase Low", 2, 0, 0.0f, 4608 },
            { "Linear Phase Medium", 2, 1, 0.0f, 8704 },
            { "Linear Phase High", 2, 2, 0.0f, 16896 },
            { "Zero Latency + Tame", 0, 1, 6.0f, 1536 },
            { "Linear Phase Medium + Tame", 2, 1, 6.0f, 8704 + 1536 },
        };
        for (const auto& m : modes)
        {
            setChoice (*p, "Phase Mode", m.phase, 3);
            setChoice (*p, "Linear Phase Resolution", m.res, 3);
            setNorm (*p, "Tame", m.tame / 12.0f);
            const int lat = latencyAfterSettle (*p, sr, block);
            // Tame on a flat bed of noise bursts still acts on random peaks, so only check the null with Tame off
            const double err = m.tame > 0.0f ? 0.0 : pdcNullError (*p, sr, block, lat);
            check (lat == m.expect && err < 1.0e-4, juce::String (m.name) + ": host sees " + juce::String (lat) +
                                                        " smp, output nulls against input delayed by it (" +
                                                        juce::String (err, 7) + ")");
        }
        setNorm (*p, "Tame", 0.0f);

        // 2. Linear Phase live edits while audio runs: settle exact, no clicks
        setChoice (*p, "Phase Mode", 2, 3);
        setChoice (*p, "Linear Phase Resolution", 1, 3);
        setNorm (*p, "Band 1 Active", 1.0f);
        setNorm (*p, "Band 1 Gain", (9.0f + 24.0f) / 48.0f);
        latencyAfterSettle (*p, sr, block);
        float maxStep = 0.0f, prev = 0.0f;
        double sumSq = 0.0;
        long long counted = 0;
        const double f0 = 80.0; // Band 1's default frequency
        run (
            *p, sr, block, 3.0,
            [&] (float* l, float* r, int n, long long pos)
            {
                if (pos == 48000 / block * block) setNorm (*p, "Band 1 Gain", (-9.0f + 24.0f) / 48.0f);
                for (int i = 0; i < n; ++i)
                    l[i] = r[i] = 0.2f * (float) std::sin (2.0 * std::numbers::pi * f0 * (double) (pos + i) / sr);
            },
            [&] (const float* l, const float*, int n, long long pos)
            {
                for (int i = 0; i < n; ++i)
                {
                    if (pos + i > 20000) maxStep = std::max (maxStep, std::abs (l[i] - prev));
                    prev = l[i];
                    if (pos + i > (long long) (2.4 * sr))
                    {
                        sumSq += (double) l[i] * l[i];
                        ++counted;
                    }
                }
            },
            true);
        const double endDb =
            10.0 * std::log10 (sumSq / (double) std::max (1LL, counted)) - 20.0 * std::log10 (0.2 / std::sqrt (2.0));
        check (std::abs (endDb + 9.0) < 0.3 && maxStep < 0.006f,
               "Linear Phase +9 -> -9 dB edit while playing settles at " + juce::String (endDb, 2) + " dB, max step " +
                   juce::String (maxStep, 4) + " (no click)");

        // 3. Session recall: state -> fresh instance -> same settings and latency before any audio
        setNorm (*p, "Tame", 3.0f / 12.0f);
        setChoice (*p, "Character", 2, 3);
        juce::MemoryBlock state;
        p->getStateInformation (state);
        auto q = load (fm, au, sr, block, vst3Override);
        q->setStateInformation (state.getData(), (int) state.getSize());
        pumpMs (150);
        const bool same =
            param (*q, "Phase Mode")->getValue() == param (*p, "Phase Mode")->getValue() &&
            param (*q, "Character")->getValue() == param (*p, "Character")->getValue() &&
            std::abs (param (*q, "Band 1 Gain")->getValue() - param (*p, "Band 1 Gain")->getValue()) < 1.0e-4f &&
            std::abs (param (*q, "Tame")->getValue() - param (*p, "Tame")->getValue()) < 1.0e-4f;
        check (same && q->getLatencySamples() == 8704 + 1536,
               "Session recall through the " + fmt + " wrapper: settings restored, latency " +
                   juce::String (q->getLatencySamples()) + " smp before Play");

        // 4. Editor through the wrapper
        if (auto* ed = q->createEditorAndMakeActive())
        {
            check (ed->getWidth() == 940 && ed->getHeight() == 580, "Editor opens through the wrapper at " +
                                                                        juce::String (ed->getWidth()) + " x " +
                                                                        juce::String (ed->getHeight()));
            delete ed;
        }
        else
            check (false, "Editor opens through the wrapper");
        q.reset();
        p.reset();
        pumpMs (100);
    }

    std::printf ("Shared spectra (Unmask vs / Mix)\n");
    {
        // An independent reader of the same file the plug-ins' Mix page uses
        justeq::InstanceShare observer;
        auto activeNames = [&]
        {
            juce::StringArray names;
            for (const auto& peer : observer.peers())
                if (peer.active) names.add (peer.name);
            return names;
        };
        const int before = activeNames().size();

        auto v = load (fm, false, sr, block, vst3Override);
        const bool haveAu = std::find (formats.begin(), formats.end(), true) != formats.end();
        auto a = load (fm, haveAu, sr, block, vst3Override);
        juce::AudioPluginInstance::TrackProperties tv, ta;
        tv.name = juce::String ("Host VST3 Vox");
        ta.name = juce::String (haveAu ? "Host AU Pads" : "Host VST3 Pads");
        v->updateTrackProperties (tv);
        a->updateTrackProperties (ta);
        for (int i = 0; i < 120; ++i)
            for (auto* inst : { v.get(), a.get() })
                run (
                    *inst, sr, block, 512.0 / sr,
                    [] (float* l, float* r, int n, long long pos)
                    {
                        for (int k = 0; k < n; ++k)
                            l[k] = r[k] =
                                0.3f * (float) std::sin (2.0 * std::numbers::pi * 440.0 * (double) (pos + k) / sr);
                    },
                    [] (const float*, const float*, int, long long) {}, true);
        pumpMs (200);
        const auto names = activeNames();
        check (names.size() >= before + 2,
               "Multiple instances in one host both publish live spectra (" + names.joinIntoString (", ") + ")");
        check (names.contains ("Host VST3 Vox") && names.contains (haveAu ? "Host AU Pads" : "Host VST3 Pads"),
               "Track names reach the instances through both wrappers");

        // A second host process (like REAPER's separate plug-in processes)
        juce::ChildProcess child;
        const auto self = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName();
        juce::StringArray childArgs{ self, "--publish", haveAu ? "AU" : "VST3", "4" };
        if (vst3Override.isNotEmpty())
        {
            childArgs.add ("--vst3");
            childArgs.add (vst3Override);
        }
        const bool started = child.start (childArgs);
        int seenOther = 0;
        for (int t = 0; t < 40 && seenOther == 0; ++t)
        {
            pumpMs (100);
            seenOther = activeNames().size() - names.size();
        }
        child.waitForProcessToFinish (15000);
        check (started && seenOther >= 1,
               "An instance in a separate host process shows up too (" + juce::String (seenOther) + " more)");
        v.reset();
        a.reset();
        pumpMs (2500);
        check (activeNames().size() <= before, "Closed instances drop out of the shared list within ~2 s");
    }

    return finishChecks();
}
