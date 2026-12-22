#include "Assistant.h"
#include "../Session.h"
#include "../Pedals.h"
#include "../Export.h"
#include "../Fx.h"
#include "../master/Master.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <map>
#include <atomic>
#include <cmath>
#include <map>
#include <optional>
#include <vector>

namespace room99::assistant
{
namespace
{
    constexpr double silenceDb      = -100.0;
    constexpr double frameSeconds   = 0.1;     // analysis frames = the BS.1770 100 ms gating steps
    constexpr int    fftOrder       = 13;      // 8192 points: one FFT per frame, up to 81.9 kHz
    constexpr int    fftSize        = 1 << fftOrder;
    constexpr double targetLufs     = -14.0;   // streaming platforms
    constexpr double targetTruePeak = -1.0;
    constexpr double tailSeconds    = 0.5;     // reverb/delay tails after the last clip

    const juce::Identifier tagProperty ("room99Assistant");   // marks plugins the assistant created

    /** Non-ASCII literals (accents) must go through fromUTF8, or JUCE asserts. */
    juce::String text (const char* utf8)            { return juce::String::fromUTF8 (utf8); }
    juce::String quoted (const juce::String& s)     { return text ("«") + s + text ("»"); }

    double powerToDb (double power)                 { return power > 1.0e-12 ? 10.0 * std::log10 (power) : silenceDb; }
    double round1 (double x)                        { return std::round (x * 10.0) / 10.0; }
    float  toFloat (const juce::var& v)             { return static_cast<float> (static_cast<double> (v)); }

    using Props = std::initializer_list<std::pair<const char*, juce::var>>;

    juce::var makeObject (Props props)
    {
        auto* o = new juce::DynamicObject();

        for (auto& [key, value] : props)
            o->setProperty (key, value);

        return juce::var (o);
    }

    juce::var makeError (const juce::String& message)  { return makeObject ({ { "error", message } }); }

    //==============================================================================
    // Bands of the spectral balance (Hz).
    enum Band { low, lowMid, mid, presence, brilliance, air, numBands };
    constexpr const char* bandKeys[numBands] = { "low", "lowMid", "mid", "presence", "brilliance", "air" };
    constexpr double bandFrom[numBands]      = { 0.0,   150.0,    500.0,  2000.0,     5000.0,       8000.0 };
    constexpr double bandTo[numBands]        = { 150.0, 500.0,    2000.0, 5000.0,     8000.0,       1.0e9 };

    /** Where a track sits in the stereo field: energy of each channel and what they share. */
    struct Stereo
    {
        double ll = 0.0, rr = 0.0, lr = 0.0;

        /** -1 = all left .. +1 = all right, as a pan knob position (equal-power law). */
        double pan() const
        {
            const auto total = ll + rr;
            if (total <= 1.0e-9) return 0.0;
            return std::asin (juce::jlimit (-1.0, 1.0, (rr - ll) / total)) * 2.0 / juce::MathConstants<double>::pi;
        }

        /** 1 = the same in both channels (mono), near 0 = wide. */
        double correlation() const
        {
            const auto d = std::sqrt (ll * rr);
            return d > 1.0e-9 ? lr / d : 1.0;
        }
    };

    /** One 100 ms slice of one track, on the song's timeline. */
    struct Frame
    {
        float k = 0.0f;                         // K-weighted power, channels summed (BS.1770)
        float e = 0.0f;                         // plain mean square, averaged over the channels
        float peak = 0.0f;                      // sample peak (linear)
        std::array<float, numBands> bands {};   // the part of `e` in each band
    };

    using Frames = std::vector<Frame>;

    //==============================================================================
    /** Transposed direct form II biquad on doubles (a0 normalised to 1). Same as Export.cpp. */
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

    /** The BS.1770-4 K-weighting filter for any sample rate (the derivation Export.cpp uses). */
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

    //==============================================================================
    /** Cuts a stereo stream that starts at some sample of the timeline into 100 ms frames and adds
        each frame's loudness, energy, peak and band energies to `frames` (so several clips of a
        track can add up in the same frames). */
    class FrameAnalyser
    {
    public:
        FrameAnalyser (Frames& f, double rate, juce::int64 startSample)
            : frames (f),
              frameLength (std::max (1, juce::roundToInt (rate * frameSeconds))),
              position (std::max ((juce::int64) 0, startSample)),
              filters { KWeighting (rate), KWeighting (rate) },
              fft (fftOrder)
        {
            const auto windowLength = (size_t) std::min (frameLength, fftSize);
            window.resize (windowLength);

            for (size_t i = 0; i < windowLength; ++i)
                window[i] = hann (i, windowLength);

            binBand.assign ((size_t) fftSize / 2 + 1, -1);

            for (int bin = 1; bin <= fftSize / 2; ++bin)
            {
                const auto hz = bin * rate / fftSize;

                for (int b = 0; b < numBands; ++b)
                    if (hz >= bandFrom[b] && hz < bandTo[b])
                        binBand[(size_t) bin] = b;
            }

            segment.reserve (windowLength);
            fftData.resize ((size_t) fftSize * 2);
            currentFrame = position / frameLength;
        }

        void process (const float* left, const float* right, int numSamples)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const double l = left[i], r = right[i];
                const auto kl = filters[0].process (l);
                const auto kr = filters[1].process (r);

                accK += kl * kl + kr * kr;
                accE += 0.5 * (l * l + r * r);
                accPeak = std::max ({ accPeak, std::abs (left[i]), std::abs (right[i]) });
                ++samplesInSegment;

                if ((int) segment.size() < fftSize)
                    segment.push_back (static_cast<float> (0.5 * (l + r)));

                if (++position % frameLength == 0)
                    flush();
            }
        }

        void finish()
        {
            if (samplesInSegment > 0)
                flush();
        }

    private:
        Frames& frames;
        const int frameLength;
        juce::int64 position, currentFrame = 0;
        std::array<KWeighting, 2> filters;
        juce::dsp::FFT fft;
        std::vector<float> window, segment, fftData;
        std::vector<int> binBand;
        double accK = 0.0, accE = 0.0;
        float accPeak = 0.0f;
        int samplesInSegment = 0;

