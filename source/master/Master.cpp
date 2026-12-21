#include "Master.h"
#include "../Loudness.h"

namespace room99::master
{
namespace
{
    juce::String text (const char* utf8)    { return juce::String::fromUTF8 (utf8); }

    juce::var makeObject (std::initializer_list<std::pair<const char*, juce::var>> props)
    {
        auto* o = new juce::DynamicObject();
        for (auto& [k, v] : props)
            o->setProperty (k, v);
        return juce::var (o);
    }

    double round1 (double v)    { return std::round (v * 10.0) / 10.0; }

    const juce::Identifier presetId ("preset"), targetId ("targetLufs"), calibratedId ("calibrated"),
                           assistantTag ("room99Assistant");

    struct Preset { const char* id; float bass, mid, treble, glue, width; };

    const Preset presets[] = {
        { "natural",   0.0f,  0.0f,  0.0f, 0.20f, 1.00f },
        { "calido",    1.5f,  0.0f, -1.0f, 0.40f, 1.05f },
        { "brillante", 0.0f, -0.5f,  2.0f, 0.30f, 1.10f },
        { "pop",       1.0f, -1.0f,  1.5f, 0.55f, 1.15f },
        { "fuerte",    1.0f,  0.0f,  1.0f, 0.70f, 1.10f },
        { "suave",     0.5f,  0.0f, -1.5f, 0.15f, 1.00f },
    };

    const Preset* findPreset (const juce::String& id)
    {
        for (auto& p : presets)
            if (id == p.id)
                return &p;
        return nullptr;
    }

    //==============================================================================
    class MasterPlugin  : public te::Plugin
    {
    public:
        MasterPlugin (te::PluginCreationInfo info)  : Plugin (info)
        {
            auto um = getUndoManager();
            auto make = [this, um] (juce::CachedValue<float>& v, te::AutomatableParameter::Ptr& p, const char* id,
                                    juce::NormalisableRange<float> range, float def)
            {
                v.referTo (state, id, um, def);
                p = addParam (id, id, range);
                p->attachToCurrentValue (v);
            };

            make (bassValue,   bass,   "bass",   { -6.0f, 6.0f }, 0.0f);
            make (midValue,    mid,    "mid",    { -6.0f, 6.0f }, 0.0f);
            make (trebleValue, treble, "treble", { -6.0f, 6.0f }, 0.0f);
            make (glueValue,   glue,   "glue",   { 0.0f, 1.0f }, 0.2f);
            make (widthValue,  width,  "width",  { 0.0f, 1.5f }, 1.0f);
            make (gainValue,   gain,   "gain",   { -12.0f, 30.0f }, 0.0f);
        }

        ~MasterPlugin() override
        {
            notifyListenersOfDeletion();

            for (auto* p : { bass.get(), mid.get(), treble.get(), glue.get(), width.get(), gain.get() })
                p->detachFromCurrentValue();
        }

        static const char* getPluginName()                  { return "Room 99 Master"; }
        static const char* xmlTypeName;

        juce::String getName() const override               { return text ("Máster Room 99"); }
        juce::String getPluginType() override               { return xmlTypeName; }
        juce::String getShortName (int) override            { return "Master"; }
        juce::String getSelectableDescription() override    { return getName(); }
        int getNumOutputChannelsGivenInputs (int) override  { return 2; }
        BusLayout getBusses() const override                { return BusLayout::singleStereoInOut(); }
        double getLatencySeconds() override                 { return lookahead / sampleRate; }

        void initialise (const te::PluginInitialisationInfo& info) override
        {
            sampleRate = info.sampleRate;
            lookahead = std::max (1, (int) std::round (0.0015 * sampleRate));
            delay.setSize (2, lookahead + 1);
            limiterReq.assign ((size_t) lookahead + 1, 1.0f);
            minQueue.assign ((size_t) lookahead + 2, {});
            stBlock = std::max (1, (int) (0.1 * sampleRate));
            kShelf = juce::IIRCoefficients::makeHighShelf (sampleRate, 1681.97, 0.7071752, juce::Decibels::decibelsToGain (3.99984f));
            kHigh  = juce::IIRCoefficients::makeHighPass  (sampleRate, 38.135, 0.5003270);
            reset();
        }

        void deinitialise() override {}

