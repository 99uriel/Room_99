#pragma once

#include <juce_core/juce_core.h>

namespace room99
{
    /** True if the file's content isn't one the engine reads as is (WAV, AIFF, FLAC, Ogg, MP3).
        Looks at the first bytes, not at the name: songs taken from the web are often an MP4/AAC
        renamed to .mp3, which the MP3 reader would happily open and play as silence. */
    bool needsDecoding (const juce::File& audio);

    /** Decodes anything Windows can play (m4a, mp4, aac, wma...) to a 24-bit WAV with Media Foundation.
        Returns an empty string, or a Spanish error message. Safe on a background thread. */
    juce::String decodeToWav (const juce::File& audio, const juce::File& wav);
}
