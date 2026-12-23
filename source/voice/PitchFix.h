#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace room99::voice
{
    struct PitchOptions
    {
        int tonic = -1;             // 0 = Do ... 11 = Si; -1 = every note (chromatic)
        bool minor = false;
        double tuningCents = 0.0;   // how far the song itself is from A = 440 Hz
        int strength = 1;           // 0 suave, 1 media, 2 fuerte, 3 robot (every instant on the note, no vibrato or slides)
    };

    /** What the take sings, every `step` seconds, as MIDI notes in the song's tuning (0 = no pitch). */
    struct PitchLine
    {
        double step = 0.0;
        std::vector<float> before, after;
        double centsBefore = 0.0, centsAfter = 0.0;   // mean distance from the note centres to their targets
    };

    /** Corrects `audio` in place: each sung note is moved as a whole towards its note of the scale, so
        vibrato and slides stay. Pitch-synchronous overlap-add: the formants, the length and the timing
        don't change, and whatever has no pitch (consonants, breaths, silence) is left untouched.
        Returns false if there is nothing sung in it (or it was stopped). */
    bool fixPitch (juce::AudioBuffer<float>& audio, double rate, const PitchOptions&, PitchLine&,
                   const std::function<bool()>& shouldStop);

    /** fixPitch over `length` seconds of `source` from `offset`, written to `dest` at the same rate.
        Blocking: call it from a background thread. Returns an empty string, or an error for the user. */
    juce::String tune (juce::AudioFormatManager&, const juce::File& source, double offset, double length,
                       const PitchOptions&, const juce::File& dest, PitchLine&, std::function<bool()> shouldStop);
}
