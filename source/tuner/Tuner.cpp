// Afinador: see Tuner.h for the design and docs/AFINADOR.md for the contract.
//
// The pitch detection part (namespace room99::tuner_detail) uses only the standard library,
// so it can be built and tested on its own by defining ROOM99_TUNER_DETECTOR_ONLY.

#ifndef ROOM99_TUNER_DETECTOR_ONLY
 #include "Tuner.h"
 #include <mutex>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace room99::tuner_detail
{

//==============================================================================
constexpr double minHz = 60.0;              // below drop D (73.4 Hz) and drop C (65.4 Hz)
constexpr double maxHz = 1500.0;            // above the voice and the piano's middle range
constexpr double windowSeconds = 0.040;     // YIN integration window
constexpr float yinThreshold = 0.15f;       // first dip of the normalised difference below this wins
constexpr float maxAperiodicity = 0.35f;    // otherwise the deepest dip must be below this
constexpr double gateOpenDb = -52.0;        // RMS (dBFS, after filtering) to start reading
constexpr double gateCloseDb = -58.0;       // ... and to stop
constexpr int medianFrames = 5;             // median over the last frames (outliers, octave slips)
constexpr int framesBeforeShowing = 3;      // ~100 ms of agreement before a note appears
constexpr int holdFrames = 10;              // keep showing the last note ~330 ms after it stops
constexpr double smoothing = 0.3;           // one-pole smoothing per frame (in semitones)
constexpr double noteHysteresis = 0.55;     // semitones away from the shown note before it changes
constexpr double inTuneCents = 3.0, leaveInTuneCents = 4.0;

/** What the UI gets: the published state of the tracker. */
struct Snapshot
{
    bool active = false;    // a note is sounding (or was, less than holdFrames ago)
    int note = -1;          // MIDI note relative to the reference pitch (-1 = none yet)
    float cents = 0.0f;     // -50..+50 (up to +-55 near the hysteresis edges)
    float hz = 0.0f;        // smoothed measured frequency
    bool inTune = false;
};

//==============================================================================
struct Biquad
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, z1 = 0.0, z2 = 0.0;

    double process (double x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    /** RBJ cookbook low/high pass. */
    static Biquad make (double rate, double freq, double q, bool highPass)
    {
        constexpr double twoPi = 6.283185307179586;
        const double w0 = twoPi * std::min (freq, 0.45 * rate) / rate;
        const double cw = std::cos (w0), alpha = std::sin (w0) / (2.0 * q), a0 = 1.0 + alpha;

        Biquad f;
        f.b0 = (highPass ? 1.0 + cw : 1.0 - cw) * 0.5 / a0;
        f.b1 = (highPass ? -(1.0 + cw) : 1.0 - cw) / a0;
        f.b2 = f.b0;
        f.a1 = -2.0 * cw / a0;
        f.a2 = (1.0 - alpha) / a0;
        return f;
    }
};

//==============================================================================
/** YIN (de Cheveigné & Kawahara 2002) on one frame, with parabolic interpolation and a
    multi-period refinement: the period is measured again at the largest multiple of it that
    fits in the frame, which divides the interpolation error by that multiple. */
class PitchDetector
{
public:
    void prepare (double rate)
    {
        sampleRate = rate;
        tauMin = std::max (2, (int) std::floor (rate / maxHz));
        tauMax = (int) std::ceil (rate / minHz);
        window = (int) std::lround (rate * windowSeconds);
        diff.assign ((size_t) tauMax + 2, 0.0f);
        cmnd.assign ((size_t) tauMax + 2, 1.0f);
    }

    /** Samples the frame passed to detect() must have. */
    int getFrameSize() const noexcept           { return window + tauMax + 2; }
    double getSampleRate() const noexcept       { return sampleRate; }

    /** Fundamental frequency in Hz, or 0 if the frame isn't periodic enough. */
    double detect (const float* frame, float* aperiodicity = nullptr)
    {
        computed = 0;
        runningSum = 0.0;
        diff[0] = 0.0f;
        cmnd[0] = 1.0f;

        // Lazily: for high notes only the first few lags are needed.
        int best = -1;

        for (int tau = tauMin; tau <= tauMax; ++tau)
        {
            computeUpTo (frame, tau + 1);

            if (cmnd[(size_t) tau] < yinThreshold)
            {
                while (tau + 1 <= tauMax)
                {
                    computeUpTo (frame, tau + 2);

                    if (cmnd[(size_t) tau + 1] >= cmnd[(size_t) tau])
                        break;

                    ++tau;
                }

                best = tau;
                break;
            }
        }

        if (best < 0)
        {
            computeUpTo (frame, tauMax + 1);
            best = tauMin;

            for (int tau = tauMin + 1; tau <= tauMax; ++tau)
                if (cmnd[(size_t) tau] < cmnd[(size_t) best])
                    best = tau;

            if (cmnd[(size_t) best] > maxAperiodicity)
                return 0.0;

            // Octave guard: prefer the shortest lag whose dip is nearly as deep.
            for (int tau = tauMin; tau < best; ++tau)
            {
                const auto v = cmnd[(size_t) tau];

                if (v < cmnd[(size_t) tau - 1] && v <= cmnd[(size_t) tau + 1] && v < cmnd[(size_t) best] + 0.05f)
                {
                    best = tau;
                    break;
                }
            }
        }

        if (aperiodicity != nullptr)
            *aperiodicity = cmnd[(size_t) best];

        const double coarse = best + parabolicOffset (diff[(size_t) best - 1], diff[(size_t) best], diff[(size_t) best + 1]);
        const double period = refine (frame, coarse);

        return period > 0.0 ? sampleRate / period : 0.0;
    }

private:
    double sampleRate = 48000.0;
    int tauMin = 32, tauMax = 800, window = 1920;
    std::vector<float> diff, cmnd;    // d(tau) and the cumulative-mean-normalised d'(tau)
    int computed = 0;
    double runningSum = 0.0;

    static double parabolicOffset (double a, double b, double c) noexcept
    {
        const double den = a - 2.0 * b + c;

        if (! (den > 0.0))
            return 0.0;

        return std::clamp (0.5 * (a - c) / den, -0.5, 0.5);
    }

    /** d(tau) over the window, single precision with four partial sums (fast scan). */
    static float difference (const float* x, int n, int tau) noexcept
    {
        const float* y = x + tau;
        float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
        int j = 0;

        for (; j + 4 <= n; j += 4)
        {
            const float d0 = x[j] - y[j], d1 = x[j + 1] - y[j + 1], d2 = x[j + 2] - y[j + 2], d3 = x[j + 3] - y[j + 3];
            s0 += d0 * d0;
            s1 += d1 * d1;
            s2 += d2 * d2;
            s3 += d3 * d3;
        }

        for (; j < n; ++j)
        {
            const float d0 = x[j] - y[j];
            s0 += d0 * d0;
        }

        return (s0 + s1) + (s2 + s3);
    }

    /** d(tau) in double precision, for the few lags used to refine. */
    static double differencePrecise (const float* x, int n, int tau) noexcept
    {
        const float* y = x + tau;
        double s0 = 0.0, s1 = 0.0;
        int j = 0;

        for (; j + 2 <= n; j += 2)
        {
            const double d0 = (double) x[j] - (double) y[j], d1 = (double) x[j + 1] - (double) y[j + 1];
            s0 += d0 * d0;
            s1 += d1 * d1;
        }

        for (; j < n; ++j)
        {
            const double d0 = (double) x[j] - (double) y[j];
            s0 += d0 * d0;
        }

        return s0 + s1;
    }

    void computeUpTo (const float* frame, int tau)
    {
        for (; computed < tau; )
        {
            ++computed;
            const auto d = difference (frame, window, computed);
            runningSum += d;
            diff[(size_t) computed] = d;
            cmnd[(size_t) computed] = runningSum > 0.0 ? (float) (d * computed / runningSum) : 1.0f;
        }
    }

    double refine (const float* frame, double coarse) const
    {
        constexpr int maxRadius = 12;
        const int maxLag = tauMax + 1;       // the frame holds window + maxLag + 1 samples
        int k = std::max (1, (int) std::floor ((maxLag - 2) / coarse));
        int radius = 1;

        for (; k > 1; --k)
        {
            radius = std::min (maxRadius, 1 + (int) std::ceil (0.12 * k));

            if ((int) std::lround (k * coarse) + radius + 1 <= maxLag)
                break;
        }

        if (k == 1)
            radius = 1;

        const int centre = (int) std::lround (k * coarse);
        const int first = centre - radius - 1;

        if (first < 1 || centre + radius + 1 > maxLag)
            return coarse;

        std::array<double, 2 * maxRadius + 3> values {};

        for (int i = 0; i < 2 * radius + 3; ++i)
            values[(size_t) i] = differencePrecise (frame, window, first + i);

        int m = 1;

        for (int i = 2; i <= 2 * radius + 1; ++i)
            if (values[(size_t) i] < values[(size_t) m])
                m = i;

        const double lag = first + m + parabolicOffset (values[(size_t) m - 1], values[(size_t) m], values[(size_t) m + 1]);
        const double period = lag / k;

        return std::abs (period - coarse) <= 0.03 * coarse ? period : coarse;
    }
};

//==============================================================================
/** Stream in, ~30 readings per second out: filters, decimates, gates and smooths. */
class PitchTracker
{
public:
    void prepare (double inputRate)
    {
        decimation = std::max (1, (int) (inputRate / 44000.0));
        highPass = Biquad::make (inputRate, 40.0, 0.7071, true);
        lowPass1 = Biquad::make (inputRate, 5000.0, 0.5412, false);   // 4th-order Butterworth
        lowPass2 = Biquad::make (inputRate, 5000.0, 1.3066, false);
        detector.prepare (inputRate / decimation);

        history.assign ((size_t) detector.getFrameSize(), 0.0f);
        staging.clear();
        staging.reserve (8192);
        filled = 0;
        phase = 0;
        freshSamples = 0;
        gateOpen = false;
        resetNote();
        last = {};
    }

    double getAnalysisRate() const noexcept     { return detector.getSampleRate(); }

    /** Input-rate samples, in order. */
    void push (const float* input, int numSamples)
    {
        if (numSamples <= 0)
            return;

        staging.clear();

        for (int i = 0; i < numSamples; ++i)
        {
            const double y = lowPass2.process (lowPass1.process (highPass.process ((double) input[i])));

            if (++phase >= decimation)
            {
                phase = 0;
                staging.push_back ((float) y);
            }
        }

        append (staging.data(), (int) staging.size());
    }

    /** One reading from the latest frame. */
    Snapshot analyse (double referenceHz)
    {
        bool voiced = false;
        double semitones = 0.0;    // MIDI note number relative to A4 = 440 Hz
        const int frameSize = (int) history.size();

        if (filled >= frameSize && freshSamples > 0)
        {
            double sum = 0.0;

            for (auto v : history)
                sum += (double) v * (double) v;

            const double db = 10.0 * std::log10 (sum / frameSize + 1.0e-20);
            gateOpen = db > (gateOpen ? gateCloseDb : gateOpenDb);

            if (gateOpen)
            {
                const double hz = detector.detect (history.data());

                if (hz > 0.0)
                {
                    voiced = true;
                    semitones = 69.0 + 12.0 * std::log2 (hz / 440.0);
                }
            }
        }

        freshSamples = 0;
        return update (voiced, semitones, referenceHz);
    }

    /** The raw detector, for tests. */
    PitchDetector& getDetector() noexcept       { return detector; }

private:
    PitchDetector detector;
    Biquad highPass, lowPass1, lowPass2;
    int decimation = 1, phase = 0;
    std::vector<float> history, staging;
    int filled = 0, freshSamples = 0;
    bool gateOpen = false;

    std::array<double, medianFrames> recent {};
    int numRecent = 0, recentPos = 0, silentFrames = 0;
    double smooth = 0.0;
    bool hasSmooth = false;
    int shownNote = -1;
    bool inTune = false;
    Snapshot last;

    void resetNote() noexcept
    {
        numRecent = recentPos = silentFrames = 0;
        hasSmooth = false;
        shownNote = -1;
        inTune = false;
    }

    void append (const float* data, int num)
    {
        const int size = (int) history.size();

        if (num <= 0 || size == 0)
            return;

        freshSamples += num;

        if (num >= size)
        {
            std::copy (data + (num - size), data + num, history.begin());
            filled = size;
            return;
        }

        std::memmove (history.data(), history.data() + num, (size_t) (size - num) * sizeof (float));
        std::copy (data, data + num, history.begin() + (size - num));
        filled = std::min (size, filled + num);
    }

    Snapshot update (bool voiced, double semitones, double referenceHz)
    {
        if (! voiced)
        {
            if (++silentFrames > holdFrames)
            {
                resetNote();
                last.active = false;
                last.inTune = false;
            }

            return last;
        }

        silentFrames = 0;
        recent[(size_t) recentPos] = semitones;
        recentPos = (recentPos + 1) % medianFrames;
        numRecent = std::min (numRecent + 1, medianFrames);

        if (numRecent < framesBeforeShowing)
            return last;

        std::array<double, medianFrames> sorted {};
        std::copy (recent.begin(), recent.begin() + numRecent, sorted.begin());
        std::sort (sorted.begin(), sorted.begin() + numRecent);
        const double median = sorted[(size_t) numRecent / 2];

        if (! hasSmooth || std::abs (median - smooth) > 0.5)
            smooth = median;                        // a new note: jump
        else
            smooth += smoothing * (median - smooth);

        hasSmooth = true;

        const double m = smooth - 12.0 * std::log2 (referenceHz / 440.0);

        if (shownNote < 0 || std::abs (m - shownNote) > noteHysteresis)
            shownNote = (int) std::lround (m);

        const double cents = (m - shownNote) * 100.0;
        inTune = std::abs (cents) < (inTune ? leaveInTuneCents : inTuneCents);

        last.active = true;
        last.note = shownNote;
        last.cents = (float) cents;
        last.hz = (float) (440.0 * std::pow (2.0, (smooth - 69.0) / 12.0));
        last.inTune = inTune;
        return last;
    }
};

} // namespace room99::tuner_detail

