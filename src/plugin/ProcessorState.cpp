#include "PluginProcessor.h"
#include "StateParameters.h"
#include <cmath>

void justEqProcessor::undo()
{
    (void) apvts.copyState();
    if (undoManager.undo()) sendChangeMessage();
}

void justEqProcessor::redo()
{
    if (undoManager.redo()) sendChangeMessage();
}

void justEqProcessor::applyTreeUndoable (const juce::ValueTree& tree, const juce::String& transactionName,
                                         bool keepLearnAudio)
{
    stateGeneration.fetch_add (1, std::memory_order_acq_rel);
    refMatchCancel.store (true, std::memory_order_release);
    refMatchGeneration.fetch_add (1, std::memory_order_acq_rel);

    auto sanitized = tree.createCopy();
    justeq::sanitizeStateParameters (*this, sanitized);
    undoManager.beginNewTransaction (transactionName);
    suppressIntensityCallback.fetch_add (1, std::memory_order_acq_rel);
    {
        const juce::ScopedLock sl (stateLock);
        restoreLearnedFromTree (sanitized, keepLearnAudio);
    }
    for (auto* param : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
        {
            float raw = rp->convertFrom0to1 (rp->getDefaultValue());
            if (const auto child = sanitized.getChildWithProperty ("id", rp->paramID);
                child.hasType ("PARAM") && child.hasProperty ("value"))
                raw = (float) child.getProperty ("value");
            const float norm = juce::jlimit (0.0f, 1.0f,
                                             rp->convertTo0to1 (rp->getNormalisableRange().snapToLegalValue (raw)));
            if (!(std::abs (rp->getValue() - norm) <= 1.0e-6f))
            {
                rp->beginChangeGesture();
                rp->setValueNotifyingHost (norm);
                rp->endChangeGesture();
            }
        }
    (void) apvts.copyState();
    suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);
}

void justEqProcessor::toggleAbSlot()
{
    abSlots[(std::size_t) activeAbSlot] = createStateXml();
    const int next = 1 - activeAbSlot;
    activeAbSlot = next;
    if (abSlots[(std::size_t) next] == nullptr)
    {
        abSlots[(std::size_t) next] = createStateXml();
        sendChangeMessage();
        return;
    }

    const auto tree = juce::ValueTree::fromXml (*abSlots[(std::size_t) next]);
    if (!tree.isValid()) return;

    bool sameLearned = false;
    {
        const juce::ScopedLock sl (stateLock);
        sameLearned = (bool) tree.getProperty ("hasLearned", false) == hasLearned.load (std::memory_order_relaxed) &&
                      tree.getProperty ("learnedExplanation", juce::String()).toString() == lastExplanation;
    }
    applyTreeUndoable (tree, "Switch A/B", sameLearned);
    sendChangeMessage();
}

void justEqProcessor::copyAbSlot()
{
    abSlots[(std::size_t) (1 - activeAbSlot)] = createStateXml();
    sendChangeMessage();
}

void justEqProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    copyXmlToBinary (*createStateXml(), destData);
}

