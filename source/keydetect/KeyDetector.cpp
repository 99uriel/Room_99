#include "KeyDetector.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numeric>
#include <utility>

namespace room99::keydetect
{
namespace
{
    using Chroma = std::array<double, 12>;
    using Scores = std::array<double, 24>;   // 0..11 = C..B major, 12..23 = C..B minor

    constexpr double pi = juce::MathConstants<double>::pi;

    //==============================================================================
    // Analysis settings
    constexpr double analysisRate       = 11025.0;             // mono mix rate
    constexpr int    fftOrder           = 13;
    constexpr int    fftSize            = 1 << fftOrder;       // 0.74 s at 11025 Hz, 1.35 Hz per bin
    constexpr int    hopSize            = fftSize / 4;         // 0.19 s
    constexpr double maxTimelineSeconds = 20.0 * 60.0;
    constexpr double minPeakHz = 50.0, maxPeakHz = 3500.0;     // spectral peaks used for chroma
    constexpr double minTuningHz = 80.0, maxTuningHz = 2500.0;
    constexpr int    maxPeaksPerFrame   = 60;
    constexpr double silenceDb          = -70.0;               // frames quieter than this are skipped
    constexpr double dynamicRangeDb     = 60.0;                // peaks further under the frame max are ignored
    constexpr double levelExponent      = 0.5;                 // peak weight = (amplitude / frame max) ^ 0.5
    constexpr int    numHarmonics       = 4;                   // sub-harmonic summation (HPCP style)
    constexpr double harmonicDecay      = 0.6;
    constexpr double softmaxTemperature = 0.05;

    // Key changes
    constexpr double windowSeconds      = 20.0;
    constexpr double windowHopSeconds   = 10.0;
    constexpr double switchPenalty      = 0.6;   // in summed correlation units, see findSections()
    constexpr double minSectionSeconds  = 25.0;

