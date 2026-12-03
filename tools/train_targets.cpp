// justeq_targets: extracts real 31-band (1/3-octave) P25/P50/P75 spectral corridors from MUSDB18-HQ WAV stems
// (Vocal, Drums, Bass, Bus) and interpolates instrument corridors (Guitar, Keys, Synth, Strings, Horns) from
// Slakh2100 octave-band CSV features, writing `src/core/TargetCurves.h`.
//
// Usage:
//   justeq_targets <musdb18hq_root> <slakh_features.csv> <out_header>
#include "../src/core/Analyzer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace justeq;

namespace
{
struct Stereo
{
    double sampleRate = 0.0;
    std::vector<float> left, right;
};

bool readWav (const fs::path& path, Stereo& out)
{
    std::ifstream in (path, std::ios::binary);
    if (!in) return false;
    char riff[12];
    if (!in.read (riff, 12) || std::memcmp (riff, "RIFF", 4) != 0 || std::memcmp (riff + 8, "WAVE", 4) != 0)
        return false;

    uint16_t audioFmt = 0, channels = 0, bits = 0;
    uint32_t sr = 0;
    std::vector<char> data;
    while (in)
    {
        char id[4];
        uint32_t sz = 0;
        if (!in.read (id, 4) || !in.read (reinterpret_cast<char*> (&sz), 4)) break;
        if (std::memcmp (id, "fmt ", 4) == 0)
        {
            if (sz < 16 || sz > 65536u) return false;
            std::vector<char> fmt (sz);
            if (!in.read (fmt.data(), (std::streamsize) sz)) return false;
            if ((sz & 1u) != 0 && !in.seekg (1, std::ios::cur)) return false;
            std::memcpy (&audioFmt, fmt.data() + 0, 2);
            std::memcpy (&channels, fmt.data() + 2, 2);
            std::memcpy (&sr, fmt.data() + 4, 4);
            std::memcpy (&bits, fmt.data() + 14, 2);
            if (audioFmt == 0xfffe && sz >= 26) std::memcpy (&audioFmt, fmt.data() + 24, 2);
        }
        else if (std::memcmp (id, "data", 4) == 0)
        {
            constexpr uint32_t kMaxDataBytes = 512u * 1024u * 1024u;
            if (sz == 0 || sz > kMaxDataBytes) return false;
            data.resize (sz);
            if (!in.read (data.data(), (std::streamsize) sz)) return false;
            if ((sz & 1u) != 0 && !in.seekg (1, std::ios::cur)) return false;
        }
        else
        {
            if (!in.seekg ((std::streamoff) ((std::uint64_t) sz + (sz & 1u)), std::ios::cur)) break;
        }
    }
    const bool validFmt = (audioFmt == 1 && (bits == 16 || bits == 24 || bits == 32)) || (audioFmt == 3 && bits == 32);
    if (!validFmt || sr < 8000u || sr > 384000u || channels == 0 || channels > 16 || data.empty()) return false;
    const std::size_t bps = bits / 8;
    const std::size_t frameBytes = bps * channels;
    if (frameBytes == 0) return false;
    const std::size_t frames = data.size() / frameBytes;

    out.sampleRate = (double) sr;
    out.left.resize (frames);
    out.right.resize (frames);
    const auto* p = reinterpret_cast<const uint8_t*> (data.data());

    auto sampleAt = [&] (const uint8_t* s) -> float
    {
        if (audioFmt == 3 && bits == 32)
        {
            float v;
            std::memcpy (&v, s, 4);
            return v;
        }
        if (audioFmt == 1 && bits == 16)
        {
            int16_t v;
            std::memcpy (&v, s, 2);
            return (float) v / 32768.0f;
        }
        if (audioFmt == 1 && bits == 24)
        {
            int32_t v = (int32_t) s[0] | ((int32_t) s[1] << 8) | ((int32_t) (int8_t) s[2] << 16);
            return (float) v / 8388608.0f;
        }
        if (audioFmt == 1 && bits == 32)
        {
            int32_t v;
            std::memcpy (&v, s, 4);
            return (float) v / 2147483648.0f;
        }
        return 0.0f;
    };

    for (std::size_t i = 0; i < frames; ++i)
    {
        const uint8_t* f = p + i * frameBytes;
        out.left[i] = sampleAt (f);
        out.right[i] = channels > 1 ? sampleAt (f + bps) : out.left[i];
    }
    return true;
}

float pct (std::vector<float>& v, float p)
{
    if (v.empty()) return 0.0f;
    std::sort (v.begin(), v.end());
    const float idx = std::clamp (p * (float) (v.size() - 1), 0.0f, (float) (v.size() - 1));
    const std::size_t lo = (std::size_t) std::floor (idx);
    const std::size_t hi = std::min (v.size() - 1, lo + 1);
    const float frac = idx - (float) lo;
    return v[lo] * (1.0f - frac) + v[hi] * frac;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 4)
    {
        std::fprintf (stderr, "usage: justeq_targets <musdb18hq_root> <slakh_features.csv> <out_header>\n");
        return 2;
    }
    const fs::path musdbRoot = argv[1];
    const fs::path slakhCsv = argv[2];
    const fs::path outHeader = argv[3];

