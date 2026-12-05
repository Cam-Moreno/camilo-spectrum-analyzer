#pragma once
#include <JuceHeader.h>
#include <cstddef>

// JUCE decodes a plain "text" literal (juce::String(const char*)) as Latin-1, so
// UTF-8 text with accents turns into mojibake ("PosiciÃ³n"). A literal written as
// "Posición"_u is decoded explicitly as UTF-8. Use it for every literal that
// contains non-ASCII characters (the project is built with /utf-8 on MSVC).
inline juce::String operator""_u (const char* text, std::size_t length)
{
    return juce::String::fromUTF8 (text, static_cast<int> (length));
}
