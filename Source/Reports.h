#pragma once
#include <JuceHeader.h>

// Saving a reading to a text file, so it can be reviewed with the screen reader's
// normal text navigation (word, line, search) in the Windows text editor.
namespace reports
{
// Default: Documents\Camilo Spectrum Analyzer\Informes
juce::File getFolder();
// Redirects the folder (tests use a temporary one). An empty File restores the default.
void setFolder(const juce::File& folder);

// Writes `body` to a new file (UTF-8 with a byte-order mark and Windows line ends,
// so that every Windows text editor shows the accents correctly) and returns it.
// Returns an invalid File if it could not be written.
juce::File save(const juce::String& body);
}