std::unique_ptr<juce::XmlElement> justEqProcessor::createStateXml()
{
    auto tree = apvts.copyState();
    for (auto* param : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
            if (auto child = tree.getChildWithProperty ("id", rp->paramID); child.isValid())
                child.setProperty ("value", rp->convertFrom0to1 (rp->getValue()), nullptr);

    {
        const juce::ScopedLock sl (stateLock);
        tree.setProperty ("stateVersion", kStateVersion, nullptr);
        tree.setProperty ("hasLearned", hasLearned.load (std::memory_order_relaxed), nullptr);
        tree.setProperty ("learnedSummary", lastSummary, nullptr);
        tree.setProperty ("learnedExplanation", lastExplanation, nullptr);
        tree.setProperty ("presetName", currentPreset.name, nullptr);
        tree.setProperty ("unmaskPeer", unmaskPeer, nullptr);
        if (hasLearned.load (std::memory_order_relaxed))
        {
            tree.setProperty ("ai_numBands", learnedPrediction.numBands, nullptr);
            tree.setProperty ("ai_profile", (int) learnedPrediction.detectedProfile, nullptr);
            tree.setProperty ("ai_conf", learnedPrediction.confidence, nullptr);
            tree.setProperty ("ai_unmask", learnedPrediction.smartUnmask, nullptr);
            tree.setProperty ("ai_refMatch", learnedPrediction.referenceMatch, nullptr);
            tree.setProperty ("ai_tested", learnedPrediction.testedOnAudio, nullptr);
            tree.setProperty ("ai_before", learnedPrediction.beforeErrDb, nullptr);
            tree.setProperty ("ai_after", learnedPrediction.afterErrDb, nullptr);
            tree.setProperty ("ai_refName", juce::String (learnedPrediction.refName), nullptr);
            for (int i = 0; i < justeq::kMaxBands; ++i)
            {
                const auto& b = learnedPrediction.baseBands[(std::size_t) i];
                const juce::String p = "ai_b" + juce::String (i) + "_";
                tree.setProperty (p + "act", b.active, nullptr);
                if (!b.active) continue;
                tree.setProperty (p + "sh", (int) b.shape, nullptr);
                tree.setProperty (p + "hz", b.freqHz, nullptr);
                tree.setProperty (p + "db", b.gainDb, nullptr);
                tree.setProperty (p + "q", b.q, nullptr);
                tree.setProperty (p + "sl", b.slopeIdx, nullptr);
                tree.setProperty (p + "st", (int) b.stereo, nullptr);
                tree.setProperty (p + "dr", b.dynRangeDb, nullptr);
                tree.setProperty (p + "dt", b.dynThreshDb, nullptr);
                tree.setProperty (p + "da", b.dynAuto, nullptr);
                tree.setProperty (p + "ds", b.dynExtSc, nullptr);
                tree.setProperty (p + "dx", b.dynSpectral, nullptr);
            }
        }
    }
    return tree.createXml();
}

void justEqProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml != nullptr) applyStateXml (*xml, true);
}

void justEqProcessor::restoreLearnedFromTree (const juce::ValueTree& tree, bool keepLearnAudio)
{
    auto finiteLimit = [] (float lo, float hi, float v, float fallback)
    { return std::isfinite (v) ? juce::jlimit (lo, hi, v) : fallback; };

    const bool learned = (bool) tree.getProperty ("hasLearned", false);
    lastSummary = tree.getProperty ("learnedSummary", juce::String()).toString();
    lastExplanation = tree.getProperty ("learnedExplanation", juce::String()).toString();
    if (!keepLearnAudio)
    {
        learnAudioL.clear();
        learnAudioR.clear();
    }
    if (tree.hasProperty ("presetName")) currentPreset.name = tree.getProperty ("presetName").toString();
    unmaskPeer = tree.hasProperty ("unmaskPeer") ? tree.getProperty ("unmaskPeer").toString() : juce::String();

    if (learned)
    {
        learnedPrediction = {};
        learnedPrediction.numBands = juce::jlimit (0, justeq::kMaxBands, (int) tree.getProperty ("ai_numBands", 0));
        learnedPrediction.detectedProfile =
            (justeq::SourceProfile) juce::jlimit (0, justeq::kNumProfiles, (int) tree.getProperty ("ai_profile", 1));
        learnedPrediction.confidence = finiteLimit (0.0f, 1.0f, (float) tree.getProperty ("ai_conf", 0.9), 0.9f);
        learnedPrediction.smartUnmask = (bool) tree.getProperty ("ai_unmask", false);
        learnedPrediction.referenceMatch = (bool) tree.getProperty ("ai_refMatch", false);
        learnedPrediction.testedOnAudio = (bool) tree.getProperty ("ai_tested", false);
        learnedPrediction.beforeErrDb = finiteLimit (-120.0f, 120.0f, (float) tree.getProperty ("ai_before", 0.0), 0.0f);
        learnedPrediction.afterErrDb = finiteLimit (-120.0f, 120.0f, (float) tree.getProperty ("ai_after", 0.0), 0.0f);
        learnedPrediction.refName = tree.getProperty ("ai_refName", juce::String()).toString().toStdString();
        for (int i = 0; i < justeq::kMaxBands; ++i)
        {
            const juce::String p = "ai_b" + juce::String (i) + "_";
            auto& b = learnedPrediction.baseBands[(std::size_t) i];
            b.active = (bool) tree.getProperty (p + "act", false);
            if (!b.active) continue;
            b.shape = (justeq::BandShape) juce::jlimit (0, 8, (int) tree.getProperty (p + "sh", 0));
            b.freqHz = finiteLimit (20.0f, 20000.0f, (float) tree.getProperty (p + "hz", 1000.0), 1000.0f);
            b.gainDb = finiteLimit (-24.0f, 24.0f, (float) tree.getProperty (p + "db", 0.0), 0.0f);
            b.q = finiteLimit (0.1f, 18.0f, (float) tree.getProperty (p + "q", 1.0), 1.0f);
            b.slopeIdx = juce::jlimit (0, 5, (int) tree.getProperty (p + "sl", 1));
            b.stereo = (justeq::BandStereo) juce::jlimit (0, 4, (int) tree.getProperty (p + "st", 0));
            b.dynRangeDb = finiteLimit (-24.0f, 24.0f, (float) tree.getProperty (p + "dr", 0.0), 0.0f);
            b.dynThreshDb = finiteLimit (-60.0f, 0.0f, (float) tree.getProperty (p + "dt", -20.0), -20.0f);
            b.dynAuto = (bool) tree.getProperty (p + "da", true);
            b.dynExtSc = (bool) tree.getProperty (p + "ds", false);
            b.dynSpectral = (bool) tree.getProperty (p + "dx", false);
        }
    }
    hasLearned.store (learned, std::memory_order_release);
}

