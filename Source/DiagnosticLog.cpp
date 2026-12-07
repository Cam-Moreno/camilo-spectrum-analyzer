#include "DiagnosticLog.h"

namespace diagnostics
{
namespace
{
constexpr juce::int64 maximumLogBytes = 256 * 1024;

juce::CriticalSection& getLock()
{
    static juce::CriticalSection lock;
    return lock;
}

juce::File& getOverride()
{
    static juce::File overrideFile;
    return overrideFile;
}
}

juce::File getLogFile()
{
    const juce::ScopedLock scopedLock (getLock());
    if (getOverride() != juce::File())
        return getOverride();

    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Camilo Spectrum Analyzer")
        .getChildFile ("diagnostico.log");
}

void setLogFile (const juce::File& file)
{
    const juce::ScopedLock scopedLock (getLock());
    getOverride() = file;
}

void log (const juce::String& message)
{
    try
    {
        const auto file = getLogFile();
        const juce::ScopedLock scopedLock (getLock());

        if (file.getParentDirectory().createDirectory().failed())
            return;

        if (file.getSize() > maximumLogBytes)
        {
            const auto rotated = file.withFileExtension (".anterior.log");
            rotated.deleteFile();
            file.moveFileTo (rotated);
        }

        const auto line = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H:%M:%S")
                        + "  " + message.replaceCharacters ("\r\n", "  ") + "\n";
        file.appendText (line, false, false, "\n");
    }
    catch (...)
    {
        // A diagnostic log must never take the plugin down.
    }
}

juce::String tail (int maxLines)
{
    try
    {
        const auto file = getLogFile();
        const juce::ScopedLock scopedLock (getLock());
        if (! file.existsAsFile())
            return {};

        juce::StringArray lines;
        lines.addLines (file.loadFileAsString());
        lines.removeEmptyStrings();
        const auto start = juce::jmax (0, lines.size() - juce::jmax (1, maxLines));
        juce::StringArray last;
        for (int i = start; i < lines.size(); ++i)
            last.add (lines[i]);
        return last.joinIntoString ("\n");
    }
    catch (...)
    {
        return {};
    }
}
}
