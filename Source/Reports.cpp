#include "Reports.h"

namespace reports
{
namespace
{
juce::File& folderOverride()
{
    static juce::File folder;
    return folder;
}
}

juce::File getFolder()
{
    if (folderOverride() != juce::File())
        return folderOverride();

    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("Camilo Spectrum Analyzer")
        .getChildFile("Informes");
}

void setFolder(const juce::File& folder) { folderOverride() = folder; }

juce::File save(const juce::String& body)
{
    try
    {
        const auto folder = getFolder();
        if (folder.createDirectory().failed())
            return {};

        const auto stamp = juce::Time::getCurrentTime().formatted("%Y-%m-%d-%H%M%S");
        auto file = folder.getChildFile("informe-" + stamp + ".txt");
        for (int suffix = 2; file.exists() && suffix < 1000; ++suffix)
            file = folder.getChildFile("informe-" + stamp + "-" + juce::String(suffix) + ".txt");

        const auto header = "Camilo Spectrum Analyzer - informe guardado el "
                          + juce::Time::getCurrentTime().formatted("%d/%m/%Y a las %H:%M:%S") + "\n\n";
        // UTF-8 with a byte-order mark and Windows line ends. (File::replaceWithText only
        // writes a byte-order mark for UTF-16, and Notepad needs it to show accents.)
        const auto text = (header + body).replace("\r\n", "\n").replace("\n", "\r\n");
        juce::MemoryBlock data;
        const unsigned char byteOrderMark[] = { 0xEF, 0xBB, 0xBF };
        data.append(byteOrderMark, sizeof(byteOrderMark));
        data.append(text.toRawUTF8(), text.getNumBytesAsUTF8());
        if (!file.replaceWithData(data.getData(), data.getSize()))
            return {};
        return file;
    }
    catch (...)
    {
        return {};
    }
}
}
