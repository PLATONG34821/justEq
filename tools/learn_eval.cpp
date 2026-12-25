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

#include "WavReader.h"

#include <CLI/CLI.hpp>
#include <Eigen/Core>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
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
    return tools::readWavFile (path, out.sr, out.l, out.r, { .seconds = seconds, .startFraction = startFrac });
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

constexpr std::array<const char*, curve::kGroups> kGroupFolders{
    "vocal", "drums", "bass", "other", "acoustic-guitar", "electric-guitar", "piano-keys", "organ", "saxophone",
    "acoustic-piano"
};

constexpr std::array kRequiredPairedGroups{ 0, 1, 2, 4, 5 };
constexpr std::array kPairedGroups{ 0, 1, 2, 4, 5, 6, 7, 8, 9 };

struct PairedExcerpt
{
    SpectralProfile before;
    SpectralProfile after;
    int group;
    std::string song;
};

std::vector<PairedExcerpt> loadPairs (const fs::path& split, std::set<fs::path>& seenSongs, int focusGroup)
{
    std::vector<PairedExcerpt> out;
    std::array<int, curve::kGroups> counts{};
    for (const auto& song : listSongs (split))
    {
        if (!seenSongs.insert (song.filename()).second)
            throw std::runtime_error ("Song appears in multiple splits: " + song.filename().string());

        for (int group : kPairedGroups)
        {
            if (focusGroup >= 0 && group != focusGroup) continue;
            for (const auto& pair : listSongs (song / kGroupFolders[(std::size_t) group]))
            {
                Clip before, after;
                if (!readWavSegment (pair / "before.wav", 0.0, 0.0, before) ||
                    !readWavSegment (pair / "after.wav", 0.0, 0.0, after) ||
                    before.sr != after.sr || before.l.size() != after.l.size())
                    throw std::runtime_error ("Expected aligned before.wav and after.wav: " + pair.string());

                const auto segmentSize = (std::size_t) (kClipSec * before.sr);
                for (std::size_t pos = 0; pos < before.l.size(); pos += segmentSize)
                {
                    const auto size = std::min (segmentSize, before.l.size() - pos);
                    if (size < (std::size_t) before.sr) break;
                    const auto x = analyzeSpectrum (before.l.data() + pos, before.r.data() + pos, size, before.sr);
                    const auto y = analyzeSpectrum (after.l.data() + pos, after.r.data() + pos, size, after.sr);
                    if (!x.valid || !y.valid || std::min (x.broadbandMeanDb, y.broadbandMeanDb) < -55.0f)
                        continue;
                    out.push_back ({ x, y, group, song.filename().string() });
                    ++counts[(std::size_t) group];
                }
            }
        }
    }

    const auto requireGroup = [&] (int group)
    {
        if (counts[(std::size_t) group] == 0)
            throw std::runtime_error ("No audible EQ pairs for " + std::string (kGroupFolders[(std::size_t) group]) +
                                      " in " + split.string());
    };
    if (focusGroup >= 0)
        requireGroup (focusGroup);
    else
        for (int group : kRequiredPairedGroups)
            requireGroup (group);
    return out;
}

struct PairScore
{
    double before = 0.0, after = 0.0;
    int count = 0;
};