    //==============================================================================
    // Krumhansl-Kessler probe-tone profiles (C major / C minor).
    constexpr Chroma majorProfile { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    constexpr Chroma minorProfile { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

    //==============================================================================
    juce::String text (const char* utf8)     { return juce::String::fromUTF8 (utf8); }

    juce::var makeObject (std::initializer_list<std::pair<const char*, juce::var>> props)
    {
        auto* o = new juce::DynamicObject();

        for (auto& [key, value] : props)
            o->setProperty (key, value);

        return juce::var (o);
    }

    juce::var errorResult (const char* utf8)  { return makeObject ({ { "error", text (utf8) } }); }
    juce::var cancelledResult()               { return makeObject ({ { "cancelled", true } }); }

    double round1 (double v)  { return std::round (v * 10.0) / 10.0; }
    double round2 (double v)  { return std::round (v * 100.0) / 100.0; }

    //==============================================================================
    /** Anti-alias low-pass (8th-order Butterworth as 4 biquads) + linear interpolation
        to analysisRate. Fed block by block; emits (outputIndex, value). */
    class Resampler
    {
    public:
        Resampler (double sourceRate, double targetRate)
            : step (sourceRate / targetRate),
              filtering (sourceRate > targetRate * 1.05)
        {
            if (! filtering)
                return;

            const double qs[] = { 0.50980, 0.60134, 0.89998, 2.56292 };
            const double w0 = 2.0 * pi * (0.38 * targetRate) / sourceRate;
            const double cw = std::cos (w0), sw = std::sin (w0);

            for (size_t i = 0; i < sections.size(); ++i)
            {
                const double alpha = sw / (2.0 * qs[i]);
                const double a0 = 1.0 + alpha;
                auto& s = sections[i];
                s.b0 = (1.0 - cw) * 0.5 / a0;
                s.b1 = (1.0 - cw) / a0;
                s.b2 = s.b0;
                s.a1 = -2.0 * cw / a0;
                s.a2 = (1.0 - alpha) / a0;
            }
        }

        template <typename Output>
        void push (const float* input, int numSamples, Output&& output)
        {
            if (numSamples <= 0)
                return;

            filtered.resize ((size_t) numSamples);

            for (int i = 0; i < numSamples; ++i)
            {
                double v = input[i];

                if (filtering)
                    for (auto& s : sections)
                        v = s.process (v);

                filtered[(size_t) i] = (float) v;
            }

            const auto blockStart = consumed, blockEnd = consumed + numSamples;

            for (;;)
            {
                const double pos = (double) nextOutput * step;
                const auto i0 = (juce::int64) pos;

                if (i0 + 1 >= blockEnd)
                    break;

                const float a = i0 < blockStart ? previous : filtered[(size_t) (i0 - blockStart)];
                const float b = filtered[(size_t) (i0 + 1 - blockStart)];
                output (nextOutput, a + (float) (pos - (double) i0) * (b - a));
                ++nextOutput;
            }

            previous = filtered.back();
            consumed = blockEnd;
        }

    private:
        struct Biquad
        {
            double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

            double process (double x) noexcept
            {
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                return y;
            }
        };

        std::array<Biquad, 4> sections;
        std::vector<float> filtered;
        double step;
        bool filtering;
        juce::int64 consumed = 0, nextOutput = 0;
        float previous = 0.0f;
    };

    //==============================================================================
    /** Plain iterative radix-2 complex FFT (juce_dsp isn't linked). */
    class FFT
    {
    public:
        explicit FFT (int order) : size (1 << order), twiddles ((size_t) size / 2), reversed ((size_t) size)
        {
            for (int i = 0; i < size / 2; ++i)
                twiddles[(size_t) i] = std::polar (1.0f, (float) (-2.0 * pi * i / size));

            for (int i = 0; i < size; ++i)
            {
                int r = 0;

                for (int b = 0; b < order; ++b)
                    if ((i >> b) & 1)
                        r |= 1 << (order - 1 - b);

                reversed[(size_t) i] = r;
            }
        }

        void perform (std::vector<std::complex<float>>& x) const
        {
            for (int i = 0; i < size; ++i)
                if (const int r = reversed[(size_t) i]; r > i)
                    std::swap (x[(size_t) i], x[(size_t) r]);

            for (int len = 2; len <= size; len <<= 1)
            {
                const int half = len / 2, stride = size / len;

                for (int start = 0; start < size; start += len)
                {
                    for (int k = 0; k < half; ++k)
                    {
                        auto& a = x[(size_t) (start + k)];
                        auto& b = x[(size_t) (start + k + half)];
                        const auto t = b * twiddles[(size_t) (k * stride)];
                        b = a - t;
                        a += t;
                    }
                }
            }
        }

    private:
        int size;
        std::vector<std::complex<float>> twiddles;
        std::vector<int> reversed;
    };

    //==============================================================================
    // Keys and names

    struct KeyProfiles
    {
        std::array<Chroma, 24> unit {};   // zero-mean, unit-norm profile of each key, indexed by pitch class

        KeyProfiles()
        {
            for (int k = 0; k < 24; ++k)
            {
                const auto& p = k < 12 ? majorProfile : minorProfile;
                const int tonic = k % 12;
                const double mean = std::accumulate (p.begin(), p.end(), 0.0) / 12.0;
                double norm = 0.0;

                for (int i = 0; i < 12; ++i)
                {
                    const double v = p[(size_t) ((i - tonic + 12) % 12)] - mean;
                    unit[(size_t) k][(size_t) i] = v;
                    norm += v * v;
                }

                for (auto& v : unit[(size_t) k])
                    v /= std::sqrt (norm);
            }
        }
    };

    const KeyProfiles& profiles()
    {
        static const KeyProfiles p;
        return p;
    }

    /** Pearson correlation of a chroma vector with each of the 24 key profiles. */
    Scores correlate (const Chroma& c)
    {
        Scores r {};
        const double mean = std::accumulate (c.begin(), c.end(), 0.0) / 12.0;
        double norm = 0.0;

        for (auto v : c)
            norm += (v - mean) * (v - mean);

        if (norm <= 1.0e-12)
            return r;

        norm = std::sqrt (norm);

        for (size_t k = 0; k < 24; ++k)
        {
            double dot = 0.0;

            for (size_t i = 0; i < 12; ++i)
                dot += (c[i] - mean) * profiles().unit[k][i];

            r[k] = dot / norm;
        }

        return r;
    }

    int best (const Scores& s)
    {
        return (int) (std::max_element (s.begin(), s.end()) - s.begin());
    }

    Scores probabilities (const Scores& s)
    {
        Scores p {};
        const double top = s[(size_t) best (s)];
        double sum = 0.0;

        for (size_t k = 0; k < 24; ++k)
            sum += (p[k] = std::exp ((s[k] - top) / softmaxTemperature));

        for (auto& v : p)
            v /= sum;

        return p;
    }

    bool isMinor (int key)    { return key >= 12; }
    int tonicOf (int key)     { return key % 12; }
    int relativeOf (int key)  { return isMinor (key) ? (tonicOf (key) + 3) % 12 : 12 + (tonicOf (key) + 9) % 12; }

    const char* const majorTonics[] = { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    const char* const minorTonics[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "Bb", "B" };

    juce::String tonicEnglish (int key)  { return isMinor (key) ? minorTonics[tonicOf (key)] : majorTonics[tonicOf (key)]; }

    /** "Bb" -> "Sib", "F#" -> "Fa#", "C" -> "Do". */
    juce::String noteSpanish (const juce::String& english)
    {
        static const char* const names[] = { "Do", "Re", "Mi", "Fa", "Sol", "La", "Si" };
        const int letter = juce::String ("CDEFGAB").indexOfChar (english[0]);
        return letter < 0 ? english : juce::String (names[letter]) + english.substring (1);
    }

    juce::String keyEnglish (int key)    { return tonicEnglish (key) + (isMinor (key) ? "m" : ""); }
    juce::String keySpanish (int key)    { return noteSpanish (tonicEnglish (key)) + (isMinor (key) ? " menor" : " mayor"); }

    struct Chord { juce::String english, spanish, degree; };

    /** Diatonic triads, spelled from the key's own letters (F# major has E#dim, not Fdim).
        Minor keys also get the major V of harmonic minor, which most songs use. */
    std::vector<Chord> diatonicChords (int key)
    {
        static const int naturalPc[] = { 0, 2, 4, 5, 7, 9, 11 };
        static const int majorSteps[] = { 0, 2, 4, 5, 7, 9, 11 };
        static const int minorSteps[] = { 0, 2, 3, 5, 7, 8, 10 };
        enum Quality { maj, min, dim };
        static const Quality majorQualities[] = { maj, min, min, maj, maj, min, dim };
        static const Quality minorQualities[] = { min, dim, maj, min, min, maj, maj };
        static const char* const majorDegrees[] = { "I", "ii", "iii", "IV", "V", "vi", "vii\xc2\xb0" };
        static const char* const minorDegrees[] = { "i", "ii\xc2\xb0", "III", "iv", "v", "VI", "VII" };

        const bool minor = isMinor (key);
        const auto tonicName = tonicEnglish (key);
        const int tonicLetter = juce::String ("CDEFGAB").indexOfChar (tonicName[0]);

        auto rootName = [&] (int degree)
        {
            const int letter = (tonicLetter + degree) % 7;
            const int pc = (tonicOf (key) + (minor ? minorSteps : majorSteps)[degree]) % 12;
            const int diff = (pc - naturalPc[letter] + 12) % 12;
            const char* accidental = diff == 1 ? "#" : diff == 2 ? "##" : diff == 11 ? "b" : diff == 10 ? "bb" : "";
            return juce::String ("CDEFGAB").substring (letter, letter + 1) + accidental;
        };

        auto make = [&] (int degree, Quality q, const char* degreeName)
        {
            const auto root = rootName (degree);
            return Chord { root + (q == min ? "m" : q == dim ? "dim" : ""),
                           noteSpanish (root) + (q == min ? juce::String ("m") : q == dim ? text ("\xc2\xb0") : juce::String()),
                           text (degreeName) };
        };

        std::vector<Chord> chords;

        for (int d = 0; d < 7; ++d)
            chords.push_back (make (d, (minor ? minorQualities : majorQualities)[d], (minor ? minorDegrees : majorDegrees)[d]));

        if (minor)
            chords.push_back (make (4, maj, "V"));

        return chords;
    }

    /** Guitar capo hint: smallest capo that lets you play with open-chord shapes. */
    juce::var capoHint (int key)
    {
        const bool minor = isMinor (key);
        const int tonic = tonicOf (key);
        const auto shapes = minor ? std::vector<int> { 9, 4, 2 }           // Am Em Dm
                                  : std::vector<int> { 7, 0, 2, 9, 4 };    // G C D A E
        int bestFret = 99, bestShape = -1;

        for (int shape : shapes)
        {
            const int fret = (tonic - shape + 12) % 12;

            if (fret == 0)
                return {};   // already an easy key

            if (fret <= 7 && fret < bestFret)
            {
                bestFret = fret;
                bestShape = shape;
            }
        }

        if (bestShape < 0)
            return {};

        const int shapeKey = minor ? 12 + bestShape : bestShape;

        return makeObject ({ { "fret",    bestFret },
                             { "shape",   keyEnglish (shapeKey) },
                             { "shapeEs", noteSpanish (tonicEnglish (shapeKey)) + (minor ? "m" : "") } });
    }

    //==============================================================================
    // Spectral analysis

    struct Peak
    {
        float hz, weight, linear;
    };

    struct Analysis
    {
        std::vector<Chroma> frames;      // per-frame chroma (not normalised)
        double tuningSemitones = 0.0;    // offset from A440, in semitones (-0.5..0.5)
        double framesPerSecond = analysisRate / hopSize;
        int firstTonal = -1, lastTonal = -1;
    };

    /** Frame time (start of the hop it represents), in seconds. */
    double frameTime (int frame)    { return (frame * (double) hopSize + fftSize * 0.5 - hopSize * 0.5) / analysisRate; }

    bool analyseSpectrum (const std::vector<float>& x, Analysis& out, const std::function<bool (double)>& keepGoing)
    {
        const auto numSamples = (juce::int64) x.size();
        const int numFrames = numSamples >= fftSize ? (int) (1 + (numSamples - fftSize) / hopSize) : 1;

        static const FFT fft (fftOrder);

        std::vector<float> window ((size_t) fftSize);
        for (int i = 0; i < fftSize; ++i)
            window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * pi * i / fftSize));

        const double binHz = analysisRate / fftSize;
        const int kLo = std::max (3, (int) std::floor (minPeakHz / binHz));
        const int kHi = std::min (fftSize / 2 - 3, (int) std::ceil (maxPeakHz / binHz));
        const float magScale = 4.0f / (float) fftSize;   // a full-scale sine reads 0 dB

        std::vector<std::complex<float>> buffer ((size_t) fftSize);
        std::vector<double> db ((size_t) fftSize / 2 + 1), prefix ((size_t) fftSize / 2 + 2);
        std::vector<Peak> peaks;
        std::vector<int> peakStart;
        peakStart.reserve ((size_t) numFrames + 1);

        for (int f = 0; f < numFrames; ++f)
        {
            if ((f & 15) == 0 && keepGoing && ! keepGoing ((double) f / numFrames))
                return false;

            peakStart.push_back ((int) peaks.size());
            const auto start = (juce::int64) f * hopSize;

            for (int i = 0; i < fftSize; ++i)
            {
                const auto idx = start + i;
                buffer[(size_t) i] = { idx < numSamples ? x[(size_t) idx] * window[(size_t) i] : 0.0f, 0.0f };
            }

            fft.perform (buffer);

            double frameMax = -200.0;

            for (int k = 0; k <= fftSize / 2; ++k)
            {
                db[(size_t) k] = 20.0 * std::log10 (std::abs (buffer[(size_t) k]) * magScale + 1.0e-9f);

                if (k >= kLo && k <= kHi)
                    frameMax = std::max (frameMax, db[(size_t) k]);
            }

            if (frameMax < silenceDb)
                continue;

            prefix[0] = 0.0;
            for (int k = 0; k <= fftSize / 2; ++k)
                prefix[(size_t) k + 1] = prefix[(size_t) k] + db[(size_t) k];

            const auto first = peaks.size();

            for (int k = kLo; k <= kHi; ++k)
            {
                const double v = db[(size_t) k];

                // Local maximum over +-2 bins: rejects the Hann window's side lobes.
                if (! (v > db[(size_t) k - 1] && v >= db[(size_t) k + 1] && v > db[(size_t) k - 2] && v >= db[(size_t) k + 2]))
                    continue;

                if (v - frameMax < -dynamicRangeDb)
                    continue;

                const double level = std::pow (10.0, (v - frameMax) / 20.0 * levelExponent);

                // Whitening: how far the peak stands out from the spectrum around it (+-1/3 octave, mean in dB).
                const int lo = std::max (1, std::min (k - 6, (int) std::floor (k * 0.7937)));
                const int hi = std::min (fftSize / 2, std::max (k + 6, (int) std::ceil (k * 1.2599)));
                const double envelope = (prefix[(size_t) hi + 1] - prefix[(size_t) lo]) / (hi - lo + 1);
                const double salience = juce::jlimit (0.0, 1.0, (v - envelope - 6.0) / 24.0);

                if (salience <= 0.0)
                    continue;

                // Quadratic interpolation of the peak in dB.
                const double a = db[(size_t) k - 1], c = db[(size_t) k + 1];
                const double denom = a - 2.0 * v + c;
                const double p = std::abs (denom) > 1.0e-9 ? juce::jlimit (-0.5, 0.5, 0.5 * (a - c) / denom) : 0.0;
                const double peakDb = v - 0.25 * (a - c) * p;

                peaks.push_back ({ (float) ((k + p) * binHz), (float) (salience * level), (float) std::pow (10.0, peakDb / 20.0) });
            }

            if (peaks.size() - first > (size_t) maxPeaksPerFrame)
            {
                std::nth_element (peaks.begin() + (std::ptrdiff_t) first, peaks.begin() + (std::ptrdiff_t) first + maxPeaksPerFrame, peaks.end(),
                                  [] (const Peak& l, const Peak& r) { return l.weight > r.weight; });
                peaks.resize (first + (size_t) maxPeaksPerFrame);
            }
        }

        peakStart.push_back ((int) peaks.size());

        // Tuning: circular mean of every strong peak's deviation from the A440 semitone grid.
        double re = 0.0, im = 0.0;

        for (auto& pk : peaks)
        {
            if (pk.hz < minTuningHz || pk.hz > maxTuningHz)
                continue;

            const double semis = 12.0 * std::log2 (pk.hz / 440.0);
            const double angle = 2.0 * pi * (semis - std::round (semis));
            const double w = pk.linear * pk.weight;
            re += w * std::cos (angle);
            im += w * std::sin (angle);
        }

        out.tuningSemitones = (re * re + im * im) > 0.0 ? std::atan2 (im, re) / (2.0 * pi) : 0.0;
        const double referenceA = 440.0 * std::pow (2.0, out.tuningSemitones / 12.0);

        // Chroma: each peak votes for its pitch class and, more weakly, for the
        // fundamentals it could be a harmonic of (f/2, f/3, f/4).
        out.frames.assign ((size_t) numFrames, Chroma {});

        for (int f = 0; f < numFrames; ++f)
        {
            auto& chroma = out.frames[(size_t) f];
            double total = 0.0;

            for (int i = peakStart[(size_t) f]; i < peakStart[(size_t) f + 1]; ++i)
            {
                const auto& pk = peaks[(size_t) i];
                double harmonicWeight = 1.0;

                for (int h = 1; h <= numHarmonics; ++h, harmonicWeight *= harmonicDecay)
                {
                    const double f0 = pk.hz / h;

                    if (f0 < minPeakHz)
                        break;

                    const double semis = 12.0 * std::log2 (f0 / referenceA) + 9.0;   // semitones above some C
                    const double nearest = std::round (semis);
                    const double d = semis - nearest;
                    const double w = std::cos (pi * d);
                    const int pc = ((int) nearest % 12 + 12) % 12;
                    const double add = pk.weight * harmonicWeight * w * w;
                    chroma[(size_t) pc] += add;
                    total += add;
                }
            }

            if (total > 1.0e-6)
            {
                if (out.firstTonal < 0)
                    out.firstTonal = f;

                out.lastTonal = f;
            }
        }

        return true;
    }

    Chroma sumFrames (const Analysis& a, int from, int to)
    {
        Chroma c {};

        for (int f = std::max (0, from); f < std::min ((int) a.frames.size(), to); ++f)
            for (size_t i = 0; i < 12; ++i)
                c[i] += a.frames[(size_t) f][i];

        return c;
    }

    //==============================================================================
    // Key changes

    struct Section
    {
        int key, startFrame, endFrame;
    };

    /** Splits the song in ~20 s windows, finds the best key path with Viterbi (a key
        change costs switchPenalty in summed correlation), refines each boundary to the
        frame where the cumulative evidence flips, and drops sections shorter than
        minSectionSeconds. Returns one section when the key never changes. */
    std::vector<Section> findSections (const Analysis& a)
    {
        const int first = a.firstTonal, last = a.lastTonal + 1;
        const int winLen = (int) std::lround (windowSeconds * a.framesPerSecond);
        const int winHop = (int) std::lround (windowHopSeconds * a.framesPerSecond);
        const int span = last - first;

        if (span < winLen * 3)
            return { { best (correlate (sumFrames (a, first, last))), first, last } };

        const int numWindows = 1 + std::max (0, (span - winLen + winHop - 1) / winHop);
        std::vector<Scores> emissions ((size_t) numWindows);
        std::vector<double> energy ((size_t) numWindows);

        for (int w = 0; w < numWindows; ++w)
        {
            const int from = first + w * winHop;
            const auto c = sumFrames (a, from, std::min (last, from + winLen));
            emissions[(size_t) w] = correlate (c);
            energy[(size_t) w] = std::accumulate (c.begin(), c.end(), 0.0);
        }

        // Windows with little tonal content (drum breaks, silence) don't vote.
        auto sorted = energy;
        std::sort (sorted.begin(), sorted.end());
        const double quiet = 0.15 * sorted[sorted.size() / 2];

        for (int w = 0; w < numWindows; ++w)
            if (energy[(size_t) w] < quiet)
                emissions[(size_t) w].fill (0.0);

        // Viterbi
        std::vector<Scores> score ((size_t) numWindows);
        std::vector<std::array<int, 24>> from ((size_t) numWindows);
        score[0] = emissions[0];

        for (int w = 1; w < numWindows; ++w)
        {
            const auto& prev = score[(size_t) w - 1];
            const int prevBest = best (prev);

            for (size_t k = 0; k < 24; ++k)
            {
                const double stay = prev[k], change = prev[(size_t) prevBest] - switchPenalty;
                from[(size_t) w][k] = stay >= change ? (int) k : prevBest;
                score[(size_t) w][k] = std::max (stay, change) + emissions[(size_t) w][k];
            }
        }

        std::vector<int> path ((size_t) numWindows);
        path.back() = best (score.back());

        for (int w = numWindows - 1; w > 0; --w)
            path[(size_t) w - 1] = from[(size_t) w][(size_t) path[(size_t) w]];

        // Window runs -> sections, with boundaries refined frame by frame.
        std::vector<Section> sections;
        int runStart = 0;

        for (int w = 1; w <= numWindows; ++w)
        {
            if (w < numWindows && path[(size_t) w] == path[(size_t) runStart])
                continue;

            sections.push_back ({ path[(size_t) runStart], 0, 0 });
            runStart = w;
        }

        sections.front().startFrame = first;
        sections.back().endFrame = last;

        if (sections.size() > 1)
        {
            int w = 0;

            for (size_t s = 0; s + 1 < sections.size(); ++s)
            {
                while (w + 1 < numWindows && path[(size_t) w + 1] == sections[s].key)
                    ++w;

                // The change happens somewhere around the centres of the last window of this
                // section and the first of the next: pick the frame where "next key" evidence
                // starts to win.
                const int centreA = first + w * winHop + winLen / 2;
                const int zoneStart = std::max (sections[s].startFrame + 1, centreA - winHop);
                const int zoneEnd = std::min (last - 1, centreA + 2 * winHop);
                const auto& ua = profiles().unit[(size_t) sections[s].key];
                const auto& ub = profiles().unit[(size_t) sections[s + 1].key];

                double running = 0.0, bestRunning = 0.0;
                int split = zoneStart;

                for (int f = zoneStart; f < zoneEnd; ++f)
                {
                    for (size_t i = 0; i < 12; ++i)
                        running += a.frames[(size_t) f][i] * (ua[i] - ub[i]);

                    if (running > bestRunning)
                    {
                        bestRunning = running;
                        split = f + 1;
                    }
                }

                sections[s].endFrame = split;
                sections[s + 1].startFrame = split;
                ++w;
            }
        }

        // Merge sections that are too short into their longer neighbour.
        const int minFrames = (int) std::lround (minSectionSeconds * a.framesPerSecond);

        for (;;)
        {
            if (sections.size() < 2)
                break;

            size_t shortest = 0;

            for (size_t s = 1; s < sections.size(); ++s)
                if (sections[s].endFrame - sections[s].startFrame < sections[shortest].endFrame - sections[shortest].startFrame)
                    shortest = s;

            auto length = [&] (size_t s) { return sections[s].endFrame - sections[s].startFrame; };

            if (length (shortest) >= minFrames)
                break;

            size_t into = shortest == 0 ? 1
                        : shortest + 1 == sections.size() ? shortest - 1
                        : (length (shortest - 1) >= length (shortest + 1) ? shortest - 1 : shortest + 1);

            if (into < shortest)
                sections[into].endFrame = sections[shortest].endFrame;
            else
                sections[into].startFrame = sections[shortest].startFrame;

            sections.erase (sections.begin() + (std::ptrdiff_t) shortest);

            for (size_t s = 0; s + 1 < sections.size();)
            {
                if (sections[s].key == sections[s + 1].key)
                {
                    sections[s].endFrame = sections[s + 1].endFrame;
                    sections.erase (sections.begin() + (std::ptrdiff_t) s + 1);
                }
                else
                {
                    ++s;
                }
            }
        }

        // Re-label every section with the key its own audio prefers.
        for (auto& s : sections)
            s.key = best (correlate (sumFrames (a, s.startFrame, s.endFrame)));

        for (size_t s = 0; s + 1 < sections.size();)
        {
            if (sections[s].key == sections[s + 1].key)
            {
                sections[s].endFrame = sections[s + 1].endFrame;
                sections.erase (sections.begin() + (std::ptrdiff_t) s + 1);
            }
            else
            {
                ++s;
            }
        }

        return sections;
    }

    //==============================================================================
    juce::var keyVar (int key, double score)
    {
        return makeObject ({ { "key", keySpanish (key) }, { "english", keyEnglish (key) }, { "score", round2 (score) } });
    }

    double confidenceOf (const Chroma& c, const Scores& r, const Scores& p, int key)
    {
        // Probability among the 24 keys, scaled down when even the best match is weak,
        // or when only one or two pitch classes sound (a tuned kick drum is not a key).
        const double clarity = juce::jlimit (0.0, 1.0, (r[(size_t) key] - 0.25) / 0.4);
        const double top = *std::max_element (c.begin(), c.end());
        const double spread = top > 0.0 ? std::accumulate (c.begin(), c.end(), 0.0) / top : 0.0;   // 1..12 "pitch classes"
        const double variety = juce::jlimit (0.0, 1.0, (spread - 3.0) / 2.5);
        return juce::jlimit (0.0, 1.0, p[(size_t) key] * clarity * variety);
    }

    juce::var buildResult (const Analysis& a, double seconds)
    {
        const auto sections = findSections (a);

        // Main key: the one that lasts longest (the whole song when it doesn't modulate).
        std::array<int, 24> framesPerKey {};

        for (auto& s : sections)
            framesPerKey[(size_t) s.key] += s.endFrame - s.startFrame;

        const int mainKey = (int) (std::max_element (framesPerKey.begin(), framesPerKey.end()) - framesPerKey.begin());

        Chroma mainChroma {};

        for (auto& s : sections)
            if (s.key == mainKey)
                for (size_t i = 0; auto v : sumFrames (a, s.startFrame, s.endFrame))
                    mainChroma[i++] += v;

        const auto r = correlate (mainChroma);
        const auto p = probabilities (r);
        const int key = sections.size() > 1 ? mainKey : best (r);

        if (r[(size_t) key] < 0.2)
            return errorResult ("No encontré notas claras para reconocer la tonalidad (¿solo hay batería o ruido?).");

        std::array<int, 24> order {};
        std::iota (order.begin(), order.end(), 0);
        std::sort (order.begin(), order.end(), [&] (int l, int x) { return r[(size_t) l] > r[(size_t) x]; });

        juce::Array<juce::var> alternatives;

        for (int k : order)
            if (k != key && alternatives.size() < 3)
                alternatives.add (keyVar (k, p[(size_t) k]));

        juce::Array<juce::var> chords, chordsEs, degrees;

        for (auto& c : diatonicChords (key))
        {
            chords.add (c.english);
            chordsEs.add (c.spanish);
            degrees.add (c.degree);
        }

        juce::Array<juce::var> sectionList;

        if (sections.size() > 1)
        {
            for (auto& s : sections)
            {
                const auto sc = sumFrames (a, s.startFrame, s.endFrame);
                const auto sr = correlate (sc);
                sectionList.add (makeObject ({ { "start",      round1 (frameTime (s.startFrame)) },
                                               { "end",        round1 (frameTime (s.endFrame)) },
                                               { "key",        keySpanish (s.key) },
                                               { "english",    keyEnglish (s.key) },
                                               { "confidence", round2 (confidenceOf (sc, sr, probabilities (sr), s.key)) } }));
            }
        }

        double cents = a.tuningSemitones * 100.0;
        double tuningHz = 440.0 * std::pow (2.0, a.tuningSemitones / 12.0);

        if (std::abs (cents) < 3.0)
        {
            cents = 0.0;
            tuningHz = 440.0;
        }

        const int relative = relativeOf (key);

        return makeObject ({ { "key",             keySpanish (key) },
                             { "tonic",           noteSpanish (tonicEnglish (key)) },
                             { "mode",            isMinor (key) ? "menor" : "mayor" },
                             { "english",         keyEnglish (key) },
                             { "pitchClass",      tonicOf (key) },
                             { "minor",           isMinor (key) },
                             { "confidence",      round2 (confidenceOf (mainChroma, r, p, key)) },
                             { "relative",        keySpanish (relative) },
                             { "relativeEnglish", keyEnglish (relative) },
                             { "alternatives",    alternatives },
                             { "tuningHz",        round1 (tuningHz) },
                             { "tuningCents",     (int) std::lround (cents) },
                             { "chords",          chords },
                             { "chordsEs",        chordsEs },
                             { "degrees",         degrees },
                             { "capo",            capoHint (key) },
                             { "sections",        sectionList },
                             { "seconds",         round1 (seconds) } });
    }

    juce::var analyseMix (const std::vector<float>& mix, const KeyDetector::KeepGoing& keepGoing, double progressFrom)
    {
        if ((double) mix.size() < analysisRate * 3.0)
            return errorResult ("La canción es demasiado corta para reconocer la tonalidad.");

        Analysis a;

        const bool finished = analyseSpectrum (mix, a, [&] (double p)
        {
            return ! keepGoing || keepGoing (progressFrom + (0.97 - progressFrom) * p);
        });

        if (! finished)
            return cancelledResult();

        if (a.firstTonal < 0)
            return errorResult ("No encontré notas claras para reconocer la tonalidad (¿solo hay batería o ruido?).");

        auto result = buildResult (a, (double) mix.size() / analysisRate);

        if (keepGoing && ! keepGoing (1.0))
            return cancelledResult();

        return result;
    }
}

//==============================================================================
juce::var KeyDetector::analyseSignal (const float* mono, juce::int64 numSamples, double sampleRate, const KeepGoing& keepGoing)
{
    if (mono == nullptr || numSamples <= 0 || sampleRate <= 0.0)
        return errorResult ("No hay audio para analizar.");

    numSamples = std::min (numSamples, (juce::int64) (maxTimelineSeconds * sampleRate));

    std::vector<float> mix ((size_t) ((double) numSamples * analysisRate / sampleRate) + 1, 0.0f);
    Resampler resampler (sampleRate, analysisRate);
    constexpr int block = 1 << 16;

    for (juce::int64 done = 0; done < numSamples; done += block)
    {
        if (keepGoing && ! keepGoing (0.3 * (double) done / (double) numSamples))
            return cancelledResult();

        resampler.push (mono + done, (int) std::min ((juce::int64) block, numSamples - done), [&] (juce::int64 i, float v)
        {
            if (i < (juce::int64) mix.size())
                mix[(size_t) i] = v;
        });
    }

    return analyseMix (mix, keepGoing, 0.3);
}

juce::var KeyDetector::analyseClips (const std::vector<ClipSource>& sources, juce::AudioFormatManager& formatManager, const KeepGoing& keepGoing)
{
    struct Open
    {
        std::unique_ptr<juce::AudioFormatReader> reader;
        const ClipSource* source;
        juce::int64 first, count, outStart;
    };

    std::vector<Open> open;
    juce::int64 totalSourceSamples = 0, mixLength = 0;
    const auto maxMix = (juce::int64) (maxTimelineSeconds * analysisRate);

    for (auto& s : sources)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (s.file));

