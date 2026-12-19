#include "Cleaner.h"
#include "BuildPaths.h"

namespace room99::voice
{
namespace
{
    juce::String u8text (const char* s) { return juce::String::fromUTF8 (s); }

    constexpr double aiRate = 48000.0;   // DeepFilterNet only works at 48 kHz

    juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& in, double fromRate, double toRate)
    {
        if (std::abs (fromRate - toRate) < 1.0)
            return in;

        auto ratio = fromRate / toRate;
        auto outLen = (int) std::ceil (in.getNumSamples() / ratio);
        juce::AudioBuffer<float> out (in.getNumChannels(), outLen);

        for (int ch = 0; ch < in.getNumChannels(); ++ch)
        {
            juce::LagrangeInterpolator interp;
            interp.process (ratio, in.getReadPointer (ch), out.getWritePointer (ch), outLen,
                            in.getNumSamples(), 0);
        }

        return out;
    }

    bool writeWav (const juce::File& f, const juce::AudioBuffer<float>& b, double rate, int bits)
    {
        f.deleteFile();
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());

        if (os == nullptr)
            return false;

        juce::WavAudioFormat wav;
        auto opts = juce::AudioFormatWriterOptions{}.withSampleRate (rate)
                                                     .withNumChannels (b.getNumChannels())
                                                     .withBitsPerSample (bits)
                                                     .withSampleFormat (bits == 32 ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                                                                   : juce::AudioFormatWriterOptions::SampleFormat::integral);
        auto w = wav.createWriterFor (os, opts);

        if (w == nullptr)
            return false;

