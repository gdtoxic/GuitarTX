#pragma once

#include <JuceHeader.h>

// Русский текст интерфейса: литералы в исходниках - UTF-8 (/utf-8), а juce::String(const char*)
// принимает только ASCII, поэтому такие строки создаются явно из UTF-8
inline juce::String u8text(const char* utf8)
{
    return juce::String::fromUTF8(utf8);
}