        static float hann (size_t i, size_t n)
        {
            if (n < 2)
                return 1.0f;

            return static_cast<float> (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (double) i / (double) (n - 1)));
        }

        void flush()
        {
            if (currentFrame >= 0 && currentFrame < (juce::int64) frames.size())
            {
                auto& f = frames[(size_t) currentFrame];
                const auto e = accE / frameLength;
                f.k += static_cast<float> (accK / frameLength);
                f.e += static_cast<float> (e);
                f.peak = std::max (f.peak, accPeak);

                if (e > 1.0e-10)
                    addBands (f, e);
            }

            accK = accE = 0.0;
            accPeak = 0.0f;
            samplesInSegment = 0;
            segment.clear();
            currentFrame = position / frameLength;
        }

        /** Splits the frame's energy between the bands in proportion to its spectrum. */
        void addBands (Frame& f, double energy)
        {
            const auto n = segment.size();
            std::fill (fftData.begin(), fftData.end(), 0.0f);

            for (size_t i = 0; i < n; ++i)
                fftData[i] = segment[i] * (n == window.size() ? window[i] : hann (i, n));

            fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

            std::array<double, numBands> power {};
            double total = 0.0;

            for (int bin = 1; bin <= fftSize / 2; ++bin)
            {
                const double magnitude = fftData[(size_t) bin];
                const auto p = magnitude * magnitude;
                total += p;

                if (const auto b = binBand[(size_t) bin]; b >= 0)
                    power[(size_t) b] += p;
            }

            if (total <= 0.0)
                return;

            for (size_t b = 0; b < numBands; ++b)
                f.bands[b] += static_cast<float> (energy * power[b] / total);
        }
    };

    //==============================================================================
    struct ClipSource
    {
        juce::File file;
        double start = 0.0, length = 0.0, offset = 0.0, gainDb = 0.0;
        bool muted = false;
    };

    /** One track: what was read on the message thread, then what the analysis found. */
    struct TrackData
    {
        juce::String id, name, kind, role;
        juce::String stem;              // the maqueta part it holds ("voz", "bateria"...), or empty
        bool bus = false;               // the maqueta when it has parts: rendered with them, not a track of its own
        double volumeDb = 0.0, pan = 0.0;
        double faderGainDb = 0.0;       // what the fader + pan do to a centred signal, per channel
        double unityScale = 1.0;        // power factor from "as heard" to "fader at 0 dB, centred"
        float gainL = 1.0f, gainR = 1.0f;
        bool mute = false, solo = false, audible = false;
        juce::var pedals;               // [{ type, name, enabled }]
        juce::StringArray assistantTags;
        juce::BigInteger bit;           // this track in Renderer::Parameters::tracksToDo
        std::vector<ClipSource> clips;

        juce::String source { "empty" };    // "render" | "clips" | "empty" | "error"
        Frames frames;
        double recordingPeakDb = silenceDb; // peak of the clips' own files, at unity gain
        juce::File rendered;
        Stereo stereo;
        std::vector<std::array<double, 3>> rides;   // start, end, dB: it steps back while another take has the spotlight
        juce::var spot;                 // the spotlight of its own take, or void
        juce::String spotClip;          // its longest take that sounds
        juce::var matchValues;          // { eq, reverb, doubler }: the assistant's "match" pedals now (or void)
        juce::var space;                // compareSpace(), for a voice with its part of the original
    };

    struct MixData
    {
        exporter::Loudness pre, post;   // before the master plugins / as the export would sound
        bool postMeasured = false, empty = true;
        Frames frames;
        juce::var master;               // the master section when the analysis started
    };

    //==============================================================================
    /** Feeds `numSamples` of `reader` from `readerStart` to `frames`, placed at `timelineStart`
        seconds with the given channel gains. Returns the file's own peak (linear, before gains). */
    float analyseReader (juce::AudioFormatReader& reader, juce::int64 readerStart, juce::int64 numSamples,
                         double timelineStart, float gainL, float gainR, Frames& frames,
                         const std::atomic<bool>& cancelled, Stereo* stereo = nullptr)
    {
        // In silence the K-weighting filters decay into denormals, which are many times slower.
        const juce::ScopedNoDenormals noDenormals;
        constexpr int chunk = 16384;
        const auto numChannels = (int) std::min (2u, reader.numChannels);
        juce::AudioBuffer<float> buffer (std::max (1, numChannels), chunk);
        std::vector<float> left ((size_t) chunk), right ((size_t) chunk);
        FrameAnalyser analyser (frames, reader.sampleRate, (juce::int64) std::llround (timelineStart * reader.sampleRate));
        float peak = 0.0f;

        for (juce::int64 pos = 0; pos < numSamples && ! cancelled; pos += chunk)
        {
            const auto n = (int) std::min ((juce::int64) chunk, numSamples - pos);

            if (! reader.read (&buffer, 0, n, readerStart + pos, true, numChannels > 1))
                break;

            const auto* l = buffer.getReadPointer (0);
            const auto* r = numChannels > 1 ? buffer.getReadPointer (1) : l;
            peak = std::max (peak, buffer.getMagnitude (0, n));

            for (int i = 0; i < n; ++i)
            {
                left[(size_t) i]  = l[i] * gainL;
                right[(size_t) i] = r[i] * gainR;
            }

            if (stereo != nullptr)
            {
                for (int i = 0; i < n; ++i)
                {
                    const double a = left[(size_t) i], b = right[(size_t) i];
                    stereo->ll += a * a;
                    stereo->rr += b * b;
                    stereo->lr += a * b;
                }
            }

            analyser.process (left.data(), right.data(), n);
        }

        analyser.finish();
        return peak;
    }

    //==============================================================================
    // The space around a voice: how much room is left ringing after each phrase, and how much of it
    // is at the sides. Measured 10 ms at a time, between 200 Hz and 7 kHz.

    constexpr double spaceStep = 0.01;

    struct Space { std::vector<float> mid, side; };

    /** A reverb (wet only) fed with the same audio, to know beforehand what that room would do to it. */
    struct RoomTrial
    {
        explicit RoomTrial (double r) : room (r) {}
        double room;
        Space space;
    };

    /** Adds the energy of `reader` to `space`, on the song's timeline, and runs the trial rooms over it. */
    void measureSpace (juce::AudioFormatReader& reader, juce::int64 readerStart, juce::int64 numSamples, double timelineStart,
                       Space& space, std::vector<RoomTrial>& trials, const std::atomic<bool>& cancelled)
    {
        const juce::ScopedNoDenormals noDenormals;
        constexpr int chunk = 8192;
        const auto rate = reader.sampleRate;
        const bool stereo = reader.numChannels > 1;
        juce::AudioBuffer<float> in (2, chunk), wet (2, chunk);

        struct Meter
        {
            juce::IIRFilter filters[2][2];

            explicit Meter (double sr)
            {
                for (auto& channel : filters)
                {
                    channel[0].setCoefficients (juce::IIRCoefficients::makeHighPass (sr, 200.0));
                    channel[1].setCoefficients (juce::IIRCoefficients::makeLowPass (sr, std::min (7000.0, sr * 0.45)));
                }
            }

            void add (juce::AudioBuffer<float>& b, int n, double startSeconds, double sr, Space& s)
            {
                auto* l = b.getWritePointer (0);
                auto* r = b.getWritePointer (1);

                for (int c = 0; c < 2; ++c)
                    for (auto& f : filters[c])
                        f.processSamples (b.getWritePointer (c), n);

                for (int i = 0; i < n; ++i)
                {
                    const auto slot = (juce::int64) ((startSeconds + i / sr) / spaceStep);

                    if (slot < 0 || slot >= (juce::int64) s.mid.size())
                        continue;

                    const auto m = 0.5f * (l[i] + r[i]), d = 0.5f * (l[i] - r[i]);
                    s.mid[(size_t) slot]  += m * m;
                    s.side[(size_t) slot] += d * d;
                }
            }
        };

        double quietFor = 0.0;
        Meter dry (rate);
        std::vector<Meter> wetMeters (trials.size(), Meter (rate));
        std::vector<std::unique_ptr<juce::Reverb>> rooms;

        for (auto& t : trials)
        {
            juce::Reverb::Parameters p;
            p.roomSize = (float) t.room;  p.damping = 0.5f;  p.wetLevel = 1.0f;  p.dryLevel = 0.0f;  p.width = 1.0f;
            rooms.push_back (std::make_unique<juce::Reverb>());
            rooms.back()->setSampleRate (rate);
            rooms.back()->setParameters (p);
            rooms.back()->reset();   // the parameters ramp up otherwise
        }

        for (juce::int64 pos = 0; pos < numSamples && ! cancelled; pos += chunk)
        {
            const auto n = (int) std::min ((juce::int64) chunk, numSamples - pos);

            if (! reader.read (&in, 0, n, readerStart + pos, true, stereo))
                break;

            if (! stereo)
                in.copyFrom (1, 0, in, 0, 0, n);

            const auto at = timelineStart + (double) pos / rate;
            quietFor = in.getMagnitude (0, n) < 1.0e-5f ? quietFor + n / rate : 0.0;

            if (quietFor > 3.0)   // nothing here, and the rooms have died away too
                continue;

            for (size_t k = 0; k < trials.size(); ++k)
            {
                wet.copyFrom (0, 0, in, 0, 0, n);
                wet.copyFrom (1, 0, in, 1, 0, n);
                rooms[k]->processStereo (wet.getWritePointer (0), wet.getWritePointer (1), n);
                wetMeters[k].add (wet, n, at, rate, trials[k].space);
            }

            dry.add (in, n, at, rate, space);
        }
    }

    /** What is left of a voice right after each phrase: dB below the end of the phrase, 0.2-0.32 s
        and 0.4-0.6 s later. `wet` mixes in the energy of a trial room.
        With `sidesOnly` the ringing is read at the sides alone (twice that: a room fills both axes the
        same), because the hiss and the bedroom of a mono microphone sit in the centre and aren't ambience. */
    struct Tails { int phrases = 0; double early = 0.0, late = 0.0; };

    std::vector<double> spaceLevels (const Space& s)
    {
        std::vector<double> e (s.mid.size(), -120.0);

        for (size_t i = 1; i + 1 < e.size(); ++i)
            e[i] = powerToDb ((s.mid[i - 1] + s.mid[i] + s.mid[i + 1] + s.side[i - 1] + s.side[i] + s.side[i + 1]) / 3.0 + 1.0e-12);

        return e;
    }

    double loudLevel (const std::vector<double>& e)
    {
        const auto top = e.empty() ? -120.0 : *std::max_element (e.begin(), e.end());
        std::vector<double> sounding;

        for (auto v : e)
            if (v > top - 45.0)
                sounding.push_back (v);

        if (sounding.empty())
            return -120.0;

        std::sort (sounding.begin(), sounding.end());
        return sounding[(size_t) ((double) (sounding.size() - 1) * 0.95)];
    }

    /** The moments where the voice stops: it falls 7 dB in 0.12 s and nothing as loud comes for 0.6 s. */
    std::vector<size_t> phraseEnds (const std::vector<double>& e)
    {
        std::vector<size_t> ends;
        const auto loud = loudLevel (e);

        for (size_t i = 15; loud > -100.0 && i + 80 < e.size(); ++i)
            if (e[i] > loud - 14.0 && e[i + 12] < e[i] - 7.0
                 && *std::max_element (e.begin() + (std::ptrdiff_t) i + 10, e.begin() + (std::ptrdiff_t) i + 60) < e[i] - 5.0)
            {
                ends.push_back (i);
                i += 30;
            }

        return ends;
    }

    Tails tailsAt (const std::vector<size_t>& ends, const Space& s, const Space* wet, double wet2, bool sidesOnly)
    {
        Tails t;
        t.phrases = (int) ends.size();
        std::vector<double> early, late;
        const auto power = [&] (size_t i)
        {
            return (double) s.mid[i] + s.side[i] + (wet != nullptr ? wet2 * ((double) wet->mid[i] + wet->side[i]) : 0.0) + 1.0e-12;
        };

        const auto left = [&] (size_t i)
        {
            return sidesOnly ? 2.0 * (s.side[i] + (wet != nullptr ? wet2 * wet->side[i] : 0.0)) + 1.0e-12 : power (i);
        };

        for (auto i : ends)
        {
            double peak = 0.0, a = 0.0, b = 0.0;
            for (size_t k = i - 15; k <= i; ++k)      peak = std::max (peak, power (k));
            for (size_t k = i + 20; k < i + 32; ++k)  a += powerToDb (left (k)) / 12.0;
            for (size_t k = i + 40; k < i + 60; ++k)  b += powerToDb (left (k)) / 20.0;
            early.push_back (std::max (-50.0, a - powerToDb (peak)));
            late.push_back (std::max (-50.0, b - powerToDb (peak)));
        }

        if (! ends.empty())
        {
            std::sort (early.begin(), early.end());
            std::sort (late.begin(), late.end());
            t.early = early[early.size() / 2];
            t.late  = late[late.size() / 2];
        }

        return t;
    }

    /** What the singer's voice has around it and mine doesn't, and the reverb and doubling that would
        bring mine there: { phrases, mineTail, stemTail, mineWidth, stemWidth, room, wet, doubler }. */
    juce::var compareSpace (const TrackData& mine, const TrackData& stem, double seconds,
                            juce::AudioFormatManager& formats, const std::atomic<bool>& cancelled)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (mine.rendered));

        if (reader == nullptr || reader->sampleRate <= 0.0)
            return {};

        const auto slots = (size_t) std::ceil (seconds / spaceStep) + 1;
        const auto empty = [slots] { return Space { std::vector<float> (slots), std::vector<float> (slots) }; };
        Space a = empty(), b = empty();

        // With an "Igualar" reverb already there, its room stays and only its amount is adjusted.
        const auto current = mine.matchValues["reverb"];
        std::vector<RoomTrial> trials, none;

        for (double room : { 0.4, 0.55, 0.7, 0.82 })
            if (! current.isObject())
                trials.emplace_back (room);

        if (current.isObject())
            trials.emplace_back ((double) current["room"]);

        for (auto& t : trials)
            t.space = empty();

        measureSpace (*reader, 0, reader->lengthInSamples, 0.0, a, trials, cancelled);

        for (auto& c : stem.clips)
            if (auto r = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (c.file)); r != nullptr && r->sampleRate > 0.0)
                measureSpace (*r, (juce::int64) (c.offset * r->sampleRate), (juce::int64) (c.length * r->sampleRate), c.start, b, none, cancelled);

        if (cancelled)
            return {};

        const auto levelsA = spaceLevels (a), levelsB = spaceLevels (b);
        const auto endsA = phraseEnds (levelsA), endsB = phraseEnds (levelsB);
        double midTail = 0.0, sideTail = 0.0;

        for (auto i : endsB)
            for (size_t k = i + 20; k < i + 60; ++k)
            {
                midTail += b.mid[k];
                sideTail += b.side[k];
            }

        const bool sides = sideTail > midTail * 0.25;   // the record's ambience is stereo (nearly always)
        const auto mineTail = tailsAt (endsA, a, nullptr, 0.0, sides), stemTail = tailsAt (endsB, b, nullptr, 0.0, sides);

        // The room and the amount that leave my phrases ringing like the singer's.
        double bestRoom = trials.front().room, bestWet = 0.0, bestError = 1.0e9;
        const RoomTrial* best = nullptr;

        if (endsA.size() >= 4 && endsB.size() >= 4)
            for (auto& t : trials)
                for (int k = 0; k <= 35; ++k)
                {
                    const auto tail = tailsAt (endsA, a, &t.space, k * k * 1.0e-4, sides);
                    const auto x = tail.early - stemTail.early, y = tail.late - stemTail.late;

                    if (const auto error = x * x + y * y; error < bestError - 0.01)
                    {
                        bestError = error;
                        bestRoom = t.room;
                        bestWet = k * 0.01;
                        best = &t;
                    }
                }

        // Width, only while both are singing loud: between phrases it is all reverb.
        const auto loudA = loudLevel (levelsA), loudB = loudLevel (levelsB);
        double midA = 0.0, sideA = 0.0, midWet = 0.0, sideWet = 0.0, midB = 0.0, sideB = 0.0;

        for (size_t i = 0; i < slots; ++i)
        {
            if (levelsA[i] < loudA - 8.0)
                continue;

            midA += a.mid[i];
            sideA += a.side[i];

            if (best != nullptr)
            {
                midWet  += best->space.mid[i] * bestWet * bestWet;
                sideWet += best->space.side[i] * bestWet * bestWet;
            }

            if (levelsB[i] >= loudB - 8.0)
            {
                midB += b.mid[i];
                sideB += b.side[i];
            }
        }

        const auto widthDb = [] (double side, double mid) { return round1 (juce::jlimit (-40.0, 6.0, powerToDb ((side + 1.0e-12) / (mid + 1.0e-12)))); };
        juce::var doubler;

        if (midA > 0.0 && midB > 0.0)
        {
            // Two copies at the sides, unrelated to the centre, put half of their power on each axis.
            const auto target = std::min (0.6, sideB / midB);
            const auto change = 2.0 * (target * (midA + midWet) - (sideA + sideWet)) / ((midA + midWet) * (1.0 - target));
            const auto now = mine.matchValues["doubler"];
            const double level = now.isObject() ? (double) now["level"] : 0.0;
            doubler = std::round (juce::jlimit (0.0, 0.8, std::sqrt (std::max (0.0, level * level + change))) * 100.0) / 100.0;
        }

        return makeObject ({ { "phrases", std::min (mineTail.phrases, stemTail.phrases) },
                             { "mineTail", juce::Array<juce::var> ({ round1 (mineTail.early), round1 (mineTail.late) }) },
                             { "stemTail", juce::Array<juce::var> ({ round1 (stemTail.early), round1 (stemTail.late) }) },
                             { "mineWidth", midA > 0.0 ? juce::var (widthDb (sideA, midA)) : juce::var() },
                             { "stemWidth", midB > 0.0 ? juce::var (widthDb (sideB, midB)) : juce::var() },
                             { "room", bestRoom }, { "wet", bestWet }, { "doubler", doubler } });
    }

    /** Muted tracks (and a failed render): read the clips' files with the fader applied, no pedals.
        v1: clip speed changes / time-stretch are ignored, the source is read 1:1. */
    void analyseClips (TrackData& t, juce::AudioFormatManager& formats, const std::atomic<bool>& cancelled)
    {
        float peak = 0.0f;

        for (auto& c : t.clips)
        {
            if (c.muted || cancelled)
                continue;

            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (c.file));

            if (reader == nullptr || reader->sampleRate <= 0.0)
                continue;

            const auto rate  = reader->sampleRate;
            const auto start = (juce::int64) std::llround (c.offset * rate);
            const auto count = std::min ((juce::int64) std::llround (c.length * rate), reader->lengthInSamples - start);
            const auto gain  = juce::Decibels::decibelsToGain (static_cast<float> (c.gainDb));

            if (count > 0)
                peak = std::max (peak, analyseReader (*reader, start, count, c.start, t.gainL * gain, t.gainR * gain,
                                                      t.frames, cancelled, &t.stereo));
        }

        t.source = "clips";
        t.recordingPeakDb = juce::Decibels::gainToDecibels ((double) peak, silenceDb);
    }

    /** Peak of what the clips play from their files, without reading the whole audio again. */
    double recordingPeak (const TrackData& t, juce::AudioFormatManager& formats)
    {
        float peak = 0.0f;

        for (auto& c : t.clips)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (c.file));

            if (c.muted || reader == nullptr || reader->sampleRate <= 0.0)
                continue;

            const auto start = (juce::int64) std::llround (c.offset * reader->sampleRate);
            const auto count = std::min ((juce::int64) std::llround (c.length * reader->sampleRate), reader->lengthInSamples - start);
            const auto numChannels = (int) std::min (2u, reader->numChannels);
            juce::Range<float> ranges[2];

            if (count <= 0)
                continue;

            reader->readMaxLevels (start, count, ranges, numChannels);

            for (int ch = 0; ch < numChannels; ++ch)
                peak = std::max ({ peak, -ranges[ch].getStart(), ranges[ch].getEnd() });
        }

        return juce::Decibels::gainToDecibels ((double) peak, silenceDb);
    }

    void analyseRendered (TrackData& t, const juce::File& file, juce::AudioFormatManager& formats,
                          const std::atomic<bool>& cancelled)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

        if (reader == nullptr || reader->sampleRate <= 0.0)
        {
            t.source = "error";
            return;
        }

        analyseReader (*reader, 0, reader->lengthInSamples, 0.0, 1.0f, 1.0f, t.frames, cancelled, &t.stereo);

        t.source = "render";
        t.rendered = file;
    }

    /** Sums the rendered (audible) tracks into the mix before the master plugins, writes it to a
        float WAV so exporter::measure() can give its loudness and true peak, and analyses it. */
    void mixDown (std::vector<TrackData>& tracks, MixData& mix, const juce::File& folder, double sampleRate,
                  juce::AudioFormatManager& formats, const std::atomic<bool>& cancelled)
    {
        const juce::ScopedNoDenormals noDenormals;
        std::vector<std::unique_ptr<juce::AudioFormatReader>> readers;
        juce::int64 length = 0;

        for (auto& t : tracks)
        {
            if (t.source != "render")
                continue;

            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (t.rendered));

            if (reader != nullptr)
            {
                length = std::max (length, reader->lengthInSamples);
                readers.push_back (std::move (reader));
            }
        }

        mix.empty = readers.empty();

        if (mix.empty)
            return;

        const auto mixFile = folder.getChildFile ("mezcla.wav");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = mixFile.createOutputStream();
        std::unique_ptr<juce::AudioFormatWriter> writer;

        if (stream != nullptr)
            writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                      .withSampleRate (sampleRate)
                                                      .withNumChannels (2)
                                                      .withBitsPerSample (32)
                                                      .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));

        constexpr int chunk = 16384;
        juce::AudioBuffer<float> sum (2, chunk), part (2, chunk);
        FrameAnalyser analyser (mix.frames, sampleRate, 0);

        for (juce::int64 pos = 0; pos < length && ! cancelled; pos += chunk)
        {
            const auto n = (int) std::min ((juce::int64) chunk, length - pos);
            sum.clear();

            for (auto& reader : readers)
            {
                const bool stereo = reader->numChannels > 1;
                reader->read (&part, 0, n, pos, true, stereo);

                sum.addFrom (0, 0, part, 0, 0, n);
                sum.addFrom (1, 0, part, stereo ? 1 : 0, 0, n);
            }

            if (writer != nullptr)
                writer->writeFromAudioSampleBuffer (sum, 0, n);

            analyser.process (sum.getReadPointer (0), sum.getReadPointer (1), n);
        }

        analyser.finish();
        writer.reset();   // flushes the file

        if (! cancelled)
            mix.pre = exporter::measure (mixFile);
    }

    //==============================================================================
    /** Gated integrated loudness (BS.1770-4) from 100 ms frames, as in Export.cpp. */
    double integratedLoudness (const Frames& frames)
    {
        std::vector<double> blocks;

        for (size_t j = 3; j < frames.size(); ++j)
            blocks.push_back (((double) frames[j - 3].k + frames[j - 2].k + frames[j - 1].k + frames[j].k) / 4.0);

        const auto meanAbove = [&blocks] (double threshold)
        {
            double total = 0.0;
            int count = 0;

            for (auto p : blocks)
            {
                if (p > threshold)
                {
                    total += p;
                    ++count;
                }
            }

            return count > 0 ? total / count : 0.0;
        };

        const auto absoluteGate = std::pow (10.0, (-70.0 + 0.691) / 10.0);
        const auto ungated = meanAbove (absoluteGate);

        if (ungated <= 0.0)
            return silenceDb;

        return -0.691 + 10.0 * std::log10 (meanAbove (std::max (absoluteGate, ungated / 10.0)));
    }

    double percentile (std::vector<double> values, double q)
    {
        if (values.empty())
            return silenceDb;

        std::sort (values.begin(), values.end());
        return values[(size_t) std::llround (q * (double) (values.size() - 1))];
    }

    struct Metrics
    {
        bool hasSound = false;
        double lufs = silenceDb, peakDb = silenceDb, rmsDb = silenceDb, activeSeconds = 0.0;
        double p10 = silenceDb, p50 = silenceDb, p80 = silenceDb, p90 = silenceDb;
        std::array<double, numBands> bandsDb {};
        std::vector<char> active;   // frames where the track is actually playing something
        double decay = 0.0;         // how much a loud moment has faded 300 ms later (dB): low = more reverb
    };

    Metrics measureFrames (const Frames& frames)
    {
        Metrics m;
        m.active.assign (frames.size(), 0);
        std::vector<double> levels;
        float peak = 0.0f;

        for (auto& f : frames)
        {
            peak = std::max (peak, f.peak);

            if (f.e > 1.0e-10f)
                levels.push_back (powerToDb (f.e));
        }

        m.peakDb = juce::Decibels::gainToDecibels ((double) peak, silenceDb);

        if (levels.empty())
            return m;

        // "Playing" = no more than 35 dB below its loud parts (and above -60 dBFS).
        const auto threshold = std::max (-60.0, percentile (levels, 0.98) - 35.0);
        double energy = 0.0;
        std::array<double, numBands> bandEnergy {};
        std::vector<double> activeLevels;

        for (size_t i = 0; i < frames.size(); ++i)
        {
            const auto& f = frames[i];

            if (f.e <= 1.0e-10f || powerToDb (f.e) <= threshold)
                continue;

            m.active[i] = 1;
            energy += f.e;
            activeLevels.push_back (powerToDb (f.e));

            for (size_t b = 0; b < numBands; ++b)
                bandEnergy[b] += f.bands[b];
        }

        if (activeLevels.empty())
            return m;

        m.hasSound = true;
        m.activeSeconds = (double) activeLevels.size() * frameSeconds;
        m.rmsDb = powerToDb (energy / (double) activeLevels.size());
        m.p10 = percentile (activeLevels, 0.1);
        m.p50 = percentile (activeLevels, 0.5);
        m.p80 = percentile (activeLevels, 0.8);
        m.p90 = percentile (activeLevels, 0.9);
        m.lufs = integratedLoudness (frames);

        for (size_t b = 0; b < numBands; ++b)
            m.bandsDb[b] = std::max (-60.0, powerToDb (bandEnergy[b] / energy));

        // Reverb, roughly: after each loud peak, how fast the sound dies away. A dry take falls
        // quickly between notes and words; a wet one keeps ringing.
        std::vector<double> drops;
        constexpr size_t later = 3;   // 300 ms

        for (size_t i = 1; i + later < frames.size(); ++i)
        {
            const auto e = frames[i].e;

            if (! m.active[i] || powerToDb (e) < m.p80 || e <= frames[i - 1].e || e < frames[i + 1].e)
                continue;

            drops.push_back (juce::jlimit (0.0, 40.0, powerToDb (e) - powerToDb (std::max (frames[i + later].e, 1.0e-12f))));
        }

        if (drops.size() >= 5)
            m.decay = percentile (drops, 0.5);

        return m;

    }

    struct Contribution
    {
        const Frames* frames;
        double scale;
        const TrackData* ridden = nullptr;   // a part read from its file: the spotlight's dips are added here
        double at (size_t i) const
        {
            double db = 0.0;
            if (ridden != nullptr)
                for (auto& r : ridden->rides)
                    db = std::min (db, fx::Spotlight::decibelsAt (((double) i + 0.5) * frameSeconds, r[0], r[1], r[2]));
            return scale * std::pow (10.0, db / 10.0) * (*frames)[i].k;
        }
    };

    /** Loudness (K-weighted) of `target` minus that of the sum of `others`, over the frames where the
        target plays. Nothing if either is silent there. */
    std::optional<double> balanceOver (const Frames& target, double targetScale, const std::vector<char>& active,
                                       const std::vector<Contribution>& others)
    {
        double a = 0.0, b = 0.0;

        for (size_t i = 0; i < target.size(); ++i)
        {
            if (! active[i])
                continue;

            a += targetScale * target[i].k;

            for (auto& o : others)
                b += o.at (i);
        }

        if (a <= 1.0e-12 || b <= 1.0e-12)
            return {};

        return 10.0 * std::log10 (a / b);
    }

    bool isVoice (const juce::String& role)     { return role == "vocal" || role == "backing"; }

    bool sameGroup (const juce::String& a, const juce::String& b)
    {
        return a == b || (isVoice (a) && isVoice (b));
    }

    /** What a track is, from its name (Spanish or the usual stem names: vocals, drums, bass, other...). */
    juce::String roleFor (const juce::String& name)
    {
        auto n = name.toLowerCase()
                     .replace (text ("á"), "a").replace (text ("é"), "e").replace (text ("í"), "i")
                     .replace (text ("ó"), "o").replace (text ("ú"), "u").replace (text ("ñ"), "n");

        const auto has = [&n] (std::initializer_list<const char*> words)
        {
            for (auto* w : words)
                if (n.contains (w))
                    return true;

            return false;
        };

        if (has ({ "no_vocal", "no vocal", "novocal", "sin voz", "instrumental", "accompan", "acompan", "karaoke" })) return "other";
        if (has ({ "coro", "backing", "choir", "armonia", "harmon" }))                                return "backing";
        if (has ({ "voz", "voces", "vocal", "voice", "vox", "canto", "cantante" }))                   return "vocal";
        if (has ({ "guitar", "gtr", "requinto" }))                                                     return "guitar";
        if (has ({ "bajo", "bass" }))                                                                  return "bass";
        if (has ({ "bateria", "drum", "perc" }))                                                       return "drums";
        if (has ({ "piano", "teclado", "keys", "synth", "sinte", "organ" }))                           return "keys";
        if (has ({ "solo", "lead", "punteo", "riff" }))                                                return "guitar";
        return "other";
    }

    //==============================================================================
    // Plugins the assistant creates (tagged with tagProperty) and their values in real units.

    te::Plugin* findTagged (te::PluginList& list, const juce::String& tag)
    {
        for (auto* p : list)
            if (p->state[tagProperty].toString() == tag)
                return p;

        return nullptr;
    }

    juce::var readEq (te::EqualiserPlugin& eq)
    {
        return makeObject ({ { "loFreq",   eq.loFreq->getCurrentValue() },   { "loGain",   eq.loGain->getCurrentValue() },   { "loQ",   eq.loQ->getCurrentValue() },
                             { "midFreq1", eq.midFreq1->getCurrentValue() }, { "midGain1", eq.midGain1->getCurrentValue() }, { "midQ1", eq.midQ1->getCurrentValue() },
                             { "midFreq2", eq.midFreq2->getCurrentValue() }, { "midGain2", eq.midGain2->getCurrentValue() }, { "midQ2", eq.midQ2->getCurrentValue() },
                             { "hiFreq",   eq.hiFreq->getCurrentValue() },   { "hiGain",   eq.hiGain->getCurrentValue() },   { "hiQ",   eq.hiQ->getCurrentValue() } });
    }

    void writeEq (te::EqualiserPlugin& eq, const juce::var& v)
    {
        // The setters clamp to the plugin's ranges (20 Hz..20 kHz, -20..+20 dB, Q 0.1..4).
        if (v.hasProperty ("loFreq"))   eq.setLowFreq   (toFloat (v["loFreq"]));
        if (v.hasProperty ("loGain"))   eq.setLowGain   (toFloat (v["loGain"]));
        if (v.hasProperty ("loQ"))      eq.setLowQ      (toFloat (v["loQ"]));
        if (v.hasProperty ("midFreq1")) eq.setMidFreq1  (toFloat (v["midFreq1"]));
        if (v.hasProperty ("midGain1")) eq.setMidGain1  (toFloat (v["midGain1"]));
        if (v.hasProperty ("midQ1"))    eq.setMidQ1     (toFloat (v["midQ1"]));
        if (v.hasProperty ("midFreq2")) eq.setMidFreq2  (toFloat (v["midFreq2"]));
        if (v.hasProperty ("midGain2")) eq.setMidGain2  (toFloat (v["midGain2"]));
        if (v.hasProperty ("midQ2"))    eq.setMidQ2     (toFloat (v["midQ2"]));
        if (v.hasProperty ("hiFreq"))   eq.setHighFreq  (toFloat (v["hiFreq"]));
        if (v.hasProperty ("hiGain"))   eq.setHighGain  (toFloat (v["hiGain"]));
        if (v.hasProperty ("hiQ"))      eq.setHighQ     (toFloat (v["hiQ"]));
    }

    /** room and wet, 0..1 (the pedal's "Sala" and "Mezcla" knobs). */
    juce::var readReverb (te::ReverbPlugin& r)
    {
        return makeObject ({ { "room", std::round (r.roomSizeParam->getCurrentValue() * 100.0f) / 100.0 },
                             { "wet",  std::round (r.wetParam->getCurrentValue() * 100.0f) / 100.0 } });
    }

    void writeReverb (te::ReverbPlugin& r, const juce::var& v)
    {
        if (v.hasProperty ("room")) r.roomSizeParam->setParameter (juce::jlimit (0.0f, 1.0f, toFloat (v["room"])), juce::sendNotification);
        if (v.hasProperty ("wet"))  r.wetParam->setParameter      (juce::jlimit (0.0f, 1.0f, toFloat (v["wet"])),  juce::sendNotification);
    }

    juce::var readDoubler (room99::fx::DoublerPlugin& d)
    {
        const auto two = [] (float v) { return std::round (v * 100.0f) / 100.0; };
        return makeObject ({ { "level", two (d.level->getCurrentValue()) }, { "width", two (d.width->getCurrentValue()) },
                             { "delay", round1 (d.delay->getCurrentValue()) }, { "centre", two (d.centre->getCurrentValue()) } });
    }

    void writeDoubler (room99::fx::DoublerPlugin& d, const juce::var& v)
    {
        if (v.hasProperty ("level"))  d.level->setParameter  (juce::jlimit (0.0f, 1.0f,  toFloat (v["level"])),  juce::sendNotification);
        if (v.hasProperty ("width"))  d.width->setParameter  (juce::jlimit (0.0f, 1.0f,  toFloat (v["width"])),  juce::sendNotification);
        if (v.hasProperty ("delay"))  d.delay->setParameter  (juce::jlimit (8.0f, 40.0f, toFloat (v["delay"])),  juce::sendNotification);
        if (v.hasProperty ("centre")) d.centre->setParameter (juce::jlimit (0.0f, 1.0f,  toFloat (v["centre"])), juce::sendNotification);
    }

    juce::var readDelay (te::DelayPlugin& d)
    {
        return makeObject ({ { "ms", d.lengthMs.get() }, { "feedback", round1 (d.feedbackDb->getCurrentValue()) },
                             { "mix", std::round (d.mixProportion->getCurrentValue() * 100.0f) / 100.0 } });
    }

    void writeDelay (te::DelayPlugin& d, const juce::var& v)
    {
        if (v.hasProperty ("ms"))       d.lengthMs = juce::jlimit (20, 1000, juce::roundToInt ((double) v["ms"]));
        if (v.hasProperty ("feedback")) d.feedbackDb->setParameter (juce::jlimit (-30.0f, -3.0f, toFloat (v["feedback"])), juce::sendNotification);
        if (v.hasProperty ("mix"))      d.mixProportion->setParameter (juce::jlimit (0.0f, 1.0f, toFloat (v["mix"])), juce::sendNotification);
    }

    /** What the "Que suene como la original" pedals hold now: { eq, reverb, doubler } (each one or void). */
    juce::var matchValuesOf (te::AudioTrack& track)
    {
        juce::var eqValues, reverbValues, doublerValues;

        for (auto* p : track.pluginList)
        {
            const auto tag = p->state[tagProperty].toString();

            if (tag == "match")
                if (auto* eq = dynamic_cast<te::EqualiserPlugin*> (p))
                    eqValues = readEq (*eq);

            if (tag == "matchverb")
                if (auto* r = dynamic_cast<te::ReverbPlugin*> (p))
                    reverbValues = readReverb (*r);

            if (tag == "matchdouble")
                if (auto* d = dynamic_cast<room99::fx::DoublerPlugin*> (p))
                    doublerValues = readDoubler (*d);
        }

        return makeObject ({ { "eq", eqValues }, { "reverb", reverbValues }, { "doubler", doublerValues } });
    }

    /** threshold in dB, ratio as "N:1" (100 = limiter, ∞:1), attack/release in ms, output in dB. */
    juce::var readCompressor (te::CompressorPlugin& c)
    {
        const auto ratio = c.ratio.getCurrentValue();   // stored as 1/ratio, 0 = ∞:1

        return makeObject ({ { "threshold", round1 (juce::Decibels::gainToDecibels (c.thresholdGain.getCurrentValue())) },
                             { "ratio",     ratio <= 0.001f ? 100.0 : round1 (1.0 / ratio) },
                             { "attack",    round1 (c.attackMs.getCurrentValue()) },
                             { "release",   round1 (c.releaseMs.getCurrentValue()) },
                             { "output",    round1 (c.outputDb.getCurrentValue()) } });
    }

    void writeCompressor (te::CompressorPlugin& c, const juce::var& v)
    {
        constexpr auto notify = juce::sendNotification;

        if (v.hasProperty ("threshold"))
            c.thresholdGain.setParameter (juce::jlimit (0.01f, 1.0f, juce::Decibels::decibelsToGain (toFloat (v["threshold"]))), notify);

        if (v.hasProperty ("ratio"))
        {
            const auto ratio = toFloat (v["ratio"]);
            c.ratio.setParameter (ratio >= 100.0f ? 0.0f : juce::jlimit (0.0f, 0.95f, 1.0f / std::max (1.0f, ratio)), notify);
        }

        if (v.hasProperty ("attack"))   c.attackMs.setParameter  (juce::jlimit (0.3f, 200.0f, toFloat (v["attack"])), notify);
        if (v.hasProperty ("release"))  c.releaseMs.setParameter (juce::jlimit (10.0f, 300.0f, toFloat (v["release"])), notify);
        if (v.hasProperty ("output"))   c.outputDb.setParameter  (juce::jlimit (-10.0f, 24.0f, toFloat (v["output"])), notify);
    }

    /** The assistant's chain on the master, as an apply payload (or the payload that removes it). */
    juce::var masterChainPayload (te::Edit& edit)
    {
        auto& list = edit.getMasterPluginList();
        auto* eq      = dynamic_cast<te::EqualiserPlugin*> (findTagged (list, "master-eq"));
        auto* glue    = dynamic_cast<te::CompressorPlugin*> (findTagged (list, "master-glue"));
        auto* limiter = dynamic_cast<te::CompressorPlugin*> (findTagged (list, "master-limiter"));

        if (eq == nullptr && glue == nullptr && limiter == nullptr)
            return makeObject ({ { "op", "removeMasterChain" } });

        return makeObject ({ { "op",      "masterChain" },
                             { "eq",      eq != nullptr ? readEq (*eq) : juce::var() },
                             { "glue",    glue != nullptr ? readCompressor (*glue) : juce::var() },
                             { "limiter", limiter != nullptr ? readCompressor (*limiter) : juce::var() } });
    }

    void removeAssistantPlugins (te::PluginList& list)
    {
        juce::Array<te::Plugin::Ptr> tagged;

        for (auto* p : list)
            if (p->state.hasProperty (tagProperty))
                tagged.add (p);

        for (auto& p : tagged)
            p->deleteFromParent();
    }

    juce::var readMaster (te::Edit& edit, bool& neutral)
    {
        juce::Array<juce::var> plugins;
        neutral = true;

        for (auto* p : edit.getMasterPluginList())
        {
            neutral = neutral && ! p->isEnabled();
            plugins.add (makeObject ({ { "name", p->getName() }, { "enabled", p->isEnabled() },
                                       { "assistant", p->state[tagProperty].toString() } }));
        }

        double volumeDb = 0.0;

        if (auto mv = edit.getMasterVolumePlugin())
            volumeDb = mv->getVolumeDb();

        neutral = neutral && std::abs (volumeDb) < 0.05;

        auto chain = masterChainPayload (edit);

        return makeObject ({ { "volumeDb", round1 (volumeDb) },
                             { "plugins",  plugins },
                             { "chain",    chain["op"].toString() == "masterChain" ? chain : juce::var() } });
    }

    te::Edit* findEdit (Session& session)
    {
        const auto state = session.getState();   // kept alive: getArray() points inside it

        if (auto* tracks = state["tracks"].getArray())
            for (auto& t : *tracks)
                if (auto* track = session.findTrack (t["id"].toString()))
                    return &track->edit;

        return nullptr;
    }

    /** The pedal pedals::add() just put in: right before the track's volume/pan plugin. */
    te::Plugin* pedalJustAdded (te::AudioTrack& t)
    {
        auto& list = t.pluginList;
        const auto volumeIndex = list.indexOf (t.getVolumePlugin());
        const auto index = volumeIndex >= 0 ? volumeIndex - 1 : list.size() - 1;
        return index >= 0 ? list[index] : nullptr;
    }

    //==============================================================================
    juce::var loudnessVar (const exporter::Loudness& l)
    {
        return makeObject ({ { "lufs", round1 (l.lufs) }, { "truePeak", round1 (l.truePeakDb) }, { "samplePeak", round1 (l.samplePeakDb) } });
    }

    juce::var bandsVar (const std::array<double, numBands>& bands)
    {
        auto* o = new juce::DynamicObject();

        for (size_t b = 0; b < numBands; ++b)
            o->setProperty (bandKeys[b], round1 (bands[b]));

        return juce::var (o);
    }

    juce::var levelsVar (const Metrics& m)
    {
        return makeObject ({ { "p10", round1 (m.p10) }, { "p50", round1 (m.p50) }, { "p80", round1 (m.p80) }, { "p90", round1 (m.p90) } });
    }

    juce::var optionalVar (std::optional<double> x)    { return x ? juce::var (round1 (*x)) : juce::var(); }

    /** Which part of the maqueta each of my tracks should sound like. */
    juce::String partFor (const juce::String& role, const juce::String& name)
    {
        if (role == "vocal")  return "voz";
        if (role == "bass")   return "bajo";
        if (role == "drums")  return "bateria";
        if (role == "keys")   return "piano";

        if (role == "guitar")
        {
            const auto n = name.toLowerCase();

            for (auto* w : { "lead", "solo", "punteo", "requinto", "arreglo", "riff" })
                if (n.contains (w))
                    return "guitarra_lead";

            return "guitarra_ritmica";
        }

        return {};
    }

    /** What to compare one of my tracks with: a part of the original, only in the passage I play.
        (A 45 s solo against the guitar of the whole song would copy the tone and level of the verses.) */
    struct Reference
    {
        size_t index = 0;
        Metrics metrics;        // of that passage
        bool partial = false;   // the part also plays a good while outside of it
    };

    std::optional<Reference> referenceFor (const std::vector<TrackData>& tracks, const std::vector<Metrics>& metrics, size_t mine)
    {
        const auto& t = tracks[mine];
        const auto& active = metrics[mine].active;
        const auto key = partFor (t.role, t.name);
        constexpr size_t margin = 10;   // 1 s: my timing isn't the record's
        std::vector<char> near (active.size(), 0);

        for (size_t f = 0; f < active.size(); ++f)
            if (active[f])
                for (size_t g = f > margin ? f - margin : 0; g < std::min (active.size(), f + margin + 1); ++g)
                    near[g] = 1;

        const bool haveParts = std::any_of (tracks.begin(), tracks.end(), [] (auto& o) { return o.stem.isNotEmpty(); });
        std::optional<Reference> best;
        double bestScore = -1.0e9;

        for (size_t j = 0; j < tracks.size(); ++j)
        {
            const auto& o = tracks[j];

            if (o.kind != "original" || o.bus || ! metrics[j].hasSound || o.role != t.role || (haveParts && o.stem.isEmpty()))
                continue;

            auto passage = o.frames;

            for (size_t f = 0; f < passage.size(); ++f)
                if (! near[f])
                    passage[f] = {};

            auto m = measureFrames (passage);

            // Silent there, or only what leaked from the other instruments: nothing to copy.
            if (! m.hasSound || m.activeSeconds < 0.25 * metrics[mine].activeSeconds || m.lufs < metrics[j].lufs - 20.0)
                continue;

            // The AI may leave a solo in the other guitar: the named part wins unless that one is much louder here.
            const double score = m.lufs + powerToDb (o.unityScale) + (o.stem == key ? 6.0 : 0.0);

            if (score > bestScore)
            {
                bestScore = score;
                best = Reference { j, std::move (m), false };
                best->partial = best->metrics.activeSeconds < 0.6 * metrics[j].activeSeconds;
            }
        }

        return best;
    }

    /** How a part sounds in my mix now. The rendered tracks already have their dips in the audio. */
    Contribution heardNow (const TrackData& t)     { return { &t.frames, 1.0, t.source == "clips" ? &t : nullptr }; }

    /** A solo against each group of the song, only while it plays (dB; void = silent there). */
    juce::var spotlightMoment (const std::vector<TrackData>& tracks, const std::vector<Metrics>& metrics, size_t solo)
    {
        std::vector<Contribution> groups[4];   // mine, voice, guitars, band: as in fx::Spotlight

        for (size_t j = 0; j < tracks.size(); ++j)
        {
            const auto& o = tracks[j];

            if (j == solo || ! o.audible || o.bus || ! metrics[j].hasSound)
                continue;

            groups[o.kind == "mine" ? 0 : o.stem == "voz" ? 1 : o.stem.startsWith ("guitarra") ? 2 : 3].push_back (heardNow (o));
        }

        auto* v = new juce::DynamicObject();
        const char* names[] = { "mine", "voice", "guitars", "band" };

        for (int g = 0; g < 4; ++g)
            v->setProperty (names[g], optionalVar (balanceOver (tracks[solo].frames, 1.0, metrics[solo].active, groups[g])));

        return juce::var (v);
    }

    /** "Que suene como la original": each of my tracks against its part of the separated song.
        Tone (band shares), level (balance against the rest, as in the record), stereo place and reverb. */
    juce::var matchOriginal (const std::vector<TrackData>& tracks, const std::vector<Metrics>& metrics)
    {
        juce::Array<juce::var> out;

        if (std::none_of (tracks.begin(), tracks.end(), [] (auto& t) { return t.stem.isNotEmpty(); }))
            return out;

        for (size_t i = 0; i < tracks.size(); ++i)
        {
            auto& t = tracks[i];

            if ((t.kind != "mine" && t.kind != "drums") || ! t.audible || ! metrics[i].hasSound)
                continue;

            const auto ref = referenceFor (tracks, metrics, i);

            if (! ref)
                continue;

            const auto s = ref->index;
            const auto& there = ref->metrics;
            const auto& stem = tracks[s];

            // Level: mine against what sounds with it, the part against the rest of the record.
            std::vector<Contribution> heard, record;

            for (size_t j = 0; j < tracks.size(); ++j)
            {
                if (j == i || j == s || tracks[j].bus || ! metrics[j].hasSound || sameGroup (tracks[j].role, t.role))
                    continue;

                if (tracks[j].audible)
                    heard.push_back (heardNow (tracks[j]));

                if (tracks[j].stem.isNotEmpty() && j != s)
                    record.push_back ({ &tracks[j].frames, tracks[j].unityScale });
            }

            const auto balance = balanceOver (t.frames, 1.0, metrics[i].active, heard);
            const auto refBalance = balanceOver (stem.frames, stem.unityScale, there.active, record);
            const auto gap = balance && refBalance && t.spot.isVoid() ? std::optional<double> (*balance - *refBalance) : std::nullopt;

            out.add (makeObject ({ { "trackId", t.id }, { "name", t.name }, { "role", t.role },
                                   { "stemId", stem.id }, { "stemName", stem.name }, { "stem", stem.stem },
                                   { "lead", partFor (t.role, t.name) == "guitarra_lead" }, { "partial", ref->partial },
                                   { "volume", round1 (t.volumeDb) }, { "pan", std::round (t.pan * 100.0) / 100.0 },
                                   { "mineBands", bandsVar (metrics[i].bandsDb) }, { "stemBands", bandsVar (there.bandsDb) },
                                   { "balance", optionalVar (balance) }, { "referenceBalance", optionalVar (refBalance) },
                                   { "gap", optionalVar (gap) },
                                   { "minePlace", std::round (t.stereo.pan() * 100.0) / 100.0 },
                                   { "stemPlace", std::round (stem.stereo.pan() * 100.0) / 100.0 },
                                   { "mineCorrelation", std::round (t.stereo.correlation() * 100.0) / 100.0 },
                                   { "stemCorrelation", std::round (stem.stereo.correlation() * 100.0) / 100.0 },
                                   { "mineDecay", round1 (metrics[i].decay) }, { "stemDecay", round1 (there.decay) },
                                   { "space", t.space }, { "current", t.matchValues } }));
        }

        return out;
    }

    /** The analysis JSON (docs/ASISTENTE.md). Cheap: everything heavy was done on the other threads. */

    juce::var buildAnalysis (const juce::String& sessionName, double seconds, double sampleRate,
                             const std::vector<TrackData>& tracks, const MixData& mix)
    {
        std::vector<Metrics> metrics;

        for (auto& t : tracks)
            metrics.push_back (measureFrames (t.frames));

        juce::Array<juce::var> trackVars;

        for (size_t i = 0; i < tracks.size(); ++i)
        {
            auto& t = tracks[i];
            auto& m = metrics[i];
            juce::Array<juce::var> tags;

            for (auto& tag : t.assistantTags)
                tags.add (tag);

            const bool solo = t.kind == "mine" && t.audible && m.hasSound && t.role == "guitar" && partFor (t.role, t.name) == "guitarra_lead";
            trackVars.add (makeObject ({ { "id", t.id }, { "name", t.name }, { "kind", t.kind }, { "role", t.role },
                                         { "moment", solo ? spotlightMoment (tracks, metrics, i) : juce::var() },
                                         { "spotlight", t.spot }, { "spotClip", t.spotClip },
                                         { "volume", round1 (t.volumeDb) }, { "pan", round1 (t.pan * 100.0) / 100.0 },
                                         { "mute", t.mute }, { "solo", t.solo }, { "audible", t.audible },
                                         { "source", t.source }, { "faderGain", round1 (t.faderGainDb) },
                                         { "pedals", t.pedals }, { "assistantPedals", tags },
                                         { "lufs", round1 (m.lufs) }, { "peak", round1 (m.peakDb) }, { "rms", round1 (m.rmsDb) },
                                         { "crest", m.hasSound ? round1 (m.peakDb - m.rmsDb) : 0.0 },
                                         { "activeSeconds", round1 (m.activeSeconds) },
                                         { "levels", levelsVar (m) }, { "bands", bandsVar (m.bandsDb) },
                                         { "recordingPeak", round1 (t.recordingPeakDb) },
                                         { "stem", t.stem }, { "bus", t.bus },
                                         { "place", round1 (t.stereo.pan() * 100.0) / 100.0 },
                                         { "correlation", std::round (t.stereo.correlation() * 100.0) / 100.0 },
                                         { "decay", round1 (m.decay) } }));
        }

        // Balances: each of my tracks against what sounds with it, compared with how the original
        // record balances the same instrument against the rest (originals at 0 dB, as in the record).
        juce::Array<juce::var> balances;

        for (size_t i = 0; i < tracks.size(); ++i)
        {
            auto& t = tracks[i];

            if (t.kind != "mine" || ! metrics[i].hasSound || t.role == "other" || t.role == "backing")
                continue;

            std::vector<Contribution> heard;

            for (size_t j = 0; j < tracks.size(); ++j)
                if (j != i && tracks[j].audible && ! tracks[j].bus && metrics[j].hasSound && ! sameGroup (tracks[j].role, t.role))
                    heard.push_back (heardNow (tracks[j]));

            const auto balance = balanceOver (t.frames, 1.0, metrics[i].active, heard);

            if (! balance)
                continue;

            const auto ref = referenceFor (tracks, metrics, i);
            std::optional<double> refBalance;

            if (ref && t.spot.isVoid())   // in the spotlight it is meant to be louder than the record's
            {
                std::vector<Contribution> band;

                for (size_t j = 0; j < tracks.size(); ++j)
                    if (j != ref->index && tracks[j].kind == "original" && ! tracks[j].bus && metrics[j].hasSound && ! sameGroup (tracks[j].role, t.role))
                        band.push_back ({ &tracks[j].frames, tracks[j].unityScale });

                refBalance = balanceOver (tracks[ref->index].frames, tracks[ref->index].unityScale, ref->metrics.active, band);
            }

            // No original to compare with: a lead vocal (or a solo, which takes its place) usually sits about 1 dB under the music.
            const bool rule = ! refBalance && (t.role == "vocal" || partFor (t.role, t.name) == "guitarra_lead");

            if (rule)
                refBalance = t.spot.isVoid() ? -1.0 : 0.5;

            const auto gap = refBalance ? std::optional<double> (*balance - *refBalance) : std::nullopt;

            balances.add (makeObject ({ { "trackId", t.id }, { "role", t.role },
                                        { "balance", round1 (*balance) },
                                        { "referenceId",   ref && ! rule ? juce::var (tracks[ref->index].id) : juce::var() },
                                        { "referenceName", ref && ! rule ? juce::var (tracks[ref->index].name) : juce::var() },
                                        { "referenceBalance", optionalVar (refBalance) },
                                        { "gap", optionalVar (gap) },
                                        { "rule", rule } }));
        }

        // The lead vocal: is it buried in the presence band (2-5 kHz, where words are understood)?
        juce::var vocalVar;
        std::optional<size_t> lead;

        for (size_t i = 0; i < tracks.size(); ++i)
            if (tracks[i].kind == "mine" && tracks[i].role == "vocal" && tracks[i].audible && metrics[i].hasSound)
                if (! lead || metrics[i].lufs > metrics[*lead].lufs)
                    lead = i;

        if (lead)
        {
            const auto& voice = tracks[*lead];
            std::vector<size_t> accomp;

            for (size_t j = 0; j < tracks.size(); ++j)
                if (j != *lead && tracks[j].audible && ! tracks[j].bus && metrics[j].hasSound && ! isVoice (tracks[j].role))
                    accomp.push_back (j);

            double vp = 0.0, ap = 0.0, ve = 0.0, ae = 0.0;
            int frames = 0, masked = 0;
            std::vector<double> presenceOf (tracks.size(), 0.0);

            for (size_t i = 0; i < voice.frames.size(); ++i)
            {
                if (! metrics[*lead].active[i])
                    continue;

                const double v = voice.frames[i].bands[presence];
                double a = 0.0;

                for (auto j : accomp)
                {
                    const double p = tracks[j].frames[i].bands[presence];
                    a += p;
                    presenceOf[j] += p;
                    ae += tracks[j].frames[i].e;
                }

                ++frames;
                masked += a > 2.0 * v ? 1 : 0;   // the music is 3 dB louder than the voice there
                vp += v;
                ap += a;
                ve += voice.frames[i].e;
            }

            juce::var loudestId, loudestName, originalAudibleId;
            double loudest = 0.0;

            for (auto j : accomp)
            {
                if (presenceOf[j] > loudest)
                {
                    loudest = presenceOf[j];
                    loudestId = tracks[j].id;
                    loudestName = tracks[j].name;
                }
            }

            for (size_t j = 0; j < tracks.size(); ++j)
                if (tracks[j].kind == "original" && tracks[j].role == "vocal" && tracks[j].audible && metrics[j].hasSound)
                    originalAudibleId = tracks[j].id;

            vocalVar = makeObject ({ { "trackId", voice.id },
                                     { "presenceBalance", ap > 0.0 && vp > 0.0 ? juce::var (round1 (powerToDb (vp / ap))) : juce::var() },
                                     { "overallBalance",  ae > 0.0 && ve > 0.0 ? juce::var (round1 (powerToDb (ve / ae))) : juce::var() },
                                     { "maskedFraction", frames > 0 ? std::round (100.0 * masked / frames) / 100.0 : 0.0 },
                                     { "loudestPresenceTrackId", loudestId },
                                     { "loudestPresenceTrackName", loudestName },
                                     { "originalAudibleId", originalAudibleId } });
        }

        const auto match = matchOriginal (tracks, metrics);
        const auto mixMetrics = measureFrames (mix.frames);

        auto mixVar = makeObject ({ { "empty", mix.empty },
                                    { "pre", loudnessVar (mix.pre) },
                                    { "post", loudnessVar (mix.post) },
                                    { "postMeasured", mix.postMeasured },
                                    { "bands", bandsVar (mixMetrics.bandsDb) },
                                    { "levels", levelsVar (mixMetrics) },
                                    { "master", mix.master } });

        return makeObject ({ { "version", 1 },
                             { "session", sessionName },
                             { "seconds", round1 (seconds) },
                             { "sampleRate", sampleRate },
                             { "frameSeconds", frameSeconds },
                             { "targets", makeObject ({ { "lufs", targetLufs }, { "truePeak", targetTruePeak } }) },
                             { "tracks", trackVars },
                             { "balances", balances },
                             { "vocal", vocalVar },
                             { "match", match },
                             { "mix", mixVar } });
    }

    //==============================================================================
    // Spanish text for the report.

    const juce::String minus = juce::String::charToString (0x2212);   // "−" (Franklin Gothic / Rockwell have it)

    juce::String number (double x, int decimals = 1)
    {
        const auto r = std::round (x * std::pow (10.0, decimals)) / std::pow (10.0, decimals);
        const auto s = decimals > 0 ? juce::String (std::abs (r), decimals) : juce::String (juce::roundToInt (std::abs (r)));
        return (r < 0.0 ? minus : juce::String()) + s;
    }

    juce::String signedNumber (double x, int decimals = 1)
    {
        return (std::round (x * std::pow (10.0, decimals)) > 0.0 ? "+" : "") + number (x, decimals);
    }

    juce::String panText (double pan)
    {
        const auto v = juce::roundToInt (pan * 100.0);
        return v == 0 ? juce::String ("C") : (v < 0 ? "L" : "R") + juce::String (std::abs (v));
    }

    juce::String minutes (double seconds)
    {
        const auto s = juce::roundToInt (seconds);
        return juce::String (s / 60) + ":" + juce::String (s % 60).paddedLeft ('0', 2);
    }

    double roundToHalf (double x)       { return std::round (x * 2.0) / 2.0; }

    juce::var metric (const juce::String& label, const juce::String& value)
    {
        return makeObject ({ { "label", label }, { "value", value } });
    }

    juce::var suggestion (const juce::String& id, const juce::String& title, const juce::String& body,
                          const juce::String& reason, const char* impact, const juce::var& apply = {})
    {
        return makeObject ({ { "id", id }, { "title", title }, { "text", body }, { "reason", reason },
                             { "impact", impact }, { "apply", apply } });
    }

    juce::var setTrackPayload (const juce::String& trackId, const char* prop, double value)
    {
        return makeObject ({ { "op", "setTrack" }, { "trackId", trackId }, { "prop", prop }, { "value", value } });
    }

    juce::var pedalPayload (const juce::String& trackId, const char* type, const char* tag, const juce::var& values)
    {
        return makeObject ({ { "op", "pedal" }, { "trackId", trackId }, { "type", type }, { "tag", tag }, { "values", values } });
    }

    struct RoleWords { const char* mine; const char* original; };   // "Tu voz" / "la original"

    RoleWords wordsFor (const juce::String& role)
    {
        if (role == "vocal")  return { "Tu voz",       "la original" };
        if (role == "guitar") return { "Tu guitarra",  "la original" };
        if (role == "keys")   return { "Tu piano",     "el original" };
        if (role == "bass")   return { "Tu bajo",      "el original" };
        if (role == "drums")  return { "Tu batería",   "la original" };
        return { "Tu pista", "la original" };
    }

    bool hasPedalType (const juce::var& pedals, const char* type)
    {
        if (auto* list = pedals.getArray())
            for (auto& p : *list)
                if (p["type"].toString() == type)
                    return true;

        return false;
    }

    bool hasTag (const juce::var& track, const char* tag)
    {
        if (auto* list = track["assistantPedals"].getArray())
            return list->contains (juce::var (tag));

        return false;
    }

    int severityOf (const juce::String& impact)     { return impact == "alto" ? 2 : impact == "medio" ? 1 : 0; }

    /** The assistant's master chain for a mix measured at `lufs`: gentle EQ, glue compressor, limiter. */
    juce::var newMasterChain (const juce::var& mix, double lufs)
    {
        const auto bands = mix["bands"];
        const double lowDb = bands["low"], airDb = bands["air"];
        const double loGain = lowDb > -4.0 ? -2.0 : lowDb < -14.0 ? 2.0 : 0.0;
        const double hiGain = airDb < -30.0 ? 2.0 : airDb > -16.0 ? -1.5 : 0.0;

        juce::var eq;

        if (loGain != 0.0 || hiGain != 0.0)
            eq = makeObject ({ { "loFreq", 100.0 }, { "loGain", loGain }, { "loQ", 0.7 },
                               { "midGain1", 0.0 }, { "midGain2", 0.0 },
                               { "hiFreq", 10000.0 }, { "hiGain", hiGain }, { "hiQ", 0.7 } });

        const double p80 = mix["levels"]["p80"];
        const auto threshold = juce::jlimit (-40.0, -3.0, std::round (p80 - 4.0));
        const auto makeup = juce::jlimit (-10.0, 24.0, round1 (targetLufs - lufs + 1.5));   // +1.5 for what the glue takes away

        return makeObject ({ { "op", "masterChain" },
                             { "eq", eq },
                             { "glue", makeObject ({ { "threshold", threshold }, { "ratio", 2.0 }, { "attack", 30.0 },
                                                      { "release", 150.0 }, { "output", makeup } }) },
                             { "limiter", makeObject ({ { "threshold", -2.5 }, { "ratio", 100.0 }, { "attack", 0.3 },
                                                         { "release", 60.0 }, { "output", 0.0 } }) } });
    }
}

