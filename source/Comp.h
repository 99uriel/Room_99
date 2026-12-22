#pragma once

#include <tracktion_engine/tracktion_engine.h>

/** Which take sounds where. The takes of a track are clips on top of each other, all but one silenced.
    Choosing a stretch of a take cuts the clips there: every take stays whole as a row of pieces, some
    sounding and some silenced, and the pieces join again as soon as they sound (or not) alike. */
namespace room99::comp
{
    namespace te = tracktion;

    inline const juce::Identifier trimmedProperty ("room99Trimmed");   // seconds of the WAV cut from the start of a take on purpose

    /** Two takes are alternatives when they share more than 2 s of the song, or half of the shorter one.
        Neighbours that only touch both keep playing. The UI uses the same rule (overlaps, in timeline.js).
        Pieces of a take don't get that margin: only one of them sounds at any point. */
    bool takesOverlap (te::Clip& a, te::Clip& b);

    /** A cut in the middle of a sound clicks: 5 ms of fade on every open edge. */
    void softenCuts (te::ClipTrack&);

    /** From `start` to `end` this take sounds and the others don't; the rest of the song stays as it was.
        False when the take has nothing there. */
    bool choose (te::ClipTrack&, te::Clip& take, double start, double end);

    /** This clip sounds and silences what it covers. */
    void play (te::ClipTrack&, te::Clip&);

    /** Edits that keep the combination whole: what they uncover goes on with the take next to it, or with another one. */
    void remove (te::ClipTrack&, te::Clip&);
    void move (te::ClipTrack&, te::Clip&, te::ClipPosition);
    void trim (te::ClipTrack&, te::Clip&, double start, double end);

    /** Takes the clip to another track, where it sounds. Its place stays silent: an older take playing
        there would double what was moved. False (and nothing changes) if it can't go there. */
    bool moveTo (te::ClipTrack& from, te::Clip&, te::ClipTrack& to, te::ClipPosition);
}
