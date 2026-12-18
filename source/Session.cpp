#include "Session.h"
#include "Pedals.h"
#include "Export.h"
#include "BuildPaths.h"

namespace
{
    const juce::Identifier kindProperty ("room99Kind");
    const juce::String kindOriginal ("original"), kindMine ("mine");

    using Props = std::initializer_list<std::pair<const char*, juce::var>>;

    juce::var makeObject (Props props)
    {
        auto* o = new juce::DynamicObject();

        for (auto& [key, value] : props)
            o->setProperty (key, value);

        return juce::var (o);
    }

    /** Non-ASCII literals (accents) must go through fromUTF8, or JUCE asserts. */
    juce::String text (const char* utf8)
    {
        return juce::String::fromUTF8 (utf8);
    }

    juce::var arg (const juce::var& v, const juce::var& fallback = {})
    {
        return v.isVoid() || v.isUndefined() ? fallback : v;
    }

    /** Engine settings (audio device, plugin list) live in room99/.datos/ajustes, not in AppData. */
    struct Room99Storage  : public te::PropertyStorage
    {
        Room99Storage() : te::PropertyStorage ("Room 99") {}

        juce::File getAppPrefsFolder() override
        {
            auto f = juce::File (ROOM99_DATA_DIR).getChildFile ("ajustes");
            f.createDirectory();
            return f;
        }
    };

    struct Room99Behaviour  : public te::EngineBehaviour
    {
        // Scan VST3s in a child process (see Main.cpp) and give up on any plugin that
        // hangs, e.g. one waiting on a licence dialog.
        bool canScanPluginsOutOfProcess() override  { return true; }

        std::optional<std::chrono::milliseconds> getPluginScanTimeout() override
        {
            return std::chrono::milliseconds (30000);
        }

        /** Recordings go next to the session file, in a "grabaciones" folder. */
        juce::File getDefaultFolderForAudioRecordings (te::Edit& e) override
        {
            if (e.editFileRetriever)
                if (auto f = e.editFileRetriever(); f != juce::File())
                    return f.getParentDirectory().getChildFile ("grabaciones");

            return {};
        }
    };
}

//==============================================================================
Session::Session (Emitter e)
    : emit (std::move (e)),
      engine (std::make_unique<Room99Storage>(), room99::pedals::makeUIBehaviour(), std::make_unique<Room99Behaviour>())
{
    {
        auto& adm = engine.getDeviceManager().deviceManager;
        auto* d = adm.getCurrentAudioDevice();
        juce::Logger::writeToLog ("Audio: tipo=" + adm.getCurrentAudioDeviceType()
                                  + " dispositivo=" + (d != nullptr ? d->getName() : juce::String ("ninguno"))
                                  + " entradas=" + juce::String (engine.getDeviceManager().getNumWaveInDevices()));
    }

    engine.getDeviceManager().addChangeListener (this);

    openSession (juce::File (ROOM99_SESSIONS_DIR).getChildFile ("Mi primer cover"));

    startTimerHz (30);
}

Session::~Session()
{
    stopTimer();
    engine.getDeviceManager().removeChangeListener (this);

    if (auto* m = meteredInput.get())   m->removeClient (inputMeterClient);
    if (auto* m = meteredOutput.get())  m->removeClient (outputMeterClient);

    peakPool.removeAllJobs (true, 2000);

    if (edit != nullptr)
    {
        edit->getTransport().removeChangeListener (this);
        edit->getTransport().stop (false, true);
        save();
        edit = nullptr;
    }
}

//==============================================================================
void Session::openSession (const juce::File& folder)
{
    sessionFolder = folder;
    sessionFolder.getChildFile ("grabaciones").createDirectory();
    sessionFolder.getChildFile ("originales").createDirectory();

    auto editFile = sessionFolder.getChildFile ("sesion.tracktionedit");

    if (editFile.existsAsFile())
        edit = te::loadEditFromFile (engine, editFile);
    else
        edit = te::createEmptyEdit (engine, editFile);

    edit->playInStopEnabled = true;
    edit->getTransport().addChangeListener (this);

    if (! editFile.existsAsFile())
        createDefaultTracks();

    splitInputsToMono();
    prepareInputs();
    save();
}

void Session::createDefaultTracks()
{
    edit->ensureNumberOfAudioTracks (2);
    auto tracks = te::getAudioTracks (*edit);

    const char* names[] = { "Mi voz", "Mi guitarra" };

    for (int i = 0; i < tracks.size(); ++i)
    {
        tracks[i]->setName (i < 2 ? names[i] : "Pista");
        tracks[i]->state.setProperty (kindProperty, kindMine, nullptr);
    }
}