void justEqProcessor::applyStateXml (const juce::XmlElement& xml, bool snapDsp)
{
    if (!xml.hasTagName (apvts.state.getType())) return;

    refMatchCancel.store (true, std::memory_order_release);
    refMatchGeneration.fetch_add (1, std::memory_order_acq_rel);
    cancelLearnInternal();
    soloBandIndex.store (-1, std::memory_order_relaxed);

    auto tree = juce::ValueTree::fromXml (xml);
    justeq::sanitizeStateParameters (*this, tree);

    const bool onMessageThread = juce::MessageManager::existsAndIsCurrentThread();
    suppressIntensityCallback.fetch_add (1, std::memory_order_acq_rel);
    uint64_t myStateGen = 0;
    {
        const juce::ScopedLock sl (stateLock);
        myStateGen = stateGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;
        restoreLearnedFromTree (tree, false);
        if (!onMessageThread) justeq::restoreStateParameters (*this, tree);
    }

    if (onMessageThread)
    {
        apvts.replaceState (tree);
        justeq::restoreStateParameters (*this, apvts.state);
        suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);

        if (snapDsp)
        {
            snapDspRequested.store (true, std::memory_order_release);
            undoManager.clearUndoHistory();
            abSlots[0].reset();
            abSlots[1].reset();
            activeAbSlot = 0;
        }
        updateLatency (true);
        sendChangeMessage();
        return;
    }

    suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);
    if (snapDsp) snapDspRequested.store (true, std::memory_order_release);
    const int lat = justeq::EqEngine::latencyFor (readParams(), currentSampleRate.load (std::memory_order_relaxed));
    reportedLatency.store (lat, std::memory_order_relaxed);
    latencyUpdatePending.store (true, std::memory_order_release);

    messageBridge.post (
        [this, myStateGen, tree, snapDsp]
        {
            if (myStateGen != stateGeneration.load (std::memory_order_acquire)) return;
            suppressIntensityCallback.fetch_add (1, std::memory_order_acq_rel);
            apvts.replaceState (tree);
            justeq::restoreStateParameters (*this, apvts.state);
            suppressIntensityCallback.fetch_sub (1, std::memory_order_acq_rel);
            if (snapDsp)
            {
                undoManager.clearUndoHistory();
                abSlots[0].reset();
                abSlots[1].reset();
                activeAbSlot = 0;
            }
            updateLatency (true);
            sendChangeMessage();
        });
}