        if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
            continue;

        const double sr = reader->sampleRate;
        const auto first = std::max ((juce::int64) 0, (juce::int64) std::llround (s.offsetSeconds * sr));
        auto count = reader->lengthInSamples - first;

        if (s.lengthSeconds > 0.0)
            count = std::min (count, (juce::int64) std::llround (s.lengthSeconds * sr));

        const auto outStart = (juce::int64) std::llround (std::max (0.0, s.startSeconds) * analysisRate);

        if (count <= 0 || outStart >= maxMix)
            continue;

        // Keep the mix within maxTimelineSeconds.
        count = std::min (count, (juce::int64) ((double) (maxMix - outStart) * sr / analysisRate));
        mixLength = std::max (mixLength, outStart + (juce::int64) ((double) count * analysisRate / sr) + 1);
        totalSourceSamples += count;
        open.push_back ({ std::move (reader), &s, first, count, outStart });
    }

    if (open.empty())
        return errorResult (sources.empty() ? "No hay pistas originales con audio para analizar."
                                            : "No pude leer el audio de las pistas originales.");

    std::vector<float> mix ((size_t) mixLength, 0.0f);
    constexpr int block = 1 << 15;
    juce::AudioBuffer<float> buffer (2, block);
    std::vector<float> mono ((size_t) block);
    juce::int64 processed = 0;

