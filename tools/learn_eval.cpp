// justeq_learn_eval: measures (and with --tune, fits) Smart Learn on real MUSDB18-HQ stems.
//
// Protocol: take a 12 s excerpt of each stem (vocals / drums / bass / other), "damage" it with a random but
// reproducible EQ (two bells of +/-3..8 dB plus a +/-3 dB shelf), and let Smart Learn correct it with the
// stem's source profile. The score is the RMS difference (dB, 1/3-octave bands 63 Hz..10 kHz, level-matched)
// between the corrected and the original clean spectrum, against the damaged one: how much of the damage
// Smart Learn undid. Undamaged excerpts are scored too, because a good corrector also leaves clean audio alone.
//
// Usage:
//   justeq_learn_eval <musdb18hq_root> [--tune] [--train-curve <out_header>] [--songs N]
//     --tune         grid-search LearnTuning on the train split (fast spectral estimate), then report the
//                    test split with the full pipeline (audio rendering + refineOnAudio) for defaults vs tuned.
//     --train-curve  train CurveModelWeights.h purely on train split (85/15 train/val), sweep LearnTuning on val,
//                    and report held-out test full pipeline scores (corridor fallback vs CurveModel).
#include "../src/core/AiEngine.h"
#include "../src/core/Analyzer.h"
#include "../src/core/CurveModel.h"
#include "../src/core/EqEngine.h"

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
#include <numbers>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;
using namespace justeq;

