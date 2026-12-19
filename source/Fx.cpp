#include "Fx.h"
#include "BuildPaths.h"

namespace room99::fx
{
const char* AmpPlugin::xmlTypeName  = "room99amp";
const char* GatePlugin::xmlTypeName = "room99gate";
const char* NamPlugin::xmlTypeName  = "room99nam";

void registerPlugins (te::Engine& engine)
{
    engine.getPluginManager().createBuiltInType<AmpPlugin>();
    engine.getPluginManager().createBuiltInType<GatePlugin>();
    engine.getPluginManager().createBuiltInType<NamPlugin>();
}

namespace
{
    struct Model
    {
        float inHp, preHz, preDb, driveMin, driveMax, bias, scoopHz, scoopDb, cabHp, resHz, midHz, midDb, cabLp;
    };

    //                  inHp  preHz  preDb  drive        bias  scoop        cabHp resHz midHz  midDb cabLp
    const Model models[] = {
        { /* Limpio */      80, 1000,  0.0f,  1.0f,   5.0f, 0.00f, 500, -2.0f,  70, 110, 2200, 2.0f, 6000 },
        { /* Crunch */     100,  900,  5.0f,  4.0f,  40.0f, 0.10f, 500, -3.0f,  75, 110, 2200, 3.0f, 5000 },
        { /* Distorsión */ 120,  800,  8.0f, 20.0f, 250.0f, 0.15f, 450, -6.0f,  80, 105, 2400, 3.0f, 4500 },
        { /* Bajo */        30,  600,  2.0f,  1.0f,  12.0f, 0.05f, 500, -2.0f,  40,  80, 1200, 2.0f, 3500 },
    };

    template <typename Fn>
    void each (juce::IIRFilter* f, Fn&& fn)    { for (int c = 0; c < 2; ++c) fn (f[c]); }
}

//==============================================================================
juce::StringArray AmpPlugin::modelNames()
{
    return { "Limpio", "Crunch", juce::String::fromUTF8 ("Distorsión"), "Bajo" };
}

AmpPlugin::AmpPlugin (te::PluginCreationInfo info)  : Plugin (info)
{
    auto attach = [this] (juce::CachedValue<float>& v, te::AutomatableParameter::Ptr& param, const char* id, const juce::String& name,
                          juce::NormalisableRange<float> range, float def, std::function<juce::String (float)> toText)
    {
        v.referTo (state, id, getUndoManager(), def);
        param = addParam (id, name, range, std::move (toText), {});
        param->attachToCurrentValue (v);
    };
    attach (modelValue, model, "model", "Tipo", { 0.0f, 3.0f, 1.0f }, 1.0f,
            [] (float v) { return modelNames()[juce::jlimit (0, 3, juce::roundToInt (v))]; });
    attach (gainValue, gain, "drive", "Gain", { 0.0f, 1.0f }, 0.5f,
            [] (float v) { return juce::String (juce::roundToInt (v * 10.0f)); });
    attach (toneValue, tone, "tone", "Tono", { 0.0f, 1.0f }, 0.5f,
            [] (float v) { return juce::String (juce::roundToInt (v * 10.0f)); });
}

AmpPlugin::~AmpPlugin()
{
    notifyListenersOfDeletion();
    for (auto* p : { model.get(), gain.get(), tone.get() })
        p->detachFromCurrentValue();
}

void AmpPlugin::initialise (const te::PluginInitialisationInfo& info)
{
    sampleRate = info.sampleRate;
    reset();
}

void AmpPlugin::reset()
{
    for (auto* f : { inHp, pre, lowShelf, highShelf, scoop, cabHp, cabRes, cabMid, cabLp1, cabLp2 })
        each (f, [] (juce::IIRFilter& x) { x.reset(); });

    lastModel = -1;
}

void AmpPlugin::updateFilters (int m, float t)
{
    const auto& d = models[m];
    const auto sr = sampleRate;
    const auto db = [] (float v) { return juce::Decibels::decibelsToGain (v); };

    if (m != lastModel)
    {
        each (inHp,   [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makeHighPass (sr, d.inHp, 0.707)); });
        each (pre,    [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, d.preHz, 0.7, db (d.preDb))); });
        each (scoop,  [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, d.scoopHz, 0.8, db (d.scoopDb))); });
        each (cabHp,  [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makeHighPass (sr, d.cabHp, 0.707)); });
        each (cabRes, [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, d.resHz, 1.4, db (3.0f))); });
        each (cabMid, [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, d.midHz, 1.2, db (d.midDb))); });
        each (cabLp1, [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, d.cabLp, 0.707)); });
        each (cabLp2, [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, d.cabLp * 1.2, 0.6)); });
    }

    // Tono: 0 = oscuro (más graves, menos agudos), 1 = brillante.
    const auto tilt = (t - 0.5f) * 2.0f;
    each (lowShelf,  [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makeLowShelf  (sr, 250.0, 0.7, db (-4.0f * tilt))); });
    each (highShelf, [&] (auto& f) { f.setCoefficients (juce::IIRCoefficients::makeHighShelf (sr, 2500.0, 0.7, db (6.0f * tilt))); });

    lastModel = m;
    lastTone = t;
}

void AmpPlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr)
        return;

    SCOPED_REALTIME_CHECK
    const int m = juce::jlimit (0, 3, juce::roundToInt (model->getCurrentValue()));
    const float t = tone->getCurrentValue();

    if (m != lastModel || std::abs (t - lastTone) > 0.005f)
        updateFilters (m, t);

    const auto& d = models[m];
    const float drive = d.driveMin * std::pow (d.driveMax / d.driveMin, gain->getCurrentValue());
    const auto shape = [&] (float x) { return std::tanh (x + d.bias) - std::tanh (d.bias); };
    // A note at -12 dBFS comes out at about -12 dBFS whatever the gain (before the trim).
    // Distortion squashes the dynamics, so it sounds louder at the same peak: trim it back.
    const float trim[] = { 1.0f, 0.7f, 0.45f, 1.0f };
    const float makeup = 0.25f / shape (drive * 0.25f) * trim[m];

    auto& buf = *fc.destBuffer;
    const int n = fc.bufferNumSamples;

    for (int c = 0; c < juce::jmin (maxCh, buf.getNumChannels()); ++c)
    {
        float* x = buf.getWritePointer (c, fc.bufferStartSample);
        inHp[c].processSamples (x, n);
        pre[c].processSamples (x, n);

        for (int i = 0; i < n; ++i)
            x[i] = shape (x[i] * drive) * makeup;

        for (auto* f : { lowShelf, highShelf, scoop, cabHp, cabRes, cabMid, cabLp1, cabLp2 })
            f[c].processSamples (x, n);
    }
}

//==============================================================================
juce::File NamPlugin::profilesFolder()
{
    return juce::File (juce::String::fromUTF8 (ROOM99_PROFILES_DIR));
}

juce::Array<juce::File> NamPlugin::profileFiles()
{
    auto files = profilesFolder().findChildFiles (juce::File::findFiles, false, "*.nam");
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
               { return a.getFileName().compareNatural (b.getFileName()) < 0; });
    return files;
}

