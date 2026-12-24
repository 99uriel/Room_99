#include "PitchFix.h"
#include "Cleaner.h"

namespace room99::voice
{
namespace
{
    constexpr double hopSeconds = 0.005, minHz = 65.0, maxHz = 1000.0;

    double semitonesToRatio (double st)     { return std::exp2 (st / 12.0); }

    struct Peak { double lag = 0.0, score = -1.0; };

    /** Normalised cross-correlation of the `len` samples from a and from b. */
    double similarity (const float* a, const float* b, int len)
    {
        float ab = 0.0f, aa = 0.0f, bb = 0.0f;

        for (int i = 0; i < len; ++i)
        {
            ab += a[i] * b[i];
            aa += a[i] * a[i];
            bb += b[i] * b[i];
        }

        return ab / std::sqrt ((double) aa * bb + 1.0e-12);
    }

    /** The top of the parabola through three points one step apart: offset in steps, and height. */
    Peak parabola (double l, double c, double r)
    {
        auto d = l - 2.0 * c + r;
        auto x = d < 0.0 ? juce::jlimit (-0.5, 0.5, 0.5 * (l - r) / d) : 0.0;
        return { x, c - 0.25 * (l - r) * x };
    }

    /** The lag in [from, to] where the signal around `centre` repeats itself best. */
    Peak bestLag (const std::vector<float>& x, double centre, int from, int to, int window)
    {
        std::vector<double> r;
        const int n = (int) x.size();

        for (int lag = from - 1; lag <= to + 1; ++lag)
        {
            auto start = (int) centre - (window + lag) / 2;
            r.push_back (start >= 0 && start + window + lag <= n
                           ? similarity (x.data() + start, x.data() + start + lag, window) : -1.0);
        }

        auto best = 1;
        for (int i = 2; i < (int) r.size() - 1; ++i)
            if (r[(size_t) i] > r[(size_t) best])
                best = i;

        auto p = parabola (r[(size_t) best - 1], r[(size_t) best], r[(size_t) best + 1]);
        return { from - 1 + best + p.lag, p.score };
    }

    //==============================================================================
    struct Analysis
    {
        std::vector<float> low;       // mono, 60 Hz to 5 kHz: only for measuring
        std::vector<double> period;   // in samples, one per hop; 0 = no pitch
        double hop = 0.0;             // samples
    };