    for (auto& o : open)
    {
        Resampler resampler (o.reader->sampleRate, analysisRate);
        const bool stereo = o.reader->numChannels > 1;
        const float gain = o.source->gain;

        for (juce::int64 done = 0; done < o.count; done += block)
        {
            if (keepGoing && ! keepGoing (0.6 * (double) processed / (double) totalSourceSamples))
                return cancelledResult();

            const int n = (int) std::min ((juce::int64) block, o.count - done);
            buffer.clear();
            o.reader->read (&buffer, 0, n, o.first + done, true, stereo);

            const float* l = buffer.getReadPointer (0);
            const float* r = buffer.getReadPointer (stereo ? 1 : 0);

            for (int i = 0; i < n; ++i)
                mono[(size_t) i] = 0.5f * (l[i] + r[i]) * gain;

            resampler.push (mono.data(), n, [&] (juce::int64 i, float v)
            {
                const auto idx = o.outStart + i;

                if (idx < mixLength)
                    mix[(size_t) idx] += v;
            });

            processed += n;
        }
    }

    auto result = analyseMix (mix, keepGoing, 0.6);

    if (auto* obj = result.getDynamicObject(); obj != nullptr && obj->hasProperty ("key"))
        obj->setProperty ("clips", (int) open.size());

    return result;
}