        void reset() override
        {
            for (auto* f : { eqLow, eqMid, eqHigh, kA, kB })
                for (int c = 0; c < 2; ++c)
                    f[c].reset();

            for (int c = 0; c < 2; ++c)
            {
                kA[c].setCoefficients (kShelf);
                kB[c].setCoefficients (kHigh);
            }

            delay.clear();
            std::fill (limiterReq.begin(), limiterReq.end(), 1.0f);
            qHead = qSize = 0; sampleCount = 0;
            glueGain = 1.0f; glueStep = 0.0f; glueLeft = 0;
            delayPos = 0;
            env = 0.0f; limGain = 1.0f; smoothGain = -1.0f;
            lastBass = lastMid = lastTreble = 1000.0f;
            stSum = 0.0; stCount = 0; blocks.fill (0.0); blockIndex = 0; blocksFilled = 0;
        }

        void applyToBuffer (const te::PluginRenderContext& fc) override
        {
            if (fc.destBuffer == nullptr)
                return;

            SCOPED_REALTIME_CHECK
            const juce::ScopedNoDenormals noDenormals;
            auto& buf = *fc.destBuffer;
            const int n = fc.bufferNumSamples, start = fc.bufferStartSample;

            if (buf.getNumChannels() == 1)
                return;

            const int m = mode.load();
            if (m == bypassAll)
                return;

            updateEq();

            float* L = buf.getWritePointer (0, start);
            float* R = buf.getWritePointer (1, start);

            for (int c = 0; c < 2; ++c)
            {
                float* d = c == 0 ? L : R;
                eqLow[c].processSamples (d, n);
                eqMid[c].processSamples (d, n);
                eqHigh[c].processSamples (d, n);
            }

            // glue: stereo-linked, 30 ms attack, 200 ms release
            const float g = glue->getCurrentValue();
            const float threshold = -12.0f - 14.0f * g, ratio = 1.0f + 3.0f * g;
            const float att = std::exp (-1.0f / (0.030f * (float) sampleRate)), rel = std::exp (-1.0f / (0.200f * (float) sampleRate));
            const float w = width->getCurrentValue();
            const float targetGain = m == noGain ? 1.0f : juce::Decibels::decibelsToGain (gain->getCurrentValue());
            if (smoothGain < 0.0f) smoothGain = targetGain;

            const float ceiling = juce::Decibels::decibelsToGain (-1.2f);   // sample peak, a little under -1 dBTP
            const float limRel = std::exp (-1.0f / (0.080f * (float) sampleRate));
            float peak = 0.0f, reduction = 1.0f;

            for (int i = 0; i < n; ++i)
            {
                float l = L[i], r = R[i];

                const float level = std::max (std::abs (l), std::abs (r));
                env = level > env ? att * env + (1.0f - att) * level : rel * env + (1.0f - rel) * level;

                // The envelope moves over tens of ms: its gain is worked out every 16 samples
                // (a third of a ms) and ramped in between, instead of a log and a pow per sample.
                if (glueLeft-- <= 0)
                {
                    const float envDb = juce::Decibels::gainToDecibels (env, -100.0f);
                    const float grDb = envDb > threshold ? (envDb - threshold) * (1.0f - 1.0f / ratio) : 0.0f;
                    glueStep = (juce::Decibels::decibelsToGain (-grDb) - glueGain) / 16.0f;
                    glueLeft = 15;
                }

                glueGain += glueStep;
                l *= glueGain; r *= glueGain;

                const float mMid = 0.5f * (l + r), side = 0.5f * (l - r) * w;
                smoothGain += (targetGain - smoothGain) * 0.0005f;
                l = (mMid + side) * smoothGain;
                r = (mMid - side) * smoothGain;

                if (m == noGain)
                {
                    L[i] = l; R[i] = r;
                }
                else
                {
                    // look-ahead limiter: the gain for the sample leaving now is the smallest the window needs
                    const float need = std::min (1.0f, ceiling / std::max (1.0e-9f, std::max (std::abs (l), std::abs (r))));
                    delay.setSample (0, delayPos, l);
                    delay.setSample (1, delayPos, r);
                    limiterReq[(size_t) delayPos] = need;

                    // Smallest need over the last lookahead + 1 samples, as a running minimum
                    // (a queue of rising values) instead of scanning the whole window per sample.
                    const auto cap = (int) minQueue.size();
                    while (qSize > 0 && minQueue[(size_t) ((qHead + qSize - 1) % cap)].value >= need)
                        --qSize;
                    minQueue[(size_t) ((qHead + qSize) % cap)] = { sampleCount, need };
                    ++qSize;
                    while (minQueue[(size_t) qHead].at <= sampleCount - (lookahead + 1))
                    {
                        qHead = (qHead + 1) % cap;
                        --qSize;
                    }
                    ++sampleCount;
                    const float windowMin = minQueue[(size_t) qHead].value;

                    limGain = windowMin < limGain ? windowMin : limRel * limGain + (1.0f - limRel) * windowMin;

                    const int out = (delayPos + 1) % (lookahead + 1);
                    L[i] = delay.getSample (0, out) * limGain;
                    R[i] = delay.getSample (1, out) * limGain;
                    delayPos = out;
                    reduction = std::min (reduction, limGain);
                }

                peak = std::max (peak, std::max (std::abs (L[i]), std::abs (R[i])));
                measure (L[i], R[i]);
            }

            peakDb = std::max (juce::Decibels::gainToDecibels (peak, -100.0f), peakDb.load() - 0.15f);
            reductionDb = juce::Decibels::gainToDecibels (reduction);
        }