    /** Pitch of a solo voice: several candidates per frame (normalised autocorrelation) and the smoothest
        path through them, which is what avoids octave jumps. Then each period is measured at full rate. */
    Analysis analyse (const juce::AudioBuffer<float>& audio, double rate, const std::function<bool()>& shouldStop)
    {
        Analysis a;
        const int n = audio.getNumSamples(), numCh = audio.getNumChannels();
        a.hop = rate * hopSeconds;
        a.low.assign ((size_t) n, 0.0f);

        for (int ch = 0; ch < numCh; ++ch)
            juce::FloatVectorOperations::addWithMultiply (a.low.data(), audio.getReadPointer (ch), 1.0f / (float) numCh, n);

        for (auto c : { juce::IIRCoefficients::makeHighPass (rate, 60.0, 0.707),
                        juce::IIRCoefficients::makeLowPass (rate, juce::jmin (4500.0, rate * 0.4), 0.5412),
                        juce::IIRCoefficients::makeLowPass (rate, juce::jmin (4500.0, rate * 0.4), 1.3066) })
        {
            juce::IIRFilter f;
            f.setCoefficients (c);
            f.processSamples (a.low.data(), n);
        }

        const int decimation = juce::jmax (1, (int) (rate / 11000.0));
        const double slow = rate / decimation;
        std::vector<float> x;
        for (int i = 0; i < n; i += decimation)
            x.push_back (a.low[(size_t) i]);

        const int numFrames = (int) (n / a.hop);
        const int minLag = juce::jmax (2, (int) (slow / maxHz)), maxLag = (int) std::ceil (slow / minHz), window = (int) (slow * 0.022);
        a.period.assign ((size_t) numFrames, 0.0);

        // How loud each frame is, against the loud parts of the take
        std::vector<double> loud ((size_t) numFrames, 0.0);
        for (int f = 0; f < numFrames; ++f)
        {
            auto from = juce::jmax (0, (int) (f * a.hop / decimation) - window / 2), to = juce::jmin ((int) x.size(), from + window);
            for (int i = from; i < to; ++i)
                loud[(size_t) f] += (double) x[(size_t) i] * x[(size_t) i];
            loud[(size_t) f] = std::sqrt (loud[(size_t) f] / juce::jmax (1, to - from));
        }

        auto sorted = loud;
        std::sort (sorted.begin(), sorted.end());
        const double reference = sorted.empty() ? 0.0 : sorted[(size_t) ((double) (sorted.size() - 1) * 0.95)];

        if (reference < 1.0e-5)
            return a;

        struct Candidate { double lag, score, total; int from; };
        std::vector<std::vector<Candidate>> path ((size_t) numFrames);
        std::vector<double> r ((size_t) maxLag + 2);

        for (int f = 0; f < numFrames; ++f)
        {
            if ((f & 255) == 0 && shouldStop())
                return a;

            auto& frame = path[(size_t) f];
            // Candidate 0 is "no pitch": the quieter the frame, the more likely
            frame.push_back ({ 0.0, 0.5 + juce::jmax (0.0, 1.0 - loud[(size_t) f] / (reference * 0.03)), 0.0, 0 });
            const double centre = f * a.hop / decimation;

            if (loud[(size_t) f] > reference * 0.003)
            {
                for (int lag = minLag - 1; lag <= maxLag + 1; ++lag)
                {
                    auto start = (int) centre - (window + lag) / 2;
                    r[(size_t) lag] = start >= 0 && start + window + lag <= (int) x.size()
                                        ? similarity (x.data() + start, x.data() + start + lag, window) : 0.0;
                }

                for (int lag = minLag; lag <= maxLag; ++lag)
                    if (r[(size_t) lag] > 0.3 && r[(size_t) lag] >= r[(size_t) lag - 1] && r[(size_t) lag] > r[(size_t) lag + 1])
                    {
                        auto p = parabola (r[(size_t) lag - 1], r[(size_t) lag], r[(size_t) lag + 1]);
                        // two periods repeat as well as one: prefer the shorter
                        frame.push_back ({ lag + p.lag, juce::jmin (1.0, p.score) - 0.05 * std::log2 ((double) lag / minLag), 0.0, 0 });
                    }

                if (frame.size() > 10)
                {
                    std::partial_sort (frame.begin() + 1, frame.begin() + 10, frame.end(), [] (auto& p, auto& q) { return p.score > q.score; });
                    frame.resize (10);
                }
            }

            for (auto& c : frame)
            {
                c.total = c.score;
                if (f == 0) continue;
                auto& before = path[(size_t) f - 1];
                double best = -1.0e30;

                for (int k = 0; k < (int) before.size(); ++k)
                {
                    auto& b = before[(size_t) k];
                    auto cost = b.lag == 0.0 && c.lag == 0.0 ? 0.0
                              : b.lag == 0.0 || c.lag == 0.0 ? 0.28
                                                             : 0.7 * std::abs (std::log2 (b.lag / c.lag));
                    if (b.total - cost > best) { best = b.total - cost; c.from = k; }
                }

                c.total += best;
            }
        }

        if (numFrames == 0)
            return a;

        auto& last = path.back();
        auto at = (int) (std::max_element (last.begin(), last.end(), [] (auto& p, auto& q) { return p.total < q.total; }) - last.begin());

        for (int f = numFrames; --f >= 0;)
        {
            auto& c = path[(size_t) f][(size_t) at];
            at = c.from;

            if (c.lag > 0.0)
            {
                auto lag = c.lag * decimation;
                a.period[(size_t) f] = bestLag (a.low, f * a.hop, (int) (lag - decimation), (int) std::ceil (lag + decimation),
                                                (int) juce::jmax (2.0 * lag, rate * 0.012)).lag;
            }
        }

        return a;
    }

    //==============================================================================
    /** One stretch with pitch, without gaps: frames [from, to). */
    struct Run
    {
        int from = 0, to = 0;
        std::vector<double> note, shift;   // MIDI note sung and correction, in semitones, per frame
    };

