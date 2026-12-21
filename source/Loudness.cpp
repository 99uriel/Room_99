#include "Loudness.h"
#include <optional>

namespace room99::exporter
{
namespace
{
    constexpr double silenceDb = -100.0;

    /** Transposed direct form II biquad on doubles (a0 normalised to 1). */
    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double s1 = 0.0, s2 = 0.0;

        double process (double x) noexcept
        {
            const auto y = b0 * x + s1;
            s1 = b1 * x - a1 * y + s2;
            s2 = b2 * x - a2 * y;
            return y;
        }
    };

    /** The BS.1770-4 K-weighting filter: the "head" high shelf followed by the RLB high-pass,
        designed for any sample rate from the analog prototypes behind the spec's 48 kHz table
        (the same derivation libebur128 uses). At 48 kHz it gives the table's coefficients:
        shelf b = 1.53512485958697, -2.69169618940638, 1.19839281085285, a = -1.69065929318241, 0.73248077421585;
        high-pass b = 1, -2, 1, a = -1.99004745483398, 0.99007225036621. */
    struct KWeighting
    {
        explicit KWeighting (double sampleRate)
        {
            const auto pi = juce::MathConstants<double>::pi;

            {
                const double f0 = 1681.974450955533, gainDb = 3.999843853973347, q = 0.7071752369554196;
                const auto k  = std::tan (pi * f0 / sampleRate);
                const auto vh = std::pow (10.0, gainDb / 20.0);
                const auto vb = std::pow (vh, 0.4996667741545416);
                const auto a0 = 1.0 + k / q + k * k;

                shelf.b0 = (vh + vb * k / q + k * k) / a0;
                shelf.b1 = 2.0 * (k * k - vh) / a0;
                shelf.b2 = (vh - vb * k / q + k * k) / a0;
                shelf.a1 = 2.0 * (k * k - 1.0) / a0;
                shelf.a2 = (1.0 - k / q + k * k) / a0;
            }

            {
                const double f0 = 38.13547087602444, q = 0.5003270373238773;
                const auto k  = std::tan (pi * f0 / sampleRate);
                const auto a0 = 1.0 + k / q + k * k;

                highPass.b0 = 1.0;
                highPass.b1 = -2.0;
                highPass.b2 = 1.0;
                highPass.a1 = 2.0 * (k * k - 1.0) / a0;
                highPass.a2 = (1.0 - k / q + k * k) / a0;
            }
        }

        double process (double x) noexcept    { return highPass.process (shelf.process (x)); }

        Biquad shelf, highPass;
    };

    /** Gated integrated loudness (BS.1770-4) from the K-weighted energy of consecutive
        100 ms steps: each 400 ms gating block is four consecutive steps (75 % overlap). */
    double integratedLoudness (const std::vector<double>& stepEnergies, int stepLength)
    {
        std::vector<double> blockPowers;

        for (size_t j = 3; j < stepEnergies.size(); ++j)
            blockPowers.push_back ((stepEnergies[j - 3] + stepEnergies[j - 2] + stepEnergies[j - 1] + stepEnergies[j])
                                     / (4.0 * stepLength));

        // The gates compare loudness, -0.691 + 10 log10 (power). Comparing the powers instead
        // gives the same answer without taking the log of a silent block.
        const auto loudnessOf = [] (double power) { return -0.691 + 10.0 * std::log10 (power); };

        const auto meanPowerAbove = [&blockPowers] (double threshold)
        {
            double sum = 0.0;
            int count = 0;

            for (auto p : blockPowers)
            {
                if (p > threshold)
                {
                    sum += p;
                    ++count;
                }
            }

            return count > 0 ? sum / count : 0.0;
        };

        const auto absoluteGate = std::pow (10.0, (-70.0 + 0.691) / 10.0);
        const auto ungated = meanPowerAbove (absoluteGate);

        if (ungated <= 0.0)
            return silenceDb; // nothing above -70 LUFS, or shorter than one 400 ms block

        const auto relativeGate = ungated / 10.0; // -10 LU below the absolute-gated loudness

        // The loudest block always passes both gates, so this mean is never zero.
        return loudnessOf (meanPowerAbove (std::max (absoluteGate, relativeGate)));
    }

}

/** True peak (BS.1770-4 Annex 2): each sample plus three points between samples, from a 4x
    polyphase interpolator of 48 taps per phase (Lanczos-windowed sinc). Points between two
    samples that are both under half the peak found so far are skipped: no real signal
    overshoots its neighbours by 6 dB. Several times cheaper than a general oversampler. */
struct TruePeakMeter
{
    static constexpr int taps = 48;
    float phase[3][taps];
    std::vector<std::array<float, taps * 2>> history;   // per channel, doubled so a window is contiguous
    int at = 0;
    float peak = 0.0f;