        juce::CachedValue<float> bassValue, midValue, trebleValue, glueValue, widthValue, gainValue;
        te::AutomatableParameter::Ptr bass, mid, treble, glue, width, gain;

        enum Mode { normal = 0, bypassAll = 1, noGain = 2 };
        std::atomic<int> mode { normal };
        std::atomic<float> shortTermLufs { -100.0f }, peakDb { -100.0f }, reductionDb { 0.0f };

    private:
        juce::IIRFilter eqLow[2], eqMid[2], eqHigh[2], kA[2], kB[2];
        juce::IIRCoefficients kShelf, kHigh;
        float lastBass = 1000.0f, lastMid = 1000.0f, lastTreble = 1000.0f;

        int lookahead = 72, delayPos = 0;
        juce::AudioBuffer<float> delay;
        std::vector<float> limiterReq;
        struct Need { juce::int64 at = 0; float value = 1.0f; };
        std::vector<Need> minQueue;
        int qHead = 0, qSize = 0;
        juce::int64 sampleCount = 0;
        float glueGain = 1.0f, glueStep = 0.0f;
        int glueLeft = 0;
        float env = 0.0f, limGain = 1.0f, smoothGain = -1.0f;

        int stBlock = 4800, stCount = 0, blockIndex = 0, blocksFilled = 0;
        double stSum = 0.0;
        std::array<double, 30> blocks {};

        void updateEq()
        {
            const float b = bass->getCurrentValue(), md = mid->getCurrentValue(), t = treble->getCurrentValue();

            if (b != lastBass)   { lastBass = b;   for (auto& f : eqLow)  f.setCoefficients (juce::IIRCoefficients::makeLowShelf  (sampleRate, 120.0, 0.7, juce::Decibels::decibelsToGain (b))); }
            if (md != lastMid)   { lastMid = md;   for (auto& f : eqMid)  f.setCoefficients (juce::IIRCoefficients::makePeakFilter (sampleRate, 900.0, 0.8, juce::Decibels::decibelsToGain (md))); }
            if (t != lastTreble) { lastTreble = t; for (auto& f : eqHigh) f.setCoefficients (juce::IIRCoefficients::makeHighShelf (sampleRate, 8000.0, 0.7, juce::Decibels::decibelsToGain (t))); }
        }

        /** Short-term loudness (3 s, BS.1770 K-weighting, ungated), for the meter. */
        void measure (float l, float r)
        {
            const float kl = kB[0].processSingleSampleRaw (kA[0].processSingleSampleRaw (l));
            const float kr = kB[1].processSingleSampleRaw (kA[1].processSingleSampleRaw (r));
            stSum += (double) kl * kl + (double) kr * kr;

            if (++stCount < stBlock)
                return;

            blocks[(size_t) blockIndex] = stSum / stCount;
            blockIndex = (blockIndex + 1) % (int) blocks.size();
            blocksFilled = std::min (blocksFilled + 1, (int) blocks.size());
            stSum = 0.0; stCount = 0;

            double mean = 0.0;
            for (int i = 0; i < blocksFilled; ++i)
                mean += blocks[(size_t) i];
            mean /= blocksFilled;

            shortTermLufs = mean > 1.0e-10 ? (float) (-0.691 + 10.0 * std::log10 (mean)) : -100.0f;
        }

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MasterPlugin)
    };

