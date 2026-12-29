// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/EditorLayout.h, then run python3 shared/sync.py.
#pragma once

#include "ParameterWidgets.h"
#include "ThemeButtons.h"

#include <initializer_list>
#include <vector>

namespace justeq::ui
{
inline void setupPill (juce::Component& parent, PillButton& button, const juce::String& name,
                       const juce::String& tooltip, juce::Colour onColour = {})
{
    button.setName (name);
    button.setTitle (name);
    button.setTooltip (tooltip);
    if (onColour != juce::Colour())
    {
        button.setClickingTogglesState (true);
        button.setColour (juce::TextButton::buttonOnColourId, onColour);
        button.setColour (juce::TextButton::textColourOnId, BasePalette::bgBottom);
    }
    parent.addAndMakeVisible (button);
}

inline void setupToggle (juce::Component& parent, juce::AudioProcessorValueTreeState& params, juce::ToggleButton& t,
                         const char* paramId, const juce::String& tooltip,
                         std::unique_ptr<juce::ButtonParameterAttachment>& attachment)
{
    t.setName (t.getButtonText());
    t.setTooltip (tooltip);
    parent.addChildComponent (t);
    attachment =
        std::make_unique<juce::ButtonParameterAttachment> (*params.getParameter (paramId), t, params.undoManager);
}

/** The order in the list is the display order, independent of the underlying enum values. */
template <typename Page>
class TabStrip
{
public:
    void attach (juce::Component& parent, const juce::String& prefix,
                 std::initializer_list<std::pair<Page, const char*>> pages, std::function<void (Page)> select)
    {
        for (const auto& [page, name] : pages)
        {
            auto button = std::make_unique<TabButton> (name);
            button->setName (prefix + name);
            button->onClick = [select, page] { select (page); };
            parent.addAndMakeVisible (*button);
            tabs.push_back ({ page, std::move (button) });
        }
    }

    void setSelected (Page page)
    {
        for (auto& tab : tabs)
            tab.button->setToggleState (page == tab.page, juce::dontSendNotification);
    }

    void layout (juce::Rectangle<int> row)
    {
        bounds = row;
        if (tabs.empty()) return;
        const int w = row.getWidth() / (int) tabs.size();
        for (auto& tab : tabs)
            tab.button->setBounds (&tab == &tabs.back() ? row : row.removeFromLeft (w));
    }

    void paint (juce::Graphics& g) const { paintTabsBox (g, bounds); }

private:
    struct Tab
    {
        Page page;
        std::unique_ptr<TabButton> button;
    };
    std::vector<Tab> tabs;
    juce::Rectangle<int> bounds;
};

/** Common glass card: menus on the left, switches on the right, page-specific controls below. */
struct ControlPanel
{
    ControlPanel (int height, int gap) : headerHeight (height), toggleGap (gap) {}

    void layout (juce::Rectangle<int> area)
    {
        bounds = area;
        body = area.reduced (18, 0);
        header = body.removeFromTop (headerHeight).withSizeKeepingCentre (body.getWidth(), 30);
    }

    void menu (ChoiceMenu& m)
    {
        m.setBounds (header.removeFromLeft (m.idealWidth()));
        header.removeFromLeft (8);
    }

    void toggle (juce::ToggleButton& t)
    {
        t.setBounds (header.removeFromRight (DashboardLookAndFeel::toggleWidth (t)));
        header.removeFromRight (toggleGap);
    }

    void paint (juce::Graphics& g) const
    {
        paintPanel (g, bounds);
        g.setColour (BasePalette::hairline);
        g.drawHorizontalLine (bounds.getY() + headerHeight, (float) bounds.getX() + 1.0f,
                              (float) bounds.getRight() - 1.0f);
    }

    const int headerHeight, toggleGap;
    juce::Rectangle<int> bounds, header, body;
};
} // namespace justeq::ui
