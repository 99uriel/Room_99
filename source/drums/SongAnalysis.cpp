#include "SongAnalysis.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>

namespace room99::drums
{
namespace
{
    constexpr double rate = 22050.0;
    constexpr int fftOrder = 10, fftSize = 1 << fftOrder, hop = 256;
    constexpr double frameRate = rate / hop;

    juce::var obj (std::initializer_list<std::pair<const char*, juce::var>> props)
    {
        auto* o = new juce::DynamicObject();
        for (auto& [k, v] : props) o->setProperty (k, v);
        return juce::var (o);
    }

    juce::var err (const char* utf8) { return obj ({ { "error", juce::String::fromUTF8 (utf8) } }); }

    /** Adds the source, mono and resampled to `rate`, into `out` at its place in the song. */
    bool addSource (juce::AudioFormatManager& fm, const Source& s, std::vector<float>& out, const std::function<bool()>& stop)
    {
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (s.file));
        if (r == nullptr || r->sampleRate <= 0)
            return false;

        const double ratio = r->sampleRate / rate;
        auto first = (juce::int64) (s.offset * r->sampleRate);
        auto total = s.length > 0 ? (juce::int64) (s.length * r->sampleRate) : r->lengthInSamples - first;
        total = std::min (total, r->lengthInSamples - first);
        auto dest = (juce::int64) (s.start * rate);

        juce::LagrangeInterpolator interp;
        const int block = 32768;
        juce::AudioBuffer<float> buf ((int) r->numChannels, block);
        std::vector<float> mono ((size_t) block + 8), res ((size_t) (block / ratio) + 16);

        for (juce::int64 pos = 0; pos < total; pos += block)
        {
            if (stop && stop()) return false;
            const int n = (int) std::min<juce::int64> (block, total - pos);
            r->read (&buf, 0, n, first + pos, true, true);
            std::fill (mono.begin(), mono.end(), 0.0f);
            for (int c = 0; c < buf.getNumChannels(); ++c)
                juce::FloatVectorOperations::addWithMultiply (mono.data(), buf.getReadPointer (c), s.gain / (float) buf.getNumChannels(), n);

            const int outN = (int) std::floor (n / ratio);
            if (outN <= 0) continue;
            interp.process (ratio, mono.data(), res.data(), outN);

            for (int i = 0; i < outN; ++i)
            {
                auto at = dest + i;
                if (at >= 0 && at < (juce::int64) out.size())
                    out[(size_t) at] += res[(size_t) i];
            }
            dest += outN;
        }
        return true;
    }

    struct Bands { std::vector<float> total, low, body, noise, high, lowE, bodyE, noiseE, highE; };