/** A USB mixer shows up as one stereo input; split it so each channel (mic, guitar, piano)
    can be recorded on its own as a mono track. */
void Session::splitInputsToMono()
{
    auto& dm = engine.getDeviceManager();
    juce::Array<te::WaveInputDevice*> stereo;

    for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
        if (auto w = dm.getWaveInDevice (i))
            if (w->getDeviceType() == te::InputDevice::waveDevice && w->getChannels().getNumChannels() == 2)
                stereo.add (w);

    JUCE_BEGIN_IGNORE_DEPRECATION_WARNINGS
    for (auto w : stereo)
        w->setStereoPair (false);
    JUCE_END_IGNORE_DEPRECATION_WARNINGS
}

void Session::prepareInputs()
{
    auto& dm = engine.getDeviceManager();
    juce::StringArray names;

    for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
    {
        if (auto w = dm.getWaveInDevice (i); w != nullptr && w->getDeviceType() == te::InputDevice::waveDevice)
        {
            w->setEnabled (true);
            w->setMonitorMode (singMode ? te::InputDevice::MonitorMode::automatic
                                        : te::InputDevice::MonitorMode::off);
            names.add (w->getName());
        }
    }

    if (! names.contains (currentInput))
        currentInput = names.isEmpty() ? juce::String() : names[0];

    edit->getTransport().ensureContextAllocated();

    // Keep the armed track (if any) listening to the current input.
    for (auto t : te::getAudioTracks (*edit))
        if (isArmed (*t))
            return armTrack (t);
}

//==============================================================================
te::AudioTrack* Session::findTrack (const juce::String& trackId) const
{
    if (edit == nullptr || trackId.isEmpty())
        return nullptr;

    return te::findAudioTrackForID (*edit, te::EditItemID::fromString (trackId));
}

te::InputDeviceInstance* Session::findInputInstance (const juce::String& name) const
{
    for (auto inst : edit->getAllInputDevices())
        if (inst->getInputDevice().getDeviceType() == te::InputDevice::waveDevice
             && inst->getInputDevice().getName() == name)
            return inst;

    return nullptr;
}

bool Session::isArmed (te::AudioTrack& t) const
{
    for (auto inst : edit->getAllInputDevices())
        if (te::isOnTargetTrack (*inst, t, 0))
            if (inst->isRecordingEnabled (t.itemID))
                return true;

    return false;
}

/** Recording is one source at a time: arming a track disarms the rest and
    routes the current input to it. nullptr just disarms everything. */
void Session::armTrack (te::AudioTrack* target)
{
    edit->getTransport().ensureContextAllocated();

    for (auto inst : edit->getAllInputDevices())
        for (auto id : inst->getTargets())
            inst->setRecordingEnabled (id, false);

    if (target == nullptr)
        return;

    auto inst = findInputInstance (currentInput);

    if (inst == nullptr)
    {
        toast (text ("No hay ninguna entrada de audio. Revisa la configuración de audio."), true);
        return;
    }

    auto result = inst->setTarget (target->itemID, true, &edit->getUndoManager(), 0);

    if (! result)
    {
        toast ("No se pudo armar la pista: " + result.error(), true);
        return;
    }

    inst->setRecordingEnabled (target->itemID, true);
    edit->restartPlayback();
}

//==============================================================================
juce::var Session::getTransport()
{
    auto& tc = edit->getTransport();
    auto loop = tc.getLoopRange();

    return makeObject ({ { "playing",   tc.isPlaying() },
                         { "recording", tc.isRecording() },
                         { "position",  tc.getPosition().inSeconds() },
                         { "looping",   (bool) tc.looping.get() },
                         { "loopStart", loop.getStart().inSeconds() },
                         { "loopEnd",   loop.getEnd().inSeconds() } });
}

juce::var Session::trackToVar (te::AudioTrack& t) const
{
    juce::Array<juce::var> clips;

    for (auto c : t.getClips())
    {
        auto pos = c->getPosition();
        clips.add (makeObject ({ { "id",     c->itemID.toString() },
                                 { "name",   c->getName() },
                                 { "start",  pos.getStart().inSeconds() },
                                 { "length", pos.getLength().inSeconds() },
                                 { "offset", pos.getOffset().inSeconds() } }));
    }

    auto vp = t.getVolumePlugin();

    return makeObject ({ { "id",     t.itemID.toString() },
                         { "name",   t.getName() },
                         { "kind",   t.state.getProperty (kindProperty, kindMine).toString() },
                         { "volume", vp != nullptr ? (double) vp->getVolumeDb() : 0.0 },
                         { "pan",    vp != nullptr ? (double) vp->getPan() : 0.0 },
                         { "mute",   t.isMuted (false) },
                         { "solo",   t.isSolo (false) },
                         { "armed",  isArmed (t) },
                         { "clips",  clips } });
}