#ifndef ROOM99_TUNER_DETECTOR_ONLY

namespace room99
{

//==============================================================================
struct Tuner::Analysis
{
    tuner_detail::PitchTracker tracker;
    bool prepared = false;                  // analysis thread only
    std::mutex lock;                        // guards published
    tuner_detail::Snapshot published;
};

namespace
{
    int packChannels (int first, int second) noexcept      { return (first + 1) | ((second + 1) << 16); }
    int firstChannel (int packed) noexcept                 { return (packed & 0xffff) - 1; }
    int secondChannel (int packed) noexcept                { return (packed >> 16) - 1; }
}

//==============================================================================
Tuner::Tuner (tracktion::Engine& e)
    : juce::Thread ("Room99 afinador"),
      engine (e),
      analysis (std::make_unique<Analysis>())
{
    fifoData.resize ((size_t) fifo.getTotalSize(), 0.0f);
}

Tuner::~Tuner()
{
    setEnabled (false);
}

void Tuner::setInput (const juce::String& newInputName)
{
    inputName = newInputName;

    if (enabled)
        resolveChannels();
}

void Tuner::resolveChannels()
{
    int first = -1, second = -1;
    auto& dm = engine.getDeviceManager();

    for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
    {
        auto* w = dm.getWaveInDevice (i);

        if (w == nullptr || w->getDeviceType() != tracktion::InputDevice::waveDevice || w->getName() != inputName)
            continue;

        // Same mapping Tracktion uses when it records this input.
        const auto& config = w->getChannels();

        if (config.getNumChannels() > 0)  first  = config[0].indexInDevice;
        if (config.getNumChannels() > 1)  second = config[1].indexInDevice;
        break;
    }

    channelPair.store (first >= 0 ? packChannels (first, second) : 0, std::memory_order_relaxed);
}

void Tuner::setEnabled (bool shouldBeEnabled)
{
    if (shouldBeEnabled == enabled)
        return;

    auto& audioDevices = engine.getDeviceManager().deviceManager;

    if (shouldBeEnabled)
    {
        // Neither the audio callback nor the thread is running here.
        resolveChannels();
        fifo.reset();
        deviceRate.store (0.0);
        deviceRestarted.store (false);
        analysis->prepared = false;

        {
            const std::scoped_lock sl (analysis->lock);
            analysis->published = {};
        }

        enabled = true;
        startThread (juce::Thread::Priority::normal);
        audioDevices.addAudioCallback (this);   // calls audioDeviceAboutToStart if a device is open
    }
    else
    {
        enabled = false;
        audioDevices.removeAudioCallback (this);   // returns once no callback is running
        signalThreadShouldExit();
        notify();
        stopThread (2000);
    }
}

void Tuner::setReferenceHz (double hz)
{
    referenceHz.store (std::isfinite (hz) ? juce::jlimit (430.0, 450.0, hz) : 440.0, std::memory_order_relaxed);
}

juce::var Tuner::getReading() const
{
    tuner_detail::Snapshot s;

    {
        const std::scoped_lock sl (analysis->lock);
        s = analysis->published;
    }

    static constexpr const char* solfege[] = { "Do", "Do#", "Re", "Re#", "Mi", "Fa", "Fa#", "Sol", "Sol#", "La", "La#", "Si" };
    static constexpr const char* letters[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

    const bool hasNote = s.note >= 0;
    const int pitchClass = hasNote ? s.note % 12 : 0;
    const int octave = hasNote ? s.note / 12 - 1 : 0;
    const auto round1 = [] (double v) { return std::round (v * 10.0) / 10.0; };

    auto* o = new juce::DynamicObject();
    o->setProperty ("active",    s.active);
    o->setProperty ("note",      hasNote ? juce::String (solfege[pitchClass]) : juce::String());
    o->setProperty ("octave",    octave);
    o->setProperty ("noteName",  hasNote ? juce::String (letters[pitchClass]) + juce::String (octave) : juce::String());
    o->setProperty ("cents",     round1 (s.cents));
    o->setProperty ("hz",        round1 (s.hz));
    o->setProperty ("inTune",    s.active && s.inTune);
    o->setProperty ("reference", round1 (getReferenceHz()));
    return juce::var (o);
}

//==============================================================================
void Tuner::run()
{
    const juce::ScopedNoDenormals noDenormals;
    auto& an = *analysis;
    constexpr double intervalMs = 1000.0 / 30.0;

    while (! threadShouldExit())
    {
        const auto started = juce::Time::getMillisecondCounterHiRes();

        if (deviceRestarted.exchange (false))
        {
            const auto rate = deviceRate.load();
            an.prepared = rate > 0.0;

            if (an.prepared)
                an.tracker.prepare (rate);
        }

        if (const int ready = fifo.getNumReady(); ready > 0)
        {
            const auto block = fifo.read (ready);

            if (an.prepared)
            {
                an.tracker.push (fifoData.data() + block.startIndex1, block.blockSize1);
                an.tracker.push (fifoData.data() + block.startIndex2, block.blockSize2);
            }
        }

        const auto snapshot = an.prepared ? an.tracker.analyse (getReferenceHz()) : tuner_detail::Snapshot {};

        {
            const std::scoped_lock sl (an.lock);
            an.published = snapshot;
        }

        wait (juce::jmax (4.0, intervalMs - (juce::Time::getMillisecondCounterHiRes() - started)));
    }
}

//==============================================================================
// Audio thread: no locks, no allocation.
void Tuner::audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                              float* const* outputChannelData, int numOutputChannels,
                                              int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    const int packed = channelPair.load (std::memory_order_relaxed);
    const int first = firstChannel (packed), second = secondChannel (packed);

    const float* a = juce::isPositiveAndBelow (first, numInputChannels)  ? inputChannelData[first]  : nullptr;
    const float* b = juce::isPositiveAndBelow (second, numInputChannels) ? inputChannelData[second] : nullptr;

    if (a != nullptr && numSamples > 0)
    {
        const auto block = fifo.write (numSamples);   // writes less if the reader fell behind

        const auto copy = [&] (int start, int size, int offset)
        {
            float* dst = fifoData.data() + start;

            if (b != nullptr)
            {
                for (int i = 0; i < size; ++i)
                    dst[i] = 0.5f * (a[offset + i] + b[offset + i]);
            }
            else if (size > 0)
            {
                std::memcpy (dst, a + offset, (size_t) size * sizeof (float));
            }
        };

        copy (block.startIndex1, block.blockSize1, 0);
        copy (block.startIndex2, block.blockSize2, block.blockSize1);
    }

    // JUCE adds every callback's output together: ours must be silence.
    for (int ch = 0; ch < numOutputChannels; ++ch)
        if (auto* out = outputChannelData[ch])
            juce::FloatVectorOperations::clear (out, numSamples);
}

void Tuner::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    deviceRate.store (device != nullptr ? device->getCurrentSampleRate() : 0.0);
    deviceRestarted.store (true);
}

void Tuner::audioDeviceStopped()
{
    deviceRate.store (0.0);
    deviceRestarted.store (true);
}

} // namespace room99

#endif // ROOM99_TUNER_DETECTOR_ONLY