    /** Spectral flux per band (and the high band's energy, for telling crashes from hats). */
    Bands analyseBands (const std::vector<float>& x, const std::function<bool()>& stop)
    {
        Bands b;
        const int frames = (int) std::max<juce::int64> (0, ((juce::int64) x.size() - fftSize) / hop);
        for (auto* v : { &b.total, &b.low, &b.body, &b.noise, &b.high, &b.lowE, &b.bodyE, &b.noiseE, &b.highE }) v->assign ((size_t) frames, 0.0f);

        juce::dsp::FFT fft (fftOrder);
        juce::dsp::WindowingFunction<float> win (fftSize, juce::dsp::WindowingFunction<float>::hann, false);
        std::vector<float> data (fftSize * 2), prev (fftSize / 2 + 1, 0.0f), mag (fftSize / 2 + 1);
        const double binHz = rate / fftSize;
        auto bin = [&] (double hz) { return juce::jlimit (1, fftSize / 2, (int) std::round (hz / binHz)); };
        const int l0 = bin (35), l1 = bin (150), b1 = bin (500), n0 = bin (1500), n1 = bin (5000), h0 = bin (6500), h1 = bin (10500);

        for (int f = 0; f < frames; ++f)
        {
            if ((f & 1023) == 0 && stop && stop()) return {};
            std::fill (data.begin(), data.end(), 0.0f);
            std::copy (x.begin() + (ptrdiff_t) f * hop, x.begin() + (ptrdiff_t) f * hop + fftSize, data.begin());
            win.multiplyWithWindowingTable (data.data(), fftSize);
            fft.performFrequencyOnlyForwardTransform (data.data(), true);

            float t = 0, lo = 0, bo = 0, no = 0, hi = 0, he = 0, le = 0, be = 0, ne = 0;
            for (int k = 1; k <= fftSize / 2; ++k)
            {
                mag[(size_t) k] = std::log1p (100.0f * data[(size_t) k]);
                const float d = std::max (0.0f, mag[(size_t) k] - prev[(size_t) k]);
                t += d;
                const float p = data[(size_t) k] * data[(size_t) k];
                if (k >= l0 && k < l1) { lo += d; le += p; }
                else if (k >= l1 && k < b1) { bo += d; be += p; }
                if (k >= n0 && k < n1) { no += d; ne += p; }
                if (k >= h0 && k < h1) { hi += d; he += data[(size_t) k] * data[(size_t) k]; }
            }
            std::swap (prev, mag);
            b.total[(size_t) f] = t; b.low[(size_t) f] = lo; b.body[(size_t) f] = bo;
            b.noise[(size_t) f] = no; b.high[(size_t) f] = hi; b.highE[(size_t) f] = he;
            b.lowE[(size_t) f] = le; b.bodyE[(size_t) f] = be; b.noiseE[(size_t) f] = ne;
        }
        return b;
    }

    /** How strong each of the 12 pitch classes is in each half of every bar (24 values per bar, 0..1). */
    juce::Array<juce::var> chromaPerBar (const std::vector<float>& x, double t0, double barSec, int bars, const std::function<bool()>& stop)
    {
        constexpr int order = 13, size = 1 << order;   // 2.7 Hz per bin: tells semitones apart from about 90 Hz up
        juce::dsp::FFT fft (order);
        juce::dsp::WindowingFunction<float> win (size, juce::dsp::WindowingFunction<float>::hann, false);
        std::vector<float> data (size * 2);
        juce::Array<juce::var> out;

        for (int h = 0; h < bars * 2; ++h)
        {
            if (stop && stop()) return {};
            float c[12] = {};
            const double from = (t0 + h * barSec / 2) * rate, to = from + barSec / 2 * rate;

            for (double c0 = from; c0 < to; c0 += size / 2)
            {
                std::fill (data.begin(), data.end(), 0.0f);
                for (int i = 0; i < size; ++i)
                {
                    const auto s = (juce::int64) c0 - size / 4 + i;
                    if (s >= 0 && s < (juce::int64) x.size()) data[(size_t) i] = x[(size_t) s];
                }
                win.multiplyWithWindowingTable (data.data(), size);
                fft.performFrequencyOnlyForwardTransform (data.data(), true);

                for (int k = (int) (90 * size / rate); k < (int) (2000 * size / rate); ++k)
                    if (data[(size_t) k] > data[(size_t) k - 1] && data[(size_t) k] >= data[(size_t) k + 1])   // peaks only: drums are a flat smear
                    {
                        const int note = (int) std::round (69 + 12 * std::log2 (k * rate / size / 440.0));
                        c[note % 12] += std::sqrt (data[(size_t) k]);
                    }
            }

            const float top = *std::max_element (c, c + 12);
            for (auto v : c) out.add (top > 1e-3f ? std::round (v / top * 1000.0f) / 1000.0f : 0.0f);
        }
        return out;
    }

    float at (const std::vector<float>& v, double i)
    {
        const int a = (int) std::floor (i);
        if (a < 0 || a + 1 >= (int) v.size()) return 0.0f;
        const float fr = (float) (i - a);
        return v[(size_t) a] * (1 - fr) + v[(size_t) a + 1] * fr;
    }

