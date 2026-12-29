#include "PluginProcessor.h"
#include "../io/SupportPaths.h"
#include <cmath>

namespace
{
struct PresetBand
{
    justeq::BandShape shape;
    float freqHz;
    float gainDb;
    float q;
    int slopeIdx = 1;
    justeq::BandStereo stereo = justeq::BandStereo::Stereo;
    float dynRangeDb = 0.0f;
    bool dynExtSc = false;
    bool dynSpectral = false;
};

struct FactoryPreset
{
    const char* name;
    bool naturalPhase;
    std::vector<PresetBand> bands;
};

const std::vector<FactoryPreset>& factoryPresets()
{
    using S = justeq::BandShape;
    using St = justeq::BandStereo;
    static const std::vector<FactoryPreset> presets{
        { "Init", false, {} },
        { "Vocal Presence",
          false,
          {
              { S::LowCut, 90.0f, 0.0f, 0.71f, 2 },
              { S::Bell, 280.0f, -1.5f, 2.0f, 1, St::Stereo, -2.5f },
              { S::Bell, 3200.0f, 2.5f, 1.1f, 1 },
              { S::Bell, 6800.0f, 0.0f, 3.5f, 1, St::Stereo, -3.5f },
              { S::HighShelf, 10000.0f, 2.0f, 0.71f, 1 },
          } },
        { "Vocal De-Harsh",
          false,
          {
              { S::LowCut, 85.0f, 0.0f, 0.71f, 1 },
              { S::Bell, 2800.0f, -0.5f, 3.5f, 1, St::Stereo, -4.0f },
              { S::Bell, 6500.0f, 0.0f, 4.0f, 1, St::Stereo, -4.5f },
          } },
        { "Bass Tight",
          false,
          {
              { S::LowCut, 32.0f, 0.0f, 0.71f, 3 },
              { S::LowCut, 120.0f, 0.0f, 0.71f, 1, St::Side },
              { S::LowShelf, 65.0f, 2.0f, 0.71f, 1 },
              { S::Bell, 220.0f, -1.5f, 1.8f, 1, St::Stereo, -2.5f },
              { S::Bell, 900.0f, 2.0f, 1.4f, 1 },
          } },
        { "Drum Punch",
          false,
          {
              { S::LowCut, 30.0f, 0.0f, 0.71f, 1 },
              { S::LowShelf, 60.0f, 2.0f, 0.71f, 1 },
              { S::Bell, 380.0f, -2.5f, 2.0f, 1 },
              { S::Bell, 3500.0f, 2.0f, 1.2f, 1 },
              { S::HighShelf, 10000.0f, 1.5f, 0.71f, 1 },
          } },
        { "Acoustic Clarity",
          false,
          {
              { S::LowCut, 80.0f, 0.0f, 0.71f, 2 },
              { S::Bell, 180.0f, -1.5f, 2.2f, 1, St::Stereo, -3.0f },
              { S::Bell, 450.0f, -1.5f, 1.5f, 1 },
              { S::HighShelf, 8000.0f, 2.5f, 0.71f, 1 },
          } },
        { "Mastering Smile",
          true,
          {
              { S::LowCut, 26.0f, 0.0f, 0.71f, 2 },
              { S::LowCut, 100.0f, 0.0f, 0.71f, 1, St::Side },
              { S::LowShelf, 70.0f, 1.2f, 0.71f, 1 },
              { S::Bell, 280.0f, -0.8f, 1.4f, 1 },
              { S::HighShelf, 9000.0f, 1.4f, 0.71f, 1, St::Side },
          } },
        { "Mid/Side Air",
          true,
          {
              { S::LowCut, 130.0f, 0.0f, 0.71f, 1, St::Side },
              { S::Bell, 100.0f, 1.5f, 1.2f, 1, St::Mid },
              { S::Bell, 2500.0f, 1.2f, 1.5f, 1, St::Mid },
              { S::HighShelf, 7500.0f, 2.5f, 0.71f, 1, St::Side },
          } },
        { "Mud Cleaner",
          false,
          {
              { S::LowCut, 60.0f, 0.0f, 0.71f, 1 },
              { S::Bell, 220.0f, -1.0f, 2.2f, 1, St::Stereo, -3.5f },
              { S::Bell, 420.0f, -0.5f, 2.5f, 1, St::Stereo, -2.5f },
          } },
        { "De-Esser Band",
          false,
          {
              { S::Bell, 6500.0f, 0.0f, 4.0f, 1, St::Stereo, -6.0f },
          } },
        { "Radio Voice",
          false,
          {
              { S::LowCut, 110.0f, 0.0f, 0.71f, 3 },
              { S::Bell, 160.0f, 2.5f, 1.2f, 1 },
              { S::Bell, 500.0f, -2.5f, 1.8f, 1 },
              { S::Bell, 3500.0f, 3.5f, 1.3f, 1 },
              { S::HighCut, 12000.0f, 0.0f, 0.71f, 1 },
          } },
        { "Sidechain Unmask",
          false,
          {
              { S::Bell, 300.0f, 0.0f, 1.6f, 1, St::Stereo, -3.5f, true },
              { S::Bell, 1500.0f, 0.0f, 2.0f, 1, St::Stereo, -4.5f, true },
              { S::Bell, 3500.0f, 0.0f, 2.2f, 1, St::Stereo, -4.0f, true },
          } },
        { "Spectral Resonance Tamer",
          false,
          {
              { S::LowCut, 70.0f, 0.0f, 0.71f, 1 },
              { S::Bell, 2500.0f, 0.0f, 0.5f, 1, St::Stereo, -6.0f, false, true },
          } },
    };
    return presets;
}
} // namespace

