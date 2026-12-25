#pragma once

#include "../PluginProcessor.h"
#include "ParameterWidgets.h"
#include "Theme.h"

#include <juce_dsp/juce_dsp.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <vector>

namespace justeq::ui
{
/** Full-width interactive parametric + dynamic EQ display:
    - Live dual-FFT (4096-pt full rate + 4096-pt on 4x decimated bass) Pre-EQ, Post-EQ and External
      Sidechain spectra with selectable tilt
    - Real-time masking collision haze whenever External Sidechain overlaps Main
    - Individual selected-band fill, static combined curve, and animated live dynamic EQ ribbon
    - Direct mouse workflow: double-click empty to add smart-shaped band, drag Freq/Gain (Shift=fine),
      Alt+drag Dynamic Range, wheel Q/Slope, double-click node to toggle bypass, right-click menu */
class EqCanvas final : public juce::Component
{
public:
    EqCanvas();
    ~EqCanvas() override { endActiveDrag(); }

    std::function<void (int bandIdx)> onSelectBand;
    std::function<void (justeq::BandShape shape, float freqHz, float gainDb)> onAddBand;
    std::function<void (int bandIdx)> onDeleteBand;
    std::function<void (int bandIdx, const char* suffix, float plainValue, int phase)> onEditBand;
    std::function<void (int bandIdx)> onToggleSolo;

    void setSelectedBand (int bandIdx);
    int getSelectedBand() const { return selectedBand; }

    void updateTelemetry (const justEqProcessor::Telemetry& t);
    void pushSpectra (const std::array<float, justEqProcessor::kSpecHistory>& pre,
                      const std::array<float, justEqProcessor::kSpecHistory>& post,
                      const std::array<float, justEqProcessor::kSpecHistory>& sc, bool scActive);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    enum class DragMode
    {
        None,
        FreqGain,
        DynRange
    };

    juce::Rectangle<float> plotArea() const;
    float displaySpanDb() const;
    float tiltDbPerOct() const;
    float xFromHz (float hz) const;
    float hzFromX (float x) const;
    float yFromDb (float db) const;
    float dbFromY (float y) const;
    float nodeDisplayGainDb (int idx) const;
    juce::Point<float> nodePos (int idx) const;
    int hitNode (juce::Point<float> pos) const;
    void computeFftInto (const float* samples, int count, std::vector<float>& smoothedDb, bool clearToFloor,
                         int decimation = 1);
    void showNodeMenu (int bandIdx);
    void endActiveDrag();

    static constexpr int kFftOrder = 12, kFftSize = 1 << kFftOrder;
    juce::dsp::FFT fft{ kFftOrder };
    juce::dsp::WindowingFunction<float> window{ (std::size_t) kFftSize, juce::dsp::WindowingFunction<float>::hann };
    std::vector<float> fftScratch = std::vector<float> ((std::size_t) kFftSize * 2, 0.0f);
    std::vector<float> preSpecDb = std::vector<float> ((std::size_t) kFftSize / 2, -140.0f);
    std::vector<float> postSpecDb = std::vector<float> ((std::size_t) kFftSize / 2, -140.0f);
    std::vector<float> scSpecDb = std::vector<float> ((std::size_t) kFftSize / 2, -140.0f);
    // Dual-FFT multirate analysis: the same 4096-pt FFT on a 4x decimated copy gives 4x finer bass bins
    // (2.9 Hz at 48 kHz) below ~300 Hz while the fast full-rate FFT keeps mids and highs responsive.
    static constexpr int kBassDecimation = 4;
    std::vector<float> preBassDb = std::vector<float> ((std::size_t) kFftSize / 2, -140.0f);
    std::vector<float> postBassDb = std::vector<float> ((std::size_t) kFftSize / 2, -140.0f);
    std::vector<float> scBassDb = std::vector<float> ((std::size_t) kFftSize / 2, -140.0f);
    bool hasScSpec = false;

    justEqProcessor::Telemetry tel{};
    int selectedBand = -1;
    int hoverBand = -1;
    int dragBand = -1;
    DragMode dragMode = DragMode::None;
    bool dragHasGain = false;
    juce::Point<float> dragStartPos{};
    juce::Point<float> lastDragPos{};
    float dragStartFreq = 1000.0f, dragStartGain = 0.0f, dragStartDyn = 0.0f;
    float dragCurrFreq = 1000.0f, dragCurrGain = 0.0f, dragCurrDyn = 0.0f;
    WheelStepper slopeWheel;

    static constexpr int kMaxSpecCols = 512;
    std::array<float, kMaxSpecCols + 1> colX{}, preY{}, postY{}, scY{}, preD{}, scD{}, smoothScratch{}, statCurveY{},
        liveCurveY{};
};
} // namespace justeq::ui