NamPlugin::NamPlugin (te::PluginCreationInfo info)  : Plugin (info)
{
    auto attach = [this] (juce::CachedValue<float>& v, te::AutomatableParameter::Ptr& param, const char* id, const juce::String& name,
                          juce::NormalisableRange<float> range, float def, std::function<juce::String (float)> toText)
    {
        v.referTo (state, id, getUndoManager(), def);
        param = addParam (id, name, range, std::move (toText), {});
        param->attachToCurrentValue (v);
    };
    const auto db = [] (float v)
    {
        auto t = juce::String (v, 1);
        return (v > 0.05f ? "+" + t : t.replace ("-", juce::String::fromUTF8 ("\xe2\x88\x92"))) + " dB";
    };
    attach (inputValue,  input,  "input",  "Entrada", { -12.0f, 12.0f }, 0.0f, db);
    attach (outputValue, output, "output", "Salida",  { -24.0f, 12.0f }, 0.0f, db);
    attach (cabValue,    cab,    "cab",    "Gabinete", { 0.0f, 1.0f, 1.0f }, 0.0f,
            [] (float v) { return juce::String::fromUTF8 (v > 0.5f ? "S\xc3\xad" : "No"); });
    profileValue.referTo (state, "profile", getUndoManager(), {});
}

NamPlugin::~NamPlugin()
{
    notifyListenersOfDeletion();
    for (auto* p : { input.get(), output.get(), cab.get() })
        p->detachFromCurrentValue();
}

void NamPlugin::initialise (const te::PluginInitialisationInfo& info)
{
    const auto sr = info.sampleRate;
    const auto d = models[0];   // the clean amp's cabinet: a speaker for profiles recorded without one

    cabHp.setCoefficients  (juce::IIRCoefficients::makeHighPass (sr, d.cabHp, 0.707));
    cabRes.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, d.resHz, 1.4, juce::Decibels::decibelsToGain (3.0f)));
    cabMid.setCoefficients (juce::IIRCoefficients::makePeakFilter (sr, d.midHz, 1.2, juce::Decibels::decibelsToGain (d.midDb)));
    cabLp1.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, d.cabLp, 0.707));
    cabLp2.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, d.cabLp * 1.2, 0.6));
    reset();

    if (sr != loadedRate || info.blockSizeSamples > loadedBlock)
        reload();
}

void NamPlugin::reset()
{
    for (auto* f : { &cabHp, &cabRes, &cabMid, &cabLp1, &cabLp2 })
        f->reset();
}

void NamPlugin::valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& id)
{
    Plugin::valueTreePropertyChanged (v, id);

    if (v == state && id.toString() == "profile" && profileValue.get() != loadedName)
        juce::MessageManager::callAsync ([self = Plugin::Ptr (this)]
                                         { static_cast<NamPlugin*> (self.get())->reload(); });
}

void NamPlugin::reload()
{
    auto name = profileValue.get();

    if (name.isEmpty())   // a new pedal starts on the first profile in the folder
        if (auto files = profileFiles(); ! files.isEmpty())
        {
            name = files[0].getFileName();
            loadedName = name;
            state.setProperty ("profile", name, nullptr);
        }

    const auto rate = sampleRate;
    const auto block = juce::jmax (512, blockSizeSamples);
    std::unique_ptr<room99::nam::Profile> next;
    juce::String text;

    if (name.isEmpty())
    {
        text = juce::String::fromUTF8 ("Elige un perfil");
    }
    else
    {
        const auto file = profilesFolder().getChildFile (name);
        std::string error;

        if (! file.existsAsFile())
            text = "No encuentro " + file.getFileNameWithoutExtension();
        else if ((next = room99::nam::Profile::load (file.getFullPathName().toWideCharPointer(), rate, block, error)) == nullptr)
            text = juce::String::fromUTF8 (error.c_str());
        else
            text = file.getFileNameWithoutExtension();
    }

    {
        const juce::SpinLock::ScopedLockType sl (lock);
        std::swap (profile, next);
    }

    statusText = text;
    loadedName = name;
    loadedRate = rate;
    loadedBlock = block;
    changed();
}   // the old profile is freed here, outside the lock

void NamPlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr)
        return;

    auto& buf = *fc.destBuffer;
    const int n = fc.bufferNumSamples, numCh = juce::jmin (2, buf.getNumChannels());

    if (numCh == 0)
        return;

    const juce::SpinLock::ScopedTryLockType sl (lock);

    if (! sl.isLocked() || profile == nullptr)
        return;   // no profile (or one is being swapped in): the guitar passes through clean

    float* x = buf.getWritePointer (0, fc.bufferStartSample);

    if (numCh > 1)
        juce::FloatVectorOperations::add (x, buf.getReadPointer (1, fc.bufferStartSample), n);

    juce::FloatVectorOperations::multiply (x, juce::Decibels::decibelsToGain (input->getCurrentValue()) * (numCh > 1 ? 0.5f : 1.0f), n);
    profile->process (x, n);

    if (cab->getCurrentValue() > 0.5f)
        for (auto* f : { &cabHp, &cabRes, &cabMid, &cabLp1, &cabLp2 })
            f->processSamples (x, n);

    juce::FloatVectorOperations::multiply (x, profile->normalisingGain() * juce::Decibels::decibelsToGain (output->getCurrentValue()), n);

    if (numCh > 1)
        buf.copyFrom (1, fc.bufferStartSample, x, n);
}

//==============================================================================
GatePlugin::GatePlugin (te::PluginCreationInfo info)  : Plugin (info)
{
    auto attach = [this] (juce::CachedValue<float>& v, te::AutomatableParameter::Ptr& param, const char* id, const juce::String& name,
                          juce::NormalisableRange<float> range, float def, std::function<juce::String (float)> toText)
    {
        v.referTo (state, id, getUndoManager(), def);
        param = addParam (id, name, range, std::move (toText), {});
        param->attachToCurrentValue (v);
    };
    attach (thresholdValue, threshold, "threshold", "Umbral", { -80.0f, -20.0f }, -55.0f,
            [] (float v) { return juce::String (juce::roundToInt (v)).replace ("-", juce::String::fromUTF8 ("\xe2\x88\x92")) + " dB"; });
    attach (releaseValue, release, "release", "Cierre", { 20.0f, 500.0f }, 120.0f,
            [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; });
}

GatePlugin::~GatePlugin()
{
    notifyListenersOfDeletion();
    for (auto* p : { threshold.get(), release.get() })
        p->detachFromCurrentValue();
}

void GatePlugin::initialise (const te::PluginInitialisationInfo& info)
{
    sampleRate = info.sampleRate;
    reset();
}

void GatePlugin::reset()
{
    env = 0.0f; gainNow = 0.0f; holdLeft = 0; open = false;
}

void GatePlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr)
        return;

    SCOPED_REALTIME_CHECK
    auto& buf = *fc.destBuffer;
    const int n = fc.bufferNumSamples, numCh = buf.getNumChannels();
    const float openAt  = juce::Decibels::decibelsToGain (threshold->getCurrentValue());
    const float closeAt = openAt * 0.5f;                                   // 6 dB lower: no chattering
    const float envRel  = std::exp (-1.0f / (0.010f * (float) sampleRate));
    const float attack  = 1.0f - std::exp (-1.0f / (0.0005f * (float) sampleRate));
    const float fall    = 1.0f - std::exp (-1.0f / (release->getCurrentValue() * 0.001f * (float) sampleRate));
    const int hold = (int) (0.040 * sampleRate);

    for (int i = 0; i < n; ++i)
    {
        float peak = 0.0f;
        for (int c = 0; c < numCh; ++c)
            peak = std::max (peak, std::abs (buf.getSample (c, fc.bufferStartSample + i)));

        env = peak > env ? peak : env * envRel;

        if (env > openAt)              { open = true; holdLeft = hold; }
        else if (env < closeAt)        { if (holdLeft > 0) --holdLeft; else open = false; }

        gainNow += ((open ? 1.0f : 0.0f) - gainNow) * (open ? attack : fall);

        for (int c = 0; c < numCh; ++c)
            buf.getWritePointer (c, fc.bufferStartSample)[i] *= gainNow;
    }
}
}