//==============================================================================
namespace
{
    /** dB of the energy share of several bands together. */
    double shareOf (const juce::var& bands, std::initializer_list<const char*> keys)
    {
        double sum = 0.0;

        for (auto* k : keys)
            sum += std::pow (10.0, (double) bands[k] / 10.0);

        return powerToDb (sum);
    }

    juce::String placeText (double place, double correlation)
    {
        if (correlation < 0.5)
            return text ("abierta");

        const auto v = juce::roundToInt (place * 100.0);
        return std::abs (v) < 8 ? juce::String ("centro") : (v < 0 ? "izq " : "der ") + juce::String (std::abs (v));
    }

    /** The report half of "Que suene como la original": for each of my tracks, the two tone curves,
        four readings and a plan at 100 % (the panel scales it with "Qué tanto"). */
    juce::var matchReport (const juce::var& match)
    {
        juce::Array<juce::var> out;
        const auto* list = match.getArray();

        for (int i = 0; list != nullptr && i < list->size(); ++i)
        {
            const auto& m = list->getReference (i);
            const auto mine = m["mineBands"], orig = m["stemBands"];
            const auto current = m["current"];
            int changes = 0;

            // Tone: what the part has more (or less) of in each band, with the overall level taken out.
            double weight = 0.0, mean = 0.0;
            std::array<double, numBands> diff {}, curveMine {}, curveOrig {};

            for (size_t b = 0; b < numBands; ++b)
            {
                const double o = orig[bandKeys[b]], y = mine[bandKeys[b]];
                const double w = std::pow (10.0, o / 10.0);
                diff[b] = (o < -40.0 && y < -40.0) ? 0.0 : o - y;
                weight += w;
                mean += w * diff[b];
            }

            mean = weight > 0.0 ? mean / weight : 0.0;
            double biggest = 0.0;
            // The separation dulls the guitars, and a solo it left in the other guitar has the chords mixed in: don't chase all of it.
            const double limit = m["role"].toString() != "guitar" ? 9.0 : (bool) m["lead"] && m["stem"].toString() != "guitarra_lead" ? 4.0 : 6.0;

            for (size_t b = 0; b < numBands; ++b)
            {
                const double o = orig[bandKeys[b]], y = mine[bandKeys[b]];
                diff[b] = (o < -40.0 && y < -40.0) ? 0.0 : juce::jlimit (-limit, limit, diff[b] - mean);

                if (b == low && (bool) m["lead"])
                    diff[b] = std::min (0.0, diff[b]);   // a solo has no business down there

                biggest = std::max (biggest, std::abs (diff[b]));
                curveOrig[b] = round1 (o);
                curveMine[b] = round1 (y + mean);   // same overall level, so only the shape differs
            }

            juce::var eqPlan;

            if (biggest >= 1.5)
            {
                ++changes;
                const auto base = current["eq"];
                const bool hasBase = base.isObject();
                // The pedal's three knobs are Graves (low shelf), Presencia (mid 1) and Brillo (high
                // shelf), so presence (or the mids) goes on mid 1 and the body on the hidden mid 2.
                // Keep the band an earlier "Igualar" chose, so its correction adds up.
                const double baseMid = hasBase ? (double) base["midFreq1"] : 0.0;
                const bool keepMid = std::abs (baseMid - 3000.0) < 50.0 || std::abs (baseMid - 1000.0) < 50.0;
                const bool presenceSide = keepMid ? baseMid > 1500.0 : std::abs (diff[presence]) >= std::abs (diff[mid]);
                auto get = [&] (const char* k, double fallback) { return hasBase ? (double) base[k] : fallback; };

                auto values = makeObject ({ { "loFreq", 120.0 }, { "loQ", 0.7 },
                                            { "midFreq1", presenceSide ? 3000.0 : 1000.0 }, { "midQ1", 1.0 },
                                            { "midFreq2", 350.0 }, { "midQ2", 1.0 },
                                            { "hiFreq", 6500.0 }, { "hiQ", 0.7 } });
                auto baseGains = makeObject ({ { "loGain", get ("loGain", 0.0) }, { "midGain1", keepMid ? get ("midGain1", 0.0) : 0.0 },

                                               { "midGain2", get ("midGain2", 0.0) }, { "hiGain", get ("hiGain", 0.0) } });
                auto delta = makeObject ({ { "loGain", round1 (diff[low] * 0.8) },
                                           { "midGain1", round1 (presenceSide ? diff[presence] : diff[mid]) },
                                           { "midGain2", round1 (diff[lowMid]) },
                                           { "hiGain", round1 ((diff[brilliance] + diff[air]) * 0.5) } });


                eqPlan = makeObject ({ { "values", values }, { "base", baseGains }, { "delta", delta } });
            }

            // Level: how far my balance is from the part's balance in the record.
            juce::var volumePlan;
            juce::String volumeText = text ("—");
            bool volumeOk = true;

            if (! m["gap"].isVoid())
            {
                const double gap = m["gap"];
                volumeOk = std::abs (gap) < 1.5;
                volumeText = volumeOk ? text ("igual") : signedNumber (gap, 0) + " dB";

                if (! volumeOk)
                {
                    ++changes;
                    volumePlan = makeObject ({ { "now", m["volume"] }, { "delta", round1 (juce::jlimit (-12.0, 12.0, -gap)) } });
                }
            }

            // Brightness: everything from 2 kHz up.
            const double bright = shareOf (mine, { "presence", "brilliance", "air" }) - shareOf (orig, { "presence", "brilliance", "air" });

            const bool brightOk = std::abs (bright) < 1.5;

            // Reverb: a take that dies away faster than the part is drier than it.
            const double mineDecay = m["mineDecay"], stemDecay = m["stemDecay"];
            juce::var reverbPlan;
            juce::String reverbText = text ("—");
            bool reverbOk = true;

            const auto space = m["space"];
            const bool hearsTails = space.isObject() && (int) space["phrases"] >= 4;

            if (hearsTails)
            {
                // A voice: what is left ringing at the end of its phrases, against the singer's.
                const auto base = current["reverb"];
                const double baseWet = base.isObject() ? (double) base["wet"] : 0.0, extra = space["wet"];
                const double dry = (((double) space["stemTail"][0] - (double) space["mineTail"][0])
                                    + ((double) space["stemTail"][1] - (double) space["mineTail"][1])) * 0.5;
                reverbOk = std::abs (dry) < 3.0 || (dry > 0.0 && extra < 0.02);
                reverbText = reverbOk ? text ("igual") : dry > 0.0 ? text ("más seco") : text ("más húmedo");

                if (! reverbOk && (dry > 0.0 || base.isObject()))
                {
                    const double wet = dry > 0.0 ? std::sqrt (baseWet * baseWet + extra * extra) : baseWet * std::pow (10.0, dry / 20.0);
                    ++changes;
                    reverbPlan = makeObject ({ { "room", space["room"] }, { "base", baseWet },
                                               { "delta", std::round ((std::min (0.4, wet) - baseWet) * 100.0) / 100.0 } });
                }
            }
            else if (mineDecay > 0.0 && stemDecay > 0.0)
            {
                const double dry = mineDecay - stemDecay;   // > 0: mine is drier
                const auto base = current["reverb"];
                const double baseWet = base.isObject() ? (double) base["wet"] : 0.0;
                reverbOk = std::abs (dry) < 3.0;
                reverbText = reverbOk ? text ("igual") : dry > 0.0 ? text ("más seca") : text ("más húmeda");

                if (! reverbOk && (dry > 0.0 || base.isObject()))
                {
                    ++changes;
                    reverbPlan = makeObject ({ { "room", base.isObject() ? (double) base["room"] : 0.45 },
                                               { "base", baseWet },
                                               { "delta", std::round (juce::jlimit (-baseWet, 0.3, dry * 0.02) * 100.0) / 100.0 } });
                }
            }

            // Width of a voice: most records double it or open it to the sides, and a take is mono.
            juce::var doublerPlan;
            juce::String widthText;
            bool widthOk = true;

            if (space.isObject() && ! space["doubler"].isVoid() && ! space["stemWidth"].isVoid())
            {
                const double wider = (double) space["stemWidth"] - (double) space["mineWidth"], level = space["doubler"];
                const auto base = current["doubler"];
                const double baseLevel = base.isObject() ? (double) base["level"] : 0.0;
                widthOk = std::abs (wider) < 2.5;
                widthText = widthOk ? text ("igual") : wider > 0.0 ? text ("cerrada") : text ("abierta");

                if (! widthOk && std::abs (level - baseLevel) >= 0.05)   // else the room alone opens it enough
                {
                    ++changes;
                    doublerPlan = makeObject ({ { "values", base.isObject() ? base : makeObject ({ { "width", 1.0 }, { "delay", 18.0 }, { "centre", 1.0 } }) },
                                                { "base", baseLevel }, { "delta", std::round ((level - baseLevel) * 100.0) / 100.0 } });
                }
            }

            // Place in the stereo field.
            const double minePlace = m["minePlace"], stemPlace = m["stemPlace"], pan = m["pan"];
            const double mineCorr = m["mineCorrelation"], stemCorr = m["stemCorrelation"];
            juce::var panPlan;
            bool placeOk = true;

            if ((bool) m["partial"])
            {
                // Its place was measured over the whole song, not in the passage I play.
            }
            else if (stemCorr < 0.5)
            {
                // A wide part (two guitars, stereo keys): mine, mono, goes to one side.
                if (mineCorr >= 0.5 && std::abs (pan) < 0.15)
                {
                    placeOk = false;
                    panPlan = makeObject ({ { "now", pan }, { "delta", m["stem"].toString() == "guitarra_lead" ? 0.3 : -0.3 },
                                            { "wide", true } });
                }
            }
            else if (std::abs (stemPlace - minePlace) > 0.12)
            {
                placeOk = false;
                panPlan = makeObject ({ { "now", pan }, { "delta", std::round ((stemPlace - minePlace) * 100.0) / 100.0 },
                                        { "where", placeText (stemPlace, stemCorr) } });

            }

            if (! placeOk)
                ++changes;

            juce::Array<juce::var> cm, co;

            for (size_t b = 0; b < numBands; ++b)
            {
                cm.add (curveMine[b]);
                co.add (curveOrig[b]);
            }

            auto metricVar = [] (const juce::String& label, const juce::String& value, bool ok)
            {
                return makeObject ({ { "label", label }, { "value", value }, { "ok", ok } });
            };

            juce::Array<juce::var> metrics;
            metrics.add (metricVar ("Volumen", volumeText, volumeOk));
            metrics.add (metricVar ("Brillo", brightOk ? text ("igual") : signedNumber (bright, 0) + " dB", brightOk));
            metrics.add (metricVar (hearsTails ? "Ambiente" : "Reverb", reverbText, reverbOk));

            if (widthText.isNotEmpty() && placeOk)   // four readings fit: the place only when it is off
                metrics.add (metricVar ("Anchura", widthText, widthOk));
            else
                metrics.add (metricVar ("Lugar", (bool) m["partial"] ? text ("—") : placeText (stemPlace, stemCorr), placeOk));

            out.add (makeObject ({ { "id", "match:" + m["trackId"].toString() }, { "trackId", m["trackId"] },
                                   { "title", m["name"] }, { "role", m["role"] }, { "versus", m["stemName"] }, { "stem", m["stem"] },
                                   { "curves", makeObject ({ { "mine", cm }, { "original", co } }) },
                                   { "diff", juce::Array<juce::var> ({ round1 (diff[0]), round1 (diff[1]), round1 (diff[2]),
                                                                       round1 (diff[3]), round1 (diff[4]), round1 (diff[5]) }) },
                                   { "metrics", metrics }, { "changes", changes },
                                   { "plan", makeObject ({ { "eq", eqPlan }, { "volume", volumePlan },
                                                           { "reverb", reverbPlan }, { "doubler", doublerPlan }, { "pan", panPlan } }) } }));
        }

        return out;
    }
}

