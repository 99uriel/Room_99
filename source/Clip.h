#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>

namespace room99::clip
{
    struct Options
    {
        double start = 0.0, end = 30.0;   // seconds of the song
        juce::String title, subtitle;
        juce::File photo;                 // none = Room 99 background with the pedal
    };

    /** Turns the rendered piece of the song into a vertical 1080x1920, 30 fps MP4 (H.264 + AAC 192 kbps)
        with Windows' own encoders: 0.5 s fades, loudness to -14 LUFS (peak under -1 dBTP), title,
        a waveform that fills in as it plays, progress bar and the ROOM 99 mark.
        `progress` goes 0..1. Returns an empty string or a Spanish error. Runs on a background thread. */
    juce::String makeVideo (const juce::File& renderedWav, const juce::File& mp4, const Options&, std::atomic<double>& progress);
}
