#pragma once

#include <juce_core/juce_core.h>

#include <memory>
#include <thread>

namespace justeq
{
/** Asks GitHub, on a background thread, whether a newer justEq release is out (shared with justStem / justComp).

    It downloads only the latest release's tag (nothing about the user is sent) and asks at most once a
    day: the answer is cached in the justEq support folder. Offline or any error: it stays quiet.
    Skipped when JUSTEQ_NO_UPDATE_CHECK is set (tests, CI, or anyone who'd rather not).

    Share one between plug-in instances with juce::SharedResourcePointer<UpdateCheck>. */
class UpdateCheck final
{
public:
    UpdateCheck();
    ~UpdateCheck();

    /** Starts the check the first time it's called: when a plug-in window opens, not when the plug-in is
        created (DAW scanners and validators create and delete it many times). Message thread. */
    void start();

    /** The newer release's version (e.g. "0.1.0"), or empty while checking / when up to date. Thread-safe. */
    juce::String newerVersion() const;

    /** The GitHub page with the latest release, to open in a browser. */
    static juce::URL releasePage();

    /** The user clicked the notice for `version`: don't show it again. */
    static void dismiss (const juce::String& version);
    static bool wasDismissed (const juce::String& version);

    /** True if `latest` (e.g. "v0.0.2") is a higher version than `current` (e.g. "0.0.1"). */
    static bool isNewer (const juce::String& latest, const juce::String& current);

private:
    struct State;
    static void runCheck (State&);
    std::shared_ptr<State> state;
    std::thread worker;
    bool started = false; // message thread

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UpdateCheck)
};
} // namespace justeq