    /** How much it costs to call a sound this note, besides how far it is. Notes outside the key are only
        for what was clearly sung there on purpose (blue notes, borrowed chords). */
    double noteBias (int note, const PitchOptions& o)
    {
        static const int major[] = { 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1 }, minor[] = { 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0 };

        if (o.tonic < 0)
            return 0.0;

        auto degree = ((note - o.tonic) % 12 + 12) % 12;

        if ((o.minor ? minor : major)[degree] != 0)
            return 0.0;

        if (o.strength == 3)   // like a hard Auto-Tune, only the notes of the key exist
            return 1.5;

        return o.minor && degree == 11 ? 0.3 : 0.6;   // the leading note of the minor key is common
    }

    /** Moving average (Hann) that doesn't look outside [from, to). */
    std::vector<double> smooth (const std::vector<double>& v, int from, int to, double seconds)
    {
        const int half = juce::jmax (1, (int) (seconds / hopSeconds / 2.0));
        std::vector<double> out ((size_t) (to - from));

        for (int i = from; i < to; ++i)
        {
            double sum = 0.0, weights = 0.0;

            for (int k = juce::jmax (from, i - half); k <= juce::jmin (to - 1, i + half); ++k)
            {
                auto w = 0.5 + 0.5 * std::cos (juce::MathConstants<double>::pi * (k - i) / (half + 1));
                sum += w * v[(size_t) k];
                weights += w;
            }

            out[(size_t) (i - from)] = sum / weights;
        }

        return out;
    }

    struct Note { int from, to, target; double centre; };

    /** Splits a run into sung notes: the cheapest sequence of notes, where changing costs enough that
        vibrato and quick slides don't become notes of their own. */
    std::vector<Note> findNotes (const Run& run, const Analysis& a, const PitchOptions& o)
    {
        auto [lo, hi] = std::minmax_element (run.note.begin(), run.note.end());
        const int first = (int) std::floor (*lo) - 1, count = (int) std::ceil (*hi) + 2 - first, len = (int) run.note.size();
        const double change = o.strength == 3 ? 3.0 : 10.0;   // semitones x frames
        std::vector<double> total ((size_t) count, 0.0);
        std::vector<int> from ((size_t) (count * len), 0);

        for (int f = 0; f < len; ++f)
        {
            auto cheapest = (int) (std::min_element (total.begin(), total.end()) - total.begin());
            auto jump = total[(size_t) cheapest] + (f > 0 ? change : 0.0);

            for (int s = 0; s < count; ++s)
            {
                auto stay = total[(size_t) s] <= jump;
                from[(size_t) (f * count + s)] = stay ? s : cheapest;
                total[(size_t) s] = (stay ? total[(size_t) s] : jump)
                                  + juce::jmin (2.0, std::abs (run.note[(size_t) f] - (first + s)) + noteBias (first + s, o));
            }
        }

        auto s = (int) (std::min_element (total.begin(), total.end()) - total.begin());
        std::vector<Note> notes;

        for (int f = len; --f >= 0;)
        {
            if (notes.empty() || notes.back().target != first + s)
                notes.push_back ({ f, f + 1, first + s, 0.0 });

            notes.back().from = f;
            s = from[(size_t) (f * count + s)];
        }

        std::reverse (notes.begin(), notes.end());

        // Where each note really sits: the median without its vibrato, counting more where the voice
        // holds still and sounds
        for (auto& note : notes)
        {
            std::vector<std::pair<double, double>> v;
            const auto line = smooth (run.note, note.from, note.to, 0.3);
            double sum = 0.0;

            for (int f = note.from; f < note.to; ++f)
            {
                auto here = [&] (int i) { return line[(size_t) (juce::jlimit (note.from, note.to - 1, i) - note.from)]; };
                auto slope = std::abs (here (f + 2) - here (f - 2));
                auto at = (int) ((run.from + f) * a.hop);
                auto level = juce::FloatVectorOperations::findMaximum (a.low.data() + at, juce::jmin ((int) a.hop, (int) a.low.size() - at));
                auto weight = (juce::jmax (0.0f, level) + 1.0e-4) / (1.0 + 10.0 * slope);
                v.push_back ({ here (f), weight });
                sum += weight;
            }

            std::sort (v.begin(), v.end());
            auto left = sum * 0.5;
            for (auto& [value, weight] : v)
            {
                note.centre = value;
                if ((left -= weight) <= 0.0) break;
            }
        }

        return notes;
    }