juce::var Session::deviceToVar() const
{
    auto& adm = engine.getDeviceManager().deviceManager;

    if (auto* d = adm.getCurrentAudioDevice())
    {
        auto sr = d->getCurrentSampleRate();
        auto latency = sr > 0 ? 1000.0 * (d->getInputLatencyInSamples() + d->getOutputLatencyInSamples()) / sr : 0.0;

        return makeObject ({ { "name",       d->getName() },
                             { "type",       d->getTypeName() },
                             { "sampleRate", sr },
                             { "bufferSize", d->getCurrentBufferSizeSamples() },
                             { "latencyMs",  std::round (latency * 10.0) / 10.0 } });
    }

    return makeObject ({ { "name", "" }, { "type", "" }, { "sampleRate", 0 }, { "bufferSize", 0 }, { "latencyMs", 0 } });
}

juce::Array<juce::var> Session::inputNames() const
{
    juce::Array<juce::var> names;
    auto& dm = engine.getDeviceManager();

    for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
        if (auto w = dm.getWaveInDevice (i); w != nullptr && w->getDeviceType() == te::InputDevice::waveDevice)
            names.add (w->getName());

    return names;
}

juce::var Session::getState()
{
    juce::Array<juce::var> tracks;

    for (auto t : te::getAudioTracks (*edit))
        tracks.add (trackToVar (*t));

    return makeObject ({ { "session",      makeObject ({ { "name", sessionFolder.getFileName() },
                                                         { "folder", sessionFolder.getFullPathName() } }) },
                         { "length",       std::max (60.0, std::ceil (edit->getLength().inSeconds()) + 5.0) },
                         { "transport",    getTransport() },
                         { "tracks",       tracks },
                         { "inputs",       inputNames() },
                         { "currentInput", currentInput },
                         { "singMode",     singMode },
                         { "device",       deviceToVar() } });
}

//==============================================================================
juce::var Session::transport (const juce::String& action, const juce::var& a, const juce::var& b, const juce::var& c)
{
    auto& tc = edit->getTransport();

    // While exporting, the playback graph belongs to the renderer.
    if (edit->isRendering())
        return getTransport();

    if (action == "toggle")
    {
        if (tc.isPlaying())  tc.stop (false, false);
        else                 tc.play (false);
    }
    else if (action == "play")
    {
        if (! tc.isPlaying())
            tc.play (false);
    }
    else if (action == "stop")
    {
        tc.stop (false, false);
    }
    else if (action == "record")
    {
        if (tc.isRecording())
        {
            tc.stop (false, false);
        }
        else
        {
            bool anyArmed = false;

            for (auto t : te::getAudioTracks (*edit))
                anyArmed = anyArmed || isArmed (*t);

            if (anyArmed)
                tc.record (false);
            else
                toast (text ("Arma una pista con el botón rojo antes de grabar."));
        }
    }
    else if (action == "start")
    {
        auto loop = tc.getLoopRange();
        tc.setPosition (tc.looping.get() && ! loop.isEmpty() ? loop.getStart() : te::TimePosition());
    }
    else if (action == "seek")
    {
        tc.setPosition (te::TimePosition::fromSeconds (std::max (0.0, (double) arg (a, 0.0))));
    }
    else if (action == "loop")
    {
        if (! b.isVoid() && ! c.isVoid())
        {
            auto start = std::max (0.0, (double) b);
            auto end   = std::max (start + 0.25, (double) c);
            tc.setLoopRange ({ te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) });
        }

        tc.looping = (bool) arg (a, ! tc.looping.get());
    }

    return getTransport();
}

juce::var Session::setTrack (const juce::String& trackId, const juce::String& prop, const juce::var& value)
{
    auto t = findTrack (trackId);

    if (t == nullptr)
        return {};

    if (prop == "volume")
    {
        if (auto vp = t->getVolumePlugin())
            vp->setVolumeDb (juce::jlimit (-60.0f, 6.0f, (float) (double) value));
    }
    else if (prop == "pan")
    {
        if (auto vp = t->getVolumePlugin())
            vp->setPan (juce::jlimit (-1.0f, 1.0f, (float) (double) value));
    }
    else if (prop == "mute")
    {
        t->setMute ((bool) value);
    }
    else if (prop == "solo")
    {
        t->setSolo ((bool) value);
    }
    else if (prop == "arm")
    {
        // Arming one track disarms the others, so the UI gets the whole state.
        armTrack ((bool) value ? t : nullptr);
        ticksUntilStateEmit = 0;
    }
    else if (prop == "name")
    {
        if (auto name = value.toString().trim(); name.isNotEmpty())
            t->setName (name);
    }

    markChanged();
    return trackToVar (*t);
}