    constexpr int kClasses = 9;
    const char* classNames[kClasses]{ "Vocal", "Drums", "Bass", "Bus", "Guitar", "Keys", "Synth", "Strings", "Horns" };
    const char* musdbStems[4]{ "vocals", "drums", "bass", "mixture" };

    // Collect 31-band relative dB profiles per class for MUSDB18-HQ train split (0..3)
    std::array<std::array<std::vector<float>, kThirdOctBands>, kClasses> dist;
    std::vector<fs::path> songs;
    for (const auto& e : fs::directory_iterator (musdbRoot / "train"))
        if (e.is_directory()) songs.push_back (e.path());
    std::sort (songs.begin(), songs.end());

    std::atomic<std::size_t> nextSong{ 0 };
    std::mutex mtx;
    const unsigned nThreads = std::max (1u, std::min (8u, std::thread::hardware_concurrency()));
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < nThreads; ++t)
    {
        workers.emplace_back (
            [&]
            {
                for (;;)
                {
                    const std::size_t idx = nextSong.fetch_add (1);
                    if (idx >= songs.size()) break;
                    const auto& song = songs[idx];
                    for (int c = 0; c < 4; ++c)
                    {
                        Stereo audio;
                        if (!readWav (song / (std::string (musdbStems[c]) + ".wav"), audio)) continue;
                        // Analyze middle 60 s (skipping intros) to match real mixing conditions
                        const std::size_t start =
                            audio.left.size() > (std::size_t) (audio.sampleRate * 40.0) ? audio.left.size() / 5 : 0;
                        const std::size_t len =
                            std::min (audio.left.size() - start, (std::size_t) (audio.sampleRate * 60.0));
                        const auto prof = analyzeSpectrum (audio.left.data() + start, audio.right.data() + start, len,
                                                           audio.sampleRate);
                        if (!prof.valid) continue;
                        const std::lock_guard<std::mutex> lk (mtx);
                        for (std::size_t b = 0; b < kThirdOctBands; ++b)
                            dist[(std::size_t) c][b].push_back (prof.bandRelDb[b]);
                    }
                }
            });
    }
    for (auto& w : workers)
        w.join();
    std::printf ("Analyzed %zu MUSDB18-HQ train songs (4 stems each)\n", songs.size());

    // For classes 4..8 (Guitar, Keys, Synth, Strings, Horns), read octave band shapes (f14..f21: 80..10000 Hz)
    // from Slakh2100 train split and smoothly log-interpolate onto the 31 ISO 1/3-octave bands.
    static constexpr float octHz[8]{ 80.0f, 160.0f, 315.0f, 630.0f, 1250.0f, 2500.0f, 5000.0f, 10000.0f };
    std::array<std::array<std::vector<float>, 8>, kClasses> octDist;
    if (std::ifstream in (slakhCsv); in)
    {
        std::string line;
        std::getline (in, line); // header
        int slakhRows = 0;
        while (std::getline (in, line))
        {
            const auto q1 = line.find ('"');
            if (q1 == std::string::npos) continue;
            const auto q2 = line.find ('"', q1 + 1);
            if (q2 == std::string::npos) continue;
            if (line.substr (0, q1 - 1) != "train") continue;
            std::stringstream rest (line.substr (q2 + 2));
            std::string tok;
            std::getline (rest, tok, ','); // stem
            std::getline (rest, tok, ',');
            const int label = std::stoi (tok);
            if (label < 4 || label >= kClasses) continue;
            std::getline (rest, tok, ','); // window_s
            float f[26]{};
            for (int i = 0; i < 26; ++i)
            {
                std::getline (rest, tok, ',');
                f[i] = std::stof (tok);
            }
            // Band shape f14..f21 normalized around bands 1..6 (160..5000 Hz)
            float core = 0.0f;
            for (int k = 1; k <= 6; ++k)
                core += f[14 + k];
            core /= 6.0f;
            for (int k = 0; k < 8; ++k)
                octDist[(std::size_t) label][(std::size_t) k].push_back (f[14 + k] - core);
            ++slakhRows;
        }
        std::printf ("Loaded %d Slakh2100 train rows for classes 4..8\n", slakhRows);
    }

    // Compute final P25 / P50 / P75 tables (9 x 31)
    std::array<std::array<float, kThirdOctBands>, kClasses> p25{}, p50{}, p75{};
    for (int c = 0; c < 4; ++c)
    {
        for (std::size_t b = 0; b < kThirdOctBands; ++b)
        {
            p25[(std::size_t) c][b] = pct (dist[(std::size_t) c][b], 0.25f);
            p50[(std::size_t) c][b] = pct (dist[(std::size_t) c][b], 0.50f);
            p75[(std::size_t) c][b] = pct (dist[(std::size_t) c][b], 0.75f);
        }
    }
    for (int c = 4; c < kClasses; ++c)
    {
        float o25[8], o50[8], o75[8];
        for (int k = 0; k < 8; ++k)
        {
            o25[k] = pct (octDist[(std::size_t) c][(std::size_t) k], 0.25f);
            o50[k] = pct (octDist[(std::size_t) c][(std::size_t) k], 0.50f);
            o75[k] = pct (octDist[(std::size_t) c][(std::size_t) k], 0.75f);
        }
        auto interp = [&] (const float* o, float hz)
        {
            const float lf = std::log2 (hz);
            if (lf <= std::log2 (octHz[0]))
            {
                const float octBelow = std::log2 (octHz[0]) - lf;
                return o[0] - 8.0f * octBelow; // gentle natural rolloff below 80 Hz
            }
            if (lf >= std::log2 (octHz[7]))
            {
                const float octAbove = lf - std::log2 (octHz[7]);
                return o[7] - 7.0f * octAbove;
            }
            for (int k = 0; k < 7; ++k)
            {
                const float l0 = std::log2 (octHz[k]), l1 = std::log2 (octHz[k + 1]);
                if (lf >= l0 && lf <= l1)
                {
                    const float t = (lf - l0) / (l1 - l0);
                    return o[k] * (1.0f - t) + o[k + 1] * t;
                }
            }
            return o[7];
        };
        // Re-center P50 on core bands 8..26 (125 Hz..8 kHz) just like analyzeSpectrum()
        float coreOff = 0.0f;
        for (std::size_t b = 8; b <= 26; ++b)
            coreOff += interp (o50, kThirdOctHz[b]);
        coreOff /= 19.0f;
        for (std::size_t b = 0; b < kThirdOctBands; ++b)
        {
            const float fz = kThirdOctHz[b];
            p50[(std::size_t) c][b] = interp (o50, fz) - coreOff;
            const float halfLo = std::max (2.5f, interp (o50, fz) - interp (o25, fz));
            const float halfHi = std::max (2.5f, interp (o75, fz) - interp (o50, fz));
            p25[(std::size_t) c][b] = p50[(std::size_t) c][b] - halfLo;
            p75[(std::size_t) c][b] = p50[(std::size_t) c][b] + halfHi;
        }
    }

    // Write C++ header
    std::ofstream out (outHeader);
    out << "// Auto-generated by tools/train_targets.cpp from real MUSDB18-HQ (train) + Slakh2100 (train) stems.\n"
        << "// Per-source 31-band (1/3-octave, 20 Hz..20 kHz) empirical P25 / P50 / P75 spectral corridors (dB rel. "
           "core).\n"
        << "#pragma once\n\n"
        << "#include \"Analyzer.h\"\n"
        << "#include <array>\n\n"
        << "namespace justeq::model\n{\n"
        << "struct SourceCorridor\n{\n"
        << "    std::array<float, kThirdOctBands> p25;\n"
        << "    std::array<float, kThirdOctBands> p50;\n"
        << "    std::array<float, kThirdOctBands> p75;\n"
        << "    float safeHpfHz; // natural sub rolloff floor (0 = keep sub-bass)\n"
        << "};\n\n"
        << "inline constexpr std::array<SourceCorridor, 9> kSourceCorridors {{\n";

    // Natural sub-rumble HPF floor per source (0 Hz on Bass, Drums, Bus so low-end weight stays intact)
    const float safeHpf[kClasses]{ 90.0f, 32.0f, 30.0f, 28.0f, 80.0f, 55.0f, 45.0f, 70.0f, 85.0f };
    auto writeArr = [&] (const std::array<float, kThirdOctBands>& a)
    {
        out << "        { ";
        for (std::size_t b = 0; b < kThirdOctBands; ++b)
        {
            char buf[32];
            std::snprintf (buf, sizeof (buf), "%.2ff", a[b]);
            out << buf << (b + 1 < kThirdOctBands ? ", " : "");
        }
        out << " }";
    };

    for (int c = 0; c < kClasses; ++c)
    {
        out << "    { // " << c << ": " << classNames[c] << "\n";
        writeArr (p25[(std::size_t) c]);
        out << ",\n";
        writeArr (p50[(std::size_t) c]);
        out << ",\n";
        writeArr (p75[(std::size_t) c]);
        out << ",\n";
        char hpfBuf[32];
        std::snprintf (hpfBuf, sizeof (hpfBuf), "%.1ff", safeHpf[c]);
        out << "        " << hpfBuf << "\n    }" << (c + 1 < kClasses ? "," : "") << "\n";
    }
    out << "}};\n} // namespace justeq::model\n";
    std::printf ("Wrote %s\n", outHeader.string().c_str());
    return 0;
}