        return w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }

    /** Runs deep-filter over `audio` (48 kHz) in place. */
    juce::String runAi (juce::AudioBuffer<float>& audio, juce::AudioFormatManager& formats,
                        const Options& o, const std::function<bool()>& shouldStop)
    {
        auto exe = deepFilterExe();

        if (! exe.existsAsFile())
            return u8text ("No encuentro el limpiador con IA (DeepFilterNet) en la carpeta herramientas.");

        auto work = juce::File::getSpecialLocation (juce::File::tempDirectory)
                        .getNonexistentChildFile ("room99-limpiar", "", false);
        work.createDirectory();
        struct Cleanup { juce::File d; ~Cleanup() { d.deleteRecursively(); } } cleanup { work };

        auto in = work.getChildFile ("voz.wav");
        auto outDir = work.getChildFile ("out");

        if (! writeWav (in, audio, aiRate, 32))
            return u8text ("No pude preparar el audio para limpiarlo.");

        // Noise: how much quieter the noise may get. Echo: the post-filter, which also dries the room.
        static const char* atten[] = { "12", "24", "100" };
        static const char* beta[]  = { "0.02", "0.04", "0.08" };
        auto s = juce::jlimit (0, 2, o.strength);

        juce::StringArray args { exe.getFullPathName(), "-D", "-a", o.noise ? atten[s] : "6", "-o", outDir.getFullPathName() };

        if (o.echo)
            args.addArray ({ "--pf", "--pf-beta", beta[s] });

        args.add (in.getFullPathName());

        juce::ChildProcess proc;

        if (! proc.start (args, 0))
            return u8text ("No pude arrancar el limpiador con IA.");

        auto deadline = juce::Time::getMillisecondCounter() + 60000 + (juce::uint32) (audio.getNumSamples() / aiRate * 3000.0);

        while (proc.isRunning())
        {
            if (shouldStop() || juce::Time::getMillisecondCounter() > deadline)
            {
                proc.kill();
                return shouldStop() ? juce::String() : u8text ("El limpiador tardó demasiado.");
            }

            juce::Thread::sleep (40);
        }

        if (proc.getExitCode() != 0)
            return u8text ("El limpiador con IA falló (código ") + juce::String (proc.getExitCode()) + ").";

        std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (outDir.getChildFile ("voz.wav")));

        if (r == nullptr)
            return u8text ("El limpiador con IA no devolvió audio.");

        // The tool may trim a few ms at the end: keep the take's exact length.
        auto n = audio.getNumSamples();
        audio.clear();
        r->read (&audio, 0, (int) juce::jmin ((juce::int64) n, r->lengthInSamples), 0, true, audio.getNumChannels() > 1);
        return {};
    }

    /** High-pass, a slow leveler, a compressor, presence, and peaks at -1 dBFS. */
    void level (juce::AudioBuffer<float>& b, double rate, int strength)
    {
        const juce::ScopedNoDenormals noDenormals;
        auto numCh = b.getNumChannels(), n = b.getNumSamples();
        auto s = juce::jlimit (0, 2, strength);

        auto filter = [&] (const juce::IIRCoefficients& c)
        {
            for (int ch = 0; ch < numCh; ++ch)
            {
                juce::IIRFilter f;
                f.setCoefficients (c);
                f.processSamples (b.getWritePointer (ch), n);
            }
        };

        filter (juce::IIRCoefficients::makeHighPass (rate, 80.0, 0.707));
        filter (juce::IIRCoefficients::makePeakFilter (rate, 300.0, 1.0, juce::Decibels::decibelsToGain (-1.5f)));

        // Leveler: brings quiet and loud phrases closer, without lifting the silences.
        {
            const float maxGainDb[] = { 6.0f, 9.0f, 12.0f };
            const float target = -20.0f;
            auto win = (int) (rate * 0.4);
            auto numWin = (size_t) (n / win + 2);
            std::vector<float> rmsAt (numWin, -100.0f), gainAt (numWin, 0.0f);

            for (size_t w = 0; w < numWin; ++w)
            {
                auto start = (int) w * win, len = juce::jmin (win, n - start);
                double sum = 0;

                for (int ch = 0; ch < numCh && len > 0; ++ch)
                    for (int i = 0; i < len; ++i)
                        sum += juce::square (b.getSample (ch, start + i));

                if (len > 0)
                    rmsAt[w] = juce::Decibels::gainToDecibels ((float) std::sqrt (sum / (len * numCh)), -100.0f);
            }

            // Silences and leftover noise sit well below the singing: they keep the gain they had.
            auto loudest = *std::max_element (rmsAt.begin(), rmsAt.end());
            auto gate = juce::jmax (-45.0f, loudest - 24.0f);
            float g = 0.0f;

            for (size_t w = 0; w < numWin; ++w)
            {
                if (rmsAt[w] > gate)
                    g = juce::jlimit (-maxGainDb[s], maxGainDb[s], (target - rmsAt[w]) * 0.7f);
                else
                    g = juce::jmin (g, 0.0f);

                gainAt[w] = g;
            }

            auto smooth = 1.0f - std::exp (-1.0f / (float) (rate * 0.25));
            float cur = gainAt.empty() ? 0.0f : gainAt[0];

            for (int i = 0; i < n; ++i)
            {
                cur += (gainAt[(size_t) (i / win)] - cur) * smooth;
                auto lin = juce::Decibels::decibelsToGain (cur);

                for (int ch = 0; ch < numCh; ++ch)
                    b.getWritePointer (ch)[i] *= lin;
            }
        }

        // Compressor, stereo-linked.
        {
            const float ratio[] = { 2.0f, 3.0f, 4.0f };
            const float thresh = -18.0f;
            auto att = std::exp (-1.0f / (float) (rate * 0.005)), rel = std::exp (-1.0f / (float) (rate * 0.12));
            float env = 0.0f;

            for (int i = 0; i < n; ++i)
            {
                float peak = 0.0f;
                for (int ch = 0; ch < numCh; ++ch)
                    peak = juce::jmax (peak, std::abs (b.getSample (ch, i)));

                env = peak > env ? att * env + (1 - att) * peak : rel * env + (1 - rel) * peak;
                auto over = juce::Decibels::gainToDecibels (env, -100.0f) - thresh;

                if (over > 0)
                {
                    auto lin = juce::Decibels::decibelsToGain (-over * (1.0f - 1.0f / ratio[s]));
                    for (int ch = 0; ch < numCh; ++ch)
                        b.getWritePointer (ch)[i] *= lin;
                }
            }
        }

        const float presence[] = { 1.5f, 2.5f, 3.5f };
        filter (juce::IIRCoefficients::makePeakFilter (rate, 3500.0, 0.9, juce::Decibels::decibelsToGain (presence[s])));

        auto peak = b.getMagnitude (0, n);
        if (peak > 0.0001f)
            b.applyGain (juce::Decibels::decibelsToGain (-1.0f) / peak);
    }
}

juce::File deepFilterExe()
{
    return juce::File (ROOM99_ROOT_DIR).getSiblingFile ("herramientas")
             .getChildFile ("deepfilternet/deep-filter-0.5.6-x86_64-pc-windows-msvc.exe");
}

juce::String clean (juce::AudioFormatManager& formats, const juce::File& source, double offset, double length,
                    const Options& o, const juce::File& dest, std::function<bool()> shouldStop)
{
    std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (source));

    if (r == nullptr || r->sampleRate <= 0)
        return u8text ("No pude abrir el audio de la toma.");

    auto start = juce::jmax ((juce::int64) 0, (juce::int64) (offset * r->sampleRate));
    auto len = (int) juce::jmin ((juce::int64) (length * r->sampleRate), r->lengthInSamples - start);

    if (len < (int) (r->sampleRate * 0.2))
        return u8text ("La toma es demasiado corta para limpiarla.");

    juce::AudioBuffer<float> audio ((int) juce::jlimit (1u, 2u, r->numChannels), len);
    r->read (&audio, 0, len, start, true, audio.getNumChannels() > 1);
    audio = resample (audio, r->sampleRate, aiRate);

    if (o.noise || o.echo)
    {
        auto err = runAi (audio, formats, o, shouldStop);

        if (err.isNotEmpty() || shouldStop())
            return err;
    }

    if (o.level)
        level (audio, aiRate, o.strength);

    if (! writeWav (dest, audio, aiRate, 24))
        return u8text ("No pude guardar la voz limpia.");

    return {};
}
}