//==============================================================================
KeyDetector::KeyDetector()
    : formats (std::make_shared<juce::AudioFormatManager>())
{
    formats->registerBasicFormats();
}

KeyDetector::~KeyDetector()
{
    // Pending callbacks are dropped: whoever owns us (the Session) is going away.
    if (current != nullptr)
        current->cancelled = true;

    current.reset();
    currentDone = nullptr;
    currentProgress = nullptr;
    pool.removeAllJobs (true, 10000);
}

void KeyDetector::analyse (std::vector<ClipSource> sources, Done done, Progress progress)
{
    JUCE_ASSERT_MESSAGE_THREAD

    cancel();

    auto job = std::make_shared<Job>();
    current = job;
    currentDone = std::move (done);
    currentProgress = std::move (progress);

    pool.addJob ([job, weak = juce::WeakReference<KeyDetector> (this), fm = formats, clips = std::move (sources)]
    {
        const juce::ScopedNoDenormals noDenormals;
        auto keepGoing = [&job, &weak] (double p)
        {
            if (job->cancelled.load())
                return false;

            const auto now = juce::Time::getMillisecondCounter();

            if (now - job->lastProgressMs.load() >= 100 || p >= 1.0)
            {
                job->lastProgressMs = now;
                juce::MessageManager::callAsync ([weak, job, p]
                {
                    if (auto* d = weak.get())
                        d->report (job, p);
                });
            }

            return true;
        };

        auto result = analyseClips (clips, *fm, keepGoing);

        juce::MessageManager::callAsync ([weak, job, result]
        {
            if (auto* d = weak.get())
                d->finish (job, result);
        });
    });
}

void KeyDetector::cancel()
{
    if (current == nullptr)
        return;

    current->cancelled = true;
    current.reset();
    currentProgress = nullptr;

    if (auto fn = std::exchange (currentDone, nullptr))
        fn (cancelledResult());
}

void KeyDetector::finish (const std::shared_ptr<Job>& job, juce::var result)
{
    if (job != current)
        return;

    current.reset();
    currentProgress = nullptr;

    if (auto fn = std::exchange (currentDone, nullptr))
        fn (result);
}

void KeyDetector::report (const std::shared_ptr<Job>& job, double progress)
{
    if (job == current && currentProgress)
        currentProgress (juce::jlimit (0.0, 1.0, progress));
}
}