    void chooseShift (Run& run, const Analysis& a, const PitchOptions& o, double (&error)[3])
    {
        static const double amounts[] = { 0.6, 0.85, 1.0 }, glide[] = { 0.12, 0.08, 0.05 };
        const auto s = juce::jlimit (0, 2, o.strength);
        const int len = (int) run.note.size();
        auto notes = findNotes (run, a, o);
        std::vector<double> anchor ((size_t) len, 0.0);
        std::vector<Note> held;

        for (auto& n : notes)
            if ((n.to - n.from) * hopSeconds >= 0.06)
                held.push_back (n);

        run.shift.assign ((size_t) len, 0.0);

        if (held.empty())
            return;

        // Robot: the pitch itself becomes a staircase, as with a hard Auto-Tune
        if (o.strength == 3)
        {
            for (auto& n : notes)
                for (int f = n.from; f < n.to; ++f)
                    anchor[(size_t) f] = n.target;

            for (auto& n : held)
            {
                error[0] += (n.to - n.from) * std::abs (n.target - n.centre);
                error[2] += n.to - n.from;
            }

            run.shift = smooth (anchor, 0, len, 0.02);
            for (size_t f = 0; f < run.shift.size(); ++f)
                run.shift[f] = juce::jlimit (-2.0, 2.0, run.shift[f] - run.note[f]);

            return;
        }

        for (size_t i = 0; i < held.size(); ++i)
        {
            auto& n = held[i];
            auto move = amounts[s] * juce::jlimit (-1.0, 1.0, n.target - n.centre);

            for (int f = n.from; f < n.to; ++f)
                anchor[(size_t) f] = move;

            // Passing notes follow the held ones around them
            for (int f = i == 0 ? 0 : held[i - 1].to; f < n.from; ++f)
            {
                auto previous = i == 0 ? move : anchor[(size_t) held[i - 1].to - 1];
                auto along = i == 0 ? 1.0 : (f + 1.0 - held[i - 1].to) / (n.from + 1.0 - held[i - 1].to);
                anchor[(size_t) f] = previous + (move - previous) * along;
            }

            auto weight = (double) (n.to - n.from);
            error[0] += weight * std::abs (n.target - n.centre);
            error[1] += weight * std::abs (n.target - n.centre - move);
            error[2] += weight;
        }

        for (int f = held.back().to; f < len; ++f)
            anchor[(size_t) f] = anchor[(size_t) held.back().to - 1];

        // Strong: also holds the slow wandering inside each long note (not its vibrato)
        if (s == 2)
            for (auto& n : held)
            {
                auto line = smooth (run.note, n.from, n.to, 0.4);

                for (int f = n.from; f < n.to; ++f)
                {
                    auto edge = juce::jmin (1.0, juce::jmin (f - n.from, n.to - 1 - f) * hopSeconds / 0.08);
                    anchor[(size_t) f] -= 0.7 * edge * juce::jlimit (-0.5, 0.5, line[(size_t) (f - n.from)] - n.centre);
                }
            }

        run.shift = smooth (anchor, 0, len, glide[s]);
    }

    //==============================================================================
    /** One mark per vibration of the voice, all at the same point of the wave: from the loudest peak of
        the run to both sides, each one where the wave looks most like the previous one. */
    std::vector<double> markPeriods (const Run& run, const Analysis& a)
    {
        const int start = (int) (run.from * a.hop), end = juce::jmin ((int) a.low.size(), (int) (run.to * a.hop));
        auto periodAt = [&] (double t) { return a.period[(size_t) juce::jlimit (run.from, run.to - 1, (int) std::lround (t / a.hop))]; };
        auto peak = start;

        for (int i = start; i < end; ++i)
            if (std::abs (a.low[(size_t) i]) > std::abs (a.low[(size_t) peak]))
                peak = i;

        auto follow = [&] (int direction)
        {
            std::vector<double> marks;
            double t = peak;

            for (;;)
            {
                const auto period = periodAt (t);
                const int half = (int) period, reach = juce::jmax (2, (int) (period * 0.12)), here = (int) std::lround (t);
                const auto expected = here + direction * (int) std::lround (periodAt (t + direction * period * 0.5));

                if (expected < start || expected >= end || here - half < 0 || here + half >= (int) a.low.size())
                    return marks;

                double best = -2.0;
                int at = expected;
                std::vector<double> r;

                for (int c = expected - reach; c <= expected + reach; ++c)
                {
                    r.push_back (c - half >= 0 && c + half < (int) a.low.size()
                                   ? similarity (a.low.data() + here - half, a.low.data() + c - half, 2 * half) : -2.0);
                    if (r.back() > best) { best = r.back(); at = c; }
                }

                auto i = (size_t) (at - expected + reach);
                auto fine = i > 0 && i + 1 < r.size() ? parabola (r[i - 1], r[i], r[i + 1]).lag : 0.0;
                auto next = at + fine + (t - here);

                if (next < start || next >= end)
                    return marks;

                marks.push_back (t = next);
            }
        };

        auto marks = follow (-1);
        std::reverse (marks.begin(), marks.end());
        marks.push_back (peak);
        for (auto m : follow (1))
            marks.push_back (m);
        return marks;
    }

