// Shared by the just plug-ins: edit justAudio/shared/src/plugin/ui/PresetMenu.h, then run python3 shared/sync.py.
#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <functional>

namespace justeq::ui
{
template <typename Processor>
void showPresetMenu (juce::PopupMenu menu, juce::Component& editor, juce::Button& button,
                     Processor& proc, std::unique_ptr<juce::FileChooser>& chooser,
                     juce::String extension, juce::String defaultName, std::function<void()> refresh)
{
    const auto folder = Processor::userPresetFolder();
    auto files = folder.findChildFiles (juce::File::findFiles, false, "*." + extension);
    files.sort();
    menu.addSeparator();
    menu.addSectionHeader ("Yours");
    for (int i = 0; i < files.size(); ++i)
        menu.addItem (1000 + i, files[i].getFileNameWithoutExtension(), true,
                      files[i].getFileNameWithoutExtension() == proc.presetName());
    menu.addItem (900, "Save Preset...");
    menu.addItem (901, "Show Preset Folder", folder.isDirectory());

    juce::Component::SafePointer<juce::Component> safe (&editor);
    menu.showMenuAsync (
        juce::PopupMenu::Options().withTargetComponent (&button),
        [safe, &proc, &chooser, files, folder, extension, defaultName, refresh] (int result)
        {
            if (!safe || result == 0) return;
            auto warn = [safe, &proc] (const juce::String& message)
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, proc.getName(), message,
                                                        {}, safe.getComponent());
            };
            auto finish = [safe, &refresh]
            {
                if (safe && refresh) refresh();
            };
            auto doSave = [warn, finish, &proc] (const juce::File& target)
            {
                if (!proc.saveUserPreset (target)) warn ("Could not save the preset file.");
                finish();
            };

            if (result >= 1 && result <= proc.getNumPrograms())
            {
                proc.selectFactoryPreset (result - 1);
                finish();
                return;
            }
            if (result >= 1000 && result - 1000 < files.size())
            {
                if (!proc.loadUserPreset (files[result - 1000])) warn ("Could not load that preset file.");
                finish();
                return;
            }
            if (result == 900)
            {
                folder.createDirectory();
                chooser = std::make_unique<juce::FileChooser> (
                    "Save " + proc.getName() + " preset", folder.getChildFile (defaultName), "*." + extension);
                chooser->launchAsync (
                    juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                    [safe, extension, finish, doSave] (const juce::FileChooser& fc)
                    {
                        if (!safe) return;
                        const auto file = fc.getResult();
                        if (file == juce::File()) return;
                        const auto target = file.hasFileExtension (extension)
                                                ? file
                                                : juce::File (file.getFullPathName() + "." + extension);
                        if (target != file && target.existsAsFile())
                        {
                            juce::AlertWindow::showOkCancelBox (
                                juce::MessageBoxIconType::QuestionIcon, "Overwrite Preset?",
                                target.getFileName() + " already exists. Replace it?", "Replace", "Cancel",
                                safe.getComponent(),
                                juce::ModalCallbackFunction::create (
                                    [safe, target, doSave] (int r)
                                    {
                                        if (safe && r != 0) doSave (target);
                                    }));
                            return;
                        }
                        doSave (target);
                    });
                return;
            }
            if (result == 901)
            {
                folder.revealToUser();
                finish();
            }
        });
}
} // namespace justeq::ui
