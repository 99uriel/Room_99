#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace room99::exporter
{
    /** Result shape of docs/CONTRATO.md ExportResult, as a juce::var (DynamicObject). */
    struct Loudness { double lufs = -100.0, truePeakDb = -100.0, samplePeakDb = -100.0, seconds = 0.0; };

    enum class Measurement { full, lufsOnly };

    /** Accumulates consecutive blocks of a mix without a temporary file.
        Use on a worker thread and call finish once after the last block. */
    class LoudnessMeter
    {
    public:
        LoudnessMeter (double sampleRate, int channels, Measurement = Measurement::full);
        ~LoudnessMeter();
        void process (const juce::AudioBuffer<float>&, int numSamples);
        Loudness finish();

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

    /** Measures integrated loudness (ITU-R BS.1770-4 / EBU R128: K-weighting, 400 ms blocks with 75 % overlap,
        absolute gate -70 LUFS, relative gate -10 LU), true peak (4x oversampled, dBTP) and sample peak of an audio file.
        Every channel is weighted 1.0, which is right for the mono and stereo files Room 99 deals with.
        -100 means silence (or nothing above the gates); an unreadable file gives the defaults (seconds = 0).
        In lufsOnly mode both peak fields stay at -100. Safe to call from a background thread. */
    Loudness measure (const juce::File& audioFile, Measurement = Measurement::full);
}
