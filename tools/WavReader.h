#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <vector>

namespace justeq::tools
{
struct WavReadOptions
{
    unsigned int maxChannels = 16;
    double minSampleRate = 8000.0;
    double maxSampleRate = 384000.0;
    double seconds = 0.0; // zero reads the full file
    double startFraction = 0.0;
};

inline bool readWavFile (const std::filesystem::path& path, double& sampleRate,
                         std::vector<float>& left, std::vector<float>& right, WavReadOptions options = {})
{
    const auto utf8 = path.u8string();
    auto stream = juce::File (juce::String::fromUTF8 (reinterpret_cast<const char*> (utf8.c_str())))
                      .createInputStream();
    if (stream == nullptr || stream->getTotalLength() < 12 ||
        stream->readInt() != 0x46464952) // RIFF
        return false;

    // JUCE may zero-fill a short audio read. Validate the chunk bounds before decoding.
    const auto end = 8 + static_cast<juce::int64> (static_cast<juce::uint32> (stream->readInt()));
    if (end < 12 || end > stream->getTotalLength() || stream->readInt() != 0x45564157) // WAVE
        return false;

    for (auto pos = stream->getPosition(); pos < end; pos = stream->getPosition())
    {
        if (end - pos < 8) return false;
        const auto id = stream->readInt();
        const auto bytes = static_cast<juce::uint32> (stream->readInt());
        const auto next = pos + 8 + bytes + (bytes & 1u);
        if (next > end || (id == 0x61746164 && bytes > (512u << 20)) || // data
            (id == 0x20746d66 && (bytes < 16 || bytes > (64u << 10))) || // fmt
            ! stream->setPosition (next))
            return false;
    }

    if (! stream->setPosition (0)) return false;
    juce::WavAudioFormat format;
    const std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (stream.release(), true));
    if (reader == nullptr || reader->lengthInSamples <= 0 ||
        reader->numChannels == 0 || reader->numChannels > options.maxChannels ||
        reader->sampleRate < options.minSampleRate || reader->sampleRate > options.maxSampleRate ||
        (reader->bitsPerSample != 16 && reader->bitsPerSample != 24 && reader->bitsPerSample != 32) ||
        (reader->usesFloatingPointData && reader->bitsPerSample != 32))
        return false;

    const auto count = options.seconds == 0.0 ? reader->lengthInSamples
                                              : static_cast<juce::int64> (options.seconds * reader->sampleRate);
    if (count <= 0 || count > reader->lengthInSamples) return false;
    const auto start = static_cast<juce::int64> (options.startFraction * (reader->lengthInSamples - count));

    left.resize (static_cast<std::size_t> (count));
    right.resize (left.size());
    float* channels[]{ left.data(), right.data() };
    if (! reader->read (channels, 2, start, static_cast<int> (count))) return false;
    if (reader->numChannels == 1) std::copy (left.begin(), left.end(), right.begin());
    sampleRate = reader->sampleRate;
    return true;
}
} // namespace justeq::tools