juce::var Session::addTrack (const juce::String& name)
{
    auto all = te::getAudioTracks (*edit);
    auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, all.getLast()), nullptr);

    if (t != nullptr)
    {
        t->setName (name.isNotEmpty() ? name : juce::String ("Pista nueva"));
        t->state.setProperty (kindProperty, kindMine, nullptr);
    }

    markChanged();
    return getState();
}

juce::var Session::removeTrack (const juce::String& trackId)
{
    if (auto t = findTrack (trackId))
    {
        if (edit->getTransport().isRecording() && isArmed (*t))
        {
            toast ("No se puede borrar la pista mientras graba.", true);
        }
        else
        {
            edit->deleteTrack (t);
            markChanged();
        }
    }

    return getState();
}

juce::var Session::setInput (const juce::String& inputName)
{
    if (inputNames().contains (inputName))
    {
        currentInput = inputName;

        for (auto t : te::getAudioTracks (*edit))
        {
            if (isArmed (*t))
            {
                armTrack (t);
                break;
            }
        }
    }

    return getState();
}

/** "Modo cantar": hear yourself through the track's pedals (software monitoring)
    while the track is armed. Off = silent, for monitoring through the mixer. */
juce::var Session::setSingMode (bool on)
{
    singMode = on;
    prepareInputs();
    return getState();
}

//==============================================================================
void Session::importOriginals (std::function<void (juce::var)> done)
{
    chooser = std::make_unique<juce::FileChooser> (text ("Elige las pistas de la canción original"),
                                                   juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                   engine.getAudioFileFormatManager().readFormatManager.getWildcardForAllFormats());

    auto flags = juce::FileBrowserComponent::openMode
               | juce::FileBrowserComponent::canSelectFiles
               | juce::FileBrowserComponent::canSelectMultipleItems;

    chooser->launchAsync (flags, [this, done] (const juce::FileChooser& fc)
    {
        for (auto& f : fc.getResults())
            addOriginal (f);

        save();
        done (getState());
    });
}

void Session::addOriginal (const juce::File& source)
{
    // Copy into the session so it keeps working if the original files move.
    auto dest = sessionFolder.getChildFile ("originales")
                             .getNonexistentChildFile (source.getFileNameWithoutExtension(), source.getFileExtension(), false);

    if (! source.copyFileTo (dest))
        dest = source;

    te::AudioFile audioFile (engine, dest);

    if (! audioFile.isValid())
    {
        toast ("No pude abrir " + source.getFileName(), true);
        return;
    }

    auto all = te::getAudioTracks (*edit);
    auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, all.getLast()), nullptr);

    if (t == nullptr)
        return;

    t->setName (source.getFileNameWithoutExtension());
    t->state.setProperty (kindProperty, kindOriginal, nullptr);
    t->insertWaveClip (t->getName(), dest,
                       { { {}, te::TimeDuration::fromSeconds (audioFile.getLength()) }, {} },
                       false);
}

void Session::getPeaks (const juce::String& clipId, int numPoints, std::function<void (juce::var)> done)
{
    auto clip = dynamic_cast<te::WaveAudioClip*> (te::findClipForID (*edit, te::EditItemID::fromString (clipId)));

    if (clip == nullptr)
    {
        done (juce::Array<juce::var>());
        return;
    }

    auto file   = clip->getOriginalFile();
    auto pos    = clip->getPosition();
    auto offset = pos.getOffset().inSeconds();
    auto length = pos.getLength().inSeconds();
    auto points = juce::jlimit (8, 6000, numPoints);
    auto& formats = engine.getAudioFileFormatManager().readFormatManager;

    peakPool.addJob ([file, offset, length, points, &formats, done]
    {
        juce::Array<juce::var> peaks;
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

        if (reader != nullptr && reader->sampleRate > 0)
        {
            auto start = (juce::int64) (offset * reader->sampleRate);
            auto total = std::min ((juce::int64) (length * reader->sampleRate), reader->lengthInSamples - start);
            auto perPoint = std::max ((juce::int64) 1, total / points);
            auto numChannels = juce::jmin (2, (int) reader->numChannels);

            for (int i = 0; i < points; ++i)
            {
                juce::Range<float> ranges[2];
                reader->readMaxLevels (start + i * perPoint, perPoint, ranges, numChannels);

                float peak = 0.0f;

                for (int ch = 0; ch < numChannels; ++ch)
                    peak = juce::jmax (peak, ranges[ch].getEnd(), -ranges[ch].getStart());

                peaks.add (juce::jlimit (0.0f, 1.0f, peak));
            }
        }

        done (peaks);
    });
}

