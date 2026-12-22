#include "Drums.h"
#include "BuildPaths.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <thread>

namespace room99::drums
{
const char* DrumPlugin::xmlTypeName = "room99drums";

const std::vector<Piece>& pieces()
{
    static const std::vector<Piece> list {
        { 49, "crash1",  "Crash 1",          "Crash_left_shank",      "Crash_left_whisker" },
        { 57, "crash2",  "Crash 2",          "Crash_right_shank",     "Crash_right_whisker" },
        { 51, "ride",    "Ride",             "Ride_tip",              "Ride_whisker" },
        { 53, "bell",    "Campana del ride", "Ride_tip_bell",         "Ride_whisker" },
        { 42, "hh",      "Hi-hat",           "Hihat_closed",          "Hihat_closed_whisker" },
        { 46, "hhopen",  "Hi-hat abierto",   "Hihat_open",            "Hihat_open_whisker" },
        { 44, "hhfoot",  "Hi-hat con el pie","Hihat_foot",            "Hihat_foot" },
        { 38, "snare",   "Tarola",           "Snare",                 "Snare_whisker" },
        { 37, "rim",     "Aro",              "Snare_rim",             "Snare_rim" },
        { 48, "tom1",    "Tom 1",            "Tom1",                  "Tom1_whisker" },
        { 45, "tom2",    "Tom 2",            "Tom2",                  "Tom2_whisker" },
        { 43, "tom3",    "Tom de piso",      "Tom3",                  "Tom3_whisker" },
        { 36, "kick",    "Bombo",            "Kdrum_without_contact", "Kdrum_without_contact" },
    };
    return list;
}

juce::File kitFolder()
{
    return juce::File (ROOM99_ROOT_DIR).getSiblingFile ("herramientas")
             .getChildFile ("baterias/DRSKit/DrumGizmo/DRSKit/Samples");
}

namespace
{
    // The 13 mics of each hit, mixed to stereo as heard from the drummer's seat.
    struct Mic { const char* id; float pan, gainDb; };
    const Mic mics[] = {
        { "AmbL", -1.0f, -6.0f }, { "AmbR", 1.0f, -6.0f }, { "OHL", -0.8f, 0.0f }, { "OHR", 0.8f, 0.0f },
        { "Hihat", -0.45f, -6.0f }, { "Ride", 0.5f, -6.0f }, { "Kdrum_back", 0.0f, -1.0f }, { "Kdrum_front", 0.0f, -4.0f },
        { "Snare_top", 0.0f, -1.0f }, { "Snare_bottom", 0.0f, -10.0f },
        { "Tom1", -0.25f, -3.0f }, { "Tom2", 0.1f, -3.0f }, { "Tom3", 0.45f, -3.0f },
    };

    struct Hit { std::vector<int16_t> data; int length = 0; float peak = 0; };

    struct Kit
    {
        std::map<std::string, std::vector<Hit>, std::less<>> layers;   // folder -> hits, softest first; std::less<> finds a name without making a string (find runs on the audio thread)
        double rate = 44100.0;
        std::atomic<bool> ready { false };
        std::atomic<float> progress { -2.0f };   // -2 not started, -1 missing, 0..1 loading

        const std::vector<Hit>* find (const char* folder) const
        {
            auto it = layers.find (folder);
            return it == layers.end() || it->second.empty() ? nullptr : &it->second;
        }
    };

    Kit& kit()
    {
        static Kit* k = new Kit();   // lives until the process ends; the loader may still be running
        return *k;
    }

    Hit toHit (const juce::AudioBuffer<float>& b, int len)
    {
        Hit h;
        h.length = len;
        h.data.resize ((size_t) len * 2);
        for (int i = 0; i < len; ++i)
            for (int c = 0; c < 2; ++c)
            {
                auto v = juce::jlimit (-1.0f, 1.0f, b.getSample (c, i));
                h.data[(size_t) i * 2 + (size_t) c] = (int16_t) juce::roundToInt (v * 32767.0f);
                h.peak = std::max (h.peak, std::abs (v));
            }
        return h;
    }

