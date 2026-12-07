#pragma once
#include <JuceHeader.h>

// A small text log for finding out what went wrong on a machine you cannot see.
// It lives in the user's application-data folder (on Windows:
// %APPDATA%\Camilo Spectrum Analyzer\diagnostico.log), keeps at most about 256 KB
// plus one rotated copy, and never throws: if the file cannot be written, logging
// silently does nothing. Do NOT call log() from the audio thread (it writes a file).
namespace diagnostics
{
juce::File getLogFile();
// Redirects the log (tests use a temporary file). An empty File restores the default.
void setLogFile (const juce::File& file);

void log (const juce::String& message);

// The last maxLines lines of the log (empty if there is none).
juce::String tail (int maxLines);
}