juce::var suggest (const juce::var& analysis)
{

    juce::Array<juce::var> summary, trackCards;
    std::map<juce::String, juce::var> balanceFor;

    if (auto* list = analysis["balances"].getArray())
        for (auto& b : *list)
            balanceFor[b["trackId"].toString()] = b;

    const auto vocal = analysis["vocal"];
    const auto leadId = vocal.isObject() ? vocal["trackId"].toString() : juce::String();
    int panSide = -1;   // the next instrument to pan goes left, then right...

    const auto* tracks = analysis["tracks"].getArray();

    for (int i = 0; tracks != nullptr && i < tracks->size(); ++i)
    {
        const auto& t = tracks->getReference (i);
        const auto id = t["id"].toString(), name = t["name"].toString(), kind = t["kind"].toString(),
                   role = t["role"].toString(), source = t["source"].toString();
        const bool mine = kind == "mine", audible = t["audible"];
        const double volume = t["volume"], pan = t["pan"], activeSeconds = t["activeSeconds"];

        // The maqueta with parts is only a bus, and a part that is off isn't part of the mix.
        if (source == "empty" || (bool) t["bus"] || (t["stem"].toString().isNotEmpty() && ! audible))
            continue;

        juce::Array<juce::var> sugs;
        juce::String headline, note;
        int worst = 0;

        const auto add = [&] (juce::var s)
        {
            worst = std::max (worst, severityOf (s["impact"].toString()));
            sugs.add (std::move (s));
        };

        if (! audible)
            note = text ("Está silenciada: la medí como si sonara, sin sus pedales.");

        if (source == "error" || activeSeconds <= 0.0)
        {
            headline = source == "error" ? text ("No pude escuchar esta pista.") : text ("No encontré sonido en esta pista.");
        }
        else
        {
            const auto words = wordsFor (role);

            // 1. Level against the original (or the rule of thumb for a vocal).
            if (auto b = balanceFor.find (id); mine && b != balanceFor.end() && ! b->second["gap"].isVoid())
            {
                const double gap = b->second["gap"];
                const bool rule = b->second["rule"];
                const auto amount = number (std::abs (gap), 0) + " dB";
                const auto who = juce::String (text (words.mine));

                if (std::abs (gap) < 1.5)
                {
                    headline = who + (rule ? text (" está bien de volumen contra la música.")
                                           : text (" está al nivel de ") + text (words.original) + ".");
                }
                else
                {
                    headline = who + text (" está ") + amount
                             + (rule ? (gap < 0 ? text (" más baja de lo recomendado") : text (" más fuerte de lo recomendado"))
                                     : (gap < 0 ? text (" por debajo de ") : text (" por encima de ")) + text (words.original))
                             + ".";

                    const auto wanted = volume - gap;
                    const auto newVolume = juce::jlimit (-60.0, 6.0, roundToHalf (wanted));
                    auto body = text ("Cambia el volumen de ") + quoted (name) + text (" de ") + signedNumber (volume)
                              + text (" dB a ") + signedNumber (newVolume) + " dB.";

                    if (wanted > 6.0 + 0.25)
                        body << text (" Aun al máximo le faltan ") << number (wanted - 6.0) << text (" dB: graba un poco más fuerte o usa un compresor con ganancia.");

                    const auto reason = rule && role == "guitar"
                        ? text ("Comparé tu solo contra la música mientras lo tocas. Lo usual es que un solo quede casi al mismo nivel que la música, en el lugar de la voz.")
                        : rule ? text ("Comparé tu voz contra la música en los momentos en que cantas. Lo usual en un cover es que la voz quede casi al mismo nivel que la música.")
                        : text ("Comparé ") + quoted (name) + text (" contra lo que suena con ella, y ") + quoted (b->second["referenceName"].toString())
                          + text (" contra el resto de la canción original. La diferencia es de ") + amount + ".";

                    add (suggestion (id + ":level", gap < 0 ? text ("Súbele ") + amount : text ("Bájale ") + amount,
                                     body, reason, std::abs (gap) >= 4.0 ? "alto" : "medio",
                                     setTrackPayload (id, "volume", newVolume)));

                    if (role == "vocal")
                        summary.add (headline);
                }
            }

            // 2. Low end on my voice or guitar: rumble, mic thumps, proximity effect.
            const double lowDb = t["bands"]["low"];
            const auto lowShare = juce::String (juce::roundToInt (100.0 * std::pow (10.0, lowDb / 10.0))) + " %";

            if (mine && role == "vocal" && lowDb > -14.0 && ! hasTag (t, "lowcut"))
                add (suggestion (id + ":lowcut", text ("Quita el retumbe"),
                                 text ("Agrego un pedal EQ (ecualizador: sube o baja graves y agudos) que baja 12 dB los graves debajo de 90 Hz."),
                                 text ("El ") + lowShare + text (" del sonido de tu voz está debajo de 150 Hz: golpes del micrófono, ruido o retumbe que ensucian la mezcla."),
                                 "medio",
                                 pedalPayload (id, "eq", "lowcut", makeObject ({ { "loFreq", 90.0 }, { "loGain", -12.0 }, { "loQ", 0.7 } }))));

            if (mine && role == "guitar" && lowDb > -10.0 && ! hasTag (t, "lowcut"))
                add (suggestion (id + ":lowcut", text ("Limpia los graves de tu guitarra"),
                                 text ("Agrego un pedal EQ que baja 10 dB lo que está debajo de 80 Hz; ahí ya suenan el bajo y la batería."),
                                 text ("El ") + lowShare + text (" del sonido de tu guitarra está debajo de 150 Hz y choca con el bajo."),
                                 "medio",
                                 pedalPayload (id, "eq", "lowcut", makeObject ({ { "loFreq", 80.0 }, { "loGain", -10.0 }, { "loQ", 0.7 } }))));

            // 3. A compressor on my voice when soft and loud parts are far apart.
            const auto levels = t["levels"];
            const double spread = (double) levels["p90"] - (double) levels["p10"];
            const double crest = t["crest"];

            if (mine && role == "vocal" && (spread > 12.0 || crest > 18.0)
                 && ! hasPedalType (t["pedals"], "compressor") && ! hasTag (t, "comp"))
            {
                const double faderGain = t["faderGain"];
                const auto preFader80 = (double) levels["p80"] - faderGain;   // the pedal sits before the fader
                const auto threshold = juce::jlimit (-40.0, -6.0, std::round (preFader80 - 3.0));
                const auto makeup = juce::jlimit (0.0, 6.0, roundToHalf (((double) levels["p90"] - faderGain - threshold) / 3.0));

                add (suggestion (id + ":comp", text ("Empareja tu voz"),
                                 text ("Agrego un compresor (empareja lo fuerte y lo suave): umbral ") + number (threshold, 0)
                                   + text (" dB, 3:1, y le devuelvo ") + number (makeup) + text (" dB de volumen."),
                                 text ("Entre tus partes suaves y fuertes hay ") + number (spread, 0)
                                   + text (" dB de diferencia: las suaves se pierden y las fuertes saltan."),
                                 "medio",
                                 pedalPayload (id, "compressor", "comp",
                                               makeObject ({ { "threshold", threshold }, { "ratio", 3.0 }, { "attack", 10.0 },
                                                             { "release", 120.0 }, { "output", makeup } }))));
            }

            // 3b. A guitar: tone, sustain, echo and body. The measures already include its pedals.
            const bool solo = role == "guitar" && partFor (role, name) == "guitarra_lead";
            const juce::String guitar = solo ? "tu solo" : "tu guitarra";

            if (mine && role == "guitar" && ! hasTag (t, "guitartone"))
            {
                const auto bands = t["bands"];
                const double body = bands["lowMid"], mids = bands["mid"], bite = bands["presence"], fizz = bands["brilliance"];
                const double bodyGain = body < -16.0 && body > -24.0 ? 4.0 : body > mids + 4.0 ? -3.0 : 0.0;
                const double biteGain = bite > mids ? -3.0 : bite < mids - 13.0 ? 3.0 : 0.0;
                const double fizzGain = fizz > -12.0 ? -3.0 : 0.0;
                juce::StringArray what, why;

                const auto addZone = [&] (double gain, const char* up, const char* down, const char* zone)
                {
                    if (gain == 0.0)
                        return;

                    why.add (text (gain > 0.0 ? up : down));
                    what.add (text (gain > 0.0 ? "sube " : "baja ") + number (std::abs (gain), 0) + text (" dB ") + text (zone));
                };

                addZone (bodyGain, "suena delgado, casi sin cuerpo", "suena opaco, con demasiado cuerpo", "el cuerpo (300 Hz)");
                addZone (biteGain, "le falta ataque para cortar en la mezcla", "suena filoso y puede cansar", "la presencia (3 kHz)");
                addZone (fizzGain, "", "la distorsión chilla en los agudos", "los agudos (7 kHz)");

                if (! what.isEmpty())
                    add (suggestion (id + ":guitartone", solo ? text ("Mejora el tono de tu solo") : text ("Mejora el tono de tu guitarra"),
                                     text ("Agrego un pedal EQ que ") + what.joinIntoString (text (" y ")) + ".",
                                     text ("Medí ") + guitar + text (" ya con sus pedales: ") + why.joinIntoString (text (" y ")) + ".",
                                     "medio",
                                     pedalPayload (id, "eq", "guitartone",
                                                   makeObject ({ { "midFreq1", 3000.0 }, { "midGain1", biteGain }, { "midQ1", 0.8 },
                                                                 { "midFreq2", 300.0 }, { "midGain2", bodyGain }, { "midQ2", 0.7 },
                                                                 { "hiFreq", 7000.0 }, { "hiGain", fizzGain }, { "hiQ", 0.7 } }))));
            }

            if (mine && solo && (spread > 9.0 || crest > 15.0)
                 && ! hasPedalType (t["pedals"], "compressor") && ! hasTag (t, "comp"))
            {
                const double faderGain = t["faderGain"];
                const auto threshold = juce::jlimit (-40.0, -6.0, std::round ((double) levels["p80"] - faderGain - 4.0));

                add (suggestion (id + ":comp", text ("Dale más sustain a tu solo"),
                                 text ("Agrego un compresor (empareja lo fuerte y lo suave): umbral ") + number (threshold, 0)
                                   + text (" dB, 3:1. Las notas largas aguantan más y las suaves no se pierden."),
                                 text ("Entre tus notas suaves y fuertes hay ") + number (spread, 0) + text (" dB de diferencia."),
                                 "medio",
                                 pedalPayload (id, "compressor", "comp",
                                               makeObject ({ { "threshold", threshold }, { "ratio", 3.0 }, { "attack", 20.0 },
                                                             { "release", 180.0 }, { "output", 2.0 } }))));
            }

            if (mine && solo && ! hasPedalType (t["pedals"], "delay") && ! hasTag (t, "delay"))
            {
                // One echo per beat, or per half beat in a slow song.
                const double bpm = analysis["bpm"];
                double ms = bpm > 0.0 ? 60000.0 / bpm : 380.0;

                while (ms > 600.0)
                    ms *= 0.5;

                add (suggestion (id + ":delay", text ("Ponle eco a tu solo"),
                                 text ("Agrego un delay de ") + number (ms, 0) + text (" ms, bajito (18 %)")
                                   + (bpm > 0.0 ? text (", al ritmo de la canción.") : juce::String (".")),
                                 text ("No tiene delay: un eco suave llena los huecos entre frases y hace que el solo suene más grande."),
                                 "bajo",
                                 pedalPayload (id, "delay", "delay", makeObject ({ { "ms", std::round (ms) }, { "feedback", -16.0 }, { "mix", 0.18 } }))));
            }

            if (mine && solo && ! hasPedalType (t["pedals"], "reverb") && ! hasTag (t, "matchverb"))
                add (suggestion (id + ":reverb", text ("Dale espacio a tu solo"),
                                 text ("Agrego una reverb de sala mediana, al 15 %."),
                                 text ("No tiene reverb y suena pegado a la bocina, fuera del cuarto de la canción."),
                                 "bajo",
                                 pedalPayload (id, "reverb", "matchverb", makeObject ({ { "room", 0.5 }, { "wet", 0.15 } }))));

            // Its moment: the rest steps back only while the solo plays.
            if (mine && solo && t["moment"].isObject() && t["spotlight"].isVoid())
            {
                const auto m = t["moment"];
                const auto ride = [&m] (const char* k, double wanted, double most)
                {
                    return m[k].isVoid() ? 0.0 : juce::jlimit (most, 0.0, roundToHalf ((double) m[k] - wanted));
                };
                const double myVoice = ride ("mine", 5.0, -12.0), voice = ride ("voice", 9.0, -15.0),
                             guitars = ride ("guitars", 11.0, -18.0), band = ride ("band", 1.0, -4.0);

                if (std::min ({ myVoice, voice, guitars, band }) <= -1.0)
                    add (suggestion (id + ":spotlight", text ("Que tu solo protagonice"),
                                     text ("Mientras suena el solo: tus otras pistas ") + number (myVoice) + text (" dB, la voz original ") + number (voice)
                                       + text (" dB, las guitarras originales ") + number (guitars) + text (" dB y el resto ") + number (band)
                                       + text (" dB. Al terminar todo regresa solo."),
                                     text ("Ahorita compite con las voces y con el solo original. Así las voces lo acompañan sin taparlo."), "alto",
                                     makeObject ({ { "op", "spotlight" }, { "trackId", id }, { "clipId", t["spotClip"] },
                                                   { "values", makeObject ({ { "mine", myVoice }, { "voice", voice }, { "guitars", guitars }, { "band", band } }) } })));
            }

            // Both solos at once. Turning the original off is for the whole song, so it is only advice.
            if (auto b = balanceFor.find (id); mine && solo && ! t["moment"].isObject() && b != balanceFor.end())
                for (auto& o : *tracks)
                    if (o["id"] == b->second["referenceId"] && (bool) o["audible"] && (double) o["volume"] > -15.0)
                        add (suggestion (id + ":double", text ("También suena el solo original"),
                                         text ("Escúchalos juntos: si se estorban, baja ") + quoted (o["name"].toString())
                                           + text (" en «Qué oír» de la maqueta. Ojo: se baja en toda la canción."),
                                         text ("Dos guitarras tocando lo mismo casi a tiempo hacen que la tuya se oiga borrosa."), "bajo"));

            // 4. Presence masking: the music covers the 2-5 kHz of the voice.
            if (id == leadId)
            {
                const double masked = vocal["maskedFraction"];
                const auto presenceBalance = vocal["presenceBalance"];

                if (masked >= 0.45 && ! presenceBalance.isVoid() && (double) presenceBalance < 0.0)
                {
                    const auto percent = juce::String (juce::roundToInt (masked * 100.0)) + " %";
                    const auto why = text ("La música tapa la zona de presencia de tu voz (2 a 5 kHz, donde se entienden las palabras) el ")
                                   + percent + text (" del tiempo.");

                    if (! hasTag (t, "presence"))
                        add (suggestion (id + ":presence", text ("Dale claridad a tu voz"),
                                         text ("Agrego un EQ que sube 3 dB la zona de 3 kHz de tu voz."),
                                         why, masked >= 0.65 ? "alto" : "medio",
                                         pedalPayload (id, "eq", "presence",
                                                       makeObject ({ { "midFreq1", 3000.0 }, { "midGain1", 3.0 }, { "midQ1", 0.8 } }))));

                    const auto otherId = vocal["loudestPresenceTrackId"].toString();
                    bool otherCarved = false;

                    for (auto& o : *tracks)
                        if (o["id"].toString() == otherId)
                            otherCarved = hasTag (o, "carve");

                    if (otherId.isNotEmpty() && ! otherCarved)
                        add (suggestion (id + ":carve", text ("Abre un hueco en ") + quoted (vocal["loudestPresenceTrackName"].toString()),
                                         text ("Agrego un EQ a ") + quoted (vocal["loudestPresenceTrackName"].toString())
                                           + text (" que baja 2.5 dB la zona de 3 kHz, para que tu voz pase por ahí."),
                                         why + text (" Esa pista es la que más suena en esa zona."), "medio",
                                         pedalPayload (otherId, "eq", "carve",
                                                       makeObject ({ { "midFreq1", 3000.0 }, { "midGain1", -2.5 }, { "midQ1", 0.8 } }))));

                    summary.add (text ("Tu voz pierde claridad: los instrumentos la tapan el ") + percent + text (" del tiempo."));
                }
            }

            // 5. How it was recorded.
            const double recordingPeak = t["recordingPeak"];

            if (mine && recordingPeak >= -0.3)
                add (suggestion (id + ":clip", text ("La grabación llegó al tope"),
                                 text ("Una parte llegó a 0 dB y pudo distorsionarse. Baja un poco la ganancia en el mixer y vuelve a grabar esa parte."),
                                 text ("Lo grabado llega a ") + number (recordingPeak) + text (" dB; arriba de 0 dB el sonido se rompe."), "alto"));
            else if (mine && recordingPeak < -30.0 && recordingPeak > silenceDb)
                add (suggestion (id + ":quiet", text ("Grabaste muy bajito"),
                                 text ("Sube la ganancia en el mixer para la próxima toma: que lo más fuerte quede entre −12 y −6 dB."),
                                 text ("Lo más fuerte de la grabación apenas llega a ") + number (recordingPeak) + text (" dB, así que al subirla también sube el ruido."),
                                 "bajo"));

            // 6. Leave the centre for the voice.
            if (mine && leadId.isNotEmpty() && id != leadId && ! isVoice (role) && ! solo && role != "bass" && role != "drums"
                 && std::abs (pan) < 0.05)
            {
                const auto newPan = 0.3 * panSide;
                panSide = -panSide;

                add (suggestion (id + ":pan", newPan < 0 ? text ("Muévela un poco a la izquierda") : text ("Muévela un poco a la derecha"),
                                 text ("Paneo ") + panText (newPan) + text (" para ") + quoted (name) + ".",
                                 text ("Tu voz y esta pista están las dos al centro; separarlas un poco deja oír mejor la letra."),
                                 "bajo", setTrackPayload (id, "pan", newPan)));
            }

            // 7. The original vocal still sounds under mine.
            if (vocal.isObject() && vocal["originalAudibleId"].toString() == id)
            {
                double myLufs = silenceDb;

                for (auto& o : *tracks)
                    if (o["id"] == vocal["trackId"])
                        myLufs = o["lufs"];

                const double under = myLufs - (double) t["lufs"];   // how far below mine it sounds
                const double newVolume = juce::jlimit (-60.0, 6.0, roundToHalf (volume - (8.0 - under)));

                if (under < 6.0)
                    add (suggestion (id + ":guide", text ("Que la voz original acompañe a la tuya"),
                                     text ("Bájala a ") + number (newVolume) + text (" dB: queda 8 dB debajo de tu voz, como un coro. Si no la quieres, apágala en «Qué oír»."),
                                     text ("Está casi tan fuerte como la tuya; dos voces iguales cantando lo mismo se estorban."), "medio",
                                     setTrackPayload (id, "volume", newVolume)));
            }
        }

        if (headline.isEmpty())
            headline = sugs.isEmpty() ? text ("Suena bien.") : sugs.getReference (0)["title"].toString() + ".";

        // The 7 parts of the maqueta would fill the panel: only the ones with something to do.
        if (t["stem"].toString().isNotEmpty() && sugs.isEmpty())
            continue;

        juce::Array<juce::var> metrics;

        if (activeSeconds > 0.0)
        {
            metrics.add (metric (text ("Volumen percibido"), number (t["lufs"]) + " LUFS"));

            metrics.add (metric (text ("Pico"), number (t["peak"]) + " dB"));
            metrics.add (metric (text ("Dinámica"), number (t["crest"], 0) + " dB"));
            metrics.add (metric (text ("Suena"), minutes (activeSeconds)));
        }

        trackCards.add (makeObject ({ { "id", "track:" + id }, { "trackId", id }, { "title", name }, { "kind", kind }, { "role", role },
                                      { "status", worst == 2 ? "bad" : worst == 1 ? "warn" : "ok" },
                                      { "headline", headline }, { "note", note },
                                      { "metrics", metrics }, { "bands", t["bands"] }, { "suggestions", sugs } }));
    }

    //==============================================================================
    // Master.
    const auto mix = analysis["mix"];
    juce::Array<juce::var> masterSugs, masterMetrics;
    juce::String headline;
    int worst = 0;

    if ((bool) mix["empty"])
    {
        headline = text ("No suena nada: todas las pistas están silenciadas.");
        worst = 2;
        summary.add (headline);
    }
    else
    {
        const double lufs = mix["post"]["lufs"], truePeak = mix["post"]["truePeak"], preLufs = mix["pre"]["lufs"];
        const bool loudnessOk = std::abs (lufs - targetLufs) <= 1.0, peakOk = truePeak <= targetTruePeak;
        const auto chain = mix["master"]["chain"];

        summary.add (loudnessOk ? text ("El volumen de la canción ya está en la meta: ") + number (lufs) + " LUFS."
                                : text ("La canción suena a ") + number (lufs) + text (" LUFS (volumen percibido); la meta para plataformas es −14."));

        if (! peakOk)
            summary.add (text ("El pico real llega a ") + signedNumber (truePeak) + text (" dBTP: se puede distorsionar en el celular. La meta es −1."));

        if (loudnessOk && peakOk)
        {
            headline = text ("Listo para subir: ") + number (lufs) + " LUFS y " + number (truePeak) + " dBTP.";
        }
        else if (chain.isObject())
        {
            // Our chain is already there: fine-tune its gain and ceiling.
            auto glue = chain["glue"].isObject() ? chain["glue"] : makeObject ({});
            auto limiter = chain["limiter"].isObject() ? chain["limiter"] : makeObject ({});
            const auto gainChange = round1 (targetLufs - lufs);
            const auto ceilingChange = peakOk ? 0.0 : round1 (truePeak - targetTruePeak + 0.3);
            const auto newOutput = juce::jlimit (-10.0, 24.0, round1 ((double) glue["output"] + gainChange));
            const auto newThreshold = juce::jlimit (-12.0, 0.0, round1 ((double) limiter["threshold"] - ceilingChange));

            auto payload = makeObject ({ { "op", "masterChain" }, { "eq", chain["eq"] },
                                         { "glue", makeObject ({ { "threshold", glue["threshold"] }, { "ratio", glue["ratio"] },
                                                                 { "attack", glue["attack"] }, { "release", glue["release"] },
                                                                 { "output", newOutput } }) },
                                         { "limiter", makeObject ({ { "threshold", newThreshold }, { "ratio", 100.0 },
                                                                    { "attack", limiter["attack"] }, { "release", limiter["release"] },
                                                                    { "output", 0.0 } }) } });

            headline = text ("Le falta un ajuste fino al máster.");
            worst = 1;
            masterSugs.add (suggestion ("master:trim", text ("Ajuste fino del máster"),
                                        (gainChange >= 0 ? text ("Subo ") : text ("Bajo ")) + number (std::abs (gainChange))
                                          + text (" dB la ganancia del máster")
                                          + (ceilingChange > 0 ? text (" y bajo el techo del limitador a ") + number (newThreshold) + " dB." : juce::String (".")),
                                        text ("Con la cadena del asistente la canción quedó en ") + number (lufs) + " LUFS y " + number (truePeak)
                                          + text (" dBTP; la meta es −14 LUFS y −1 dBTP."),
                                        "medio", payload));
        }
        else
        {
            const double base = (bool) mix["postMeasured"] ? lufs : preLufs;
            headline = loudnessOk ? text ("Los picos pasan de −1 dBTP.")
                                  : text ("La canción está ") + number (std::abs (lufs - targetLufs)) + " LU "
                                      + (lufs < targetLufs ? text ("por debajo") : text ("por encima")) + text (" de la meta.");
            worst = std::abs (lufs - targetLufs) > 3.0 || truePeak > 0.0 ? 2 : 1;
            masterSugs.add (suggestion ("master:chain", text ("Prepara el máster para plataformas"),
                                        text ("Pongo en el máster tres pedales: un EQ suave, un compresor que pega la mezcla y un limitador "
                                              "(no deja pasar los picos) para llegar a −14 LUFS y −1 dBTP. Solo se pone si presionas Aplicar."),
                                        text ("Spotify, YouTube y Apple Music bajan las canciones que pasan de −14 LUFS, y los picos arriba de −1 dBTP "
                                              "se distorsionan al convertir a MP3 o AAC."),
                                        worst == 2 ? "alto" : "medio", newMasterChain (mix, base)));
        }

        masterMetrics.add (metric (text ("Volumen percibido"), number (lufs) + " LUFS"));
        masterMetrics.add (metric (text ("Pico real"), number (truePeak) + " dBTP"));

        if ((bool) mix["postMeasured"])
            masterMetrics.add (metric (text ("Antes del máster"), number (preLufs) + " LUFS"));
    }

    auto masterCard = makeObject ({ { "id", "master" }, { "title", text ("Máster") }, { "kind", "master" },
                                    { "status", worst == 2 ? "bad" : worst == 1 ? "warn" : "ok" },
                                    { "headline", headline }, { "note", juce::var() },
                                    { "loudness", makeObject ({ { "lufs", mix["post"]["lufs"] }, { "truePeak", mix["post"]["truePeak"] },
                                                                { "target", targetLufs }, { "ceiling", targetTruePeak } }) },
                                    { "metrics", masterMetrics }, { "bands", mix["bands"] }, { "suggestions", masterSugs } });

    juce::Array<juce::var> cards;
    cards.add (masterCard);
    cards.addArray (trackCards);

    return makeObject ({ { "version", 1 }, { "engine", "reglas" }, { "summary", summary }, { "cards", cards },
                         { "match", matchReport (analysis["match"]) } });
}