    /** Mixes the 13 mics of one hit to stereo, trims the silent tail. */
    bool premix (juce::AudioFormatManager& fm, const juce::File& dir, const juce::String& prefix,
                 juce::AudioBuffer<float>& out, double& rate)
    {
        out.setSize (2, 0);
        for (auto& m : mics)
        {
            std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (dir.getChildFile (prefix + m.id + ".flac")));
            if (r == nullptr)
                continue;

            rate = r->sampleRate;
            auto n = (int) r->lengthInSamples;
            if (n > out.getNumSamples())
                out.setSize (2, n, true, true);

            juce::AudioBuffer<float> mono (1, n);
            r->read (&mono, 0, n, 0, true, false);
            auto g = juce::Decibels::decibelsToGain (m.gainDb);
            auto angle = (m.pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
            out.addFrom (0, 0, mono, 0, 0, n, g * std::cos (angle) * 1.4142f);
            out.addFrom (1, 0, mono, 0, 0, n, g * std::sin (angle) * 1.4142f);
        }

        auto n = out.getNumSamples();
        if (n == 0)
            return false;

        out.applyGain (0.35f);   // 13 mics added up
        auto peak = out.getMagnitude (0, n);
        int end = n;
        while (end > 1 && std::abs (out.getSample (0, end - 1)) < peak * 0.0005f
                       && std::abs (out.getSample (1, end - 1)) < peak * 0.0005f)
            --end;

        auto fade = std::min (end, (int) (rate * 0.01));
        end = std::min (n, end + fade);
        out.applyGainRamp (end - fade, fade, 1.0f, 0.0f);
        out.setSize (2, end, true);
        return true;
    }

    void load()
    {
        auto& k = kit();
        auto root = kitFolder();

        if (! root.isDirectory())
        {
            k.progress = -1.0f;
            return;
        }

        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        juce::WavAudioFormat wav;
        auto cache = root.getSiblingFile ("room99-cache");

        std::vector<std::string> folders;
        for (auto& p : pieces())
            for (auto* f : { p.sticks, p.brushes })
                if (std::find (folders.begin(), folders.end(), f) == folders.end())
                    folders.push_back (f);

        // Count first, so the progress means something.
        std::vector<std::pair<std::string, juce::Array<int>>> todo;
        int total = 0;
        for (auto& f : folders)
        {
            juce::Array<int> idx;
            for (auto& file : root.getChildFile (f).findChildFiles (juce::File::findFiles, false, "*-OHL.flac"))
                idx.add (file.getFileName().upToFirstOccurrenceOf ("-", false, false).getIntValue());
            idx.sort();
            total += idx.size();
            todo.push_back ({ f, idx });
        }

        int done = 0;
        for (auto& [folder, idx] : todo)
        {
            std::vector<Hit> hits;
            auto dir = root.getChildFile (folder);

            for (auto i : idx)
            {
                auto cached = cache.getChildFile (folder).getChildFile (juce::String (i) + ".wav");
                juce::AudioBuffer<float> buf;
                double rate = 44100.0;

                if (std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (cached)); r != nullptr)
                {
                    rate = r->sampleRate;
                    buf.setSize (2, (int) r->lengthInSamples);
                    r->read (&buf, 0, buf.getNumSamples(), 0, true, true);
                }

                // Not there, or left unfinished (it reads as 0 samples) by closing the app while the kit loaded.
                if (buf.getNumSamples() == 0 && premix (fm, dir, juce::String (i) + "-" + folder + "-", buf, rate))
                {
                    cached.getParentDirectory().createDirectory();
                    juce::TemporaryFile temp (cached);   // only takes its place once it's whole
                    bool written = false;

                    {
                        std::unique_ptr<juce::OutputStream> os (temp.getFile().createOutputStream().release());
                        if (os != nullptr)
                            if (auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (rate)
                                                                      .withNumChannels (2).withBitsPerSample (16)))
                                written = w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
                    }

                    if (written)
                        temp.overwriteTargetFileWithTemporary();
                }

                if (buf.getNumSamples() > 0)
                {
                    k.rate = rate;
                    hits.push_back (toHit (buf, buf.getNumSamples()));
                }

                k.progress = (float) ++done / (float) std::max (1, total) * 0.999f;
            }

            std::sort (hits.begin(), hits.end(), [] (const Hit& a, const Hit& b) { return a.peak < b.peak; });
            k.layers[folder] = std::move (hits);
        }

        k.ready = true;
        k.progress = 1.0f;
    }

    void ensureLoading()
    {
        auto& k = kit();
        float expected = -2.0f;
        if (k.progress.compare_exchange_strong (expected, 0.0f))
            std::thread (load).detach();
    }
}

float kitProgress()
{
    ensureLoading();
    return kit().progress;
}

void registerPlugin (te::Engine& engine)
{
    engine.getPluginManager().createBuiltInType<DrumPlugin>();
}

