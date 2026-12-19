#pragma once
#include <juce_core/juce_core.h>
#include <functional>

/*  Pulls the drums out of a finished song with Demucs (htdemucs), running offline in the
    Python kept in herramientas/demucs (see tools/separar.py). Takes about 0.7x the song's
    length on the CPU. */
namespace room99::drums
{
    bool separatorInstalled();

    /** Blocking: call it from a background thread. Writes `dest` (44.1 kHz float WAV, the same
        timing as `source`). Returns an empty string, or an error for the user. */
    juce::String separateDrums (const juce::File& source, const juce::File& dest,
                                std::function<bool()> shouldStop, std::function<void (double)> progress);
}