double scorePairs (const std::vector<PairedExcerpt>& pairs, const curve::Weights& weights, bool report = false)
{
    curve::setOverride (&weights);
    std::map<std::string_view, std::array<PairScore, curve::kGroups>> bySong;
    for (const auto& pair : pairs)
    {
        auto corrected = pair.before.bandAbsDb;
        const auto correction = curve::predictCorrection (pair.before, pair.group);
        for (std::size_t band = 0; band < corrected.size(); ++band)
            corrected[band] += correction[band];
        auto& score = bySong[pair.song][(std::size_t) pair.group];
        score.before += specDistance (pair.before.bandAbsDb, pair.after.bandAbsDb);
        score.after += specDistance (corrected, pair.after.bandAbsDb);
        ++score.count;
    }
    curve::setOverride (nullptr);

    std::array<PairScore, curve::kGroups> groupTotals{};
    std::array<int, curve::kGroups> songsPerGroup{};
    for (const auto& [song, scores] : bySong)
    {
        double songBefore = 0.0, songAfter = 0.0;
        int groups = 0;
        for (int group : kPairedGroups)
        {
            const auto index = (std::size_t) group;
            const auto& score = scores[index];
            if (score.count == 0) continue;
            auto& total = groupTotals[index];
            const double before = score.before / score.count, after = score.after / score.count;
            total.before += before;
            total.after += after;
            total.count += score.count;
            ++songsPerGroup[index];
            songBefore += before;
            songAfter += after;
            ++groups;
        }
        if (report)
            std::printf ("  Song %.*s: %.3f -> %.3f dB mean error (%d groups)\n", (int) song.size(), song.data(),
                         songBefore / groups, songAfter / groups, groups);
    }

    double total = 0.0;
    int measuredGroups = 0;
    for (int group : kPairedGroups)
    {
        const auto index = (std::size_t) group;
        if (songsPerGroup[index] == 0) continue;
        const auto& score = groupTotals[index];
        const double distance = score.after / songsPerGroup[index];
        total += distance;
        ++measuredGroups;
        if (report)
            std::printf ("  %-16s %.3f -> %.3f dB spectral error (%d excerpts)\n", kGroupFolders[index],
                         score.before / songsPerGroup[index], distance, score.count);
    }
    return total / measuredGroups;
}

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
};

struct AdamW
{
    Grad m{}, v{};
    int stepCount = 0;
};

void stepAdamW (curve::Weights& w, AdamW& opt, const Grad& g, float lr, float wd, bool adaptGroupsAndOutput,
                bool adaptSingleGroup)
{
    ++opt.stepCount;
    const float b1 = 0.9f, b2 = 0.999f, eps = 1.0e-8f;
    const float corr1 = 1.0f / (1.0f - std::pow (b1, (float) opt.stepCount));
    const float corr2 = 1.0f / (1.0f - std::pow (b2, (float) opt.stepCount));

    auto normSq = [] (const auto& arr)
    { return Eigen::Map<const Eigen::ArrayXf> (arr.data(), (Eigen::Index) arr.size()).cast<double>().square().sum(); };
    const double totalSq =
        normSq (g.w1) + normSq (g.b1) + normSq (g.w2) + normSq (g.b2) + normSq (g.w3) + normSq (g.b3);
    const double norm = std::sqrt (totalSq);
    const float clip = norm > 5.0 ? (float) (5.0 / norm) : 1.0f;

    auto upd = [&] (auto& param, auto& m, auto& v, const auto& grad, float decay)
    {
        const auto n = (Eigen::Index) param.size();
        Eigen::Map<Eigen::ArrayXf> p (param.data(), n);
        Eigen::Map<Eigen::ArrayXf> mv (m.data(), n);
        Eigen::Map<Eigen::ArrayXf> vv (v.data(), n);
        const Eigen::Map<const Eigen::ArrayXf> gv (grad.data(), n);
        const auto gi = gv * clip;
        mv = b1 * mv + (1.0f - b1) * gi;
        vv = b2 * vv + (1.0f - b2) * gi.square();
        p = p * (1.0f - lr * decay) - lr * (mv * corr1) / ((vv * corr2).sqrt() + eps);
    };
    const bool freezeFeatures = adaptGroupsAndOutput || adaptSingleGroup;
    upd (w.w1, opt.m.w1, opt.v.w1, g.w1, freezeFeatures ? 0.0f : wd);
    if (!freezeFeatures)
    {
        upd (w.b1, opt.m.b1, opt.v.b1, g.b1, 0.0f);
        upd (w.w2, opt.m.w2, opt.v.w2, g.w2, wd);
        upd (w.b2, opt.m.b2, opt.v.b2, g.b2, 0.0f);
    }
    if (!adaptSingleGroup)
    {
        upd (w.w3, opt.m.w3, opt.v.w3, g.w3, wd);
        upd (w.b3, opt.m.b3, opt.v.b3, g.b3, 0.0f);
    }
}