//==============================================================================
struct DrumPlugin::Voice
{
    const Hit* hit = nullptr;
    int note = 0, delay = 0;
    double pos = 0, step = 1;
    float gain = 1, fade = 1, fadeStep = 0;
};

DrumPlugin::DrumPlugin (te::PluginCreationInfo info)  : Plugin (info)
{
    brushes.referTo (state, "brushes", getUndoManager(), false);
    voices.resize (96);
    ensureLoading();
}

DrumPlugin::~DrumPlugin()
{
    notifyListenersOfDeletion();
}

void DrumPlugin::initialise (const te::PluginInitialisationInfo& info)
{
    sampleRate = info.sampleRate;
    reset();
}

void DrumPlugin::reset()
{
    for (auto& v : voices)
        v.hit = nullptr;
}

void DrumPlugin::start (int note, float velocity, int offset)
{
    auto& k = kit();
    const Piece* piece = nullptr;
    for (auto& p : pieces())
        if (p.note == note)
            piece = &p;

    if (piece == nullptr)
        return;

    auto* layer = k.find (brushes.get() ? piece->brushes : piece->sticks);
    if (layer == nullptr)
        return;

    // Closing the hi-hat cuts the open one.
    if (note == 42 || note == 44)
        for (auto& v : voices)
            if (v.hit != nullptr && v.note == 46)
                v.fadeStep = 1.0f / (float) (0.03 * sampleRate);

    // The softer the hit, the softer the recording; never the same one twice in a row.
    const int n = (int) layer->size();
    const int centre = juce::roundToInt (velocity * (float) (n - 1));
    int pick = centre;
    for (int tries = 0; tries < 4; ++tries)
    {
        pick = juce::jlimit (0, n - 1, centre + random.nextInt (3) - 1);
        if (pick != lastHit[(size_t) note] || n < 3)
            break;
    }
    lastHit[(size_t) note] = pick;

    const auto& hit = (*layer)[(size_t) pick];
    const float top = layer->back().peak;
    const float target = top * std::pow (std::max (0.02f, velocity), 1.7f);

    // A free voice, or the one that has played longest.
    Voice* v = &voices[0];
    for (auto& x : voices)
    {
        if (x.hit == nullptr) { v = &x; break; }
        if (x.pos > v->pos) v = &x;
    }

    v->hit = &hit;
    v->note = note;
    v->delay = offset;
    v->pos = 0;
    v->step = k.rate / sampleRate;
    // +9 dB: the mixed-down kit peaks around -9 dBFS on its hardest snare.
    v->gain = juce::jlimit (0.3f, 2.5f, target / std::max (0.0001f, hit.peak)) * 2.8f;
    v->fade = 1.0f;
    v->fadeStep = 0;
}

void DrumPlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr)
        return;

    SCOPED_REALTIME_CHECK
    auto& buf = *fc.destBuffer;
    const int n = fc.bufferNumSamples, s0 = fc.bufferStartSample;
    buf.clear (s0, n);

    if (! kit().ready.load (std::memory_order_acquire))
        return;

    if (auto* midi = fc.bufferForMidiMessages)
    {
        if (midi->isAllNotesOff)
            for (auto& v : voices)
                if (v.hit != nullptr)
                    v.fadeStep = std::max (v.fadeStep, 1.0f / (float) (0.05 * sampleRate));

        for (auto& m : *midi)
            if (m.isNoteOn())
                start (m.getNoteNumber(), m.getFloatVelocity(),
                       juce::jlimit (0, n - 1, juce::roundToInt (m.getTimeStamp() * sampleRate)));
    }

    if (buf.getNumChannels() < 2)
        return;

    float* L = buf.getWritePointer (0, s0);
    float* R = buf.getWritePointer (1, s0);
    constexpr float scale = 1.0f / 32768.0f;

    for (auto& v : voices)
    {
        if (v.hit == nullptr)
            continue;

        const auto* d = v.hit->data.data();
        const int len = v.hit->length;

        for (int i = v.delay; i < n; ++i)
        {
            const int idx = (int) v.pos;
            if (idx + 1 >= len || v.fade <= 0.0f) { v.hit = nullptr; break; }

            const float frac = (float) (v.pos - idx);
            const float g = v.gain * v.fade * scale;
            L[i] += g * ((float) d[idx * 2]     + frac * (float) (d[idx * 2 + 2] - d[idx * 2]));
            R[i] += g * ((float) d[idx * 2 + 1] + frac * (float) (d[idx * 2 + 3] - d[idx * 2 + 1]));
            v.pos += v.step;
            v.fade -= v.fadeStep;
        }

        v.delay = 0;
    }
}
}
