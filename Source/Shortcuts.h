#pragma once
#include <JuceHeader.h>
#include <vector>

// Every keyboard shortcut of the plugin lives in this one table. The key handler
// and the Help tab both read it, so the documentation can never drift from what
// the keyboard actually does. All shortcuts are Ctrl+Alt+<key> (left Alt).
namespace shortcuts
{
enum class Action
{
    // live
    liveSummary, liveTopPeaks, fundamentalNote, focusFrequency,
    // capture
    toggleCapture, historyReport, historyPeaks, clearHistory,
    // timeline
    readTimelinePoint, previousPoint, nextPoint, firstPoint, lastPoint, focusGoToBar,
    // plugin
    tabLive, tabCapture, tabSettings, tabHelp, diagnostics, help, repeatReading, copyResult
};

struct Shortcut
{
    Action action;
    int keyCode;      // upper-case ASCII for letters and digits, or a juce::KeyPress code
    bool shift;       // Ctrl+Alt+Shift+<key>
    juce::String keys;        // as shown to the user, e.g. "Ctrl+Alt+R"
    juce::String group;       // heading in the help text
    juce::String description; // short description, starting with a verb or noun
};

const std::vector<Shortcut>& all();

// The shortcut matching a key press made with Ctrl+Alt held, if any.
const Shortcut* find(const juce::KeyPress& key);

// The text of the Help tab: shortcuts grouped by purpose, then the basic workflow.
juce::String makeHelpText();
}