bool writeCurveWeightsHeader (const fs::path& outPath, const curve::Weights& w, std::size_t numExcerpts, bool paired)
{
    std::ofstream out (outPath);
    if (!out) return false;
    out << "// Auto-generated by tools/learn_eval.cpp --train-curve on " << numExcerpts
        << (paired ? " paired EQ train excerpts" : " MUSDB18-HQ train excerpts") << " — do not edit by hand.\n"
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

int runTrainCurve (const fs::path& root, const fs::path& outHeader, int maxSongs, const LearnTuning& baseTuning,
                   bool paired, bool adaptGroupsAndOutput, int focusGroup)
{
    std::vector<Excerpt> trainExcerpts;
    std::vector<Case> valCases;
    std::vector<PairedExcerpt> trainPairs, valPairs, testPairs;
    if (paired)
    {
        std::set<fs::path> seenSongs;
        trainPairs = loadPairs (root / "train", seenSongs, focusGroup);
        valPairs = loadPairs (root / "validation", seenSongs, focusGroup);
        testPairs = loadPairs (root / "test", seenSongs, focusGroup);
        std::printf ("%zu train | %zu validation | %zu test paired excerpts\n",
                     trainPairs.size(), valPairs.size(), testPairs.size());
    }
    else
    {
        const auto songs = listSongs (root / "train", maxSongs);
        if (songs.size() < 4)
        {
            std::fprintf (stderr, "Not enough songs in %s\n", (root / "train").string().c_str());
            return 1;
        }
        const auto split = songs.begin() + (std::ptrdiff_t) ((songs.size() * 85) / 100);
        trainExcerpts = extractExcerpts ({ songs.begin(), split });
        valCases = buildCasesFromSongs ({ split, songs.end() }, 2);
        std::printf ("  %zu train excerpts | %zu val cases\n", trainExcerpts.size(), valCases.size());
        if (trainExcerpts.empty() || valCases.empty()) return 1;
    }

    using SongExamples = std::vector<const PairedExcerpt*>;
    std::array<std::map<std::string_view, SongExamples>, curve::kGroups> trainingSongs;
    for (const auto& pair : trainPairs)
        trainingSongs[(std::size_t) pair.group][pair.song].push_back (&pair);

    std::array<std::vector<SongExamples>, curve::kGroups> trainingByGroup;
    for (std::size_t group = 0; group < trainingSongs.size(); ++group)
        for (auto& entry : trainingSongs[group])
            trainingByGroup[group].push_back (std::move (entry.second));

    std::vector<int> availableGroups;
    for (int group : kPairedGroups)
        if (!trainingByGroup[(std::size_t) group].empty())
            availableGroups.push_back (group);

    Rng rng{ 20261129u };
    curve::Weights w{};
    w.valid = true;
    auto initMat = [&] (auto& mat, int fanIn, int fanOut)
    {
        const double limit = std::sqrt (6.0 / (double) (fanIn + fanOut));
        for (float& v : mat)
            v = (float) rng.range (-limit, limit);
    };
    if (paired)
        w = curve::trained();
    else
    {
        initMat (w.w1, curve::kIn, curve::kH1);
        initMat (w.w2, curve::kH1, curve::kH2);
        initMat (w.w3, curve::kH2, curve::kOut);
    }

    AdamW opt{};
    Grad grad{};
    curve::Weights bestWeights = w;
    double bestValObj = paired ? -scorePairs (valPairs, w) : -1.0e9;

    if (paired)
        std::printf ("  shipped curve validation error %.3f dB\n", -bestValObj);

    const int steps = paired ? 2000 : 12000;
    const int validationInterval = paired ? 25 : 500;
    const double maxRate = focusGroup >= 0 ? 1.0e-3 : paired ? 1.0e-4 : 3.0e-3;
    const double minRate = paired ? 1.0e-5 : 1.0e-4;
    constexpr int kBatch = 64;
    AiEngine::tuning() = baseTuning;

    using RowMat = Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;
    Eigen::MatrixXf X (curve::kIn, kBatch), Z1 (curve::kH1, kBatch), S1 (curve::kH1, kBatch), H1 (curve::kH1, kBatch);
    Eigen::MatrixXf Z2 (curve::kH2, kBatch), S2 (curve::kH2, kBatch), H2 (curve::kH2, kBatch), Y (curve::kOut, kBatch);
    Eigen::MatrixXf GY (curve::kOut, kBatch), dZ2 (curve::kH2, kBatch), dZ1 (curve::kH1, kBatch);
    std::array<std::array<float, kThirdOctBands>, kBatch> batchCleanDb{};
    std::array<std::array<float, curve::kOut>, kBatch> batchTarget{};
    std::array<bool, kBatch> batchIsClean{};

    for (int step = 1; step <= steps; ++step)
    {
        const double t = (double) (step - 1) / (double) (steps - 1);
        const float lr = (float) (minRate + 0.5 * (maxRate - minRate) * (1.0 + std::cos (std::numbers::pi * t)));

        for (int bi = 0; bi < kBatch; ++bi)
        {
            Excerpt ex{};
            std::array<float, kThirdOctBands> damagedDb{};
            bool isClean = false;
            if (paired)
            {
                const auto groupIndex = (std::size_t) (rng.uni() * (double) availableGroups.size());
                const auto& songs = trainingByGroup[(std::size_t) availableGroups[groupIndex]];
                const auto& examples = songs[(std::size_t) (rng.uni() * (double) songs.size())];
                const auto& pair = *examples[(std::size_t) (rng.uni() * (double) examples.size())];
                ex = { pair.after.bandAbsDb, pair.group };
                isClean = rng.uni() < 0.25;
                damagedDb = isClean ? ex.cleanDb : pair.before.bandAbsDb;
            }
            else
            {
                ex = trainExcerpts[(std::size_t) (rng.uni() * (double) trainExcerpts.size())];
                isClean = rng.uni() < 0.25;
                damagedDb = ex.cleanDb;
            }

            const int group = !paired && rng.uni() < 0.20 ? -1 : ex.group;
            if (!paired && !isClean)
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
            }

            std::array<float, curve::kOut> target{};
            if (!isClean)
            {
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
            std::copy (x.begin(), x.end(), X.col (bi).data());
            batchCleanDb[(std::size_t) bi] = ex.cleanDb;
            batchTarget[(std::size_t) bi] = target;
            batchIsClean[(std::size_t) bi] = isClean;
        }

        const Eigen::Map<const RowMat> W1 (w.w1.data(), curve::kH1, curve::kIn);
        const Eigen::Map<const Eigen::VectorXf> B1 (w.b1.data(), curve::kH1);
        const Eigen::Map<const RowMat> W2 (w.w2.data(), curve::kH2, curve::kH1);
        const Eigen::Map<const Eigen::VectorXf> B2 (w.b2.data(), curve::kH2);
        const Eigen::Map<const RowMat> W3 (w.w3.data(), curve::kOut, curve::kH2);
        const Eigen::Map<const Eigen::VectorXf> B3 (w.b3.data(), curve::kOut);

        Z1.noalias() = W1 * X;
        Z1.colwise() += B1;
        S1.array() = 1.0f / (1.0f + (-Z1.array().max (-20.0f).min (20.0f)).exp());
        H1.array() = Z1.array() * S1.array();

        Z2.noalias() = W2 * H1;
        Z2.colwise() += B2;
        S2.array() = 1.0f / (1.0f + (-Z2.array().max (-20.0f).min (20.0f)).exp());
        H2.array() = Z2.array() * S2.array();

        Y.noalias() = W3 * H2;
        Y.colwise() += B3;

        double batchLoss = 0.0;
        for (int bi = 0; bi < kBatch; ++bi)
        {
            const auto& cleanDb = batchCleanDb[(std::size_t) bi];
            const auto& target = batchTarget[(std::size_t) bi];
            const bool isClean = batchIsClean[(std::size_t) bi];

            std::array<float, curve::kOut> rawDb{};
            double meanCorePred = 0.0;
            for (int o = 0; o < curve::kOut; ++o)
            {
                rawDb[(std::size_t) o] = Y (o, bi) * curve::kOutScale;
                if (o >= 1 && o <= 23) meanCorePred += rawDb[(std::size_t) o];
            }
            meanCorePred /= 23.0;

            float cleanCoreMean = 0.0f;
            for (std::size_t b = 5; b <= 27; ++b)
                cleanCoreMean += cleanDb[b];
            cleanCoreMean /= 23.0f;

            std::array<float, curve::kOut> pred{}, gPred{};
            for (int o = 0; o < curve::kOut; ++o)
                pred[(std::size_t) o] = rawDb[(std::size_t) o] - (float) meanCorePred;

            const float wSample = isClean ? 1.4f : 1.0f;
            for (int o = 0; o < curve::kOut; ++o)
            {
                const std::size_t b = (std::size_t) (curve::kFirstOut + o);
                const float bandW =
                    ((b >= 5 && b <= 27) ? 1.0f : 0.4f) * (cleanDb[b] < cleanCoreMean - 28.0f ? 0.15f : 1.0f);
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

            for (int o = 0; o < curve::kOut; ++o)
            {
                float gRaw = gPred[(std::size_t) o];
                if (o >= 1 && o <= 23) gRaw += anchorGrad - invCore;
                GY (o, bi) = gRaw * curve::kOutScale;
            }
        }

        const float invB = 1.0f / (float) kBatch;
        Eigen::Map<RowMat> gW3 (grad.w3.data(), curve::kOut, curve::kH2);
        Eigen::Map<Eigen::VectorXf> gB3 (grad.b3.data(), curve::kOut);
        Eigen::Map<RowMat> gW2 (grad.w2.data(), curve::kH2, curve::kH1);
        Eigen::Map<Eigen::VectorXf> gB2 (grad.b2.data(), curve::kH2);
        Eigen::Map<RowMat> gW1 (grad.w1.data(), curve::kH1, curve::kIn);
        Eigen::Map<Eigen::VectorXf> gB1 (grad.b1.data(), curve::kH1);

        gB3.noalias() = GY.rowwise().sum() * invB;
        gW3.noalias() = GY * H2.transpose();
        gW3 *= invB;

        dZ2.noalias() = W3.transpose() * GY;
        dZ2.array() *= S2.array() * (1.0f + Z2.array().max (-20.0f).min (20.0f) * (1.0f - S2.array()));
        gB2.noalias() = dZ2.rowwise().sum() * invB;
        gW2.noalias() = dZ2 * H1.transpose();
        gW2 *= invB;

        dZ1.noalias() = W2.transpose() * dZ2;
        dZ1.array() *= S1.array() * (1.0f + Z1.array().max (-20.0f).min (20.0f) * (1.0f - S1.array()));
        gB1.noalias() = dZ1.rowwise().sum() * invB;
        gW1.noalias() = dZ1 * X.transpose();
        gW1 *= invB;

        const bool adaptSingleGroup = focusGroup >= 0;
        if (adaptSingleGroup)
        {
            const auto column = curve::kSpecIn + focusGroup;
            gW1.leftCols (column).setZero();
            gW1.rightCols (curve::kIn - column - 1).setZero();
            gB3.setZero();
            gW3.setZero();
        }
        if (adaptGroupsAndOutput || adaptSingleGroup)
        {
            // Preserve the learned spectral features while adapting the instrument flags.
            gW1.leftCols (curve::kSpecIn).setZero();
            gB1.setZero();
            gW2.setZero();
            gB2.setZero();
        }
        stepAdamW (w, opt, grad, lr, 5.0e-4f, adaptGroupsAndOutput, adaptSingleGroup);

        if (step % validationInterval == 0 || step == steps)
        {
            if (paired)
            {
                const double error = scorePairs (valPairs, w);
                const bool improved = -error > bestValObj;
                if (improved)
                {
                    bestValObj = -error;
                    bestWeights = w;
                }
                std::printf ("  step %5d/%d  paired val error %.3f dB%s\n", step, steps, error,
                             improved ? " *" : "");
                continue;
            }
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
            std::printf ("  step %5d/%d  loss %.4f  val undid %+.2f dB  clean %.2f dB  obj %+.3f%s\n", step, steps,
                         batchLoss / (double) kBatch, vs.improvement(), vs.harm(), obj,
                         obj >= bestValObj - 1.0e-6 ? " *" : "");
        }
    }

    if (paired)
    {
        std::printf ("  selected curve validation error %.3f dB\n", -bestValObj);
        std::printf ("\nHeld-out test split, shipped curve:\n");
        scorePairs (testPairs, curve::trained(), true);
        std::printf ("\nHeld-out test split, paired candidate curve:\n");
        scorePairs (testPairs, bestWeights, true);
        if (!writeCurveWeightsHeader (outHeader, bestWeights, trainPairs.size(), true))
            throw std::runtime_error ("Failed to write " + outHeader.string());
        return 0;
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
        if (writeCurveWeightsHeader (outHeader, bestWeights, trainExcerpts.size(), false))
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
    CLI::App app{ "Train or evaluate Smart Learn", "justeq_learn_eval" };
    std::string rootArg, trainCurveArg, focusGroupArg;
    bool tune = false, paired = false, adaptGroupsAndOutput = false;
    int songs = 1000;
    app.add_option ("dataset_root", rootArg)->required();
    app.add_flag ("--paired", paired, "Train on instrument-labeled before/after EQ pairs");
    app.add_flag ("--adapt-groups-and-output", adaptGroupsAndOutput,
                  "Fine-tune the instrument inputs and output layer")->needs ("--paired");
    app.add_option ("--fine-tune-group", focusGroupArg, "Adapt only the named instrument input")
        ->needs ("--paired")->excludes ("--adapt-groups-and-output");
    app.add_flag ("--tune", tune, "Tune Learn parameters before scoring");
    app.add_option ("--train-curve", trainCurveArg, "Train and write curve weights");
    app.add_option ("--songs", songs, "Maximum songs per split")->check (CLI::NonNegativeNumber);
    try { app.parse (argc, app.ensure_utf8 (argv)); }
    catch (const CLI::ParseError& e) { return app.exit (e) == 0 ? 0 : 2; }

    const fs::path root { std::u8string (rootArg.begin(), rootArg.end()) };
    const fs::path trainCurveOut { std::u8string (trainCurveArg.begin(), trainCurveArg.end()) };

    const LearnTuning defaults = AiEngine::tuning();
    if (paired && (trainCurveOut.empty() || tune))
    {
        std::fprintf (stderr, "--paired requires --train-curve and cannot be combined with --tune\n");
        return 2;
    }
    int focusGroup = -1;
    if (!focusGroupArg.empty())
    {
        for (int group : kPairedGroups)
            if (focusGroupArg == kGroupFolders[(std::size_t) group])
                focusGroup = group;
        if (focusGroup == -1)
        {
            std::fprintf (stderr, "Unknown paired EQ group: %s\n", focusGroupArg.c_str());
            return 2;
        }
    }
    if (!trainCurveOut.empty())
    {
        try { return runTrainCurve (root, trainCurveOut, songs, defaults, paired, adaptGroupsAndOutput, focusGroup); }
        catch (const std::exception& error)
        {
            std::fprintf (stderr, "%s\n", error.what());
            return 1;
        }
    }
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
