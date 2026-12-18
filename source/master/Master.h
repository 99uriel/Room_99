#pragma once

#include <tracktion_engine/tracktion_engine.h>

/**
    The song's master: one built-in plugin at the end of the master chain with EQ (graves, medios,
    brillo), glue compression, stereo width, gain and a look-ahead limiter at -1 dB. Presets set the
    knobs; the gain comes from calibrate(), which renders the song and measures it so the export lands
    on the chosen loudness (-14, -11 or -9 LUFS).

    Plugin settings live in the Edit, so they're saved, undoable, and used by every export.
*/
namespace room99::master
{
    namespace te = tracktion;

    /** Once, before any Edit is loaded. */
    void registerPlugin (te::Engine&);

    /** { on, preset, bass, mid, treble, glue, width, target, gain, calibrated } */
    juce::var get (te::Edit&);

    /** Any of: on, preset (fills the knobs), bass, mid, treble (dB), glue (0..1), width (0..1.5), target (LUFS).
        Turning it on takes the assistant's older master chain out. Returns get(). */
    juce::var set (te::Edit&, const juce::var& changes);

    /** Turns it off (the assistant does this when it puts its own chain in). */
    void disable (te::Edit&);

    /** Live output while playing: { lufs (short-term, 3 s), peak (dB), reduction (dB the limiter takes) } or void if off. */
    juce::var meter (te::Edit&);

    /** Renders the song twice to set the gain that reaches the target. With choosePreset it also picks
        the preset from the mix's tone first. The transport must be stopped; done runs on the message thread
        with get() plus { lufs, preset } or { error }. */
    void calibrate (te::Edit&, bool choosePreset, std::function<void (juce::var)> done);
}