    /** Reads a channel `delay` samples late, with a windowed sinc for the fraction. */
    struct Reader
    {
        Reader (const float* d, int n, double delay)  : data (d), size (n), whole ((int) std::floor (delay))
        {
            auto fraction = delay - whole;
            exact = fraction < 1.0e-6;

            for (int i = 0; i < taps; ++i)
            {
                auto x = i - taps / 2 + 1 - fraction, p = juce::MathConstants<double>::pi * x;
                kernel[i] = (float) ((std::abs (x) < 1.0e-9 ? 1.0 : std::sin (p) / p)
                                       * (0.5 + 0.5 * std::cos (p / (taps / 2 + 1))));
            }
        }

        float operator[] (int i) const
        {
            i -= whole;
            if (exact) return i >= 0 && i < size ? data[i] : 0.0f;
            float sum = 0.0f;
            for (int k = 0; k < taps; ++k)
                if (auto at = i - (k - taps / 2 + 1); at >= 0 && at < size)
                    sum += kernel[k] * data[at];
            return sum;
        }

        static constexpr int taps = 24;
        const float* data;
        int size, whole;
        bool exact;
        float kernel[taps];
    };

    /** Lays the run's vibrations again at their new spacing. Each one keeps its shape, and with it the
        timbre; now and then one is repeated or skipped so that the timing stays where it was. */
    void resynthesise (juce::AudioBuffer<float>& out, const juce::AudioBuffer<float>& in, const Run& run, const Analysis& a)
    {
        if (std::all_of (run.shift.begin(), run.shift.end(), [] (double s) { return std::abs (s) < 0.02; }))
            return;

        auto marks = markPeriods (run, a);

        if (marks.size() < 4)
            return;

        auto shiftAt = [&] (double t)
        {
            auto f = juce::jlimit (0.0, run.shift.size() - 1.0, t / a.hop - run.from);
            auto i = (size_t) f;
            auto next = juce::jmin (i + 1, run.shift.size() - 1);
            return run.shift[i] + (run.shift[next] - run.shift[i]) * (f - (double) i);
        };

        // The new count of vibrations at each old mark. It must end on a whole one to join what follows:
        // the rounding is spread over the whole run, up to a few cents.
        std::vector<double> count { 0.0 };
        for (size_t i = 1; i < marks.size(); ++i)
            count.push_back (count.back() + semitonesToRatio (shiftAt ((marks[i - 1] + marks[i]) * 0.5)));

        auto fit = juce::jlimit (semitonesToRatio (-0.12), semitonesToRatio (0.12), std::round (count.back()) / count.back());
        for (auto& c : count) c *= fit;

        struct Grain { double at, delay; };
        std::vector<Grain> grains;

        for (size_t i = 0; i + 1 < marks.size(); ++i)
            for (auto k = std::ceil (count[i] - 1.0e-9); k < count[i + 1] - 1.0e-9; ++k)
            {
                auto at = marks[i] + (marks[i + 1] - marks[i]) * juce::jmax (0.0, (k - count[i]) / (count[i + 1] - count[i]));
                grains.push_back ({ at, at - (at - marks[i] < marks[i + 1] - at ? marks[i] : marks[i + 1]) });
            }

        // back to the untouched audio
        grains.push_back ({ juce::jmax (marks.back(), grains.back().at + (marks.back() - marks[marks.size() - 2]) * 0.5), 0.0 });

        for (int ch = 0; ch < in.getNumChannels(); ++ch)
        {
            auto* dest = out.getWritePointer (ch);
            auto reader = [&] (const Grain& g) { return Reader (in.getReadPointer (ch), in.getNumSamples(), g.delay); };
            auto left = reader (grains.front());

            for (size_t g = 0; g + 1 < grains.size(); ++g)
            {
                auto right = reader (grains[g + 1]);
                const auto from = grains[g].at, length = grains[g + 1].at - from;

                for (int i = (int) std::ceil (from); i < juce::jmin (out.getNumSamples(), (int) std::ceil (from + length)); ++i)
                {
                    // the join takes the middle half, where a vibration is weakest
                    auto x = juce::jlimit (0.0, 1.0, ((i - from) / length - 0.25) * 2.0);
                    auto w = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::pi * x));
                    dest[i] = (w < 1.0f ? left[i] * (1.0f - w) : 0.0f) + (w > 0.0f ? right[i] * w : 0.0f);
                }

                left = right;
            }
        }
    }
}

