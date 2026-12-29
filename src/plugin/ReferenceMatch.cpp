#include "PluginProcessor.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <cmath>
#include <utility>

juce::String justEqProcessor::analyzeReferenceFile (const juce::File& file, const std::atomic<bool>* cancel,
                                                justeq::SpectralProfile& outSpec) const
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr || reader->lengthInSamples <= 0 || !std::isfinite (reader->sampleRate) ||
        reader->sampleRate < 8000.0 || reader->sampleRate > 384000.0)
        return "Couldn't read " + file.getFileName() + ".";

    const auto total = reader->lengthInSamples;
    const auto start = total > (juce::int64) (reader->sampleRate * 40.0) ? total / 5 : 0;
    const int len = (int) std::min<juce::int64> (total - start, (juce::int64) (reader->sampleRate * 60.0));
    if (len < 4096) return "The reference audio is too short.";

    juce::AudioBuffer<float> refBuf (2, len);
    refBuf.clear();
    constexpr int kChunk = 65536;
    for (int done = 0; done < len;)
    {
        if (cancel != nullptr && cancel->load (std::memory_order_acquire)) return {};
        const int n = std::min (kChunk, len - done);
        if (!reader->read (&refBuf, done, n, start + done, true, true))
            return "Couldn't read " + file.getFileName() + ".";
        done += n;
    }

    if (cancel != nullptr && cancel->load (std::memory_order_acquire)) return {};
    outSpec = justeq::analyzeSpectrum (refBuf.getReadPointer (0), refBuf.getReadPointer (1), (std::size_t) len,
                                       reader->sampleRate, cancel);
    if (!outSpec.valid) return "The reference audio is silent.";
    return {};
}

juce::String justEqProcessor::matchReference (const juce::File& file)
{
    refMatchCancel.store (true, std::memory_order_release);
    refMatchGeneration.fetch_add (1, std::memory_order_acq_rel);
    if (refMatchThread.joinable()) refMatchThread.join();
    cancelLearnInternal();

    std::vector<float> l, r;
    double learnedSr = 48000.0;
    {
        const juce::ScopedLock sl (stateLock);
        if (!hasLearned.load() || learnAudioL.empty())
            return "Press Learn on your track first, then match a reference.";
        l = learnAudioL;
        r = learnAudioR;
        learnedSr = learnAudioRate;
    }

    justeq::SpectralProfile refSpec;
    if (const auto err = analyzeReferenceFile (file, nullptr, refSpec); err.isNotEmpty()) return err;

    const auto trackSpec = justeq::analyzeSpectrum (l.data(), r.data(), l.size(), learnedSr);
    if (!trackSpec.valid) return "The learned track audio is silent.";

    const float intensity = pIntensity->load (std::memory_order_relaxed) * 0.01f;
    auto pred = justeq::AiEngine::matchReference (trackSpec, refSpec, file.getFileNameWithoutExtension().toStdString());
    const auto scaledBands = justeq::AiEngine::applyIntensity (pred, intensity);

    const auto sep = juce::String::fromUTF8 ("  \xc2\xb7  ");
    juce::String text;
    {
        const juce::ScopedLock sl (stateLock);
        learnedPrediction = pred;
        lastExplanation = juce::String (justeq::AiEngine::explain (pred, intensity));
        lastSummary =
            "Match" + sep + file.getFileNameWithoutExtension() + sep + juce::String (pred.numBands) + " bands";
        text = lastExplanation;
    }
    hasLearned.store (true, std::memory_order_release);
    applyBandsToHost (scaledBands, true, "Match Reference EQ");
    sendChangeMessage();
    return text;
}

void justEqProcessor::matchReferenceAsync (const juce::File& file, std::function<void (juce::String)> onDone)
{
    refMatchCancel.store (true, std::memory_order_release);
    const uint64_t myGen = refMatchGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;
    if (refMatchThread.joinable()) refMatchThread.join();
    cancelLearnInternal();

    std::vector<float> l, r;
    double learnedSr = 48000.0;
    {
        const juce::ScopedLock sl (stateLock);
        if (!hasLearned.load() || learnAudioL.empty())
        {
            if (onDone) onDone ("Press Learn on your track first, then match a reference.");
            return;
        }
        l = learnAudioL;
        r = learnAudioR;
        learnedSr = learnAudioRate;
    }

    refMatchCancel.store (false, std::memory_order_release);
    const uint64_t startStateGen = stateGeneration.load (std::memory_order_acquire);
    const float intensity = pIntensity->load (std::memory_order_relaxed) * 0.01f;

    refMatchThread = std::thread (
        [this, file, refL = std::move (l), refR = std::move (r), learnedSr, intensity, myGen, startStateGen,
         doneCb = std::move (onDone)]() mutable
        {
            juce::ScopedNoDenormals noDenormals;
            justeq::SpectralProfile refSpec;
            juce::String err = analyzeReferenceFile (file, &refMatchCancel, refSpec);
            justeq::AiPrediction pred{};
            std::array<justeq::BandParams, justeq::kMaxBands> scaledBands{};
            if (err.isEmpty() && !refMatchCancel.load (std::memory_order_acquire))
            {
                const auto trackSpec =
                    justeq::analyzeSpectrum (refL.data(), refR.data(), refL.size(), learnedSr, &refMatchCancel);
                if (!refMatchCancel.load (std::memory_order_acquire))
                {
                    if (!trackSpec.valid)
                        err = "The learned track audio is silent.";
                    else
                    {
                        pred = justeq::AiEngine::matchReference (trackSpec, refSpec,
                                                                 file.getFileNameWithoutExtension().toStdString());
                        scaledBands = justeq::AiEngine::applyIntensity (pred, intensity);
                    }
                }
            }

            if (refMatchCancel.load (std::memory_order_acquire)) return;

            auto replyCb = std::make_shared<std::function<void (juce::String)>> (std::move (doneCb));
            messageBridge.post (
                [this, myGen, startStateGen, file, pred, scaledBands, intensity, err, replyCb]
                {
                    if (myGen != refMatchGeneration.load (std::memory_order_acquire) ||
                        startStateGen != stateGeneration.load (std::memory_order_acquire))
                        return;

                    if (err.isNotEmpty())
                    {
                        if (*replyCb) (*replyCb) (err);
                        return;
                    }

                    const auto sep = juce::String::fromUTF8 ("  \xc2\xb7  ");
                    juce::String text;
                    {
                        const juce::ScopedLock sl (stateLock);
                        learnedPrediction = pred;
                        lastExplanation = juce::String (justeq::AiEngine::explain (pred, intensity));
                        lastSummary = "Match" + sep + file.getFileNameWithoutExtension() + sep +
                                      juce::String (pred.numBands) + " bands";
                        text = lastExplanation;
                    }
                    hasLearned.store (true, std::memory_order_release);
                    applyBandsToHost (scaledBands, true, "Match Reference EQ");
                    sendChangeMessage();
                    if (*replyCb) (*replyCb) (text);
                });
        });
}