    const char* MasterPlugin::xmlTypeName = "room99master";

    MasterPlugin* find (te::Edit& edit)
    {
        for (auto* p : edit.getMasterPluginList())
            if (auto* m = dynamic_cast<MasterPlugin*> (p))
                return m;
        return nullptr;
    }

    MasterPlugin* findOrCreate (te::Edit& edit)
    {
        if (auto* m = find (edit))
            return m;

        auto& list = edit.getMasterPluginList();
        auto plugin = edit.getPluginCache().createNewPlugin (MasterPlugin::xmlTypeName, {});

        if (plugin == nullptr || ! list.canInsertPlugin())
            return nullptr;

        list.insertPlugin (plugin->state, -1);
        return find (edit);
    }

    //==============================================================================
    double tilt (const juce::File&);

    /** Renders the whole song through the master, measures it on the render thread (so the screen
        never waits for it) and hands back the result on the message thread. */
    struct Measured { bool ok = false; room99::exporter::Loudness loudness; double tilt = 0.0; };

    struct RenderJob
    {
        std::shared_ptr<te::EditRenderer::Handle> handle;
        std::unique_ptr<juce::TemporaryFile> file;
    };

    void renderSong (te::Edit& edit, bool wantTilt, std::function<void (const Measured&)> then)
    {
        auto job = std::make_shared<RenderJob>();
        job->file = std::make_unique<juce::TemporaryFile> (".wav");

        te::Renderer::Parameters params (edit);
        params.destFile           = job->file->getFile();
        params.audioFormat        = edit.engine.getAudioFileFormatManager().getWavFormat();
        params.bitDepth           = 32;
        params.sampleRateForAudio = 48000.0;
        params.time               = te::TimeRange (te::TimePosition(), edit.getLength());
        params.useMasterPlugins   = true;
        params.canRenderInMono    = false;

        job->handle = te::EditRenderer::render (std::move (params), [job, then, wantTilt] (tl::expected<juce::File, std::string> result)
        {
            Measured m;
            m.ok = result.has_value() && result->existsAsFile();

            if (m.ok)
            {
                // The preset only needs the spectral tilt. Later passes only need LUFS.
                if (wantTilt)
                    m.tilt = tilt (*result);
                else
                {
                    m.loudness = room99::exporter::measure (*result, room99::exporter::Measurement::lufsOnly);
                    m.ok = m.loudness.seconds > 0.0;
                }
            }

            juce::MessageManager::callAsync ([job, then, m]
            {
                job->handle.reset();   // ends the render status before anything rebuilds the graph
                job->file.reset();
                then (m);
            });
        });
    }

    /** 3) with the gain and the limiter on: correct what the limiter took, up to four renders. */
    void verifyPass (te::Edit& edit, double before, std::function<void (juce::var)> finish, int pass,
                     float prevGain = 0.0f, double prevLufs = 0.0)
    {
        renderSong (edit, false, [&edit, before, finish, pass, prevGain, prevLufs] (const Measured& f)
        {
            auto* mp = find (edit);
            if (mp == nullptr || ! f.ok)
            {
                finish (makeObject ({ { "error", text ("No se pudo medir la canción.") } }));
                return;
            }

            const auto& l = f.loudness;
            const auto target = (double) mp->state.getProperty (targetId, -14.0);
            const auto old = mp->gain->getCurrentValue();
            // How many dB the song comes up per dB of gain (less than 1 once the limiter works).
            auto slope = 1.0;
            if (pass > 1 && std::abs (old - prevGain) > 0.05f)
                slope = juce::jlimit (0.25, 1.0, (l.lufs - prevLufs) / (double) (old - prevGain));
            const auto next = juce::jlimit (-12.0f, 30.0f, (float) (old + (target - l.lufs) / slope));
            const bool close = std::abs (target - l.lufs) <= 0.3;

            if (l.lufs > -99.0 && ! close && std::abs (next - old) > 0.05f && pass < 4)
            {
                mp->gain->setParameter (next, juce::sendNotificationSync);
                verifyPass (edit, before, finish, pass + 1, old, l.lufs);
                return;
            }

            mp->state.setProperty (calibratedId, true, mp->getUndoManager());

            auto result = get (edit);
            auto* o = result.getDynamicObject();
            o->setProperty ("lufs", round1 (l.lufs));
            o->setProperty ("before", round1 (before));
            o->setProperty ("passes", pass);
            o->setProperty ("maxed", ! close && next >= 30.0f);
            finish (result);
        });
    }