int justEqProcessor::getNumPrograms() { return (int) factoryPresets().size(); }

const juce::String justEqProcessor::getProgramName (int index)
{
    const auto& ps = factoryPresets();
    return juce::isPositiveAndBelow (index, (int) ps.size()) ? juce::String (ps[(std::size_t) index].name)
                                                             : juce::String();
}

void justEqProcessor::setCurrentProgram (int index)
{
    const auto& ps = factoryPresets();
    if (!juce::isPositiveAndBelow (index, (int) ps.size()) || index == currentPreset.program) return;
    if (juce::MessageManager::existsAndIsCurrentThread())
        selectFactoryPreset (index, false);
    else
        messageBridge.post ([this, index] { selectFactoryPreset (index, false); });
}

void justEqProcessor::selectFactoryPreset (int index) { selectFactoryPreset (index, true); }

void justEqProcessor::selectFactoryPreset (int index, bool notifyHostProgram)
{
    const auto& ps = factoryPresets();
    if (!juce::isPositiveAndBelow (index, (int) ps.size())) return;
    stateGeneration.fetch_add (1, std::memory_order_acq_rel);
    refMatchCancel.store (true, std::memory_order_release);
    refMatchGeneration.fetch_add (1, std::memory_order_acq_rel);
    cancelLearnInternal();
    currentPreset.program = index;
    soloBandIndex.store (-1, std::memory_order_relaxed);

    const auto& pr = ps[(std::size_t) index];
    std::array<justeq::BandParams, justeq::kMaxBands> bands{};
    for (std::size_t i = 0; i < pr.bands.size() && i < justeq::kMaxBands; ++i)
    {
        auto& d = bands[i];
        const auto& s = pr.bands[i];
        d.active = true;
        d.shape = s.shape;
        d.freqHz = s.freqHz;
        d.gainDb = s.gainDb;
        d.q = s.q;
        d.slopeIdx = s.slopeIdx;
        d.stereo = s.stereo;
        d.dynRangeDb = s.dynRangeDb;
        d.dynAuto = true;
        d.dynExtSc = s.dynExtSc;
        d.dynSpectral = s.dynSpectral;
    }

    hasLearned.store (false, std::memory_order_release);
    suppressIntensityCallback.fetch_add (1, std::memory_order_acq_rel);
    applyBandsToHost (bands, true, "Load Preset");
    auto setGlobal = [this] (const char* id, float plain)
    {
        if (auto* p = apvts.getParameter (id))
        {
            const float norm = p->convertTo0to1 (p->getNormalisableRange().snapToLegalValue (plain));
            if (std::abs (p->getValue() - norm) > 1.0e-6f)
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (norm);
                p->endChangeGesture();
            }
        }
    };
    setGlobal ("input_gain", 0.0f);
    setGlobal ("output_gain", 0.0f);
    setGlobal ("phase_mode", pr.naturalPhase ? 1.0f : 0.0f);
    setGlobal ("linear_res", 1.0f);
    setGlobal ("auto_gain", 0.0f);
    setGlobal ("character", 0.0f);
    setGlobal ("tame", 0.0f);
    (void) apvts.copyState();
    suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);

    {
        const juce::ScopedLock sl (stateLock);
        currentPreset.name = pr.name;
        unmaskPeer.clear();
        lastSummary.clear();
        lastExplanation.clear();
    }
    if (notifyHostProgram) updateHostDisplay (ChangeDetails().withProgramChanged (true));
    sendChangeMessage();
}

juce::File justEqProcessor::userPresetFolder()
{
    return justeq::paths::presets();
}

bool justEqProcessor::saveUserPreset (const juce::File& file)
{
    if (!currentPreset.save (file, stateLock, [this] { return createStateXml(); })) return false;
    sendChangeMessage();
    return true;
}

bool justEqProcessor::loadUserPreset (const juce::File& file)
{
    const auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr || !xml->hasTagName (apvts.state.getType())) return false;
    const auto tree = juce::ValueTree::fromXml (*xml);
    if (!tree.isValid()) return false;
    cancelLearnInternal();
    soloBandIndex.store (-1, std::memory_order_relaxed);
    applyTreeUndoable (tree, "Load User Preset", false);
    currentPreset.program = -1;
    {
        const juce::ScopedLock sl (stateLock);
        currentPreset.name = file.getFileNameWithoutExtension();
    }
    sendChangeMessage();
    return true;
}