//==============================================================================
struct Assistant::Run
{
    explicit Run (te::Edit& e) : edit (e) {}

    ~Run()
    {
        if (folder != juce::File())
            folder.deleteRecursively();
    }

    te::Edit& edit;
    Assistant* owner = nullptr;
    std::function<void (juce::var)> done;
    std::atomic<bool> cancelled { false };

    juce::String sessionName;
    double sampleRate = 48000.0, seconds = 0.0;
    juce::File folder;
    std::vector<TrackData> tracks;
    MixData mix;

    bool masterNeutral = true, mixStarted = false, masterStarted = false, contextWasActive = false;
    size_t next = 0;
    int stepsDone = 0, totalSteps = 1, tracksToListen = 0, tracksListened = 0;
    juce::String label;
    int active = 0;                     // renders and file reads running now
    std::map<int, std::shared_ptr<te::EditRenderer::Handle>> renders;   // by track index; -1 = master

    JUCE_DECLARE_NON_COPYABLE (Run)
};

//==============================================================================
Assistant::Assistant (Session& s, Emitter e)
    : session (s), emit (std::move (e))
{
}

Assistant::~Assistant()
{
    stopRun (false);   // the browser is going away: nobody to answer
}

void Assistant::analyse (std::function<void (juce::var)> done)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (isBusy())
    {
        done (makeError (text ("Ya estoy analizando la mezcla.")));
        return;
    }

    if (session.isExporting())
    {
        done (makeError (text ("Espera a que termine la exportación.")));
        return;
    }

    const auto state = session.getState();
    te::Edit* edit = findEdit (session);

    if (edit == nullptr)
    {
        done (makeError (text ("No hay pistas que analizar.")));

        return;
    }

    if (edit->getTransport().isRecording())
    {
        done (makeError (text ("Termina de grabar antes de analizar.")));
        return;
    }

    if (edit->isRendering())
    {
        done (makeError (text ("Espera a que termine la exportación.")));
        return;
    }

    if (edit->getLength() <= te::TimeDuration())
    {
        done (makeError (text ("Todavía no hay audio que analizar: importa la canción o graba algo.")));
        return;
    }

    auto r = std::make_shared<Run> (*edit);
    r->owner = this;
    r->done = std::move (done);
    r->sessionName = state["session"]["name"].toString();
    r->seconds = edit->getLength().inSeconds() + tailSeconds;

    if (auto* device = edit->engine.getDeviceManager().deviceManager.getCurrentAudioDevice())
        if (device->getCurrentSampleRate() > 0.0)
            r->sampleRate = device->getCurrentSampleRate();

    const auto numFrames = (size_t) std::ceil (r->seconds / frameSeconds);

    r->folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getChildFile ("room99-asistente")
                    .getNonexistentChildFile ("analisis", {}, false);
    r->folder.createDirectory();

    float unityL = 1.0f, unityR = 1.0f;
    te::getGainsFromVolumeFaderPositionAndPan (te::decibelsToVolumeFaderPosition (0.0f), 0.0f, te::getDefaultPanLaw(), unityL, unityR);

    // The maqueta with its parts: the parts play into it, so it is rendered together with them (one
    // "bus" for the mix) and each part is read from its own file, through the maqueta's fader.
    const auto maquetaId = state["maqueta"].toString();
    double maquetaGain = 1.0;
    juce::Array<te::Track*> maquetaAndParts;

    if (auto* list = state["tracks"].getArray())
    {
        for (auto& tv : *list)
        {
            if (tv["stem"].toString().isNotEmpty())
                if (auto* part = session.findTrack (tv["id"].toString()))
                    maquetaAndParts.add (part);

            if (maquetaId.isNotEmpty() && tv["id"].toString() == maquetaId)
                maquetaGain = juce::Decibels::decibelsToGain ((double) tv["volume"]);
        }

        if (! maquetaAndParts.isEmpty())
            if (auto* m = session.findTrack (maquetaId))
                maquetaAndParts.add (m);

        for (auto& tv : *list)
        {
            auto* track = session.findTrack (tv["id"].toString());

            if (track == nullptr)
                continue;

            TrackData t;
            t.id      = tv["id"].toString();
            t.name    = tv["name"].toString();
            t.kind    = tv["kind"].toString();
            t.role    = roleFor (t.name);
            t.volumeDb = tv["volume"];
            t.pan     = tv["pan"];
            t.mute    = tv["mute"];
            t.solo    = tv["solo"];
            t.audible = track->shouldBePlayed();
            t.stem    = tv["stem"].toString();
            t.bus     = t.id == maquetaId && maquetaAndParts.size() > 1;

            te::getGainsFromVolumeFaderPositionAndPan (te::decibelsToVolumeFaderPosition (static_cast<float> (t.volumeDb)),
                                                       static_cast<float> (t.pan), te::getDefaultPanLaw(), t.gainL, t.gainR);

            if (t.stem.isNotEmpty())
            {
                t.gainL *= (float) maquetaGain;
                t.gainR *= (float) maquetaGain;
            }
            const auto heardPower = (double) t.gainL * t.gainL + (double) t.gainR * t.gainR;
            t.faderGainDb = powerToDb (heardPower / 2.0);
            t.unityScale = heardPower > 1.0e-12 ? ((double) unityL * unityL + (double) unityR * unityR) / heardPower : 0.0;

            juce::Array<juce::var> pedalList;

            const auto pedalsNow = pedals::list (*track);   // kept alive: getArray() points inside it

            if (auto* pedalsArray = pedalsNow.getArray())
                for (auto& p : *pedalsArray)
                    pedalList.add (makeObject ({ { "type", p["type"] }, { "name", p["name"] }, { "enabled", p["enabled"] } }));

            t.pedals = pedalList;

            for (auto* p : track->pluginList)
                if (p->state.hasProperty (tagProperty))
                    t.assistantTags.add (p->state[tagProperty].toString());

            t.matchValues = matchValuesOf (*track);

            juce::Array<te::Track*> justThis;
            justThis.add (track);
            t.bit = te::toBitSet (t.bus ? maquetaAndParts : justThis);

            for (auto& s : fx::Spotlight::all (*edit))
                if (const auto depth = s.depthFor (*track); depth < 0.0)
                    t.rides.push_back ({ s.start, s.end, depth });

            double longest = 0.0;

            for (auto* clip : track->getClips())
            {
                if (const auto length = clip->getPosition().getLength().inSeconds(); ! clip->isMuted() && length > longest)
                {
                    longest = length;
                    t.spotClip = clip->itemID.toString();
                    t.spot = juce::JSON::parse (clip->state[fx::Spotlight::property].toString());
                }

                if (auto* wave = dynamic_cast<te::WaveAudioClip*> (clip))
                {
                    const auto pos = wave->getPosition();
                    ClipSource c;
                    c.file   = wave->getOriginalFile();
                    c.start  = pos.getStart().inSeconds();
                    c.length = pos.getLength().inSeconds();
                    c.offset = pos.getOffset().inSeconds();
                    c.gainDb = wave->getGainDB();
                    c.muted  = wave->isMuted();
                    t.clips.push_back (c);
                }
            }

            t.frames.resize (numFrames);
            r->tracksToListen += t.clips.empty() ? 0 : 1;
            r->tracks.push_back (std::move (t));
        }
    }

    r->mix.frames.resize (numFrames);
    r->mix.master = readMaster (*edit, r->masterNeutral);
    r->totalSteps = r->tracksToListen + 1 + (r->masterNeutral ? 0 : 1);

    // Like the export: the renders borrow the playback graph, so playback stops meanwhile.
    auto& transport = edit->getTransport();
    r->contextWasActive = transport.isPlayContextActive();
    transport.stop (false, false);

    run = r;
    lastProgress = 0.0;
    startTimerHz (10);
    step();
}

