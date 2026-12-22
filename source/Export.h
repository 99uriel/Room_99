#pragma once

#include <tracktion_engine/tracktion_engine.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include "Clip.h"

namespace room99::exporter
{
    namespace te = tracktion;

    /** Result shape of docs/CONTRATO.md ExportResult, as a juce::var (DynamicObject). */
    struct Loudness { double lufs = -100.0, truePeakDb = -100.0, samplePeakDb = -100.0, seconds = 0.0; };

    /** Measures integrated loudness (ITU-R BS.1770-4 / EBU R128: K-weighting, 400 ms blocks with 75 % overlap,
        absolute gate -70 LUFS, relative gate -10 LU), true peak (4x oversampled, dBTP) and sample peak of an audio file.
        Every channel is weighted 1.0, which is right for the mono and stereo files Room 99 deals with.
        -100 means silence (or nothing above the gates); an unreadable file gives the defaults (seconds = 0).
        With peaks = false it skips both peaks (they stay at -100) and takes about a third as long.
        Safe to call from a background thread. */
    Loudness measure (const juce::File& audioFile, bool peaks = true);

    /** Asks the user where to save (FileChooser, default name "<session name>.wav" in the user's Music folder,
        remembering the last folder), renders the whole Edit (from 0 to the end of its last clip, plus a 1 s tail)
        to a 24-bit stereo WAV at the device sample rate (or 48 kHz if none), reporting progress 0..1 through
        `progress` (called on the message thread, at most ~20 times per second), measures it with measure(), and calls
        `done` on the message thread (with mp3, it renders a 16-bit WAV and encodes it to a 320 kbps MP3) with the ExportResult var, or with a void var if the user cancelled, or with a var
        holding { error: "<Spanish message>" } on failure. Must not block the message thread for the whole render:
        run the render on a background thread or use Tracktion's async render job, and keep the Edit alive / safe
        (the caller keeps the Edit alive; stop playback before rendering if Tracktion requires it). */
    void exportWav (te::Edit& edit, const juce::String& sessionName, bool mp3,
                    std::function<void (double progress)> progress,
                    std::function<void (juce::var result)> done);

    /** Like exportWav, but renders options.start..end and saves it as a vertical MP4 for social apps (see clip::makeVideo). */
    void exportClip (te::Edit& edit, const juce::String& sessionName, const clip::Options& options,
                     std::function<void (double progress)> progress,
                     std::function<void (juce::var result)> done);
}