bool fixPitch (juce::AudioBuffer<float>& audio, double rate, const PitchOptions& o, PitchLine& line,
               const std::function<bool()>& shouldStop)
{
    const juce::ScopedNoDenormals noDenormals;
    const auto a = analyse (audio, rate, shouldStop);
    const auto in = audio;
    const int frames = (int) a.period.size();
    double error[3] = {};
    std::vector<float> before ((size_t) frames, 0.0f), after ((size_t) frames, 0.0f);

    for (int f = 0; f < frames && ! shouldStop(); ++f)
    {
        if (a.period[(size_t) f] <= 0.0)
            continue;

        Run run { f };

        for (; f < frames && a.period[(size_t) f] > 0.0; ++f)
            run.note.push_back (69.0 + 12.0 * std::log2 (rate / a.period[(size_t) f] / 440.0) - o.tuningCents / 100.0);

        run.to = f;

        if (run.note.size() * hopSeconds < 0.05)   // too short to be sung
            continue;

        chooseShift (run, a, o, error);
        resynthesise (audio, in, run, a);

        for (size_t i = 0; i < run.note.size(); ++i)
        {
            before[(size_t) run.from + i] = (float) run.note[i];
            after[(size_t) run.from + i] = (float) (run.note[i] + run.shift[i]);
        }
    }

    constexpr int skip = 4;
    line = { hopSeconds * skip };

    for (size_t f = 0; f < before.size(); f += skip)
    {
        line.before.push_back (before[f]);
        line.after.push_back (after[f]);
    }

    if (error[2] > 0.0)
    {
        line.centsBefore = 100.0 * error[0] / error[2];
        line.centsAfter = 100.0 * error[1] / error[2];
    }

    return error[2] > 0.0 && ! shouldStop();
}

juce::String tune (juce::AudioFormatManager& formats, const juce::File& source, double offset, double length,
                   const PitchOptions& o, const juce::File& dest, PitchLine& line, std::function<bool()> shouldStop)
{
    std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (source));

    if (r == nullptr || r->sampleRate <= 0)
        return juce::String::fromUTF8 ("No pude abrir el audio de la toma.");

    const auto start = juce::jmax ((juce::int64) 0, (juce::int64) std::llround (offset * r->sampleRate));
    const auto len = (int) juce::jmin ((juce::int64) std::llround (length * r->sampleRate), r->lengthInSamples - start);

    if (len < (int) (r->sampleRate * 0.2))
        return juce::String::fromUTF8 ("La toma es demasiado corta para afinarla.");

    juce::AudioBuffer<float> audio ((int) juce::jlimit (1u, 2u, r->numChannels), len);
    r->read (&audio, 0, len, start, true, audio.getNumChannels() > 1);

    if (! fixPitch (audio, r->sampleRate, o, line, shouldStop))
        return juce::String::fromUTF8 ("No encontré notas cantadas en esta toma.");

    if (! writeWav (dest, audio, r->sampleRate, r->usesFloatingPointData ? 32 : 24))
        return juce::String::fromUTF8 ("No pude guardar la voz afinada.");

    return {};
}
}