void Assistant::cancel()
{
    stopRun (true);
}

void Assistant::stopRun (bool callCompletion)
{
    stopTimer();

    if (run == nullptr)
        return;

    auto r = std::exchange (run, nullptr);
    r->cancelled = true;
    r->renders.clear();                     // cancels the renders and joins their threads
    pool.removeAllJobs (true, 10000);       // the jobs check `cancelled` every few milliseconds

    if (! callCompletion)
        return;

    if (r->contextWasActive)
        r->edit.getTransport().ensureContextAllocated();

    auto done = std::move (r->done);
    r.reset();   // deletes the temporary files

    if (done)
        done (makeObject ({ { "cancelled", true } }));
}

void Assistant::continueLater (std::weak_ptr<Run> weak, int job)
{
    juce::MessageManager::callAsync ([weak, job]
    {
        // `owner` is only used while the run isn't cancelled: the destructor cancels it first.
        if (auto r = weak.lock(); r != nullptr && ! r->cancelled && r->owner != nullptr)
            r->owner->stepFinished (job);
    });
}

void Assistant::stepFinished (int job)
{
    if (run == nullptr)
        return;

    run->renders.erase (job);   // that render has called back already, so this join is immediate
    --run->active;
    ++run->stepsDone;
    step();
}

void Assistant::step()
{
    auto r = run;

    if (r == nullptr || r->cancelled)
        return;

    auto& formats = r->edit.engine.getAudioFileFormatManager().readFormatManager;

    // 1. Each track: audible ones rendered through their pedals and fader, muted ones from their files.
    // Several at once: each track's render has its own plugins, so they don't share anything.
    const int maxAtOnce = juce::jlimit (2, 6, juce::SystemStats::getNumPhysicalCpus() / 2);

    while (r->next < r->tracks.size() && r->active < maxAtOnce)
    {
        const auto index = r->next++;
        auto& t = r->tracks[index];

        if (t.clips.empty())
            continue;

        r->label = text ("Escuchando ") + quoted (t.name) + " (" + juce::String (++r->tracksListened)
                 + " de " + juce::String (r->tracksToListen) + ")";
        ++r->active;

        if (t.audible && t.stem.isEmpty())   // a part alone renders silent: it plays through the maqueta
        {
            startRender ((int) index);
        }

        else
        {
            pool.addJob ([weak = std::weak_ptr<Run> (r), index, &formats]
            {
                if (auto job = weak.lock(); job != nullptr && ! job->cancelled)
                {
                    analyseClips (job->tracks[index], formats, job->cancelled);
                    job->tracks[index].source = "clips";
                }

                continueLater (weak, (int) index);
            });
        }
    }

    if (r->next < r->tracks.size() || r->active > 0)
        return;   // the rest start as these finish

    // 2. The space around each voice, against the singer's alone (its reverb and how wide it is)...
    if (! r->mixStarted)
    {
        const TrackData* singer = nullptr;

        for (auto& t : r->tracks)
            if (t.stem == "voz" && ! t.clips.empty())
                singer = &t;

        for (size_t i = 0; singer != nullptr && i < r->tracks.size(); ++i)
        {
            auto& t = r->tracks[i];

            if (t.kind != "mine" || t.role != "vocal" || ! t.audible || t.rendered == juce::File())
                continue;

            ++r->active;

            pool.addJob ([weak = std::weak_ptr<Run> (r), i, singer, &formats]
            {
                if (auto job = weak.lock(); job != nullptr && ! job->cancelled)
                    job->tracks[i].space = compareSpace (job->tracks[i], *singer, job->seconds, formats, job->cancelled);

                continueLater (weak, -4);
            });
        }
    }

    // ...while the mix bus is measured, before the master plugins.
    if (! r->mixStarted)
    {
        r->mixStarted = true;
        r->label = text ("Midiendo la canción completa");
        ++r->active;

        pool.addJob ([weak = std::weak_ptr<Run> (r), &formats]
        {
            if (auto job = weak.lock(); job != nullptr && ! job->cancelled)
            {
                mixDown (job->tracks, job->mix, job->folder, job->sampleRate, formats, job->cancelled);

                if (job->masterNeutral)
                    job->mix.post = job->mix.pre;   // nothing on the master: the export sounds the same
            }

            continueLater (weak, -2);
        });

        return;
    }

    // 3. As the export would sound, when the master has plugins or a volume change.
    if (! r->masterNeutral && ! r->masterStarted && ! r->mix.empty)
    {
        r->masterStarted = true;
        r->label = text ("Escuchando el máster");
        ++r->active;
        startRender (-1);
        return;
    }

    finish();
}