    /** Treble minus bass energy (dB) of a rendered mix: how bright or dark it is. */
    double tilt (const juce::File& f)
    {
        const juce::ScopedNoDenormals noDenormals;
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (f.createInputStream().release(), true));
        if (reader == nullptr)
            return -18.0;

        juce::IIRFilter lo, hi;
        lo.setCoefficients (juce::IIRCoefficients::makeLowPass (reader->sampleRate, 150.0));
        hi.setCoefficients (juce::IIRCoefficients::makeHighPass (reader->sampleRate, 4000.0));
        juce::AudioBuffer<float> buf (1, 8192), copy (1, 8192);
        double eLo = 1.0e-12, eHi = 1.0e-12;

        for (juce::int64 pos = 0; pos < reader->lengthInSamples; pos += 8192)
        {
            const int n = (int) std::min<juce::int64> (8192, reader->lengthInSamples - pos);
            reader->read (&buf, 0, n, pos, true, false);
            copy.copyFrom (0, 0, buf, 0, 0, n);
            lo.processSamples (buf.getWritePointer (0), n);
            hi.processSamples (copy.getWritePointer (0), n);
            for (int i = 0; i < n; ++i)
            {
                eLo += (double) buf.getSample (0, i) * buf.getSample (0, i);
                eHi += (double) copy.getSample (0, i) * copy.getSample (0, i);
            }
        }

        return 10.0 * std::log10 (eHi / eLo);
    }

    void applyPreset (MasterPlugin& m, const Preset& p)
    {
        auto um = m.getUndoManager();
        m.state.setProperty (presetId, p.id, um);
        m.bass->setParameter (p.bass, juce::sendNotificationSync);
        m.mid->setParameter (p.mid, juce::sendNotificationSync);
        m.treble->setParameter (p.treble, juce::sendNotificationSync);
        m.glue->setParameter (p.glue, juce::sendNotificationSync);
        m.width->setParameter (p.width, juce::sendNotificationSync);
    }
}

//==============================================================================
void registerPlugin (te::Engine& engine)
{
    engine.getPluginManager().createBuiltInType<MasterPlugin>();
}

juce::var get (te::Edit& edit)
{
    auto* m = find (edit);

    if (m == nullptr)
        return makeObject ({ { "on", false }, { "preset", "natural" }, { "bass", 0.0 }, { "mid", 0.0 }, { "treble", 0.0 },
                             { "glue", 0.2 }, { "width", 1.0 }, { "target", -14.0 }, { "gain", 0.0 }, { "calibrated", false } });

    return makeObject ({ { "on",         m->isEnabled() },
                         { "preset",     m->state.getProperty (presetId, "natural") },
                         { "bass",       round1 (m->bass->getCurrentValue()) },
                         { "mid",        round1 (m->mid->getCurrentValue()) },
                         { "treble",     round1 (m->treble->getCurrentValue()) },
                         { "glue",       std::round (m->glue->getCurrentValue() * 100.0) / 100.0 },
                         { "width",      std::round (m->width->getCurrentValue() * 100.0) / 100.0 },
                         { "target",     (double) m->state.getProperty (targetId, -14.0) },
                         { "gain",       round1 (m->gain->getCurrentValue()) },
                         { "calibrated", (bool) m->state.getProperty (calibratedId, false) } });
}