void Session::showAudioSettings()
{
    juce::DialogWindow::LaunchOptions o;
    o.dialogTitle = text ("Configuración de audio");
    o.dialogBackgroundColour = juce::Colour (0xff261b15);
    o.content.setOwned (new juce::AudioDeviceSelectorComponent (engine.getDeviceManager().deviceManager,
                                                                1, 16, 2, 2, false, false, false, false));
    o.content->setSize (480, 420);
    o.resizable = false;
    o.launchAsync();
}

void Session::exportWav (std::function<void (juce::var)> done)
{
    auto& tc = edit->getTransport();

    if (tc.isRecording())
    {
        done (makeObject ({ { "error", "Termina de grabar antes de exportar." } }));
        return;
    }

    tc.stop (false, false);
    save();

    // The export renders on another thread that uses the Edit, so quitting waits for it (see isExporting).
    exporting = true;

    room99::exporter::exportWav (*edit, sessionFolder.getFileName(),
                                 [this] (double progress)
                                 {
                                     auto* o = new juce::DynamicObject();
                                     o->setProperty ("progress", progress);
                                     emit ("exportProgress", juce::var (o));
                                 },
                                 [this, done = std::move (done)] (juce::var result)
                                 {
                                     exporting = false;
                                     done (result);
                                 });
}

//==============================================================================
void Session::toast (const juce::String& message, bool isError)
{
    emit ("toast", makeObject ({ { "message", message }, { "kind", isError ? "error" : "info" } }));
}

void Session::save()
{
    if (edit != nullptr)
        te::EditFileOperations (*edit).save (false, true, false);
}

void Session::markChanged()
{
    ticksUntilSave = 60; // save about 2 s after the last change
}

void Session::updateMeterClients()
{
    te::LevelMeasurer* input = nullptr;

    if (auto inst = findInputInstance (currentInput))
        input = &inst->getInputDevice().levelMeasurer;

    if (input != meteredInput.get())
    {
        if (auto* old = meteredInput.get())
            old->removeClient (inputMeterClient);

        meteredInput = input;

        if (input != nullptr)
            input->addClient (inputMeterClient);
    }

    te::LevelMeasurer* output = nullptr;

    if (auto ctx = edit->getTransport().getCurrentPlaybackContext())
        output = &ctx->masterLevels;

    if (output != meteredOutput.get())
    {
        if (auto* old = meteredOutput.get())
            old->removeClient (outputMeterClient);

        meteredOutput = output;

        if (output != nullptr)
            output->addClient (outputMeterClient);
    }
}

void Session::timerCallback()
{
    updateMeterClients();

    float inputDb = -100.0f;

    for (int ch = 0; ch < inputMeterClient.getNumChannelsUsed(); ++ch)
        inputDb = std::max (inputDb, inputMeterClient.getAndClearAudioLevel (ch).dB);

    auto outL = outputMeterClient.getAndClearAudioLevel (0).dB;
    auto outR = outputMeterClient.getNumChannelsUsed() > 1 ? outputMeterClient.getAndClearAudioLevel (1).dB : outL;

    auto tick = getTransport();

    if (auto* o = tick.getDynamicObject())
    {
        o->setProperty ("inputDb", inputDb);
        o->setProperty ("outL", outL);
        o->setProperty ("outR", outR);
    }

    emit ("tick", tick);

    if (ticksUntilStateEmit >= 0 && ticksUntilStateEmit-- == 0)
        emit ("state", getState());

    if (ticksUntilSave >= 0 && ticksUntilSave-- == 0 && ! edit->getTransport().isRecording())
        save();
}

void Session::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == &engine.getDeviceManager())
    {
        splitInputsToMono();
        prepareInputs();
        ticksUntilStateEmit = 3;
    }
    else if (edit != nullptr && source == &edit->getTransport())
    {
        const bool recording = edit->getTransport().isRecording();

        if (wasRecording && ! recording)
        {
            // The new clips are added as the recording stops; give them a moment.
            ticksUntilStateEmit = 10;
            ticksUntilSave = 15;
        }

        wasRecording = recording;
    }
}