void Assistant::startRender (int trackIndex)
{
    auto& r = *run;
    auto& formats = r.edit.engine.getAudioFileFormatManager().readFormatManager;

    te::Renderer::Parameters params (r.edit);
    params.destFile           = r.folder.getChildFile (trackIndex >= 0 ? "pista-" + juce::String (trackIndex) + ".wav" : juce::String ("master.wav"));
    params.audioFormat        = r.edit.engine.getAudioFileFormatManager().getWavFormat();
    params.bitDepth           = 32;      // float: levels over 0 dBFS survive, so they can be measured
    params.sampleRateForAudio = r.sampleRate;
    auto seconds = r.seconds;

    // A track only needs rendering until its last clip ends, plus room for reverb and delay tails;
    // the rest of its frames stay silent.
    if (trackIndex >= 0 && ! r.tracks[(size_t) trackIndex].bus)
    {
        double end = 0.0;
        for (auto& c : r.tracks[(size_t) trackIndex].clips)
            end = std::max (end, c.start + c.length);
        seconds = std::min (seconds, end + 8.0);
    }

    params.time               = te::TimeRange (te::TimePosition(), te::TimeDuration::fromSeconds (seconds));
    params.usePlugins         = true;
    params.useMasterPlugins   = trackIndex < 0;
    params.canRenderInMono    = false;

    if (trackIndex >= 0)
        params.tracksToDo = r.tracks[(size_t) trackIndex].bit;

    r.edit.getTransport().stop (false, false);

    // The callback runs on the render thread: the analysis of the file stays there.
    r.renders[trackIndex] = te::EditRenderer::render (std::move (params),
                                               [weak = std::weak_ptr<Run> (run), trackIndex, &formats]
                                               (tl::expected<juce::File, std::string> result)
    {
        if (auto job = weak.lock(); job != nullptr && ! job->cancelled)
        {
            if (trackIndex >= 0)
            {
                auto& t = job->tracks[(size_t) trackIndex];

                if (result)
                    analyseRendered (t, *result, formats, job->cancelled);

                if (! result || t.source == "error")
                {
                    t.frames.assign (t.frames.size(), {});
                    analyseClips (t, formats, job->cancelled);   // still better than nothing
                }
                else if (t.kind == "mine")
                {
                    t.recordingPeakDb = recordingPeak (t, formats);
                }
            }
            else if (result)
            {
                job->mix.post = exporter::measure (*result);
                job->mix.postMeasured = true;
            }
        }

        continueLater (weak, trackIndex);
    });
}

