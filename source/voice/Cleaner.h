#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace room99::voice
{
    struct Options
    {
        bool noise = true;      // DeepFilterNet: background noise
        bool echo  = false;     // DeepFilterNet's post-filter: a drier, closer voice
        bool level = true;      // classic: high-pass, leveler, compressor, presence
        int strength = 1;       // 0 suave, 1 media, 2 fuerte
    };

    /** The deep-filter command-line tool, or a non-existent file if it isn't installed. */
    juce::File deepFilterExe();

    /** Replaces `file` with a WAV of the buffer: 32 bits means floating point. */
    bool writeWav (const juce::File& file, const juce::AudioBuffer<float>&, double rate, int bits);

    /** Reads `length` seconds of `source` from `offset`, cleans it and writes `dest` (48 kHz, 24-bit WAV).
        Blocking: call it from a background thread. Returns an empty string, or an error for the user.
        `shouldStop` is polled while the AI runs. */
    juce::String clean (juce::AudioFormatManager&, const juce::File& source, double offset, double length,
                        const Options&, const juce::File& dest, std::function<bool()> shouldStop);
}
