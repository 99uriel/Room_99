#pragma once

#include <juce_core/juce_core.h>

namespace room99
{
    /** Encodes a 32/44.1/48 kHz WAV into a 320 kbps MP3 with Windows' own MP3 encoder (Media Foundation).
        Returns an empty string, or a Spanish error message. Safe on a background thread. */
    juce::String encodeMp3 (const juce::File& wav, const juce::File& mp3);
}