juce::var set (te::Edit& edit, const juce::var& c)
{
    auto* m = findOrCreate (edit);
    if (m == nullptr)
        return get (edit);

    auto um = m->getUndoManager();

    if (c.hasProperty ("on"))
    {
        const bool on = c["on"];
        m->setEnabled (on);

        if (on)
        {
            // The assistant's older chain (EQ, compressor, limiter) would master the song twice.
            juce::Array<te::Plugin::Ptr> old;
            for (auto* p : edit.getMasterPluginList())
                if (p->state[assistantTag].toString().startsWith ("master-"))
                    old.add (p);
            for (auto& p : old)
                p->deleteFromParent();
        }
    }

    if (c.hasProperty ("preset"))
        if (auto* p = findPreset (c["preset"].toString()))
            applyPreset (*m, *p);

    auto knob = [&c, &m, um] (const char* key, te::AutomatableParameter::Ptr& p, float lo, float hi)
    {
        if (c.hasProperty (key))
        {
            p->setParameter (juce::jlimit (lo, hi, (float) (double) c[key]), juce::sendNotificationSync);
            m->state.setProperty (presetId, "custom", um);
        }
    };

    knob ("bass", m->bass, -6.0f, 6.0f);
    knob ("mid", m->mid, -6.0f, 6.0f);
    knob ("treble", m->treble, -6.0f, 6.0f);
    knob ("glue", m->glue, 0.0f, 1.0f);
    knob ("width", m->width, 0.0f, 1.5f);

    if (c.hasProperty ("target"))
    {
        const auto old = (double) m->state.getProperty (targetId, -14.0);
        const auto target = juce::jlimit (-20.0, -6.0, (double) c["target"]);
        m->state.setProperty (targetId, target, um);
        m->gain->setParameter (juce::jlimit (-12.0f, 30.0f, (float) (m->gain->getCurrentValue() + (target - old))), juce::sendNotificationSync);   // close enough until the next calibration
    }

    return get (edit);
}

void disable (te::Edit& edit)
{
    if (auto* m = find (edit))
        m->setEnabled (false);
}

juce::var meter (te::Edit& edit)
{
    auto* m = find (edit);
    if (m == nullptr || ! m->isEnabled())
        return {};

    return makeObject ({ { "lufs", round1 (m->shortTermLufs.load()) }, { "peak", round1 (m->peakDb.load()) },
                         { "reduction", round1 (-m->reductionDb.load()) } });
}

void calibrate (te::Edit& edit, bool choosePreset, std::function<void (juce::var)> done)
{
    auto* m = findOrCreate (edit);

    if (m == nullptr || edit.getLength() <= te::TimeDuration())
    {
        done (makeObject ({ { "error", text ("No hay nada que medir: la canción todavía no tiene audio.") } }));
        return;
    }

    edit.getTransport().stop (false, false);
    const bool contextWasActive = edit.getTransport().isPlayContextActive();
    m->setEnabled (true);

    struct State { double lufs = -100.0; juce::String preset; };
    auto st = std::make_shared<State>();
    auto finish = [&edit, contextWasActive, done] (juce::var result)
    {
        if (contextWasActive)
            edit.getTransport().ensureContextAllocated();
        done (result);
    };
    auto fail = [finish] { finish (makeObject ({ { "error", text ("No se pudo medir la canción.") } })); };

    auto verify = [&edit, st, finish] { verifyPass (edit, st->lufs, finish, 1); };

    // 2) knobs on, no gain or limiter: the gain is the distance to the target
    auto level = [&edit, st, verify, fail]
    {
        if (auto* mp = find (edit)) mp->mode = MasterPlugin::noGain;

        renderSong (edit, false, [&edit, st, verify, fail] (const Measured& f)
        {
            auto* mp = find (edit);
            if (mp != nullptr) mp->mode = MasterPlugin::normal;
            if (mp == nullptr || ! f.ok) { fail(); return; }

            const auto& l = f.loudness;
            if (l.lufs <= -99.0) { fail(); return; }

            const auto target = (double) mp->state.getProperty (targetId, -14.0);
            st->lufs = l.lufs;
            mp->gain->setParameter (juce::jlimit (-12.0f, 30.0f, (float) (target - l.lufs)), juce::sendNotificationSync);
            verify();
        });
    };

    if (! choosePreset)
    {
        level();
        return;
    }

    // 1) everything off: how bright or dark the mix is picks the preset
    m->mode = MasterPlugin::bypassAll;
    renderSong (edit, true, [&edit, level, fail] (const Measured& f)
    {
        auto* mp = find (edit);
        if (mp != nullptr) mp->mode = MasterPlugin::normal;
        if (mp == nullptr || ! f.ok) { fail(); return; }

        const auto t = f.tilt;
        applyPreset (*mp, *findPreset (t < -26.0 ? "brillante" : t > -12.0 ? "calido" : "natural"));
        level();
    });
}
}