namespace
{
constexpr double kClipSec = 12.0;

struct Clip
{
    std::vector<float> l, r;
    double sr = 44100.0;
};

// Reads `seconds` of a 16/24/32-bit PCM or float WAV starting at `startFrac` of its length.
bool readWavSegment (const fs::path& path, double startFrac, double seconds, Clip& out)
{
    std::ifstream in (path, std::ios::binary);
    char riff[12];
    if (!in.read (riff, 12) || std::memcmp (riff, "RIFF", 4) != 0 || std::memcmp (riff + 8, "WAVE", 4) != 0)
        return false;
    uint16_t fmtTag = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    while (in)
    {
        char id[4];
        uint32_t sz = 0;
        if (!in.read (id, 4) || !in.read (reinterpret_cast<char*> (&sz), 4)) return false;
        if (std::memcmp (id, "fmt ", 4) == 0)
        {
            if (sz < 16 || sz > 65536u) return false;
            std::vector<char> f (sz);
            if (!in.read (f.data(), (std::streamsize) sz)) return false;
            if ((sz & 1u) != 0 && !in.seekg (1, std::ios::cur)) return false;
            std::memcpy (&fmtTag, f.data(), 2);
            std::memcpy (&channels, f.data() + 2, 2);
            std::memcpy (&rate, f.data() + 4, 4);
            std::memcpy (&bits, f.data() + 14, 2);
            if (fmtTag == 0xfffe && sz >= 26) std::memcpy (&fmtTag, f.data() + 24, 2);
        }
        else if (std::memcmp (id, "data", 4) == 0)
        {
            constexpr uint32_t kMaxDataBytes = 512u * 1024u * 1024u;
            const bool validFmt =
                (fmtTag == 1 && (bits == 16 || bits == 24 || bits == 32)) || (fmtTag == 3 && bits == 32);
            const std::size_t bps = bits / 8, frameBytes = bps * channels;
            if (!validFmt || rate < 8000u || rate > 384000u || channels == 0 || channels > 16 || frameBytes == 0 ||
                sz == 0 || sz > kMaxDataBytes)
                return false;
            const std::size_t frames = sz / frameBytes;
            const auto want = (std::size_t) (seconds * rate);
            if (want == 0 || frames < want) return false;
            const auto start = (std::size_t) (startFrac * (double) (frames - want));
            if (!in.seekg ((std::streamoff) (start * frameBytes), std::ios::cur)) return false;
            const std::size_t rawBytes = want * frameBytes;
            if (rawBytes > kMaxDataBytes) return false;
            std::vector<uint8_t> raw (rawBytes);
            if (!in.read (reinterpret_cast<char*> (raw.data()), (std::streamsize) raw.size())) return false;
            auto sample = [&] (const uint8_t* s) -> float
            {
                if (fmtTag == 3 && bits == 32)
                {
                    float v;
                    std::memcpy (&v, s, 4);
                    return v;
                }
                if (fmtTag == 1 && bits == 16)
                {
                    int16_t v;
                    std::memcpy (&v, s, 2);
                    return (float) v / 32768.0f;
                }
                if (fmtTag == 1 && bits == 24)
                    return (float) ((int32_t) s[0] | ((int32_t) s[1] << 8) | ((int32_t) (int8_t) s[2] << 16)) /
                           8388608.0f;
                if (fmtTag == 1 && bits == 32)
                {
                    int32_t v;
                    std::memcpy (&v, s, 4);
                    return (float) v / 2147483648.0f;
                }
                return 0.0f;
            };
            out.sr = rate;
            out.l.resize (want);
            out.r.resize (want);
            for (std::size_t i = 0; i < want; ++i)
            {
                out.l[i] = sample (raw.data() + i * frameBytes);
                out.r[i] = channels > 1 ? sample (raw.data() + i * frameBytes + bps) : out.l[i];
            }
            return true;
        }
        else
        {
            if (!in.seekg ((std::streamoff) ((std::uint64_t) sz + (sz & 1u)), std::ios::cur)) return false;
        }
    }
    return false;
}

struct Rng
{
    uint32_t s;
    double uni()
    {
        s = s * 1664525u + 1013904223u;
        return (double) (s >> 8) / (double) (1u << 24);
    }
    double range (double a, double b) { return a + (b - a) * uni(); }
};

EqParams damageFor (uint32_t seed)
{
    Rng rng{ seed * 2654435761u + 12345u };
    EqParams p{};
    for (int i = 0; i < 2; ++i)
    {
        auto& b = p.bands[(std::size_t) i];
        b.active = true;
        b.shape = BandShape::Bell;
        b.freqHz = (float) std::exp2 (rng.range (std::log2 (120.0), std::log2 (8000.0)));
        b.gainDb = (float) ((rng.uni() < 0.5 ? -1.0 : 1.0) * rng.range (3.0, 8.0));
        b.q = (float) rng.range (0.7, 2.0);
    }
    auto& sh = p.bands[2];
    sh.active = true;
    sh.shape = rng.uni() < 0.5 ? BandShape::LowShelf : BandShape::HighShelf;
    sh.freqHz = sh.shape == BandShape::LowShelf ? (float) rng.range (120.0, 300.0) : (float) rng.range (4000.0, 9000.0);
    sh.gainDb = (float) rng.range (-3.0, 3.0);
    sh.q = 0.71f;
    return p;
}

void render (const EqParams& p, Clip& c)
{
    EqEngine eq;
    eq.prepare (c.sr, false);
    eq.setParams (p, true);
    for (std::size_t pos = 0; pos < c.l.size(); pos += 512)
        eq.process (c.l.data() + pos, c.r.data() + pos, std::min<std::size_t> (512, c.l.size() - pos));
}

// Level-matched RMS spectral difference over 63 Hz .. 10 kHz (bands 5..27)
double specDistance (const std::array<float, kThirdOctBands>& a, const std::array<float, kThirdOctBands>& b)
{
    double mean = 0.0;
    for (std::size_t k = 5; k <= 27; ++k)
        mean += a[k] - b[k];
    mean /= 23.0;
    double sq = 0.0;
    for (std::size_t k = 5; k <= 27; ++k)
    {
        const double d = a[k] - b[k] - mean;
        sq += d * d;
    }
    return std::sqrt (sq / 23.0);
}

struct Case
{
    std::string name;
    SourceProfile profile = SourceProfile::Bus;
    bool damaged = false;
    uint32_t seed = 0;
    std::array<float, kThirdOctBands> cleanDb{};
    SpectralProfile input{}; // spectrum Smart Learn sees
    SignalFeatures features{};
    fs::path file; // test split: re-read for the full pipeline
    double startFrac = 0.3;
};

SignalFeatures featuresOf (const Clip& c)
{
    FeatureAnalyzer fa;
    fa.prepare (c.sr);
    fa.resetLearn();
    fa.pushSamples (c.l.data(), c.r.data(), c.l.size());
    return fa.computeLearnFeatures();
}

std::vector<fs::path> listSongs (const fs::path& splitDir, int maxSongs = 10000)
{
    std::vector<fs::path> songs;
    if (!fs::exists (splitDir)) return songs;
    for (const auto& e : fs::directory_iterator (splitDir))
        if (e.is_directory()) songs.push_back (e.path());
    std::sort (songs.begin(), songs.end());
    if ((int) songs.size() > maxSongs) songs.resize ((std::size_t) maxSongs);
    return songs;
}

std::vector<Case> buildCasesFromSongs (const std::vector<fs::path>& songs, int damagesPerStem)
{
    static const std::array<std::pair<const char*, SourceProfile>, 4> stems{ std::pair{ "vocals.wav",
                                                                                        SourceProfile::Vocal },
                                                                             { "drums.wav", SourceProfile::Drums },
                                                                             { "bass.wav", SourceProfile::Bass },
                                                                             { "other.wav", SourceProfile::Bus } };

    std::vector<Case> cases;
    std::mutex lock;
    std::atomic<std::size_t> next{ 0 };
    auto worker = [&]
    {
        for (std::size_t i; (i = next.fetch_add (1)) < songs.size();)
            for (const auto& [file, profile] : stems)
            {
                Clip clean;
                if (!readWavSegment (songs[i] / file, 0.3, kClipSec, clean)) continue;
                const auto cleanSpec = analyzeSpectrum (clean.l.data(), clean.r.data(), clean.l.size(), clean.sr);
                if (!cleanSpec.valid || cleanSpec.broadbandMeanDb < -55.0f) continue; // mostly silent excerpt
                for (int d = 0; d <= damagesPerStem; ++d)
                {
                    Case c;
                    c.name = songs[i].filename().string() + "/" + file;
                    c.profile = profile;
                    c.damaged = d > 0;
                    c.seed = (uint32_t) (i * 97 + (std::size_t) d * 13 + (std::size_t) profile);
                    c.cleanDb = cleanSpec.bandAbsDb;
                    c.file = songs[i] / file;
                    Clip x = clean;
                    if (c.damaged) render (damageFor (c.seed), x);
                    c.input = c.damaged ? analyzeSpectrum (x.l.data(), x.r.data(), x.l.size(), x.sr) : cleanSpec;
                    c.features = featuresOf (x);
                    const std::lock_guard<std::mutex> g (lock);
                    cases.push_back (std::move (c));
                }
            }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < std::max (2u, std::thread::hardware_concurrency()); ++t)
        pool.emplace_back (worker);
    for (auto& t : pool)
        t.join();
    std::sort (cases.begin(), cases.end(),
               [] (const Case& a, const Case& b) { return std::tie (a.name, a.seed) < std::tie (b.name, b.seed); });
    return cases;
}

std::vector<Case> buildCases (const fs::path& splitDir, int maxSongs, int damagesPerStem)
{
    return buildCasesFromSongs (listSongs (splitDir, maxSongs), damagesPerStem);
}

struct Score
{
    double damagedBefore = 0.0, damagedAfter = 0.0, cleanAfter = 0.0;
    int damaged = 0, clean = 0;
    double improvement() const { return (damagedBefore - damagedAfter) / std::max (1, damaged); }
    double harm() const { return cleanAfter / std::max (1, clean); }
    double objective() const { return improvement() - harm(); }
};

// Fast estimate: corrected spectrum = input band levels + the predicted EQ's response at each band centre
Score scoreFast (const std::vector<Case>& cases)
{
    Score s;
    for (const auto& c : cases)
    {
        const auto pred = AiEngine::predictSmartLearn (c.features, c.input, c.profile);
        const auto bands = AiEngine::applyIntensity (pred, 1.0f);
        std::array<float, kThirdOctBands> corrected = c.input.bandAbsDb;
        for (std::size_t k = 0; k < kThirdOctBands; ++k)
            for (const auto& b : bands)
                corrected[k] += EqEngine::bandResponseDb (b, 0.45f * b.dynRangeDb, 1.0f, false, kThirdOctHz[k], 44100.0,
                                                          PhaseMode::ZeroLatency);
        const double after = specDistance (corrected, c.cleanDb);
        if (c.damaged)
        {
            s.damagedBefore += specDistance (c.input.bandAbsDb, c.cleanDb);
            s.damagedAfter += after;
            ++s.damaged;
        }
        else
        {
            s.cleanAfter += after;
            ++s.clean;
        }
    }
    return s;
}

// Full pipeline: re-render the damaged audio, Smart Learn + refineOnAudio, render the correction, re-analyse
Score scoreFull (const std::vector<Case>& cases)
{
    Score total;
    std::mutex lock;
    std::atomic<std::size_t> next{ 0 };
    auto worker = [&]
    {
        for (std::size_t i; (i = next.fetch_add (1)) < cases.size();)
        {
            const auto& c = cases[i];
            Clip x;
            if (!readWavSegment (c.file, c.startFrac, kClipSec, x)) continue;
            if (c.damaged) render (damageFor (c.seed), x);
            auto pred = AiEngine::predictSmartLearn (c.features, c.input, c.profile);
            AiEngine::refineOnAudio (pred, 1.0f, x.l.data(), x.r.data(), x.l.size(), x.sr);
            EqParams fix{};
            fix.bands = AiEngine::applyIntensity (pred, 1.0f);
            render (fix, x);
            const auto out = analyzeSpectrum (x.l.data(), x.r.data(), x.l.size(), x.sr);
            const double after = specDistance (out.bandAbsDb, c.cleanDb);
            const std::lock_guard<std::mutex> g (lock);
            if (c.damaged)
            {
                total.damagedBefore += specDistance (c.input.bandAbsDb, c.cleanDb);
                total.damagedAfter += after;
                ++total.damaged;
            }
            else
            {
                total.cleanAfter += after;
                ++total.clean;
            }
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < std::max (2u, std::thread::hardware_concurrency()); ++t)
        pool.emplace_back (worker);
    for (auto& t : pool)
        t.join();
    return total;
}

void print (const char* label, const Score& s)
{
    std::printf ("  %-28s damaged %.2f -> %.2f dB (undid %.2f dB, %d clips) | clean clips moved %.2f dB (%d clips) | "
                 "objective %+.3f\n",
                 label, s.damagedBefore / std::max (1, s.damaged), s.damagedAfter / std::max (1, s.damaged),
                 s.improvement(), s.damaged, s.harm(), s.clean, s.objective());
}

void printTuning (const LearnTuning& t)
{
    std::printf ("  margin %.2f, cut %.2f, boost %.2f, maxCut %.1f, maxBoost %.1f, macroBands %d, resonance %.1f dB, "
                 "minBand %.2f, curveScale %.2f, deadzone %.2f\n",
                 t.corridorMarginDb, t.cutFactor, t.boostFactor, t.maxCutDb, t.maxBoostDb, t.macroBands,
                 t.resonanceMinProminenceDb, t.minBandGainDb, t.curveScale, t.curveDeadzoneDb);
}

struct Excerpt
{
    std::array<float, kThirdOctBands> cleanDb{};
    int group = 3;
};

std::vector<Excerpt> extractExcerpts (const std::vector<fs::path>& songs)
{
    static const std::array<std::pair<const char*, int>, 5> stems{
        std::pair{ "vocals.wav", 0 }, std::pair{ "drums.wav", 1 }, std::pair{ "bass.wav", 2 },
        std::pair{ "other.wav", 3 }, std::pair{ "mixture.wav", 3 }
    };
    static constexpr double starts[6]{ 0.10, 0.25, 0.40, 0.55, 0.70, 0.85 };

    std::vector<Excerpt> out;
    std::mutex lock;
    std::atomic<std::size_t> next{ 0 };
    auto worker = [&]
    {
        for (std::size_t i; (i = next.fetch_add (1)) < songs.size();)
            for (const auto& [file, group] : stems)
                for (double st : starts)
                {
                    Clip clip;
                    if (!readWavSegment (songs[i] / file, st, kClipSec, clip)) continue;
                    const auto spec = analyzeSpectrum (clip.l.data(), clip.r.data(), clip.l.size(), clip.sr);
                    if (!spec.valid || spec.broadbandMeanDb < -55.0f) continue;
                    const std::lock_guard<std::mutex> g (lock);
                    out.push_back ({ spec.bandAbsDb, group });
                }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < std::max (2u, std::thread::hardware_concurrency()); ++t)
        pool.emplace_back (worker);
    for (auto& t : pool)
        t.join();
    return out;
}

std::array<float, kThirdOctBands> applyEqSpectral (const std::array<float, kThirdOctBands>& cleanDb, const EqParams& eq)
{
    static const std::array<std::array<double, 3>, kThirdOctBands> subHz = []
    {
        std::array<std::array<double, 3>, kThirdOctBands> s{};
        const double fStep = std::exp2 (1.0 / 12.0);
        for (std::size_t b = 0; b < kThirdOctBands; ++b)
        {
            const double fc = kThirdOctHz[b];
            s[b] = { std::min (20000.0, fc / fStep), std::min (20000.0, fc), std::min (20000.0, fc * fStep) };
        }
        return s;
    }();
    static const std::array<float, kMaxBands> zeroDyn{};

    auto res = cleanDb;
    for (std::size_t b = 2; b <= 29; ++b)
    {
        double pwr = 0.0;
        for (int k = 0; k < 3; ++k)
        {
            const double db = EqEngine::totalResponseDb (eq, zeroDyn, subHz[b][(std::size_t) k], 44100.0);
            pwr += std::pow (10.0, 0.1 * db);
        }
        res[b] += (float) (10.0 * std::log10 (std::max (1.0e-12, pwr / 3.0)));
    }
    return res;
}

struct Grad
{
    std::array<float, curve::kH1 * curve::kIn> w1{};
    std::array<float, curve::kH1> b1{};
    std::array<float, curve::kH2 * curve::kH1> w2{};
    std::array<float, curve::kH2> b2{};
    std::array<float, curve::kOut * curve::kH2> w3{};
    std::array<float, curve::kOut> b3{};
    void zero()
    {
        w1.fill (0.0f);
        b1.fill (0.0f);
        w2.fill (0.0f);
        b2.fill (0.0f);
        w3.fill (0.0f);
        b3.fill (0.0f);
    }
};

struct AdamW
{
    Grad m{}, v{};
    int stepCount = 0;
};

void stepAdamW (curve::Weights& w, AdamW& opt, const Grad& g, float lr, float wd)
{
    ++opt.stepCount;
    const float b1 = 0.9f, b2 = 0.999f, eps = 1.0e-8f;
    const float corr1 = 1.0f / (1.0f - std::pow (b1, (float) opt.stepCount));
    const float corr2 = 1.0f / (1.0f - std::pow (b2, (float) opt.stepCount));

    auto normSq = [] (const auto& arr)
    {
        double s = 0.0;
        for (float x : arr)
            s += (double) x * (double) x;
        return s;
    };
    const double totalSq =
        normSq (g.w1) + normSq (g.b1) + normSq (g.w2) + normSq (g.b2) + normSq (g.w3) + normSq (g.b3);
    const double norm = std::sqrt (totalSq);
    const float clip = norm > 5.0 ? (float) (5.0 / norm) : 1.0f;

    auto upd = [&] (auto& param, auto& m, auto& v, const auto& grad, float decay)
    {
        for (std::size_t i = 0; i < param.size(); ++i)
        {
            const float gi = grad[i] * clip;
            m[i] = b1 * m[i] + (1.0f - b1) * gi;
            v[i] = b2 * v[i] + (1.0f - b2) * gi * gi;
            const float mh = m[i] * corr1;
            const float vh = v[i] * corr2;
            param[i] *= (1.0f - lr * decay);
            param[i] -= lr * mh / (std::sqrt (vh) + eps);
        }
    };
    upd (w.w1, opt.m.w1, opt.v.w1, g.w1, wd);
    upd (w.b1, opt.m.b1, opt.v.b1, g.b1, 0.0f);
    upd (w.w2, opt.m.w2, opt.v.w2, g.w2, wd);
    upd (w.b2, opt.m.b2, opt.v.b2, g.b2, 0.0f);
    upd (w.w3, opt.m.w3, opt.v.w3, g.w3, wd);
    upd (w.b3, opt.m.b3, opt.v.b3, g.b3, 0.0f);
}

bool writeCurveWeightsHeader (const fs::path& outPath, const curve::Weights& w, std::size_t numExcerpts)
{
    std::ofstream out (outPath);
    if (!out) return false;
    out << "// Auto-generated by tools/learn_eval.cpp --train-curve on " << numExcerpts
        << " real MUSDB18-HQ train excerpts — do not edit by hand.\n"
        << "#pragma once\n\n"
        << "#include \"CurveModel.h\"\n\n"
        << "namespace justeq::curve\n{\n"
        << "inline constexpr Weights kTrainedWeights {\n"
        << "    true,\n";

    auto writeArr = [&] (const auto& arr, const char* suffix)
    {
        out << "    {{\n        ";
        for (std::size_t i = 0; i < arr.size(); ++i)
        {
            char buf[32];
            std::snprintf (buf, sizeof (buf), "%.6ff", arr[i]);
            out << buf;
            if (i + 1 < arr.size()) out << ((i + 1) % 8 == 0 ? ",\n        " : ", ");
        }
        out << "\n    }}" << suffix << "\n";
    };
    writeArr (w.w1, ",");
    writeArr (w.b1, ",");
    writeArr (w.w2, ",");
    writeArr (w.b2, ",");
    writeArr (w.w3, ",");
    writeArr (w.b3, "");
    out << "};\n} // namespace justeq::curve\n";
    return (bool) out;
}

int runTrainCurve (const fs::path& root, const fs::path& outHeader, int maxSongs, const LearnTuning& baseTuning)
{
    auto trainSplitSongs = listSongs (root / "train", maxSongs);
    if (trainSplitSongs.size() < 4)
    {
        std::fprintf (stderr, "Not enough songs in %s\n", (root / "train").string().c_str());
        return 1;
    }
    const std::size_t nTrain = std::max<std::size_t> (1, (trainSplitSongs.size() * 85) / 100);
    std::vector<fs::path> trainSongs (trainSplitSongs.begin(), trainSplitSongs.begin() + (std::ptrdiff_t) nTrain);
    std::vector<fs::path> valSongs (trainSplitSongs.begin() + (std::ptrdiff_t) nTrain, trainSplitSongs.end());

    std::printf ("Extracting clean spectra from %zu train songs (holding out %zu val songs)...\n", trainSongs.size(),
                 valSongs.size());
    const auto trainExcerpts = extractExcerpts (trainSongs);
    const auto valCases = buildCasesFromSongs (valSongs, 2);
    std::printf ("  %zu train excerpts | %zu val cases\n", trainExcerpts.size(), valCases.size());
    if (trainExcerpts.empty() || valCases.empty()) return 1;

    Rng rng{ 20261129u };
    curve::Weights w{};
    w.valid = true;
    auto initMat = [&] (auto& mat, int fanIn, int fanOut)
    {
        const double limit = std::sqrt (6.0 / (double) (fanIn + fanOut));
        for (float& v : mat)
            v = (float) rng.range (-limit, limit);
    };
    initMat (w.w1, curve::kIn, curve::kH1);
    initMat (w.w2, curve::kH1, curve::kH2);
    initMat (w.w3, curve::kH2, curve::kOut);

    AdamW opt{};
    Grad grad{};
    curve::Weights bestWeights = w;
    double bestValObj = -1.0e9;

    constexpr int kSteps = 12000;
    constexpr int kBatch = 64;
    AiEngine::tuning() = baseTuning;

    auto dSilu = [] (float z) noexcept
    {
        const float cz = std::clamp (z, -20.0f, 20.0f);
        const float s = 1.0f / (1.0f + std::exp (-cz));
        return s * (1.0f + cz * (1.0f - s));
    };

    for (int step = 1; step <= kSteps; ++step)
    {
        const double t = (double) (step - 1) / (double) (kSteps - 1);
        const float lr = (float) (1.0e-4 + 0.5 * (3.0e-3 - 1.0e-4) * (1.0 + std::cos (std::numbers::pi * t)));

        grad.zero();
        double batchLoss = 0.0;

        for (int bi = 0; bi < kBatch; ++bi)
        {
            const auto& ex =
                trainExcerpts[(std::size_t) (rng.uni() * (double) trainExcerpts.size()) % trainExcerpts.size()];
            const bool isClean = rng.uni() < 0.25;
            const int group = rng.uni() < 0.20 ? -1 : ex.group;

            std::array<float, kThirdOctBands> damagedDb = ex.cleanDb;
            std::array<float, curve::kOut> target{};
            if (!isClean)
            {
                EqParams eq{};
                const int nBells = 1 + (int) (rng.uni() * 3.0) % 3;
                for (int i = 0; i < nBells; ++i)
                {
                    auto& b = eq.bands[(std::size_t) i];
                    b.active = true;
                    b.shape = BandShape::Bell;
                    b.freqHz = (float) std::exp2 (rng.range (std::log2 (65.0), std::log2 (10000.0)));
                    b.gainDb = (float) ((rng.uni() < 0.5 ? -1.0 : 1.0) * rng.range (2.0, 9.0));
                    b.q = (float) rng.range (0.55, 2.8);
                }
                if (rng.uni() < 0.65)
                {
                    auto& sh = eq.bands[(std::size_t) nBells];
                    sh.active = true;
                    sh.shape = rng.uni() < 0.5 ? BandShape::LowShelf : BandShape::HighShelf;
                    sh.freqHz = sh.shape == BandShape::LowShelf ? (float) rng.range (80.0, 320.0)
                                                                : (float) rng.range (3000.0, 10000.0);
                    sh.gainDb = (float) rng.range (-4.5, 4.5);
                    sh.q = 0.71f;
                }
                damagedDb = applyEqSpectral (ex.cleanDb, eq);

                double meanCoreDiff = 0.0;
                for (int o = 1; o <= 23; ++o)
                    meanCoreDiff += (double) (ex.cleanDb[(std::size_t) (curve::kFirstOut + o)] -
                                              damagedDb[(std::size_t) (curve::kFirstOut + o)]);
                meanCoreDiff /= 23.0;
                for (int o = 0; o < curve::kOut; ++o)
                    target[(std::size_t) o] = (ex.cleanDb[(std::size_t) (curve::kFirstOut + o)] -
                                               damagedDb[(std::size_t) (curve::kFirstOut + o)]) -
                                              (float) meanCoreDiff;
            }

            const auto x = curve::inputs (damagedDb, group);
            curve::Activations act{};
            const auto y = curve::forward (w, x, &act);

            std::array<float, curve::kOut> rawDb{};
            double meanCorePred = 0.0;
            for (int o = 0; o < curve::kOut; ++o)
            {
                rawDb[(std::size_t) o] = y[(std::size_t) o] * curve::kOutScale;
                if (o >= 1 && o <= 23) meanCorePred += rawDb[(std::size_t) o];
            }
            meanCorePred /= 23.0;

            float cleanCoreMean = 0.0f;
            for (std::size_t b = 5; b <= 27; ++b)
                cleanCoreMean += ex.cleanDb[b];
            cleanCoreMean /= 23.0f;

            std::array<float, curve::kOut> pred{}, gPred{};
            for (int o = 0; o < curve::kOut; ++o)
                pred[(std::size_t) o] = rawDb[(std::size_t) o] - (float) meanCorePred;

            const float wSample = isClean ? 1.4f : 1.0f;
            for (int o = 0; o < curve::kOut; ++o)
            {
                const std::size_t b = (std::size_t) (curve::kFirstOut + o);
                const float bandW =
                    ((b >= 5 && b <= 27) ? 1.0f : 0.4f) * (ex.cleanDb[b] < cleanCoreMean - 28.0f ? 0.15f : 1.0f);
                const float diff = pred[(std::size_t) o] - target[(std::size_t) o];
                const float weight = (wSample / (float) curve::kOut) * bandW;
                batchLoss += (double) (weight * diff * diff);
                gPred[(std::size_t) o] += 2.0f * weight * diff;
            }

            const float smoothW = 0.04f * wSample / (float) curve::kOut;
            for (int o = 0; o + 1 < curve::kOut; ++o)
            {
                const float d = pred[(std::size_t) (o + 1)] - pred[(std::size_t) o];
                batchLoss += (double) (smoothW * d * d);
                const float ds = 2.0f * smoothW * d;
                gPred[(std::size_t) (o + 1)] += ds;
                gPred[(std::size_t) o] -= ds;
            }

            double gCoreSum = 0.0;
            for (int o = 0; o < curve::kOut; ++o)
                gCoreSum += gPred[(std::size_t) o];

            batchLoss += 0.25 * meanCorePred * meanCorePred;
            const float anchorGrad = 0.5f * (float) meanCorePred / 23.0f;
            const float invCore = (float) (gCoreSum / 23.0);

            std::array<float, curve::kOut> gY{};
            for (int o = 0; o < curve::kOut; ++o)
            {
                float gRaw = gPred[(std::size_t) o];
                if (o >= 1 && o <= 23) gRaw += anchorGrad - invCore;
                gY[(std::size_t) o] = gRaw * curve::kOutScale;
            }

            // Backprop (SiLU hidden layers)
            std::array<float, curve::kH2> gh2{};
            for (int o = 0; o < curve::kOut; ++o)
            {
                const float gy = gY[(std::size_t) o];
                grad.b3[(std::size_t) o] += gy;
                const std::size_t row = (std::size_t) o * curve::kH2;
                for (int j = 0; j < curve::kH2; ++j)
                {
                    grad.w3[row + (std::size_t) j] += gy * act.h2[(std::size_t) j];
                    gh2[(std::size_t) j] += w.w3[row + (std::size_t) j] * gy;
                }
            }

            std::array<float, curve::kH1> gh1{};
            for (int j = 0; j < curve::kH2; ++j)
            {
                const float dz = gh2[(std::size_t) j] * dSilu (act.z2[(std::size_t) j]);
                grad.b2[(std::size_t) j] += dz;
                const std::size_t row = (std::size_t) j * curve::kH1;
                for (int i = 0; i < curve::kH1; ++i)
                {
                    grad.w2[row + (std::size_t) i] += dz * act.h1[(std::size_t) i];
                    gh1[(std::size_t) i] += w.w2[row + (std::size_t) i] * dz;
                }
            }

            for (int j = 0; j < curve::kH1; ++j)
            {
                const float dz = gh1[(std::size_t) j] * dSilu (act.z1[(std::size_t) j]);
                grad.b1[(std::size_t) j] += dz;
                const std::size_t row = (std::size_t) j * curve::kIn;
                for (int i = 0; i < curve::kIn; ++i)
                    grad.w1[row + (std::size_t) i] += dz * x[(std::size_t) i];
            }
        }

        const float invB = 1.0f / (float) kBatch;
        for (float& v : grad.w1)
            v *= invB;
        for (float& v : grad.b1)
            v *= invB;
        for (float& v : grad.w2)
            v *= invB;
        for (float& v : grad.b2)
            v *= invB;
        for (float& v : grad.w3)
            v *= invB;
        for (float& v : grad.b3)
            v *= invB;

        stepAdamW (w, opt, grad, lr, 5.0e-4f);

        if (step % 500 == 0 || step == kSteps)
        {
            curve::setOverride (&w);
            LearnTuning evalT = baseTuning;
            evalT.curveDeadzoneDb = 0.5f;
            evalT.minBandGainDb = 1.0f;
            AiEngine::tuning() = evalT;
            const auto vs = scoreFast (valCases);
            const double obj = vs.objective();
            if (obj > bestValObj)
            {
                bestValObj = obj;
                bestWeights = w;
            }
            std::printf ("  step %5d/%d  loss %.4f  val undid %+.2f dB  clean %.2f dB  obj %+.3f%s\n", step, kSteps,
                         batchLoss / (double) kBatch, vs.improvement(), vs.harm(), obj,
                         obj >= bestValObj - 1.0e-6 ? " *" : "");
        }
    }

    // Sweep LearnTuning on held-out valCases only (no test leakage)
    curve::setOverride (&bestWeights);
    LearnTuning bestT = baseTuning, uncondT = baseTuning;
    double bestSweepObj = -1.0e9, uncondObj = -1.0e9;
    Score bestSweepScore{}, uncondScore{};
    for (float sc : { 0.9f, 1.05f, 1.2f, 1.35f, 1.5f })
        for (float dz : { 0.0f, 0.35f, 0.65f, 0.95f, 1.25f })
            for (float mb : { 0.8f, 1.05f, 1.3f, 1.6f })
                for (int bands : { 3, 4 })
                {
                    LearnTuning t = baseTuning;
                    t.curveScale = sc;
                    t.curveDeadzoneDb = dz;
                    t.minBandGainDb = mb;
                    t.macroBands = bands;
                    t.maxCutDb = 7.0f;
                    t.maxBoostDb = 6.0f;
                    AiEngine::tuning() = t;
                    const auto s = scoreFast (valCases);
                    if (s.objective() > uncondObj)
                    {
                        uncondObj = s.objective();
                        uncondScore = s;
                        uncondT = t;
                    }
                    if (s.improvement() >= 0.18 && s.objective() > bestSweepObj)
                    {
                        bestSweepObj = s.objective();
                        bestSweepScore = s;
                        bestT = t;
                    }
                }
    if (bestSweepObj < -1.0e8)
    {
        bestT = uncondT;
        bestSweepScore = uncondScore;
    }

    std::printf ("\nValidation sweep best (val only):\n");
    print ("val best", bestSweepScore);
    printTuning (bestT);

    if (!outHeader.empty())
    {
        if (writeCurveWeightsHeader (outHeader, bestWeights, trainExcerpts.size()))
            std::printf ("Wrote %s\n", outHeader.string().c_str());
        else
            std::fprintf (stderr, "Failed to write %s\n", outHeader.string().c_str());
    }

    std::printf ("\nLoading held-out test split...\n");
    const auto test = buildCases (root / "test", maxSongs, 2);
    std::printf ("  %zu cases\n", test.size());
    std::printf ("Held-out test split, full pipeline:\n");
    curve::Weights empty{};
    curve::setOverride (&empty);
    AiEngine::tuning() = baseTuning;
    print ("corridor fallback", scoreFull (test));

    curve::setOverride (&bestWeights);
    AiEngine::tuning() = bestT;
    print ("trained CurveModel", scoreFull (test));

    curve::setOverride (nullptr);
    return 0;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf (stderr,
                      "usage: justeq_learn_eval <musdb18hq_root> [--tune] [--train-curve <out_header>] [--songs N]\n");
        return 2;
    }
    const fs::path root = argv[1];
    bool tune = false;
    fs::path trainCurveOut;
    int songs = 1000;
    for (int i = 2; i < argc; ++i)
    {
        if (std::strcmp (argv[i], "--tune") == 0)
            tune = true;
        else if (std::strcmp (argv[i], "--train-curve") == 0 && i + 1 < argc)
            trainCurveOut = argv[++i];
        else if (std::strcmp (argv[i], "--songs") == 0 && i + 1 < argc)
            songs = std::atoi (argv[++i]);
    }

    const LearnTuning defaults = AiEngine::tuning();
    if (!trainCurveOut.empty()) return runTrainCurve (root, trainCurveOut, songs, defaults);
    std::printf ("Loading test split...\n");
    const auto test = buildCases (root / "test", songs, 2);
    std::printf ("  %zu cases\n", test.size());

    if (!tune)
    {
        print ("current (full pipeline)", scoreFull (test));
        return 0;
    }

    std::printf ("Loading train split...\n");
    const auto train = buildCases (root / "train", songs, 2);
    std::printf ("  %zu cases\n", train.size());

    AiEngine::tuning() = defaults;
    const Score base = scoreFast (train);
    print ("train, current (estimate)", base);

    // Coordinate search: sweep one knob at a time around the best so far, three passes
    LearnTuning best = defaults;
    double bestObj = base.objective();
    struct Knob
    {
        float LearnTuning::* f;
        std::vector<float> values;
    };
    const std::vector<Knob> knobs{
        { &LearnTuning::corridorMarginDb, { 0.0f, 0.4f, 0.8f, 1.5f, 2.5f } },
        { &LearnTuning::cutFactor, { 0.35f, 0.5f, 0.65f, 0.8f, 0.95f } },
        { &LearnTuning::boostFactor, { 0.2f, 0.35f, 0.5f, 0.7f, 0.9f } },
        { &LearnTuning::maxCutDb, { 3.0f, 4.0f, 5.0f, 7.0f, 9.0f } },
        { &LearnTuning::maxBoostDb, { 2.0f, 3.0f, 4.0f, 6.0f, 8.0f } },
        { &LearnTuning::resonanceMinProminenceDb, { 6.0f, 7.5f, 9.0f, 11.0f } },
    };
    for (int pass = 0; pass < 3; ++pass)
    {
        for (const auto& k : knobs)
            for (float v : k.values)
            {
                LearnTuning t = best;
                t.*(k.f) = v;
                AiEngine::tuning() = t;
                const double obj = scoreFast (train).objective();
                if (obj > bestObj + 1.0e-4)
                {
                    bestObj = obj;
                    best = t;
                }
            }
        for (int mb : { 2, 3, 4 })
        {
            LearnTuning t = best;
            t.macroBands = mb;
            AiEngine::tuning() = t;
            const double obj = scoreFast (train).objective();
            if (obj > bestObj + 1.0e-4)
            {
                bestObj = obj;
                best = t;
            }
        }
        std::printf ("  pass %d objective %+.3f\n", pass + 1, bestObj);
    }
    AiEngine::tuning() = best;
    print ("train, tuned (estimate)", scoreFast (train));
    std::printf ("Tuned settings:\n");
    printTuning (best);

    std::printf ("Held-out test split, full pipeline:\n");
    AiEngine::tuning() = defaults;
    print ("current defaults", scoreFull (test));
    AiEngine::tuning() = best;
    print ("tuned", scoreFull (test));
    return 0;
}
