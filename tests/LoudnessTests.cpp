#include "Loudness.h"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace room99::exporter;
using Buffer = juce::AudioBuffer<float>;

static void check (bool ok, const char* message)
{
    if (! ok) throw std::runtime_error (message);
}

static void compare (const Loudness& a, const Loudness& b)
{
    check (a.seconds == b.seconds, "duration");
    check (std::abs (a.lufs - b.lufs) < 1.0e-8, "LUFS");
    check (std::abs (a.samplePeakDb - b.samplePeakDb) < 1.0e-6, "sample peak");
    check (std::abs (a.truePeakDb - b.truePeakDb) < 1.0e-6, "true peak");
}

static Buffer signal (int rate, int channels, int samples)
{
    Buffer audio (channels, samples);
    for (int ch = 0; ch < channels; ++ch)
    {
        auto* out = audio.getWritePointer (ch);
        for (int i = 0; i < samples; ++i)
        {
            const auto t = juce::MathConstants<double>::twoPi * i / rate;
            out[i] = (i / rate) % 7 == 5 ? 0.0f
                   : (float) (0.22 * std::sin ((440 + 17 * ch) * t) + 0.09 * std::cos (3111 * t));
        }
        // A peak between the last two samples exercises flushing the interpolator.
        out[samples - 2] = out[samples - 1] = 1.125f;
    }
    return audio;
}

static void writeWav (const juce::File& file, const Buffer& audio, int rate)
{
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
        .withSampleRate (rate).withNumChannels (audio.getNumChannels()).withBitsPerSample (32)
        .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    for (int i = 0; i < audio.getNumSamples(); i += 16384)
        check (writer && writer->writeFromAudioSampleBuffer (audio, i, std::min (16384, audio.getNumSamples() - i)), "write WAV");
}

static Loudness streamMix (Buffer& audio, int rate, int block)
{
    LoudnessMeter meter (rate, audio.getNumChannels());
    for (int i = 0; i < audio.getNumSamples(); i += block)
    {
        const auto n = std::min (block, audio.getNumSamples() - i);
        Buffer view (audio.getArrayOfWritePointers(), audio.getNumChannels(), i, n);
        meter.process (view, n);
    }
    return meter.finish();
}

static void test()
{
    juce::TemporaryFile missing (".wav");
    compare (measure (missing.getFile()), {});
    Buffer silence (2, 48000);
    silence.clear();
    compare (streamMix (silence, 48000, 337), { -100, -100, -100, 1 });

    // Leading silence can be skipped, but filter history after a signal must still be flushed.
    auto late = signal (48000, 2, 49001);
    late.clear (0, 32768);
    compare (streamMix (late, 48000, 16384), streamMix (late, 48000, 49001));

    for (const int rate : { 44100, 48000, 96000 })
        for (const int channels : { 1, 2 })
            for (const int samples : { rate * 4 / 10 - 1, rate * 4 / 10, rate * 7 + 37 })
            {
                auto audio = signal (rate, channels, samples);
                juce::TemporaryFile wav (".wav");
                writeWav (wav.getFile(), audio, rate);
                const auto full = measure (wav.getFile());
                check (full.seconds == (double) samples / rate, "file duration");
                check ((full.lufs == -100) == (samples < rate * 4 / 10), "400 ms gate");
                check (full.truePeakDb > full.samplePeakDb && full.samplePeakDb > 0, "last peak");
                // Independent reference from the original file meter on main (13c2e5c).
                if (rate == 48000 && channels == 2 && samples == rate * 7 + 37)
                    compare (full, { -12.57930261832, 2.94046480511, 1.02305044895, (double) samples / rate });

                compare (streamMix (audio, rate, 337), full);
                const auto level = measure (wav.getFile(), Measurement::lufsOnly);
                compare (level, { full.lufs, -100, -100, full.seconds });
            }
}

// Isolate measurement from Tracktion rendering. Alternate order and report medians.
static void benchmark()
{
    constexpr int rate = 48000;
    auto audio = signal (rate, 2, rate * 210);
    juce::TemporaryFile wav (".wav");
    writeWav (wav.getFile(), audio, rate);
    const auto reference = measure (wav.getFile());
    std::array<std::vector<double>, 4> times;
    for (int pass = 0; pass < 7; ++pass)
        for (int i = 0; i < 4; ++i)
        {
            const int mode = (i + pass) % 4;
            const auto start = std::chrono::steady_clock::now();
            if (mode == 0) compare (measure (wav.getFile()), reference);
            if (mode == 1) compare (measure (wav.getFile(), Measurement::lufsOnly), { reference.lufs, -100, -100, reference.seconds });
            if (mode == 2)
            {
                juce::TemporaryFile mix (".wav");
                writeWav (mix.getFile(), audio, rate);
                compare (measure (mix.getFile()), reference);
            }
            if (mode == 3) compare (streamMix (audio, rate, 16384), reference);
            const auto elapsed = std::chrono::steady_clock::now() - start;
            times[(size_t) mode].push_back (std::chrono::duration<double, std::milli> (elapsed).count());
        }

    const char* names[] = { "full WAV", "LUFS only", "write + measure WAV", "stream" };
    for (size_t i = 0; i < times.size(); ++i)
    {
        auto& t = times[i];
        std::sort (t.begin(), t.end());
        std::cout << names[i] << ": " << t[t.size() / 2] << " ms\n";
    }
}

int main (int argc, char** argv)
{
    try
    {
        test();
        std::cout << "Loudness tests OK\n";
        if (argc == 2 && std::string (argv[1]) == "--bench") benchmark();
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "Failed: " << e.what() << '\n';
        return 1;
    }
}
