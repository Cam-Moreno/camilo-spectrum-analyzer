#pragma once
#include <JuceHeader.h>
#include <vector>

// Every keyboard shortcut of the plugin lives in this one table. The key handler
// and the Help tab both read it, so the documentation can never drift from what
// the keyboard actually does. A shortcut is "<modifiers>+<key>", where the
// modifiers come from a profile the user picks in Settings (some hosts or graphics
// drivers keep certain combinations for themselves).
namespace shortcuts
{
enum class Action
{
    // live
    liveSummary, liveTopPeaks, fundamentalNote, focusFrequency,
    // capture
    toggleCapture, historyReport, historyPeaks, clearHistory,
    // timeline
    readTimeline, previousBeat, nextBeat, previousBar, nextBar, previousPoint, nextPoint,
    firstPoint, lastPoint, focusGoToBar,
    // tabs and help
    tabLive, tabCapture, tabSettings, tabHelp, help, diagnostics,
    // speech and results
    repeatReading, stopSpeech, toggleConcise, copyResult, saveReport
};

struct Shortcut
{
    Action action;
    int keyCode;              // upper-case ASCII for letters and digits, or a juce::KeyPress code
    juce::String keyName;     // as shown to the user, e.g. "R" or "Flecha izquierda"
    juce::String group;       // heading in the help text
    juce::String description; // short description, starting with a verb or noun
};

constexpr int profileCount = 3;
constexpr int defaultProfile = 0;

// 0: Ctrl+Alt, 1: Ctrl+Alt+Shift, 2: Ctrl+Shift.
juce::String profileName(int profile);
juce::String modifierPrefix(int profile); // e.g. "Ctrl+Alt+"
bool matchesModifiers(const juce::ModifierKeys& modifiers, int profile);

const std::vector<Shortcut>& all();

// The shortcut matching a key press for this profile, if any.
const Shortcut* find(const juce::KeyPress& key, int profile);

// "Ctrl+Alt+R" for this profile.
juce::String keysText(const Shortcut& shortcut, int profile);

// The text of the Help tab: the basic workflow, then the shortcuts grouped by purpose.
juce::String makeHelpText(int profile);
}
