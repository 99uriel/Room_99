#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>

/*  Splits a finished song with Demucs (htdemucs_6s), running offline in the Python kept in
    herramientas/demucs (see tools/separar.py). It writes into `outDir`, with the same timing
    as `source`: voz, guitarra_ritmica, guitarra_lead, bajo, bateria, piano, otros (.wav)
    and info.json. Takes about the song's length on the CPU. */
namespace room99::drums
{
    bool separatorInstalled();

    /** Blocking: call it from a background thread. Returns an empty string, or an error for the user. */
    juce::String separateSong (juce::AudioFormatManager&, const juce::File& source, const juce::File& outDir,
                               std::function<bool()> shouldStop, std::function<void (double)> progress);
}