void Assistant::finish()
{
    stopTimer();
    auto r = std::exchange (run, nullptr);

    if (r->contextWasActive)
        r->edit.getTransport().ensureContextAllocated();

    if (r->masterNeutral || ! r->mix.postMeasured)
        r->mix.post = r->mix.pre;

    emit ("assistantProgress", makeObject ({ { "progress", 1.0 }, { "label", text ("Pensando sugerencias") } }));

    const auto analysis = buildAnalysis (r->sessionName, r->seconds, r->sampleRate, r->tracks, r->mix);
    analysis.getDynamicObject()->setProperty ("bpm", (double) session.getState()["song"]["bpm"]);
    const auto report = suggest (analysis);
    auto done = std::move (r->done);
    r.reset();   // deletes the temporary files

    if (done)
        done (makeObject ({ { "analysis", analysis }, { "report", report } }));
}

void Assistant::timerCallback()
{
    if (run == nullptr)
    {
        stopTimer();
        return;
    }

    double current = 0.5 * run->active;   // file reads: halfway, as before

    for (auto& [index, handle] : run->renders)
        if (handle != nullptr)
            current += 0.9 * handle->getProgress() - 0.5;

    const auto progress = juce::jlimit (0.0, 0.98, (run->stepsDone + std::max (0.0, current)) / std::max (1, run->totalSteps));
    lastProgress = std::max (lastProgress, progress);

    emit ("assistantProgress", makeObject ({ { "progress", lastProgress }, { "label", run->label } }));
}

//==============================================================================
juce::var Assistant::apply (const juce::var& action)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (isBusy())
        return makeError (text ("Espera a que termine el análisis."));

    juce::var result;

    if (auto* list = action.getArray())
    {
        juce::Array<juce::var> undos;
        juce::StringArray messages, errors;

        for (auto& a : *list)
        {
            const auto one = applyOne (a);

            if (one.hasProperty ("error"))
            {
                errors.add (one["error"].toString());
            }
            else
            {
                messages.add (one["message"].toString());
                undos.insert (0, one["undo"]);   // undo in reverse order
            }
        }

        if (messages.isEmpty() && ! errors.isEmpty())
            return makeError (errors[0]);

        auto message = messages.size() == 1 ? messages[0]
                                            : text ("Listo: apliqué ") + juce::String (messages.size()) + text (" cambios.");

        if (! errors.isEmpty())
            message << text (" No pude con ") << juce::String (errors.size()) << ": " << errors[0];

        result = makeObject ({ { "ok", true }, { "message", message }, { "undo", undos } });
    }
    else
    {
        result = applyOne (action);

        if (result.hasProperty ("error"))
            return result;
    }

    session.save();

    if (auto* o = result.getDynamicObject())
        o->setProperty ("state", session.getState());

    return result;
}

juce::var Assistant::applyOne (const juce::var& a)
{
    const auto op = a["op"].toString();
    const auto trackId = a["trackId"].toString();

    if (op == "setTrack")
    {
        const auto prop = a["prop"].toString();
        const auto& v = a["value"];
        const auto value = (double) v;
        auto* track = session.findTrack (trackId);
        auto* vp = track != nullptr ? track->getVolumePlugin() : nullptr;

        if (vp == nullptr)
            return makeError (text ("Esa pista ya no existe."));

        if (! (prop == "volume" || prop == "pan") || ! (v.isDouble() || v.isInt() || v.isInt64()) || ! std::isfinite (value))
            return makeError (text ("Ese cambio no lo sé hacer."));

        const bool isVolume = prop == "volume";
        const auto old = isVolume ? (double) vp->getVolumeDb() : (double) vp->getPan();
        session.setTrack (trackId, prop, value);

        const auto now = isVolume ? signedNumber (vp->getVolumeDb()) + " dB" : panText (vp->getPan());

        return makeObject ({ { "ok", true },
                             { "message", text ("Listo: ") + quoted (track->getName()) + text (" quedó en ") + now + "." },
                             { "undo", setTrackPayload (trackId, isVolume ? "volume" : "pan", old) } });
    }

    if (op == "spotlight")
    {
        const auto clipId = a["clipId"].toString();
        const auto clipIn = [&clipId] (const juce::var& state)
        {
            if (auto* list = state["tracks"].getArray())
                for (auto& t : *list)
                    if (auto* clips = t["clips"].getArray())
                        for (auto& c : *clips)
                            if (c["id"].toString() == clipId)
                                return c;
            return juce::var();
        };
        const auto before = clipIn (session.getState());

        if (before.isVoid())
            return makeError (text ("Esa toma ya no existe. Analiza de nuevo."));

        session.setSpotlight (clipId, a["values"]);

        return makeObject ({ { "ok", true },
                             { "message", a["values"].isObject() ? text ("Listo: tu solo protagoniza mientras suena.") : text ("Listo: ya nada se baja durante el solo.") },
                             { "undo", makeObject ({ { "op", "spotlight" }, { "trackId", trackId }, { "clipId", clipId }, { "values", before["spotlight"] } }) } });
    }

    if (op == "pedal" || op == "removePedal")
    {
        auto* track = session.findTrack (trackId);
        const auto tag = a["tag"].toString();

        if (track == nullptr || tag.isEmpty())
            return makeError (text ("Esa pista ya no existe."));

        auto* existing = findTagged (track->pluginList, tag);

        if (op == "removePedal")
        {
            if (existing != nullptr)
                existing->deleteFromParent();

            return makeObject ({ { "ok", true },
                                 { "message", text ("Quité el pedal del asistente de ") + quoted (track->getName()) + "." },
                                 { "undo", juce::var() } });
        }

        const auto type = a["type"].toString();

        if (type != "eq" && type != "compressor" && type != "reverb" && type != "doubler" && type != "delay")
            return makeError (text ("Ese pedal no lo sé poner."));

        juce::var undo;
        auto* plugin = existing;

        if (plugin != nullptr)
        {
            if (auto* eq = dynamic_cast<te::EqualiserPlugin*> (plugin))
                undo = pedalPayload (trackId, "eq", tag.toRawUTF8(), readEq (*eq));
            else if (auto* comp = dynamic_cast<te::CompressorPlugin*> (plugin))
                undo = pedalPayload (trackId, "compressor", tag.toRawUTF8(), readCompressor (*comp));
            else if (auto* verb = dynamic_cast<te::ReverbPlugin*> (plugin))
                undo = pedalPayload (trackId, "reverb", tag.toRawUTF8(), readReverb (*verb));
            else if (auto* doubler = dynamic_cast<room99::fx::DoublerPlugin*> (plugin))
                undo = pedalPayload (trackId, "doubler", tag.toRawUTF8(), readDoubler (*doubler));
            else if (auto* delay = dynamic_cast<te::DelayPlugin*> (plugin))
                undo = pedalPayload (trackId, "delay", tag.toRawUTF8(), readDelay (*delay));
        }
        else
        {
            pedals::add (*track, type);
            plugin = pedalJustAdded (*track);

            const bool rightType = type == "eq"         ? dynamic_cast<te::EqualiserPlugin*> (plugin) != nullptr
                                 : type == "compressor" ? dynamic_cast<te::CompressorPlugin*> (plugin) != nullptr
                                 : type == "delay"      ? dynamic_cast<te::DelayPlugin*> (plugin) != nullptr
                                 : type == "doubler"    ? dynamic_cast<room99::fx::DoublerPlugin*> (plugin) != nullptr
                                                        : dynamic_cast<te::ReverbPlugin*> (plugin) != nullptr;

            if (plugin == nullptr || ! rightType || plugin->state.hasProperty (tagProperty))
                return makeError (text ("No pude agregar el pedal a ") + quoted (track->getName()) + ".");

            plugin->state.setProperty (tagProperty, tag, nullptr);
            undo = makeObject ({ { "op", "removePedal" }, { "trackId", trackId }, { "tag", tag } });
        }

        if (auto* eq = dynamic_cast<te::EqualiserPlugin*> (plugin))
            writeEq (*eq, a["values"]);
        else if (auto* comp = dynamic_cast<te::CompressorPlugin*> (plugin))
            writeCompressor (*comp, a["values"]);
        else if (auto* verb = dynamic_cast<te::ReverbPlugin*> (plugin))
            writeReverb (*verb, a["values"]);
        else if (auto* doubler = dynamic_cast<room99::fx::DoublerPlugin*> (plugin))
            writeDoubler (*doubler, a["values"]);
        else if (auto* delay = dynamic_cast<te::DelayPlugin*> (plugin))
            writeDelay (*delay, a["values"]);
        else
            return makeError (text ("Ese pedal no es del tipo que esperaba."));

        const auto pedalName = type == "eq" ? juce::String ("EQ") : type == "reverb" ? text ("reverb")
                               : type == "doubler" ? text ("doblador") : type == "delay" ? juce::String ("delay") : text ("compresor");


        return makeObject ({ { "ok", true },
                             { "message", existing != nullptr ? text ("Listo: ajusté el ") + pedalName + text (" de ") + quoted (track->getName()) + "."
                                                              : text ("Listo: agregué un ") + pedalName + " a " + quoted (track->getName()) + "." },
                             { "undo", undo } });
    }

    if (op == "masterChain" || op == "removeMasterChain")
    {
        auto* edit = findEdit (session);

        if (edit == nullptr)
            return makeError (text ("No hay sesión abierta."));

        auto& list = edit->getMasterPluginList();
        const auto undo = masterChainPayload (*edit);
        removeAssistantPlugins (list);

        if (op == "removeMasterChain")
            return makeObject ({ { "ok", true }, { "message", text ("Quité la cadena del asistente del máster.") }, { "undo", undo } });

        const auto insert = [edit, &list] (const char* xmlType, const char* tag) -> te::Plugin*
        {
            if (! list.canInsertPlugin())
                return nullptr;

            auto plugin = edit->getPluginCache().createNewPlugin (xmlType, {});

            if (plugin == nullptr)
                return nullptr;

            plugin->state.setProperty (tagProperty, tag, nullptr);
            return list.insertPlugin (plugin->state, -1).get();
        };

        room99::master::disable (*edit);   // one master at a time

        // In this order, after any master plugins the user has: EQ -> glue compressor -> limiter.
        int added = 0;

        if (a["eq"].isObject())
        {
            if (auto* eq = dynamic_cast<te::EqualiserPlugin*> (insert (te::EqualiserPlugin::xmlTypeName, "master-eq")))
            {
                writeEq (*eq, a["eq"]);
                ++added;
            }
        }

        for (auto* stage : { "glue", "limiter" })
        {
            if (! a[stage].isObject())
                continue;

            const auto tag = juce::String ("master-") + stage;

            if (auto* comp = dynamic_cast<te::CompressorPlugin*> (insert (te::CompressorPlugin::xmlTypeName, tag.toRawUTF8())))
            {
                writeCompressor (*comp, a[stage]);
                ++added;
            }
        }

        if (added == 0)
            return makeError (text ("No pude poner los pedales en el máster."));

        return makeObject ({ { "ok", true },
                             { "message", text ("Listo: el máster tiene su cadena (EQ, compresor y limitador). Vuelve a analizar para comprobar.") },
                             { "undo", undo } });
    }

    return makeError (text ("Ese cambio no lo sé hacer todavía."));
}

} // namespace room99::assistant
