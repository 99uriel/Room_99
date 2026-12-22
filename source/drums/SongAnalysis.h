#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include <vector>

/*  Listens to the imported original for the virtual drummer: tempo, where the first bar
    starts, loudness per bar, and (if the drums came as their own stem) a rough copy of
    what the drummer plays: kick, snare, hi-hat and crashes on a 16th grid.

    Result (timeline seconds, already corrected for "Tono y velocidad"):
    { bpm, start, beats, bars, energy:[dB per bar], drumEnergy:[dB]|null,
      chroma:[24 per bar: the 12 pitch classes of each half], voice:[dB]|null, voiceChroma:[24 per bar]|null,
      hits:[bar, step, note, velocity, offset(hundredths of a step), ...] } or { error }. */
namespace room99::drums
{
    struct Source
    {
        juce::File file;
        double offset = 0, length = 0, start = 0;   // in the file's own time
        float gain = 1.0f;
        bool drums = false;
        bool inMix = true;   // false for a stem pulled out of a song that's already in the mix
        bool voice = false;  // the singer on their own: tells the verses and choruses apart
    };

    juce::var analyseSong (juce::AudioFormatManager&, const std::vector<Source>&, double speed, int beatsPerBar,
                           std::function<bool()> shouldStop, std::function<void (double)> progress);
}