    /** Onset strength: the flux minus its local average. */
    std::vector<float> onsetEnvelope (const std::vector<float>& flux)
    {
        const int n = (int) flux.size(), w = (int) (0.4 * frameRate);
        std::vector<float> e ((size_t) n);
        double sum = 0;
        for (int i = 0; i < std::min (n, w); ++i) sum += flux[(size_t) i];
        for (int i = 0; i < n; ++i)
        {
            const int a = i - w, b = i + w;
            if (b < n) sum += flux[(size_t) b];
            if (a >= 0) sum -= flux[(size_t) a];
            const int cnt = std::min (n - 1, b) - std::max (0, a) + 1;
            e[(size_t) i] = std::max (0.0f, flux[(size_t) i] - (float) (sum / std::max (1, cnt)));
        }
        return e;
    }

    double findTempo (const std::vector<float>& e)
    {
        const int n = (int) e.size();
        auto ac = [&] (double lag)
        {
            double s = 0;
            for (int i = 0; i + lag + 1 < n; i += 1) s += e[(size_t) i] * at (e, i + lag);
            return s / std::max (1.0, n - lag);
        };

        double best = 120, bestScore = -1;
        for (double bpm = 60; bpm <= 200; bpm += 0.5)
        {
            const double lag = 60.0 * frameRate / bpm;
            const double oct = std::log2 (bpm / 110.0);
            const double prior = std::exp (-0.5 * oct * oct / (0.7 * 0.7));
            const double s = (ac (lag) + 0.5 * ac (lag * 2) + 0.25 * ac (lag * 4)) * prior;
            if (s > bestScore) { bestScore = s; best = bpm; }
        }

        // afinar alrededor del mejor, de 0.05 en 0.05
        double fine = best, fineScore = -1;
        for (double bpm = best - 0.6; bpm <= best + 0.6; bpm += 0.05)
        {
            const double lag = 60.0 * frameRate / bpm;
            double s = 0;
            for (int k = 1; k <= 8; ++k) s += ac (lag * k) / k;
            if (s > fineScore) { fineScore = s; fine = bpm; }
        }
        if (std::abs (fine - std::round (fine)) < 0.25) fine = std::round (fine);
        return fine;
    }

    float percentile (std::vector<float> v, double p)
    {
        v.erase (std::remove_if (v.begin(), v.end(), [] (float x) { return x <= 1e-6f; }), v.end());
        if (v.empty()) return 1.0f;
        auto k = (size_t) juce::jlimit (0.0, (double) v.size() - 1, p * (double) (v.size() - 1));
        std::nth_element (v.begin(), v.begin() + (ptrdiff_t) k, v.end());
        return std::max (1e-6f, v[k]);
    }

    float rmsDb (const std::vector<float>& x, double t0, double t1)
    {
        auto a = (size_t) std::max (0.0, t0 * rate), b = std::min (x.size(), (size_t) std::max (0.0, t1 * rate));
        if (b <= a) return -100.0f;
        double s = 0;
        for (auto i = a; i < b; ++i) s += (double) x[i] * x[i];
        return (float) juce::Decibels::gainToDecibels (std::sqrt (s / (double) (b - a)), -100.0);
    }
}