    explicit TruePeakMeter (int numChannels) : history ((size_t) numChannels)
    {
        const auto sinc = [] (double x) { return std::abs (x) < 1.0e-9 ? 1.0 : std::sin (juce::MathConstants<double>::pi * x) / (juce::MathConstants<double>::pi * x); };

        for (int p = 0; p < 3; ++p)
        {
            const double frac = (p + 1) * 0.25;
            double sum = 0.0;
            double h[taps];

            for (int k = 0; k < taps; ++k)
            {
                const double t = k - (taps / 2 - 1) - frac;   // the point sits between the two middle taps
                h[k] = sinc (t) * sinc (t / (taps / 2));
                sum += h[k];
            }

            for (int k = 0; k < taps; ++k)
                phase[p][k] = (float) (h[k] / sum);
        }

        for (auto& h : history)
            h.fill (0.0f);
    }

    void process (const float* const* data, int numChannels, int numSamples)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            for (int ch = 0; ch < numChannels; ++ch)
            {
                auto& h = history[(size_t) ch];
                h[(size_t) at] = h[(size_t) (at + taps)] = data[ch][i];
                const float* w = h.data() + at + 1;   // the last `taps` samples, oldest first

                if (std::max (std::abs (w[taps / 2 - 1]), std::abs (w[taps / 2])) < 0.5f * peak)
                    continue;

                for (auto& c : phase)
                {
                    float y = 0.0f;
                    for (int k = 0; k < taps; ++k)
                        y += w[k] * c[k];
                    peak = std::max (peak, std::abs (y));
                }
            }

            at = (at + 1) % taps;
        }
    }
};

struct LoudnessMeter::Impl
{
    Impl (double rate, int channels, Measurement mode)
        : sampleRate (rate), numChannels (channels),
          stepLength (std::max (1, juce::roundToInt (rate * 0.1))),
          filters ((size_t) channels, KWeighting (rate))
    {
        if (mode == Measurement::full)
            truePeak.emplace (channels);
    }

    const double sampleRate;
    const int numChannels, stepLength;
    std::vector<KWeighting> filters;
    std::vector<double> stepEnergies;
    double energy = 0.0;
    int samplesInStep = 0;
    juce::int64 samples = 0;
    float samplePeak = 0.0f;
    std::optional<TruePeakMeter> truePeak;

    void process (const juce::AudioBuffer<float>& buffer, int numSamples)
    {
        jassert (buffer.getNumChannels() == numChannels && numSamples <= buffer.getNumSamples());
        const juce::ScopedNoDenormals noDenormals;
        const auto* const* data = buffer.getArrayOfReadPointers();
        samples += numSamples;
        if (truePeak)
        {
            samplePeak = std::max (samplePeak, buffer.getMagnitude (0, numSamples));
            // Until the first non-silent block the interpolation history is still all zeros.
            if (samplePeak > 0.0f)
                truePeak->process (data, numChannels, numSamples);
        }

        for (int i = 0; i < numSamples; ++i)
        {
            for (int ch = 0; ch < numChannels; ++ch)
            {
                const auto y = filters[(size_t) ch].process (data[ch][i]);
                energy += y * y;
            }

            // Only complete steps count; a partial one at the very end is dropped, as the spec says.
            if (++samplesInStep == stepLength)
            {
                stepEnergies.push_back (energy);
                energy = 0.0;
                samplesInStep = 0;
            }
        }
    }

    Loudness finish()
    {
        const juce::ScopedNoDenormals noDenormals;
        Loudness result;
        result.lufs = integratedLoudness (stepEnergies, stepLength);
        result.seconds = (double) samples / sampleRate;
        if (truePeak)
        {
            // Flush the last window, including any overshoot after the final sample.
            juce::AudioBuffer<float> tail (numChannels, TruePeakMeter::taps);
            tail.clear();
            truePeak->process (tail.getArrayOfReadPointers(), numChannels, TruePeakMeter::taps);
            result.truePeakDb = juce::Decibels::gainToDecibels ((double) std::max (truePeak->peak, samplePeak), silenceDb);
            result.samplePeakDb = juce::Decibels::gainToDecibels ((double) samplePeak, silenceDb);
        }
        return result;
    }
};

LoudnessMeter::LoudnessMeter (double rate, int channels, Measurement mode)
    : impl (std::make_unique<Impl> (rate, channels, mode)) {}

LoudnessMeter::~LoudnessMeter() = default;

void LoudnessMeter::process (const juce::AudioBuffer<float>& buffer, int numSamples)
{
    impl->process (buffer, numSamples);
}

Loudness LoudnessMeter::finish() { return impl->finish(); }

Loudness measure (const juce::File& audioFile, Measurement mode)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (audioFile));

    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->numChannels == 0)
        return {};

    const auto sampleRate  = reader->sampleRate;
    const auto numChannels = (int) reader->numChannels;
    constexpr int chunkSize = 16384;

    LoudnessMeter meter (sampleRate, numChannels, mode);
    juce::AudioBuffer<float> buffer (numChannels, chunkSize);
    for (juce::int64 pos = 0; pos < reader->lengthInSamples; pos += chunkSize)
    {
        const auto numSamples = (int) std::min ((juce::int64) chunkSize, reader->lengthInSamples - pos);

        if (! reader->read (buffer.getArrayOfWritePointers(), numChannels, pos, numSamples))
            return {};

        meter.process (buffer, numSamples);
    }

    return meter.finish();
}
}
