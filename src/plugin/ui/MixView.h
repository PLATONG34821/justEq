#pragma once

#include "../PluginProcessor.h"
#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <vector>

namespace justeq::ui
{
/** Mix page: every other justEq track on this computer, one row each, with where the two collide.
    Each row's strip runs 50 Hz .. 10 kHz: the warm upper half is where THIS track hides the other one
    (what Smart Unmask would cut here), the cool lower half where the other track hides this one.
    Clicking a row makes it the Smart Unmask target (click again to go back to the External Sidechain). */
class MixView final : public juce::Component, public juce::SettableTooltipClient
{
public:
    std::function<void (const juce::String& name)> onPickTarget;

    void update (const justEqProcessor::MixSnapshot& snapshot, const juce::String& currentTarget);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    static constexpr int kFirstBand = 4, kLastBand = 27; // 50 Hz .. 10 kHz

private:
    struct Row
    {
        juce::String name;
        bool active = false;
        std::array<float, justeq::kThirdOctBands> hidesThem {}, hidesUs {};
        int worstBand = -1;
        float worstScore = 0.0f;
    };

    int rowAt (juce::Point<int>) const;
    juce::Rectangle<int> rowBounds (int index) const;
    int visibleRows() const;

    std::vector<Row> rows;
    juce::String target, selfName;
    bool selfActive = false;
    int hoverRow = -1;
};
} // namespace justeq::ui