juce::var analyseSong (juce::AudioFormatManager& fm, const std::vector<Source>& sources, double speed, int bpb,
                       std::function<bool()> stop, std::function<void (double)> progress)
{
    if (sources.empty())
        return err ("Primero importa la canción original.");

    speed = juce::jlimit (0.25, 2.0, speed);
    bpb = juce::jlimit (2, 7, bpb);

    double songLen = 0;
    bool hasDrums = false, hasVoice = false;
    for (auto& s : sources)
    {
        double len = s.length;
        if (len <= 0)
            if (std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (s.file)); r != nullptr && r->sampleRate > 0)
                len = (double) r->lengthInSamples / r->sampleRate - s.offset;
        songLen = std::max (songLen, s.start + len);
        hasDrums = hasDrums || s.drums;
        hasVoice = hasVoice || s.voice;
    }
    songLen = std::min (songLen, 20.0 * 60.0);
    if (songLen < 8.0)
        return err ("La canción es muy corta para sacarle el tempo.");

    std::vector<float> mix ((size_t) (songLen * rate) + 1, 0.0f), drums, voice;
    if (hasDrums) drums.assign (mix.size(), 0.0f);
    if (hasVoice) voice.assign (mix.size(), 0.0f);

    int done = 0;
    for (auto& s : sources)
    {
        if ((s.inMix && ! addSource (fm, s, mix, stop)) || (s.drums && ! addSource (fm, s, drums, stop))
             || (s.voice && ! addSource (fm, s, voice, stop)))
            if (stop && stop()) return obj ({ { "cancelled", true } });
        if (progress) progress (0.4 * ++done / (double) sources.size());
    }

    auto main = analyseBands (hasDrums ? drums : mix, stop);
    if (stop && stop()) return obj ({ { "cancelled", true } });
    if (progress) progress (0.7);
    if (main.total.size() < (size_t) (4 * frameRate))
        return err ("No pude oír la canción.");

    // ── tempo y dónde cae el pulso ──
    auto env = onsetEnvelope (main.total);
    const double bpm = findTempo (env);
    const double P = 60.0 * frameRate / bpm;

    double phase = 0, phaseScore = -1;
    for (double ph = 0; ph < P; ph += 0.25)
    {
        double s = 0;
        for (double i = ph; i < env.size(); i += P) s += at (env, i);
        if (s > phaseScore) { phaseScore = s; phase = ph; }
    }

    // el primer tiempo del compás: donde más pega el bombo
    auto kick = onsetEnvelope (main.low);
    int down = 0;
    double downScore = -1;
    for (int d = 0; d < bpb; ++d)
    {
        double s = 0;
        for (double i = phase + d * P; i < kick.size(); i += P * bpb)
            s += std::max ({ at (kick, i - 1), at (kick, i), at (kick, i + 1) });
        if (s > downScore) { downScore = s; down = d; }
    }

    const double beatSec = 60.0 / bpm, barSec = beatSec * bpb;
    // the first bar that starts once the music has started
    double firstSound = 0;
    {
        float loud = -100;
        for (double t = 0; t < songLen; t += 0.05) loud = std::max (loud, rmsDb (mix, t, t + 0.05));
        for (double t = 0; t < songLen; t += 0.05)
            if (rmsDb (mix, t, t + 0.05) > loud - 30) { firstSound = t; break; }
    }
    // a frame's flux peaks when the hit is about half-way into its window
    const double latency = 0.5 * fftSize / rate;
    double t0 = (phase + down * P) / frameRate + latency;
    t0 = std::fmod (t0, barSec);
    while (t0 + barSec <= firstSound - beatSec * 0.5) t0 += barSec;
    const int bars = std::max (1, (int) std::floor ((songLen - t0) / barSec + 0.25));

    juce::Array<juce::var> energy, drumEnergy, voiceEnergy;
    for (int b = 0; b < bars; ++b)
    {
        energy.add (rmsDb (mix, t0 + b * barSec, t0 + (b + 1) * barSec));
        if (hasDrums) drumEnergy.add (rmsDb (drums, t0 + b * barSec, t0 + (b + 1) * barSec));
        if (hasVoice) voiceEnergy.add (rmsDb (voice, t0 + b * barSec, t0 + (b + 1) * barSec));
    }
    const auto chroma = chromaPerBar (mix, t0, barSec, bars, stop);
    const auto voiceChroma = hasVoice ? chromaPerBar (voice, t0, barSec, bars, stop) : juce::Array<juce::var>();
    if (stop && stop()) return obj ({ { "cancelled", true } });

    // ── copiar la batería original, en dieciseisavos ──
    juce::Array<juce::var> hits;
    if (hasDrums)
    {
        // each band's "loud" level, to judge a hit against
        const float rl = percentile (main.lowE, 0.99), rb = percentile (main.bodyE, 0.99),
                    rn = percentile (main.noiseE, 0.99), rh = percentile (main.highE, 0.99);
        const double stepSec = beatSec / 4.0;
        const int steps = bpb * 4;
        const double win = 0.42 * stepSec * frameRate;
        const int F = (int) main.total.size();
        auto mean = [&] (const std::vector<float>& v, int a, int b)
        {
            double sum = 0; int n = 0;
            for (int i = std::max (0, a); i <= std::min (F - 1, b); ++i) { sum += v[(size_t) i]; ++n; }
            return n ? sum / n : 0.0;
        };
        auto dB = [] (double x, double ref) { return 10.0 * std::log10 (std::max (1e-12, x) / std::max (1e-12, (double) ref)); };
        const float onsetFloor = percentile (env, 0.6);

        for (int b = 0; b < bars; ++b)
        {
            if (stop && stop()) return obj ({ { "cancelled", true } });
            for (int s = 0; s < steps; ++s)
            {
                const double c = (t0 - latency + (b * steps + s) * stepSec) * frameRate;
                int on = -1; float best = 0;
                for (int i = (int) std::ceil (c - win); i <= (int) std::floor (c + win); ++i)
                    if (i >= 0 && i < F && env[(size_t) i] > best) { best = env[(size_t) i]; on = i; }
                if (on < 0 || best <= onsetFloor) continue;

                // energy just after the hit, and how much it rose from just before
                struct Band { double level, rise; };
                auto band = [&] (const std::vector<float>& v, float ref)
                {
                    const double after = mean (v, on + 1, on + 4), before = mean (v, on - 5, on - 2);
                    return Band { dB (after, ref), dB (after, before) };
                };
                const auto lo = band (main.lowE, rl), bo = band (main.bodyE, rb), no = band (main.noiseE, rn), hi = band (main.highE, rh);

                const int off = juce::jlimit (-45, 45, (int) std::round ((on - c) / (stepSec * frameRate) * 100.0));
                auto vel = [] (double level) { return juce::jlimit (25, 127, (int) std::round (127 + level * 4.5)); };
                auto push = [&] (int note, double level) { hits.add (b); hits.add (s); hits.add (note); hits.add (vel (level)); hits.add (off); };

                // bombo: manda el grave; tarola: manda el medio y el "chasquido"
                const bool kickHit = lo.level > -14 && lo.rise > 4 && lo.level >= bo.level + 3;
                const bool snare = no.level > -12 && bo.level > -14 && no.rise > 4 && lo.level < bo.level + 3;
                if (kickHit) push (36, lo.level);
                if (snare) push (38, std::max (bo.level, no.level));
                else if (! kickHit && no.level > -22 && no.rise > 4 && bo.level > -24 && lo.level < bo.level) push (38, no.level - 6);   // golpe fantasma

                if (hi.level > -20 && hi.rise > 2 && (! snare || hi.level > no.level + 2))
                {
                    // ¿suena largo? platillo; ¿corto? hi-hat
                    // medido antes del siguiente golpe de la cuadrícula
                    const double sf = stepSec * frameRate;
                    const double later = mean (main.highE, on + (int) (0.55 * sf), on + std::max ((int) (0.55 * sf), (int) (0.85 * sf)));
                    const double decay = dB (later, (float) mean (main.highE, on + 1, on + 4));
                    if (hi.level > -6 && decay > -5) push (49, hi.level);
                    else if (decay > -10) push (46, hi.level - 2);
                    else push (42, hi.level - 3);
                }
            }
        }
    }

    if (progress) progress (1.0);

    // a la velocidad de la línea de tiempo ("Tono y velocidad" la puede hacer más lenta)
    return obj ({ { "bpm", std::round (bpm * speed * 10.0) / 10.0 },
                  { "start", t0 / speed },
                  { "beats", bpb },
                  { "bars", bars },
                  { "energy", energy },
                  { "drumEnergy", hasDrums ? juce::var (drumEnergy) : juce::var() },
                  { "chroma", chroma },
                  { "voice", hasVoice ? juce::var (voiceEnergy) : juce::var() },
                  { "voiceChroma", hasVoice ? juce::var (voiceChroma) : juce::var() },
                  { "hits", hits } });
}
}
