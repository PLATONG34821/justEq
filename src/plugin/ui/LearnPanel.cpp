// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/LearnPanel.cpp, then run python3 shared/sync.py.
#include "LearnPanel.h"
#include "EditorLayout.h"

namespace justeq::ui
{
void LearnPanel::attach (juce::Component& editor, justEqProcessor& proc, const juce::String& tooltip,
                         const juce::String& dialogTitle, std::function<void()> refresh)
{
    setupPill (editor, matchButton, "Match Reference", tooltip);
    matchButton.setVisible (false);
    juce::Component::SafePointer<juce::Component> safe (&editor);
    matchButton.onClick = [this, safe, &proc, dialogTitle, refresh]
    {
        chooser =
            std::make_unique<juce::FileChooser> (dialogTitle, juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe, &proc, refresh] (const juce::FileChooser& fc)
                              {
                                  if (!safe || !fc.getResult().existsAsFile()) return;
                                  proc.matchReferenceAsync (fc.getResult(),
                                                            [safe, refresh] (const juce::String& msg)
                                                            {
                                                                if (!safe) return;
                                                                refresh();
                                                                if (safe && !msg.startsWith ("Matched "))
                                                                    juce::AlertWindow::showMessageBoxAsync (
                                                                        juce::MessageBoxIconType::InfoIcon,
                                                                        "Match Reference", msg, {},
                                                                        safe.getComponent());
                                                            });
                              });
    };
}

void LearnPanel::paint (juce::Graphics& g, const justEqProcessor& proc, const justEqProcessor::Telemetry& tel,
                        Style style) const
{
    auto a = resultArea;
    g.setFont (capsFont (style.titleSize));
    g.setColour (BasePalette::dim);
    g.drawText ("LAST SMART LEARN", a.removeFromTop (style.titleHeight), juce::Justification::centredLeft, false);
    const auto summary = proc.statusLine();
    g.setFont (font (Weight::Regular, 14.0f));
    g.setColour (summary.isNotEmpty() ? BasePalette::text : BasePalette::faint);
    g.drawFittedText (summary.isNotEmpty() ? summary : juce::String (style.hint), a.removeFromTop (22),
                      juce::Justification::centredLeft, 1);
    const auto why = proc.explanation();
    g.setColour (BasePalette::dim);
    if (why.isNotEmpty())
    {
        g.setFont (font (Weight::Regular, style.detailSize));
        g.drawFittedText (why, a.removeFromTop (style.detailHeight), juce::Justification::topLeft, 3, 1.0f);
    }
    else if (tel.detectedConfidence > 0.35f)
    {
        g.setFont (font (Weight::Regular, style.hearingSize));
        const juce::String name = profileName (tel.detectedProfile);
        g.drawText ("Hearing: " + (style.lowercaseProfile ? name.toLowerCase() : name) + dot() + "crest " +
                        juce::String (tel.crestDb, 1) + " dB",
                    a.removeFromTop (style.hearingHeight), juce::Justification::centredLeft, false);
    }
}
} // namespace justeq::ui
