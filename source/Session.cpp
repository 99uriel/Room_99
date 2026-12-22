#include "Session.h"
#include "Pedals.h"
#include "Export.h"
#include "master/Master.h"
#include "voice/Cleaner.h"
#include "voice/PitchFix.h"
#include "Fx.h"
#include "drums/Drums.h"
#include "drums/SongAnalysis.h"
#include "drums/Separate.h"
#include "BuildPaths.h"
#include "Decode.h"
#include "Comp.h"

namespace
{
    const juce::Identifier kindProperty ("room99Kind");
    const juce::String kindOriginal ("original"), kindMine ("mine"), kindDrums ("drums");
    const juce::Identifier stemProperty ("room99Stem"), maquetaProperty ("room99Maqueta"), songProperty ("room99Song");
    using room99::comp::trimmedProperty;

    te::MidiClip* drumClipOf (te::AudioTrack& t)
    {
        for (auto c : t.getClips())
            if (auto m = dynamic_cast<te::MidiClip*> (c))
                return m;
        return nullptr;
    }

    room99::drums::DrumPlugin* drumPluginOf (te::AudioTrack& t)
    {
        for (auto p : t.pluginList)
            if (auto d = dynamic_cast<room99::drums::DrumPlugin*> (p))
                return d;
        return nullptr;
    }

    bool hasDrums (te::Edit& e)
    {
        for (auto t : te::getAudioTracks (e))
            if (drumPluginOf (*t) != nullptr)
                return true;
        return false;
    }
    constexpr int maxBackups = 20;

    /** How long the recording behind a clip is. If its file is missing, only what is already in the song. */
    double recordedLength (te::Clip& clip)
    {
        auto audio = dynamic_cast<te::AudioClipBase*> (&clip);
        return audio != nullptr && audio->getSourceLength() > te::TimeDuration()
                 ? audio->getMaximumLength().inSeconds()
                 : (clip.getPosition().getOffset() + clip.getPosition().getLength()).inSeconds();
    }

    /** Tracktion's audio cache closes a project's files about 2 s after the project closes;
        until then Windows won't move its folder. Keeps trying for up to 5 s. */
    bool retryFileOp (const std::function<bool()>& op)
    {
        for (int i = 0; i < 25; ++i)
        {
            if (op())
                return true;

            juce::Thread::sleep (200);
        }

        return false;
    }

    juce::Array<juce::File> backupsOf (const juce::File& folder)
    {
        auto files = folder.getChildFile ("respaldos").findChildFiles (juce::File::findFiles, false, "*.tracktionedit");
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
                   { return a.getLastModificationTime() > b.getLastModificationTime(); });
        return files;
    }

    /** Copies the project's session file into respaldos/, unless the newest copy is the same. Keeps the last 20. */
    void backupFolder (const juce::File& folder)
    {
        auto src = folder.getChildFile ("sesion.tracktionedit");
        if (! src.existsAsFile())
            return;

        auto files = backupsOf (folder);
        if (! files.isEmpty() && files.getFirst().hasIdenticalContentTo (src))
            return;

        auto dir = folder.getChildFile ("respaldos");
        dir.createDirectory();
        auto dest = dir.getNonexistentChildFile ("sesion " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M%S"), ".tracktionedit", false);

        if (src.copyFileTo (dest))
        {
            dest.setLastModificationTime (juce::Time::getCurrentTime());
            files.insert (0, dest);
        }

        for (int i = maxBackups; i < files.size(); ++i)
            files.getReference (i).deleteFile();
    }

    /** Event and tick property names, made once: building an Identifier looks it up in a global pool. */
    namespace ids
    {
        const juce::Identifier tick ("tick"), state ("state"), toast ("toast"), exportProgress ("exportProgress"),
                               playing ("playing"), recording ("recording"), position ("position"),
                               looping ("looping"), loopStart ("loopStart"), loopEnd ("loopEnd"),
                               inputDb ("inputDb"), outL ("outL"), outR ("outR");
    }

    constexpr auto sharedWasapiType     = "Windows Audio";
    constexpr auto lowLatencyWasapiType = "Windows Audio (Low Latency Mode)";
    constexpr auto lowLatencyProbeKey   = "room99LowLatencyProbe";
    constexpr auto lastProjectKey       = "room99LastProject";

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

    /** The name the UI shows for an input. Windows names channels "Input channel 1" and Tracktion
        joins pairs as "Input channel 1 + 2"; those become "Entrada 1" / "Entradas 1 + 2". Other
        names (an ASIO driver's "Mic 1", say) are already the device's own words and stay as they are.
        It's a pure function of the device name, so the mapping is stable. */
    juce::String inputDisplayName (const juce::String& deviceName)
    {
        for (auto prefix : { "Input channels ", "Input channel ", "Input " })
        {
            if (! deviceName.startsWith (prefix))
                continue;

            auto rest = deviceName.substring ((int) std::strlen (prefix)).trim();

            if (rest.isEmpty() || ! rest.containsOnly ("0123456789 +to"))
                break;

            const bool several = rest.containsChar ('+') || rest.contains (" to ");
            return (several ? "Entradas " : "Entrada ") + rest.replace (" to ", " a ");
        }

        return deviceName;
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

        static juce::File recordingsFolder (te::Edit& e)
        {
            if (e.editFileRetriever)
                if (auto f = e.editFileRetriever(); f != juce::File())
                    return f.getParentDirectory().getChildFile ("grabaciones");

            return {};
        }

        juce::File getDefaultFolderForAudioRecordings (te::Edit& e) override
        {
            return recordingsFolder (e);
        }

        /** Takes go in the session's "grabaciones" folder as "<track> - toma <n>.wav". Without this,
            Tracktion puts them next to the session file: an Edit with a file ignores the folder above. */
        juce::File getFileForNewAudioRecording (te::Track& track, const juce::String& extension) override
        {
            auto folder = recordingsFolder (track.edit);

            if (folder == juce::File() || ! folder.createDirectory())
                return {};

            auto base = juce::File::createLegalFileName (track.getName().trim());

            if (base.isEmpty())
                base = "Pista";

            for (int take = 1;; ++take)
                if (auto f = folder.getChildFile (base + " - toma " + juce::String (take) + extension); ! f.exists())
                    return f;
        }
    };
}

//==============================================================================
Session::Session (Emitter e)
    : emit (std::move (e)),
      engine (std::make_unique<Room99Storage>(), room99::pedals::makeUIBehaviour(), std::make_unique<Room99Behaviour>())
{
    room99::master::registerPlugin (engine);
    room99::fx::registerPlugins (engine);
    room99::drums::registerPlugin (engine);

    auto& dm = engine.getDeviceManager();

    preferLowLatencyDevice();

    // Tracktion builds its inputs asynchronously once the device is open. Build them now, so
    // the session opens with its inputs (and its armed track) already in place.
    dm.deviceManager.dispatchPendingMessages();
    dm.dispatchPendingUpdates();

    logAudioDevice();
    lastDeviceSignature = deviceSignature();

    if (auto* type = dm.deviceManager.getCurrentDeviceTypeObject())
        lastDeviceList = type->getDeviceNames (false).joinIntoString ("|") + "#" + type->getDeviceNames (true).joinIntoString ("|");

    dm.addChangeListener (this);
    dm.deviceManager.addChangeListener (this);

    {
        const juce::File root (ROOM99_SESSIONS_DIR);
        auto last = root.getChildFile (engine.getPropertyStorage().getPropertiesFile().getValue (lastProjectKey, "Mi primer cover"));
        openSession (last.isDirectory() && last.getParentDirectory() == root ? last : root.getChildFile ("Mi primer cover"));
    }

    startTimerHz (30);
}

Session::~Session()
{
    shutdown();

    engine.getDeviceManager().removeChangeListener (this);
    engine.getDeviceManager().deviceManager.removeChangeListener (this);

    if (auto* m = meteredInput.get())   m->removeClient (inputMeterClient);
    if (auto* m = meteredOutput.get())  m->removeClient (outputMeterClient);

    closeSession();
}

void Session::closeSession()
{
    if (edit == nullptr)
        return;

    peakPool.removeAllJobs (true, 4000);
    edit->getTransport().removeListener (this);
    edit->getTransport().stop (false, true);
    save();
    takePreview.reset();
    edit = nullptr;
    armedTrackId = {};
}

bool Session::canSwitchProject()
{
    if (isRecording())
    {
        toast (text ("Termina de grabar antes de cambiar de proyecto."));
        return false;
    }

    return canChangeStructure();
}

void Session::detectKey (const juce::var& trackIds, std::function<void (juce::var)> done)
{
    juce::StringArray wanted;
    if (auto* ids = trackIds.getArray())
        for (auto& id : *ids) wanted.add (id.toString());

    auto collect = [&] (bool originalsOnly)
    {
        std::vector<room99::keydetect::ClipSource> out;
        for (auto t : te::getAudioTracks (*edit))
        {
            const bool pick = ! wanted.isEmpty() ? wanted.contains (t->itemID.toString())
                            : ! originalsOnly || t->state.getProperty (kindProperty).toString() == kindOriginal;
            if (! pick || (wanted.isEmpty() && t->state.hasProperty (stemProperty))) continue;
            for (auto c : t->getClips())
                if (auto w = dynamic_cast<te::WaveAudioClip*> (c))
                {
                    auto pos = w->getPosition();
                    out.push_back ({ w->getOriginalFile(), pos.getOffset().inSeconds(), pos.getLength().inSeconds(),
                                     pos.getStart().inSeconds(), 1.0f });
                }
        }
        return out;
    };

    auto sources = collect (true);
    if (sources.empty() && wanted.isEmpty())
        sources = collect (false);

    keyDetector.analyse (std::move (sources), std::move (done), [this] (double p)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("progress", p);
        emit ("keyProgress", juce::var (o));
    });
}

juce::var Session::getLyrics() const
{
    auto f = sessionFolder.getChildFile ("letra.cho");
    return makeObject ({ { "text", f.existsAsFile() ? f.loadFileAsString() : juce::String() } });
}

void Session::setLyrics (const juce::String& textToSave)
{
    sessionFolder.getChildFile ("letra.cho").replaceWithText (textToSave, false, false, "\n");
}

juce::var Session::listProjects()
{
    struct P { juce::String name; juce::Time modified; };
    std::vector<P> found;

    for (const auto& entry : juce::RangedDirectoryIterator (juce::File (ROOM99_SESSIONS_DIR), false, "*", juce::File::findDirectories))
    {
        auto f = entry.getFile().getChildFile ("sesion.tracktionedit");
        if (f.existsAsFile())
            found.push_back ({ entry.getFile().getFileName(), f.getLastModificationTime() });
    }

    std::sort (found.begin(), found.end(), [] (const P& a, const P& b) { return a.modified > b.modified; });

    juce::Array<juce::var> list;
    for (const auto& p : found)
        list.add (makeObject ({ { "name", p.name },
                                { "modified", (double) p.modified.toMilliseconds() },
                                { "current", p.name == sessionFolder.getFileName() } }));
    return list;
}

juce::var Session::openProject (const juce::String& name)
{
    const juce::File root (ROOM99_SESSIONS_DIR);
    auto folder = root.getChildFile (juce::File::createLegalFileName (name));

    if (name.isEmpty() || folder.getParentDirectory() != root || ! folder.getChildFile ("sesion.tracktionedit").existsAsFile())
        return makeObject ({ { "error", text ("No encontré ese proyecto.") } });

    if (folder == sessionFolder)
        return getState();

    if (! canSwitchProject())
        return makeObject ({ { "error", text ("Ahora no se puede cambiar de proyecto.") } });

    closeSession();
    openSession (folder);
    engine.getPropertyStorage().getPropertiesFile().setValue (lastProjectKey, folder.getFileName());
    emit ("lyrics", getLyrics());   // the lyrics panel drops any pending save and shows this project's
    return getState();
}

juce::var Session::deleteProject (const juce::String& name)
{
    const juce::File root (ROOM99_SESSIONS_DIR);
    auto folder = root.getChildFile (juce::File::createLegalFileName (name));

    if (name.isEmpty() || folder.getParentDirectory() != root || ! folder.isDirectory())
        return makeObject ({ { "error", text ("No encontré ese proyecto.") } });

    if (folder == sessionFolder)
        return makeObject ({ { "error", text ("Abre otro proyecto antes de borrar este.") } });

    if (! retryFileOp ([&] { return folder.moveToTrash(); }))
        return makeObject ({ { "error", text ("No se pudo mandar a la papelera.") } });

    return listProjects();
}

juce::var Session::renameProject (const juce::String& from, const juce::String& to)
{
    const juce::File root (ROOM99_SESSIONS_DIR);
    auto folder = root.getChildFile (juce::File::createLegalFileName (from));
    auto newName = juce::File::createLegalFileName (to.trim()).trim();

    if (from.isEmpty() || folder.getParentDirectory() != root || ! folder.isDirectory())
        return makeObject ({ { "error", text ("No encontré ese proyecto.") } });
    if (newName.isEmpty())
        return makeObject ({ { "error", text ("Escribe un nombre.") } });

    auto target = root.getChildFile (newName);
    if (target == folder)
        return makeObject ({ { "list", listProjects() }, { "state", getState() } });
    if (target.exists() && ! target.getFullPathName().equalsIgnoreCase (folder.getFullPathName()))
        return makeObject ({ { "error", text ("Ya hay un proyecto con ese nombre.") } });

    const bool isOpen = folder == sessionFolder;
    if (isOpen && ! canSwitchProject())
        return makeObject ({ { "error", text ("Ahora no se puede renombrar este proyecto.") } });

    if (isOpen)
        closeSession();

    const bool moved = retryFileOp ([&] { return folder.moveFileTo (target); });

    if (isOpen)
    {
        openSession (moved ? target : folder);
        engine.getPropertyStorage().getPropertiesFile().setValue (lastProjectKey, sessionFolder.getFileName());
    }

    if (! moved)
        return makeObject ({ { "error", text ("No se pudo renombrar (¿está abierta la carpeta en otro programa?).") } });

    return makeObject ({ { "list", listProjects() }, { "state", getState() } });
}

juce::var Session::newProject (const juce::String& name)
{
    if (! canSwitchProject())
        return makeObject ({ { "error", text ("Ahora no se puede cambiar de proyecto.") } });

    auto base = juce::File::createLegalFileName (name.trim()).trim();
    if (base.isEmpty())
        base = text ("Nuevo cover");

    auto folder = juce::File (ROOM99_SESSIONS_DIR).getChildFile (base);
    for (int n = 2; folder.exists(); ++n)
        folder = folder.getSiblingFile (base + " " + juce::String (n));

    if (! folder.createDirectory())
        return makeObject ({ { "error", text ("No pude crear la carpeta del proyecto.") } });

    closeSession();
    openSession (folder);
    engine.getPropertyStorage().getPropertiesFile().setValue (lastProjectKey, folder.getFileName());
    emit ("lyrics", getLyrics());   // the lyrics panel drops any pending save and shows this project's
    return getState();
}

void Session::shutdown()
{
    if (isShutDown)
        return;

    isShutDown = true;
    stopTimer();

    // Peak jobs check shouldExit() between reads, so they stop at once. A file copy can't be
    // interrupted, but quitting is refused while an import runs (see canChangeStructure).
    peakPool.removeAllJobs (true, 4000);
    ioPool.removeAllJobs (true, 10000);
}

//==============================================================================
void Session::openSession (const juce::File& folder)
{
    sessionFolder = folder;
    sessionFolder.getChildFile ("grabaciones").createDirectory();
    sessionFolder.getChildFile ("originales").createDirectory();

    auto editFile = sessionFolder.getChildFile ("sesion.tracktionedit");

    if (editFile.existsAsFile())
    {
        // An empty file (the PC went off while writing it) would load as a blank song, with no warning.
        if (editFile.getSize() > 0)
            edit = te::loadEditFromFile (engine, editFile);

        if (edit == nullptr)
        {
            // Unreadable: keep it aside untouched (it may be recoverable) and start a new one.
            auto damaged = editFile.getSiblingFile ("sesion (danada " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M%S")
                                                    + ").tracktionedit");
            editFile.moveFileTo (damaged);
            juce::Logger::writeToLog ("Session file unreadable, moved to " + damaged.getFullPathName());
            toast (text ("No se pudo leer la sesión; quedó guardada aparte como ") + damaged.getFileName()
                     + text (". Empezamos una nueva."), true);
        }
    }

    const bool isNew = edit == nullptr;

    if (! isNew)
        backupFolder (sessionFolder);   // the session as it was when opened
    ticksUntilBackup = 30 * 60 * 10;

    if (isNew)
        edit = te::createEmptyEdit (engine, editFile);

    edit->playInStopEnabled = true;
    edit->alwaysUseRelativePaths = true;   // takes stay valid when the project folder is renamed
    edit->getTransport().addListener (this);

    if (isNew)
        createDefaultTracks();

    bool added = false;
    for (auto t : te::getAudioTracks (*edit))
        added = room99::fx::FadePlugin::ensureOn (*t) || added;
    if (added)
        edit->getUndoManager().clearUndoHistory();   // the user didn't do that

    splitInputsToMono();
    prepareInputs();

    for (auto t : te::getAudioTracks (*edit))
    {
        if (isArmed (*t))
        {
            armedTrackId = t->itemID;
            break;
        }
    }

    restoreArmedTrack();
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

/** With no device chosen yet, Windows opens the default device in shared mode with 10 ms
    buffers. If the same device can do WASAPI's low-latency shared mode (IAudioClient3) with
    smaller buffers, use that instead: it still shares the device with other apps. Tried once per
    pair of devices; the result is saved by Tracktion as a normal choice, so the audio settings
    window can always change it and that choice wins from then on. */
void Session::preferLowLatencyDevice()
{
    auto& adm = engine.getDeviceManager().deviceManager;
    auto* current = adm.getCurrentAudioDevice();

    if (current == nullptr || adm.createStateXml() != nullptr || current->getTypeName() != sharedWasapiType)
        return;

    juce::AudioIODeviceType* type = nullptr;

    for (auto* t : adm.getAvailableDeviceTypes())
        if (t->getTypeName() == lowLatencyWasapiType)
            type = t;

    if (type == nullptr)
        return;

    const auto setup = adm.getAudioDeviceSetup();
    auto& props = engine.getPropertyStorage().getPropertiesFile();
    const auto devices = setup.outputDeviceName + "|" + setup.inputDeviceName;

    if (props.getValue (lowLatencyProbeKey) == devices)
        return;

    props.setValue (lowLatencyProbeKey, devices);

    if ((setup.outputDeviceName.isNotEmpty() && ! type->getDeviceNames (false).contains (setup.outputDeviceName))
         || (setup.inputDeviceName.isNotEmpty() && ! type->getDeviceNames (true).contains (setup.inputDeviceName)))
        return;

    juce::Array<int> sizes;

    {
        // Creating the device only asks the driver what it can do; nothing is opened.
        std::unique_ptr<juce::AudioIODevice> probe (type->createDevice (setup.outputDeviceName, setup.inputDeviceName));

        if (probe != nullptr)
            sizes = probe->getAvailableBufferSizes();
    }

    const auto rate = current->getCurrentSampleRate();
    const auto currentSize = current->getCurrentBufferSizeSamples();
    juce::Logger::writeToLog ("Audio: low latency mode buffer sizes: "
                              + (sizes.isEmpty() ? juce::String ("none") : juce::String (sizes.getFirst()) + ".." + juce::String (sizes.getLast()))
                              + " (now " + juce::String (currentSize) + ")");

    // The smallest size of at least ~5 ms: smaller ones save little and risk clicks with pedals.
    const auto target = juce::roundToInt (rate * 0.005);
    int chosen = 0;

    for (auto size : sizes)
    {
        if (size >= target)
        {
            chosen = size;
            break;
        }
    }

    if (chosen <= 0 || chosen >= currentSize)
        return;

    const auto makeSetupXml = [&] (const juce::String& typeName, int bufferSize)
    {
        juce::XmlElement xml ("DEVICESETUP");
        xml.setAttribute ("deviceType", typeName);
        xml.setAttribute ("audioOutputDeviceName", setup.outputDeviceName);
        xml.setAttribute ("audioInputDeviceName", setup.inputDeviceName);
        xml.setAttribute ("audioDeviceRate", rate);
        xml.setAttribute ("audioDeviceBufferSize", bufferSize);
        return xml;
    };

    const auto numChannels = te::DeviceManager::defaultNumChannelsToOpen;
    const auto previous = makeSetupXml (sharedWasapiType, currentSize);
    const auto lowLatency = makeSetupXml (lowLatencyWasapiType, chosen);

    adm.closeAudioDevice();
    auto error = adm.initialise (numChannels, numChannels, &lowLatency, false);

    if (error.isNotEmpty() || adm.getCurrentAudioDevice() == nullptr)
    {
        juce::Logger::writeToLog ("Audio: low latency mode failed (" + error + "), back to shared mode");
        adm.closeAudioDevice();
        adm.initialise (numChannels, numChannels, &previous, true);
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

    for (auto w : stereo)
        dm.setDeviceNumChannels (*w, 1);
}

void Session::prepareInputs()
{
    auto& dm = engine.getDeviceManager();
    juce::StringArray names;

    // Both calls do nothing unless the value changes (a change restarts the transport).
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
}

/** Keeps the track the user armed listening to the current input, e.g. after the devices
    were rebuilt. Without an input it waits: the track is re-armed when one comes back. */
void Session::restoreArmedTrack()
{
    if (isRecording())
        return;

    auto t = te::findAudioTrackForID (*edit, armedTrackId);

    if (t == nullptr)
    {
        armedTrackId = {};
        return;
    }

    if (auto inst = findInputInstance (currentInput))
        if (! (te::isOnTargetTrack (*inst, *t, 0) && inst->isRecordingEnabled (t->itemID)))
            armTrack (t);
}

//==============================================================================
te::AudioTrack* Session::findTrack (const juce::String& trackId) const
{
    if (edit == nullptr || trackId.isEmpty())
        return nullptr;

    return te::findAudioTrackForID (*edit, te::EditItemID::fromString (trackId));
}

te::WaveInputDevice* Session::findWaveInput (const juce::String& deviceName) const
{
    auto& dm = engine.getDeviceManager();

    for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
        if (auto w = dm.getWaveInDevice (i); w != nullptr && w->getDeviceType() == te::InputDevice::waveDevice
                                              && w->getName() == deviceName)
            return w;

    return nullptr;
}

te::InputDeviceInstance* Session::findInputInstance (const juce::String& deviceName) const
{
    for (auto inst : edit->getAllInputDevices())
        if (inst->getInputDevice().getDeviceType() == te::InputDevice::waveDevice
             && inst->getInputDevice().getName() == deviceName)
            return inst;

    return nullptr;
}

bool Session::isArmed (te::AudioTrack& t) const
{
    for (auto inst : edit->getAllInputDevices())
        if (inst->getInputDevice().getDeviceType() == te::InputDevice::waveDevice
             && te::isOnTargetTrack (*inst, t, 0) && inst->isRecordingEnabled (t.itemID))
            return true;

    return false;
}

bool Session::isRecording() const
{
    return edit != nullptr && edit->getTransport().isRecording();
}

/** Recording is one source at a time: arming a track routes the current input to it and only to
    it, and clears every other input assignment. nullptr just disarms everything. Not undoable:
    it's a recording setting, not an edit. Callers make sure nothing is recording. */
bool Session::armTrack (te::AudioTrack* target)
{
    jassert (! isRecording());
    edit->getTransport().ensureContextAllocated();

    auto chosen = target != nullptr ? findInputInstance (currentInput) : nullptr;

    for (auto inst : edit->getAllInputDevices())
    {
        if (inst->getInputDevice().getDeviceType() != te::InputDevice::waveDevice)
            continue;

        for (auto id : inst->getTargets())
            if (inst != chosen || id != target->itemID)
                (void) inst->removeTarget (id, nullptr);
    }

    bool armed = false;

    if (target != nullptr && chosen == nullptr)
    {
        toast (text ("No hay ninguna entrada de audio. Revisa la configuración de audio."), true);
    }
    else if (target != nullptr)
    {
        armed = true;

        if (! te::isOnTargetTrack (*chosen, *target, 0))
        {
            if (auto result = chosen->setTarget (target->itemID, true, nullptr, 0); ! result)
            {
                toast ("No se pudo armar la pista: " + result.error(), true);
                armed = false;
            }
        }

        if (armed)
            chosen->setRecordingEnabled (target->itemID, true);
    }

    edit->restartPlayback();
    return armed;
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
        auto* audio = dynamic_cast<te::AudioClipBase*> (c);
        clips.add (makeObject ({ { "id",     c->itemID.toString() },
                                 { "name",   c->getName() },
                                 { "start",  pos.getStart().inSeconds() },
                                 { "length", pos.getLength().inSeconds() },
                                 { "offset", pos.getOffset().inSeconds() },
                                 { "source", recordedLength (*c) },   // how long its WAV is
                                 { "trimmed", (double) c->state.getProperty (trimmedProperty, 0.0) },
                                 { "take",   c->getCurrentSourceFile().getFileName() },   // the pieces of a take share it
                                 { "fadeIn",  audio != nullptr ? audio->getFadeIn().inSeconds() : 0.0 },
                                 { "fadeOut", audio != nullptr ? audio->getFadeOut().inSeconds() : 0.0 },
                                 { "spotlight", juce::JSON::parse (c->state[room99::fx::Spotlight::property].toString()) },
                                 { "muted",  c->isMuted() } }));
    }

    auto vp = t.getVolumePlugin();
    juce::var drums;

    if (auto dp = drumPluginOf (t))
    {
        juce::Array<juce::var> hits;   // flat: seconds from the clip's start, note, velocity
        if (auto mc = drumClipOf (t))
        {
            auto start = mc->getPosition().getStart();
            for (auto n : mc->getSequence().getNotes())
            {
                hits.add ((mc->getTimeOfContentBeat (n->getStartBeat()) - start).inSeconds());
                hits.add (n->getNoteNumber());
                hits.add (n->getVelocity());
            }
        }
        drums = makeObject ({ { "brushes", dp->brushes.get() }, { "hits", hits },
                              { "plan", t.state.getProperty ("room99DrumPlan").toString() } });
    }

    return makeObject ({ { "id",     t.itemID.toString() },
                         { "drums",  drums },
                         { "name",   t.getName() },
                         { "kind",   t.state.getProperty (kindProperty, kindMine).toString() },
                         { "stem",   t.state.getProperty (stemProperty).toString() },
                         { "volume", vp != nullptr ? (double) vp->getVolumeDb() : 0.0 },
                         { "pan",    vp != nullptr ? (double) vp->getPan() : 0.0 },
                         { "mute",   t.isMuted (false) },
                         { "solo",   t.isSolo (false) },
                         { "armed",  isArmed (t) },
                         { "clips",  clips } });
}

/** latencyMs is the round trip the driver reports: input plus output latency, buffers included.
    It's also what Tracktion shifts each take back by (plus the latency of the pedals), so takes
    line up with the song. */
juce::var Session::deviceToVar() const
{
    auto& adm = engine.getDeviceManager().deviceManager;

    if (auto* d = adm.getCurrentAudioDevice())
    {
        auto sr = d->getCurrentSampleRate();
        auto latency = sr > 0 ? 1000.0 * (d->getInputLatencyInSamples() + d->getOutputLatencyInSamples()) / sr : 0.0;

        return makeObject ({ { "name",       d->getName() },   // with WASAPI, the output's name
                             { "input",      adm.getAudioDeviceSetup().inputDeviceName },
                             { "type",       d->getTypeName() },
                             { "sampleRate", sr },
                             { "bufferSize", d->getCurrentBufferSizeSamples() },
                             { "latencyMs",  std::round (latency * 10.0) / 10.0 } });
    }

    return makeObject ({ { "name", "" }, { "input", "" }, { "type", "" }, { "sampleRate", 0 }, { "bufferSize", 0 }, { "latencyMs", 0 } });
}

juce::Array<juce::var> Session::inputNames() const
{
    juce::Array<juce::var> names;
    auto& dm = engine.getDeviceManager();

    for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
        if (auto w = dm.getWaveInDevice (i); w != nullptr && w->getDeviceType() == te::InputDevice::waveDevice)
            names.add (inputDisplayName (w->getName()));

    return names;
}

juce::var Session::getState()
{
    if (! uiReady)
    {
        // The page is up: deliver what happened before it could listen, after this answer.
        uiReady = true;

        juce::MessageManager::callAsync ([weak = juce::WeakReference<Session> (this)]
        {
            if (auto* s = weak.get())
                s->flushPendingToasts();
        });
    }

    juce::Array<juce::var> tracks;

    for (auto t : te::getAudioTracks (*edit))
        tracks.add (trackToVar (*t));

    return makeObject ({ { "session",      makeObject ({ { "name", sessionFolder.getFileName() },
                                                         { "folder", sessionFolder.getFullPathName() } }) },
                         { "length",       std::max (60.0, std::ceil (edit->getLength().inSeconds()) + 5.0) },
                         { "transport",    getTransport() },
                         { "tracks",       tracks },
                         { "maqueta",      maquetaTrack() != nullptr ? juce::var (maquetaTrack()->itemID.toString()) : juce::var() },
                         { "separator",    room99::drums::separatorInstalled() },
                         { "inputs",       inputNames() },
                         { "currentInput", currentInput.isEmpty() ? juce::String() : inputDisplayName (currentInput) },
                         { "singMode",     singMode },
                         { "metronome",    metronomeToVar() },
                         { "original",     makeObject ({ { "pitch", (double) originalSettings().first },
                                                         { "speed", originalSettings().second } }) },
                         { "song",         songToVar() },
                         { "master",       room99::master::get (*edit) },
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
        else if (engine.getDeviceManager().deviceManager.getCurrentAudioDevice() == nullptr)
        {
            toast (text ("No hay dispositivo de audio: conecta tu mezcladora o revisa la configuración de audio."), true);
        }
        else
        {
            auto armed = te::findAudioTrackForID (*edit, armedTrackId);

            if (armed != nullptr && isArmed (*armed))
            {
                tc.record (false);

                if (originalSettings().second < 0.999)
                    toast (text ("Ojo: el original va más lento; esta toma no cuadrará a velocidad normal."));
            }
            else if (armed != nullptr)
                toast (text ("La pista armada no tiene entrada de audio. Revisa la configuración de audio."), true);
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
    else if (prop == "arm" && drumPluginOf (*t) != nullptr)
    {
        toast (text ("La batería virtual no se graba: sus golpes se editan en la cuadrícula."));
    }
    else if (prop == "arm")
    {
        if (isRecording())
        {
            toast (text ("Termina de grabar antes de cambiar la pista armada."));
        }
        else if ((bool) value)
        {
            if (armTrack (t))
                armedTrackId = t->itemID;
        }
        else
        {
            armTrack (nullptr);
            armedTrackId = {};
        }

        // Arming one track disarms the others, so the UI gets the whole state.
        requestState (0);
    }
    else if (prop == "name")
    {
        if (auto name = value.toString().trim(); name.isNotEmpty())
            t->setName (name);
    }

    markChanged();

    // A knob sends one of these per frame while it's dragged: it gets back only what changed,
    // not every clip and drum hit of the track.
    if (auto vp = t->getVolumePlugin(); vp != nullptr && (prop == "volume" || prop == "pan"))
        return makeObject ({ { "id", trackId }, { prop == "volume" ? "volume" : "pan", (double) (prop == "volume" ? vp->getVolumeDb() : vp->getPan()) } });

    return trackToVar (*t);
}

juce::var Session::addTrack (const juce::String& name)
{
    if (canChangeStructure())
    {
        auto all = te::getAudioTracks (*edit);
        auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, all.getLast()), nullptr);

        if (t != nullptr)
        {
            t->setName (name.isNotEmpty() ? name : juce::String ("Pista nueva"));
            t->state.setProperty (kindProperty, kindMine, nullptr);
        }

        markChanged();
    }

    return getState();
}

juce::var Session::removeTrack (const juce::String& trackId)
{
    if (auto t = findTrack (trackId); t != nullptr && canChangeStructure())
    {
        if (isRecording() && isArmed (*t))
        {
            toast ("No se puede borrar la pista mientras graba.", true);
        }
        else
        {
            if (t->itemID == armedTrackId)
                armedTrackId = {};

            edit->deleteTrack (t);
            markChanged();
        }
    }

    return getState();
}

/** Asked each time the Output menu opens, so it always matches what is plugged in. */
juce::var Session::getOutputs() const
{
    auto& adm = engine.getDeviceManager().deviceManager;
    juce::Array<juce::var> names;

    if (auto* type = adm.getCurrentDeviceTypeObject())
        for (auto& name : type->getDeviceNames (false))
            names.add (name);

    const bool open = adm.getCurrentAudioDevice() != nullptr;
    return makeObject ({ { "outputs", names }, { "current", open ? adm.getAudioDeviceSetup().outputDeviceName : juce::String() } });
}

juce::var Session::setOutput (const juce::String& outputName)
{
    if (isRecording())
    {
        toast (text ("Termina de grabar antes de cambiar la salida."));
        return getState();
    }

    auto& adm = engine.getDeviceManager().deviceManager;
    auto setup = adm.getAudioDeviceSetup();

    if (setup.outputDeviceName != outputName || adm.getCurrentAudioDevice() == nullptr)
    {
        setup.outputDeviceName = outputName;
        setup.useDefaultOutputChannels = true;

        if (auto error = adm.setAudioDeviceSetup (setup, true); error.isNotEmpty())
            toast (text ("No pude usar esa salida: ") + error, true);
    }

    return getState();
}

juce::var Session::setInput (const juce::String& inputName)
{
    if (isRecording())
    {
        toast (text ("Termina de grabar antes de cambiar la entrada."));
        return getState();
    }

    auto& dm = engine.getDeviceManager();

    for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
    {
        if (auto w = dm.getWaveInDevice (i); w != nullptr && w->getDeviceType() == te::InputDevice::waveDevice
                                              && (inputDisplayName (w->getName()) == inputName || w->getName() == inputName))
        {
            currentInput = w->getName();

            if (auto t = te::findAudioTrackForID (*edit, armedTrackId))
                armTrack (t);

            markChanged();
            break;
        }
    }

    return getState();
}

/** "Modo cantar": hear yourself through the track's pedals (software monitoring)
    while the track is armed. Off = silent, for monitoring through the mixer. */
juce::var Session::setSingMode (bool on)
{
    // Changing the monitoring restarts the transport, which would cut a take short.
    if (isRecording())
    {
        toast (text ("Termina de grabar antes de cambiar el modo cantar."));
        return getState();
    }

    singMode = on;
    prepareInputs();
    restoreArmedTrack();
    return getState();
}

//==============================================================================
juce::var Session::undo (bool redo)
{
    if (isRecording())
    {
        toast (redo ? text ("Termina de grabar antes de rehacer.") : text ("Termina de grabar antes de deshacer."));
        return getState();
    }

    if (! canChangeStructure())
        return getState();

    auto& um = edit->getUndoManager();

    if (redo ? ! um.canRedo() : ! um.canUndo())
    {
        toast (redo ? text ("No hay nada que rehacer.") : text ("No hay nada que deshacer."));
        return getState();
    }

    if (redo) edit->redo();
    else      edit->undo();

    if (te::findAudioTrackForID (*edit, armedTrackId) == nullptr)
        armedTrackId = {};

    markChanged();
    return getState();
}

juce::var Session::metronomeToVar() const
{
    const auto mode = ! edit->clickTrackEnabled.get() ? "off" : edit->clickTrackRecordingOnly.get() ? "rec" : "always";
    const auto countIn = edit->getCountInMode();
    auto* tempo = edit->tempoSequence.getTempo (0);
    auto* sig = edit->tempoSequence.getTimeSig (0);

    return makeObject ({ { "mode",    mode },
                         { "bpm",     tempo != nullptr ? std::round (tempo->getBpm() * 10.0) / 10.0 : 120.0 },
                         { "beats",   sig != nullptr ? sig->numerator.get() : 4 },
                         { "countIn", countIn == te::Edit::CountIn::oneBar ? 1 : countIn == te::Edit::CountIn::twoBar ? 2 : 0 } });
}

juce::var Session::setMetronome (const juce::var& settings)
{
    if (settings.hasProperty ("mode"))
    {
        auto mode = settings["mode"].toString();
        edit->clickTrackEnabled = mode == "rec" || mode == "always";
        edit->clickTrackRecordingOnly = mode == "rec";
    }

    if (settings.hasProperty ("bpm"))
        if (auto* tempo = edit->tempoSequence.getTempo (0))
            tempo->setBpm (juce::jlimit (40.0, 240.0, (double) settings["bpm"]));

    if (settings.hasProperty ("countIn"))
    {
        const int bars = (int) settings["countIn"];
        edit->setCountInMode (bars == 1 ? te::Edit::CountIn::oneBar : bars == 2 ? te::Edit::CountIn::twoBar : te::Edit::CountIn::none);
    }

    markChanged();
    return getState();
}

/** Read back from the originals themselves, so undo can't leave them out of step. */
std::pair<float, double> Session::originalSettings() const
{
    for (auto t : te::getAudioTracks (*edit))
        if (t->state.getProperty (kindProperty).toString() == kindOriginal)
            for (auto c : t->getClips())
                if (auto ac = dynamic_cast<te::AudioClipBase*> (c))
                    return { ac->getPitchChange(), ac->getSpeedRatio() };

    return { 0.0f, 1.0 };
}

void Session::applyOriginalSettings (te::AudioClipBase& c, float pitch, double speed)
{
    c.setAutoTempo (false);
    c.setAutoPitch (false);
    c.setTimeStretchMode (pitch != 0.0f || speed != 1.0 ? te::TimeStretcher::signalsmithDefault : te::TimeStretcher::disabled);
    c.setPitchChange (pitch);

    // The clip keeps playing the same audio, so it gets longer as it slows down.
    auto pos = c.getPosition();
    const auto old = c.getSpeedRatio();
    c.setSpeedRatio (speed);
    c.setPosition ({ { pos.getStart(), pos.getLength() * (old / speed) }, pos.getOffset() * (old / speed) });
}

juce::var Session::setOriginal (const juce::var& settings)
{
    if (isRecording())
    {
        toast (text ("Termina de grabar antes de cambiar el original."));
        return getState();
    }

    if (! canChangeStructure())
        return getState();

    auto [pitch, speed] = originalSettings();

    if (settings.hasProperty ("pitch"))
        pitch = (float) juce::jlimit (-6, 6, (int) settings["pitch"]);
    if (settings.hasProperty ("speed"))
        speed = juce::jlimit (0.5, 1.0, std::round ((double) settings["speed"] * 100.0) / 100.0);

    for (auto t : te::getAudioTracks (*edit))
        if (t->state.getProperty (kindProperty).toString() == kindOriginal)
            for (auto c : t->getClips())
                if (auto ac = dynamic_cast<te::AudioClipBase*> (c))
                    applyOriginalSettings (*ac, pitch, speed);

    markChanged();
    return getState();
}

void Session::cleanVoice (const juce::String& clipId, const juce::var& options, std::function<void (juce::var)> done)
{
    room99::voice::Options o;
    o.noise    = (bool) options.getProperty ("noise", true);
    o.echo     = (bool) options.getProperty ("echo", false);
    o.level    = (bool) options.getProperty ("level", true);
    o.strength = (int)  options.getProperty ("strength", 1);

    if (! (o.noise || o.echo || o.level))
        return done (makeObject ({ { "error", text ("Elige al menos una opción.") } }));

    processTake (clipId, " (limpia)", [o] (auto& formats, auto& source, double offset, double length, auto& dest, auto stop, juce::var&)
    {
        return room99::voice::clean (formats, source, offset, length, o, dest, stop);
    }, std::move (done));
}

void Session::tuneVoice (const juce::String& clipId, const juce::var& options, std::function<void (juce::var)> done)
{
    room99::voice::PitchOptions o;
    o.tonic       = juce::jlimit (-1, 11, (int) options.getProperty ("tonic", -1));
    o.minor       = (bool) options.getProperty ("minor", false);
    o.tuningCents = juce::jlimit (-50.0, 50.0, (double) options.getProperty ("tuningCents", 0.0));
    o.strength    = (int) options.getProperty ("strength", 0);

    processTake (clipId, " (afinada)", [o] (auto& formats, auto& source, double offset, double length, auto& dest, auto stop, juce::var& extra)
    {
        room99::voice::PitchLine line;
        auto err = room99::voice::tune (formats, source, offset, length, o, dest, line, stop);

        auto notes = [] (const std::vector<float>& v)
        {
            juce::Array<juce::var> a;
            for (auto n : v) a.add (std::round (n * 100.0) / 100.0);
            return juce::var (a);
        };

        extra = makeObject ({ { "step", line.step }, { "before", notes (line.before) }, { "after", notes (line.after) },
                              { "centsBefore", line.centsBefore }, { "centsAfter", line.centsAfter } });
        return err;
    }, std::move (done));
}

/** Runs `work` on what a take plays and puts the result over it as a new take, playing. */
void Session::processTake (const juce::String& clipId, const juce::String& suffix, TakeWork work, std::function<void (juce::var)> done)
{
    auto clip = dynamic_cast<te::WaveAudioClip*> (te::findClipForID (*edit, te::EditItemID::fromString (clipId)));
    auto fail = [&] (const juce::String& why) { done (makeObject ({ { "error", why } })); };

    if (clip == nullptr || clip->getClipTrack() == nullptr)
        return fail ("No encuentro esa toma.");

    if (isRecording() || ! canChangeStructure())
        return fail (text ("Ahorita no se puede: termina de grabar o exportar."));

    auto source = clip->getOriginalFile();
    auto pos = clip->getPosition();
    auto dest = source.getParentDirectory().getNonexistentChildFile (clip->getName() + suffix, ".wav", false);
    auto track = clip->getClipTrack()->itemID;
    auto name = clip->getName();
    auto gainDb = clip->getGainDB();
    auto fadeIn = clip->getFadeIn(), fadeOut = clip->getFadeOut();   // a trimmed take starts in the middle of a sound
    auto& formats = engine.getAudioFileFormatManager().readFormatManager;

    cleaning = true;

    ioPool.addJob ([=, &formats, done = std::move (done), weak = juce::WeakReference<Session> (this)]
    {
        auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();
        juce::var extra;
        auto err = work (formats, source, pos.getOffset().inSeconds(), pos.getLength().inSeconds(), dest,
                         [job] { return job != nullptr && job->shouldExit(); }, extra);

        juce::MessageManager::callAsync ([=]
        {
            auto* s = weak.get();

            if (s == nullptr)
                return;

            s->cleaning = false;

            if (err.isNotEmpty() || ! dest.existsAsFile() || s->isRecording())
            {
                dest.deleteFile();
                done (makeObject ({ { "error", err.isNotEmpty() ? err : juce::String ("No se pudo procesar la toma.") } }));
                return;
            }

            // Until the user keeps it, everything is one undo step that discardCleaned takes back whole
            s->takePreview.reset();
            s->edit->getUndoManager().beginNewTransaction();
            s->takePreview = std::make_unique<te::Edit::UndoTransactionInhibitor> (*s->edit);

            auto t = dynamic_cast<te::ClipTrack*> (te::findTrackForID (*s->edit, track));
            te::ClipPosition p { { pos.getStart(), pos.getLength() }, {} };
            auto c = t != nullptr ? t->insertWaveClip (name + suffix, dest, p, false) : nullptr;

            if (c == nullptr)
            {
                s->takePreview.reset();
                done (makeObject ({ { "error", text ("No pude poner la toma nueva en la pista.") } }));
                return;
            }

            c->setGainDB (gainDb);
            c->setFadeIn (fadeIn);
            c->setFadeOut (fadeOut);
            auto r = s->selectTake (c->itemID.toString());
            r.getDynamicObject()->setProperty ("clip", c->itemID.toString());
            r.getDynamicObject()->setProperty ("result", extra);
            done (r);
        });
    });
}

juce::var Session::discardCleaned (const juce::String& cleanClipId, const juce::String& originalClipId)
{
    if (takePreview != nullptr && ! isRecording() && edit->getUndoManager().undoCurrentTransactionOnly())
    {
        takePreview.reset();
        markChanged();
        return getState();
    }

    takePreview.reset();

    if (auto c = te::findClipForID (*edit, te::EditItemID::fromString (cleanClipId)))
        if ((c->getName().endsWith ("(limpia)") || c->getName().endsWith ("(afinada)")) && ! isRecording())
            c->removeFromParent();

    return selectTake (originalClipId);
}

juce::var Session::keepTake (const juce::String& clipId)
{
    auto r = selectTake (clipId);
    takePreview.reset();
    edit->getUndoManager().beginNewTransaction();
    return r;
}

//==============================================================================
juce::var Session::addDrumTrack()
{
    if (! canChangeStructure())
        return getState();

    auto all = te::getAudioTracks (*edit);
    auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, all.getLast()), nullptr);

    if (t == nullptr)
        return getState();

    t->setName (text ("Batería"));
    t->state.setProperty (kindProperty, kindDrums, nullptr);

    if (auto p = edit->getPluginCache().createNewPlugin (room99::drums::DrumPlugin::xmlTypeName, {}))
        t->pluginList.insertPlugin (p, 0, nullptr);

    // A clip as long as the song (whole bars, at least 16), with a simple beat to start from.
    auto& ts = edit->tempoSequence;
    auto bpb = std::max (1, ts.getTimeSig (0)->numerator.get());
    auto songBeats = ts.toBeats (te::TimePosition() + edit->getLength()).inBeats();
    auto bars = std::max (16, (int) std::ceil (songBeats / bpb));
    auto end = ts.toTime (te::BeatPosition::fromBeats (bars * bpb));

    if (auto mc = t->insertMIDIClip (text ("Batería"), { te::TimePosition(), end }, nullptr))
    {
        auto& seq = mc->getSequence();
        juce::Random r (bars);
        auto add = [&] (int note, double beat, int vel)
        { seq.addNote (note, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (0.25),
                       juce::jlimit (1, 127, vel + r.nextInt (11) - 5), 0, nullptr); };

        for (int b = 0; b < bars; ++b)
        {
            const double s = b * bpb;
            if (b == 0) add (49, s, 110);
            for (int i = 0; i < bpb * 2; ++i) add (42, s + i * 0.5, i % 2 == 0 ? 92 : 62);
            add (36, s, 105);
            if (bpb >= 4) { add (36, s + 2, 100); add (38, s + 1, 104); add (38, s + 3, 108); }
            if (b % 2 == 1 && bpb >= 4) add (36, s + 2.5, 80);
        }
    }

    markChanged();
    return getState();
}

namespace
{
    struct DrumBar { te::MidiClip* clip = nullptr; int bpb = 4, bars = 0; double startBeat = 0; };

    DrumBar drumBarOf (te::Edit& e, te::AudioTrack* t, int bar)
    {
        DrumBar d;
        if (t == nullptr || (d.clip = drumClipOf (*t)) == nullptr)
            return d;
        d.bpb = std::max (1, e.tempoSequence.getTimeSig (0)->numerator.get());
        auto pos = d.clip->getPosition();
        d.bars = (int) std::round (d.clip->getContentBeatAtTime (pos.getEnd()).inBeats() / d.bpb);
        d.startBeat = d.clip->getContentBeatAtTime (pos.getStart()).inBeats() + bar * d.bpb;
        return d;
    }
}

juce::var Session::getDrumBar (const juce::String& trackId, int bar)
{
    auto t = findTrack (trackId);
    auto d = drumBarOf (*edit, t, bar);

    if (d.clip == nullptr)
        return makeObject ({ { "error", text ("Esta pista no es de batería.") } });

    juce::Array<juce::var> cells;
    for (auto n : d.clip->getSequence().getNotes())
    {
        auto rel = n->getStartBeat().inBeats() - d.startBeat;
        if (rel > -0.125 && rel < d.bpb - 0.125)
            cells.add (juce::Array<juce::var> { n->getNoteNumber(), juce::roundToInt (rel * 4.0), n->getVelocity() });
    }

    auto dp = drumPluginOf (*t);
    return makeObject ({ { "bar", bar }, { "bars", d.bars }, { "steps", d.bpb * 4 },
                         { "brushes", dp != nullptr && dp->brushes.get() }, { "cells", cells } });
}

juce::var Session::setDrumHit (const juce::String& trackId, int bar, int step, int note, int velocity)
{
    auto t = findTrack (trackId);
    auto d = drumBarOf (*edit, t, bar);

    if (d.clip != nullptr && bar >= 0 && bar < d.bars && step >= 0 && step < d.bpb * 4)
    {
        auto& seq = d.clip->getSequence();
        auto& um = edit->getUndoManager();
        auto beat = d.startBeat + step * 0.25;

        for (auto n : juce::Array<te::MidiNote*> (seq.getNotes()))
            if (n->getNoteNumber() == note && std::abs (n->getStartBeat().inBeats() - beat) < 0.125)
                seq.removeNote (*n, &um);

        if (velocity > 0)
            seq.addNote (note, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (0.25),
                         juce::jlimit (1, 127, velocity), 0, &um);

        markChanged();
    }

    return getDrumBar (trackId, bar);
}

juce::var Session::copyDrumBar (const juce::String& trackId, int fromBar, int toBar)
{
    auto t = findTrack (trackId);
    auto from = drumBarOf (*edit, t, fromBar), to = drumBarOf (*edit, t, toBar);

    if (from.clip != nullptr && toBar >= 0 && toBar < to.bars && fromBar != toBar)
    {
        auto& seq = from.clip->getSequence();
        auto& um = edit->getUndoManager();
        auto inBar = [&] (te::MidiNote* n, double s) { auto r = n->getStartBeat().inBeats() - s; return r > -0.125 && r < from.bpb - 0.125; };
        juce::Array<te::MidiNote*> src;

        for (auto n : juce::Array<te::MidiNote*> (seq.getNotes()))
        {
            if (inBar (n, to.startBeat))
                seq.removeNote (*n, &um);
            else if (inBar (n, from.startBeat))
                src.add (n);
        }

        for (auto n : src)
            seq.addNote (n->getNoteNumber(), n->getStartBeat() + te::BeatDuration::fromBeats (to.startBeat - from.startBeat),
                         n->getLengthBeats(), n->getVelocity(), 0, &um);

        markChanged();
    }

    return getDrumBar (trackId, toBar);
}

void Session::analyzeSong (std::function<void (juce::var)> done)
{
    if (analysing)
    {
        done (makeObject ({ { "error", text ("Ya estoy escuchando la canción.") } }));
        return;
    }

    const double speed = originalSettings().second;
    const juce::String drumWords[] = { "bater", "drum", "perc" };
    std::vector<room99::drums::Source> sources;

    for (auto t : te::getAudioTracks (*edit))
    {
        // the AI drum stem stays muted (it's already inside the song) but the drummer still hears it
        const auto stemName = t->state.getProperty (stemProperty).toString();
        const bool stem = stemName.isNotEmpty(), drumStem = stemName == "drums" || stemName == "bateria",
                   voiceStem = stemName == "voz";
        const bool maqueta = t == maquetaTrack();

        if (t->state.getProperty (kindProperty).toString() != kindOriginal || (stem && ! drumStem && ! voiceStem) || (t->isMuted (false) && ! stem && ! maqueta))
            continue;

        for (auto c : t->getClips())
            if (auto w = dynamic_cast<te::WaveAudioClip*> (c); w != nullptr && (! w->isMuted() || maqueta))
            {
                auto pos = w->getPosition();
                auto name = (t->getName() + " " + w->getName()).toLowerCase();
                bool drums = drumStem;
                for (auto& word : drumWords) drums = drums || name.contains (word);
                sources.push_back ({ w->getOriginalFile(), pos.getOffset().inSeconds() * speed, pos.getLength().inSeconds() * speed,
                                     pos.getStart().inSeconds() * speed, juce::Decibels::decibelsToGain (w->getGainDB()), drums, ! stem,
                                     voiceStem || (! stem && ! drums && (name.contains ("voz") || name.contains ("vocal"))) });
            }
    }

    const int bpb = std::max (1, edit->tempoSequence.getTimeSig (0)->numerator.get());
    auto& formats = engine.getAudioFileFormatManager().readFormatManager;
    analysing = true;

    ioPool.addJob ([=, &formats, done = std::move (done), weak = juce::WeakReference<Session> (this)]
    {
        auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();
        auto result = room99::drums::analyseSong (formats, sources, speed, bpb,
            [job] { return job != nullptr && job->shouldExit(); },
            [weak] (double p)
            {
                juce::MessageManager::callAsync ([weak, p]
                {
                    if (auto* s = weak.get())
                        s->emit ("drumProgress", makeObject ({ { "progress", p } }));
                });
            });

        juce::MessageManager::callAsync ([=]
        {
            if (auto* s = weak.get())
            {
                s->analysing = false;
                done (result);
            }
        });
    });
}

juce::var Session::setSong (const juce::var& song)
{
    const double speed = originalSettings().second, bpm = song.getProperty ("bpm", 0.0), start = song.getProperty ("start", 0.0);

    if (bpm > 0 && std::isfinite (bpm) && std::isfinite (start) && song.getProperty ("sections", {}).isArray())
    {
        auto kept = song.clone();
        kept.getDynamicObject()->setProperty ("bpm", bpm / speed);
        kept.getDynamicObject()->setProperty ("start", start * speed);
        edit->state.setProperty (songProperty, juce::JSON::toString (kept, true), nullptr);   // not undoable: it's what was heard, not an edit
        markChanged();
    }
    return getState();
}

juce::var Session::songToVar() const
{
    auto song = juce::JSON::parse (edit->state.getProperty (songProperty).toString());

    if (auto* o = song.getDynamicObject())
    {
        const double speed = originalSettings().second;
        o->setProperty ("bpm", (double) song["bpm"] * speed);
        o->setProperty ("start", (double) song["start"] / speed);
        return song;
    }
    return {};
}

te::AudioTrack* Session::maquetaTrack() const
{
    // the one marked when the song was split, or else the longest original that isn't a stem
    te::AudioTrack* best = nullptr;
    double bestLen = 0;
    const juce::String drumWords[] = { "bater", "drum", "perc" };

    for (auto t : te::getAudioTracks (*edit))
    {
        if (t->state.getProperty (kindProperty).toString() != kindOriginal || t->state.hasProperty (stemProperty))
            continue;
        if ((bool) t->state.getProperty (maquetaProperty, false))
            return t;

        bool drums = false;
        for (auto& word : drumWords) drums = drums || t->getName().toLowerCase().contains (word);

        for (auto c : t->getClips())
            if (auto len = c->getPosition().getLength().inSeconds(); ! drums && len > bestLen)
                best = t, bestLen = len;
    }

    return best;
}

te::WaveAudioClip* Session::maquetaClip() const
{
    te::WaveAudioClip* best = nullptr;
    if (auto t = maquetaTrack())
        for (auto c : t->getClips())
            if (auto w = dynamic_cast<te::WaveAudioClip*> (c); w != nullptr && (best == nullptr || w->getPosition().getLength() > best->getPosition().getLength()))
                best = w;
    return best;
}

void Session::separateSong (std::function<void (juce::var)> done)
{
    auto fail = [&] (const juce::String& why) { done (makeObject ({ { "error", why } })); };

    if (separating)
        return fail (text ("Ya estoy separando la canción."));
    if (isRecording() || ! canChangeStructure())
        return fail (text ("Ahorita no se puede: termina de grabar o exportar."));
    if (! room99::drums::separatorInstalled())
        return fail (text ("No encuentro la IA que separa la canción (Demucs) en la carpeta herramientas."));

    auto song = maquetaClip();
    if (song == nullptr)
        return fail (text ("Primero importa la canción original."));

    auto source = song->getOriginalFile();
    auto outDir = sessionFolder.getChildFile ("separada").getNonexistentChildFile (source.getFileNameWithoutExtension(), {}, false);
    auto songClip = song->itemID;
    auto& formats = engine.getAudioFileFormatManager().readFormatManager;
    separating = true;

    ioPool.addJob ([=, &formats, done = std::move (done), weak = juce::WeakReference<Session> (this)]
    {
        auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();
        auto err = room99::drums::separateSong (formats, source, outDir, [job] { return job != nullptr && job->shouldExit(); },
            [weak] (double p)
            {
                juce::MessageManager::callAsync ([weak, p]
                {
                    if (auto* s = weak.get())
                        s->emit ("separateProgress", makeObject ({ { "progress", p } }));
                });
            });

        juce::MessageManager::callAsync ([=]
        {
            auto* s = weak.get();
            if (s == nullptr)
                return;

            s->separating = false;
            auto clip = dynamic_cast<te::WaveAudioClip*> (te::findClipForID (*s->edit, songClip));

            if (err.isNotEmpty() || clip == nullptr)
            {
                outDir.deleteRecursively();
                done (makeObject ({ { "error", err.isNotEmpty() ? err : text ("No se pudo separar la canción.") } }));
                return;
            }

            s->addStems (*clip, outDir);
            auto r = s->getState();
            auto info = juce::JSON::parse (outDir.getChildFile ("info.json"));
            r.getDynamicObject()->setProperty ("leadShare", info.getProperty ("leadShare", 0.0));
            done (r);
        });
    });
}

void Session::holdUndoStep()
{
    // Tracktion starts a new undo step on a timer; new clips keep adjusting themselves for a moment
    auto hold = std::make_shared<te::Edit::UndoTransactionInhibitor> (*edit);
    juce::Timer::callAfterDelay (2000, [hold] {});
}

void Session::addStems (te::WaveAudioClip& clip, const juce::File& dir)
{
    // what the separated parts are called, in the order they show in "Qué oír"
    static const char* const parts[][2] = { { "voz", "Voz" }, { "guitarra_ritmica", "Guitarra rítmica" }, { "guitarra_lead", "Guitarra lead" },
                                            { "bajo", "Bajo" }, { "bateria", "Batería" }, { "piano", "Piano" }, { "otros", "Otros" } };
    auto* maqueta = dynamic_cast<te::AudioTrack*> (clip.getClipTrack());
    if (maqueta == nullptr)
        return;

    // one undo step for the whole separation, including the clips' own follow-up changes
    edit->getUndoManager().beginNewTransaction();
    holdUndoStep();

    // the stems this replaces: their mute, volume and pan carry over by name
    struct Was { bool muted; float volume, pan; };
    std::map<juce::String, Was> was;
    for (auto t : te::getAudioTracks (*edit))
        if (t->state.hasProperty (stemProperty))
        {
            auto vp = t->getVolumePlugin();
            was[t->state.getProperty (stemProperty).toString()] = { t->isMuted (false), vp != nullptr ? vp->getVolumeDb() : 0.0f, vp != nullptr ? vp->getPan() : 0.0f };
            edit->deleteTrack (t);
        }

    maqueta->state.setProperty (maquetaProperty, true, nullptr);
    clip.setMuted (true);   // the parts play instead, through the maqueta's fader and pan

    auto pos = clip.getPosition();
    const double ratio = clip.getSpeedRatio();
    const te::ClipPosition p { { pos.getStart(), pos.getLength() * ratio }, pos.getOffset() * ratio };
    te::Track* after = maqueta;

    for (auto& part : parts)
    {
        auto file = dir.getChildFile (juce::String (part[0]) + ".wav");
        if (! file.existsAsFile())
            continue;

        auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, after), nullptr);
        if (t == nullptr)
            continue;

        t->setName (text (part[1]));
        t->state.setProperty (kindProperty, kindOriginal, nullptr);
        t->state.setProperty (stemProperty, part[0], nullptr);
        t->getOutput().setOutputToTrack (maqueta);
        if (auto it = was.find (part[0]); it != was.end())
        {
            t->setMute (it->second.muted);
            if (auto vp = t->getVolumePlugin())
            {
                vp->setVolumeDb (it->second.volume);
                vp->setPan (it->second.pan);
            }
        }

        if (auto c = t->insertWaveClip (t->getName(), file, p, false))
            applyOriginalSettings (*c, clip.getPitchChange(), ratio);

        after = t.get();
    }

    markChanged();
}

juce::var Session::removeStems()
{
    if (isRecording() || ! canChangeStructure())
        return getState();

    edit->getUndoManager().beginNewTransaction();
    holdUndoStep();

    for (auto t : te::getAudioTracks (*edit))
        if (t->state.hasProperty (stemProperty))
            edit->deleteTrack (t);

    if (auto c = maquetaClip())
        c->setMuted (false);

    markChanged();
    return getState();
}

juce::var Session::setDrumPlan (const juce::String& trackId, const juce::String& plan)
{
    if (auto t = findTrack (trackId); t != nullptr && drumPluginOf (*t) != nullptr)
    {
        t->state.setProperty ("room99DrumPlan", plan, nullptr);   // not undoable: the notes are
        markChanged();
    }

    return makeObject ({ { "ok", true } });
}

juce::var Session::writeDrumBars (const juce::String& trackId, int totalBars, const juce::var& bars, const juce::var& notes,
                                  double startSeconds)
{
    auto t = findTrack (trackId);
    auto mc = t != nullptr ? drumClipOf (*t) : nullptr;

    if (mc == nullptr || ! canChangeStructure())
        return getState();

    auto& ts = edit->tempoSequence;
    const int bpb = std::max (1, ts.getTimeSig (0)->numerator.get());
    totalBars = juce::jlimit (1, 2000, totalBars);
    auto& um = edit->getUndoManager();
    um.beginNewTransaction();

    auto start = startSeconds >= 0 ? te::TimePosition::fromSeconds (startSeconds) : mc->getPosition().getStart();
    auto end = ts.toTime (ts.toBeats (start) + te::BeatDuration::fromBeats (totalBars * bpb));
    if (std::abs ((start - mc->getPosition().getStart()).inSeconds()) > 0.0005
        || std::abs ((end - mc->getPosition().getEnd()).inSeconds()) > 0.0005)
        mc->setPosition ({ { start, end }, te::TimeDuration() });   // the notes move with the clip

    std::vector<bool> replace ((size_t) totalBars + 1, false);
    if (auto* arr = bars.getArray())
        for (auto& b : *arr)
            if ((int) b >= 0 && (int) b < totalBars)
                replace[(size_t) (int) b] = true;

    auto& seq = mc->getSequence();
    for (auto n : juce::Array<te::MidiNote*> (seq.getNotes()))
    {
        // a note a hair early (humanized) belongs to the bar it leads into
        const int bar = (int) std::floor ((n->getStartBeat().inBeats() + 0.125) / bpb);
        if (bar >= totalBars || replace[(size_t) bar])
            seq.removeNote (*n, &um);
    }

    if (auto* arr = notes.getArray())
        for (int i = 0; i + 2 < arr->size(); i += 3)
        {
            const double beat = std::max (0.0, (double) (*arr)[i]);
            const int note = (int) (*arr)[i + 1], vel = juce::jlimit (1, 127, (int) (*arr)[i + 2]);
            const int bar = (int) std::floor ((beat + 0.125) / bpb);
            if (bar < totalBars && replace[(size_t) bar])
                seq.addNote (note, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (0.25), vel, 0, &um);
        }

    markChanged();
    return getState();
}

juce::var Session::setDrumBrushes (const juce::String& trackId, bool brushes)
{
    if (auto t = findTrack (trackId))
        if (auto dp = drumPluginOf (*t))
        {
            dp->brushes = brushes;
            markChanged();
        }

    return getState();
}

juce::var Session::selectTake (const juce::String& clipId)
{
    auto clip = te::findClipForID (*edit, te::EditItemID::fromString (clipId));

    if (clip != nullptr && clip->getClipTrack() != nullptr && ! isRecording())
    {
        room99::comp::play (*clip->getClipTrack(), *clip);
        markChanged();
    }

    return getState();
}

/** Takes a recording out of the song. Its WAV stays in the project folder, so undo can bring it back.
    If it was silencing other takes of the same part, the newest of them plays again. */
juce::var Session::removeClip (const juce::String& clipId)
{
    te::Clip::Ptr clip (te::findClipForID (*edit, te::EditItemID::fromString (clipId)));
    auto track = clip != nullptr ? clip->getClipTrack() : nullptr;

    if (track == nullptr || track->state.getProperty (kindProperty, kindMine).toString() != kindMine || ! canChangeStructure())
        return getState();

    if (isRecording())
    {
        toast (text ("Termina de grabar antes de borrar una toma."));
        return getState();
    }

    edit->getUndoManager().beginNewTransaction();
    room99::comp::remove (*track, *clip);
    markChanged();
    return getState();
}

/** Moves a recording earlier or later. What would fall before 0:00 is hidden, not lost:
    it comes back when the take moves to the right again. */
juce::var Session::moveClip (const juce::String& clipId, double seconds, const juce::String& toTrackId)
{
    te::Clip::Ptr clip (te::findClipForID (*edit, te::EditItemID::fromString (clipId)));
    auto track = clip != nullptr ? clip->getClipTrack() : nullptr;

    if (track == nullptr || track->state.getProperty (kindProperty, kindMine).toString() != kindMine
         || ! std::isfinite (seconds) || ! canChangeStructure())
        return getState();

    if (isRecording())
    {
        toast (text ("Termina de grabar antes de mover una toma."));
        return getState();
    }

    const auto pos = clip->getPosition();
    const double start = pos.getStart().inSeconds(), offset = pos.getOffset().inSeconds();
    // What is hidden before 0:00. A start that was trimmed on purpose stays trimmed.
    const double hidden = start < 1.0e-4 ? std::max (0.0, offset - (double) clip->state.getProperty (trimmedProperty, 0.0)) : 0.0;
    const double origin = start - hidden + seconds;      // where the audio begins, maybe before 0:00
    const double newHidden = std::max (0.0, -origin);
    const double newLength = pos.getLength().inSeconds() + hidden - newHidden;

    if (newLength < 0.1)
        return getState();

    const auto newStart = te::TimePosition::fromSeconds (std::max (0.0, origin));

    const te::ClipPosition position { { newStart, te::TimeDuration::fromSeconds (newLength) },
                                      te::TimeDuration::fromSeconds (offset - hidden + newHidden) };
    auto to = toTrackId.isNotEmpty() ? findTrack (toTrackId) : nullptr;

    if (toTrackId.isNotEmpty() && (to == nullptr || to->state.getProperty (kindProperty, kindMine).toString() != kindMine))
        return getState();

    edit->getUndoManager().beginNewTransaction();

    if (to != nullptr && to != track)
    {
        if (! room99::comp::moveTo (*track, *clip, *to, position))
            toast (text ("No pude pasar la toma a esa pista."), true);
    }
    else
    {
        room99::comp::move (*track, *clip, position);
    }

    markChanged();
    return getState();
}

juce::var Session::moveTrack (const juce::String& trackId, const juce::String& beforeId)
{
    auto t = findTrack (trackId), before = findTrack (beforeId);
    auto fixed = [&] (te::AudioTrack* x) { return x == maquetaTrack() || x->state.hasProperty (stemProperty); };

    if (t == nullptr || t == before || fixed (t) || (beforeId.isNotEmpty() && (before == nullptr || fixed (before))) || ! canChangeStructure())
        return getState();

    if (isRecording())
    {
        toast (text ("Termina de grabar antes de mover una pista."));
        return getState();
    }

    auto last = te::getAudioTracks (*edit).getLast();

    if (before == nullptr && last == t)
        return getState();

    edit->getUndoManager().beginNewTransaction();
    edit->moveTrack (t, before != nullptr ? te::TrackInsertPoint (*before, true) : te::TrackInsertPoint (*last, false));
    markChanged();
    return getState();
}

/** Drags an edge of a recording: the new start and end, in seconds of the song. The audio stays where it
    is and nothing is erased from the WAV, so the edge can be dragged back out. */
juce::var Session::trimClip (const juce::String& clipId, double newStart, double newEnd)
{
    te::Clip::Ptr clip (te::findClipForID (*edit, te::EditItemID::fromString (clipId)));
    auto track = clip != nullptr ? clip->getClipTrack() : nullptr;

    if (track == nullptr || track->state.getProperty (kindProperty, kindMine).toString() != kindMine
         || ! std::isfinite (newStart) || ! std::isfinite (newEnd) || ! canChangeStructure())
        return getState();

    if (isRecording())
    {
        toast (text ("Termina de grabar antes de recortar una toma."));
        return getState();
    }

    const auto pos = clip->getPosition();
    const double origin = pos.getStart().inSeconds() - pos.getOffset().inSeconds();   // where the WAV begins
    const double end = std::min (newEnd, origin + recordedLength (*clip));
    const double start = std::max ({ newStart, origin, 0.0 });

    if (end - start < 0.05)
        return getState();

    edit->getUndoManager().beginNewTransaction();
    room99::comp::trim (*track, *clip, start, end);
    markChanged();
    return getState();
}

/** "Que protagonice": how many dB the rest of the song steps back while this take plays. void = no longer. */
juce::var Session::setSpotlight (const juce::String& clipId, const juce::var& amounts)
{
    te::Clip::Ptr clip (te::findClipForID (*edit, te::EditItemID::fromString (clipId)));
    auto track = clip != nullptr ? clip->getClipTrack() : nullptr;

    if (track == nullptr || track->state.getProperty (kindProperty, kindMine).toString() != kindMine || ! canChangeStructure())
        return getState();

    if (isRecording())
    {
        toast (text ("Termina de grabar antes de cambiar quién protagoniza."));
        return getState();
    }

    auto& um = edit->getUndoManager();
    um.beginNewTransaction();

    if (amounts.isObject())
    {
        auto* o = new juce::DynamicObject();
        for (auto* k : { "mine", "voice", "guitars", "band" })
            o->setProperty (k, juce::jlimit (-24.0, 0.0, std::round ((double) amounts[k] * 2.0) / 2.0));
        clip->state.setProperty (room99::fx::Spotlight::property, juce::JSON::toString (juce::var (o), true), &um);
    }
    else
    {
        clip->state.removeProperty (room99::fx::Spotlight::property, &um);
    }

    markChanged();
    return getState();
}

/** How long a clip takes to come in and to die away, in seconds. The maqueta's parts follow it. */
juce::var Session::setFades (const juce::String& clipId, double in, double out)
{
    te::Clip::Ptr clip (te::findClipForID (*edit, te::EditItemID::fromString (clipId)));
    auto audio = dynamic_cast<te::AudioClipBase*> (clip.get());
    auto track = audio != nullptr ? audio->getClipTrack() : nullptr;

    if (track == nullptr || ! std::isfinite (in) || ! std::isfinite (out) || ! canChangeStructure())
        return getState();

    if (isRecording())
    {
        toast (text ("Termina de grabar antes de cambiar la entrada o la salida."));
        return getState();
    }

    const double length = audio->getPosition().getLength().inSeconds();
    in  = juce::jlimit (0.0, length, in);
    out = juce::jlimit (0.0, length - in, out);

    auto set = [&] (te::AudioClipBase& c)
    {
        c.setFadeOut ({});   // so the engine doesn't squeeze the new one against the old one
        c.setFadeIn  (te::TimeDuration::fromSeconds (in));
        c.setFadeOut (te::TimeDuration::fromSeconds (out));
    };

    edit->getUndoManager().beginNewTransaction();
    set (*audio);

    if (track->state.hasProperty (maquetaProperty))
        for (auto t : te::getAudioTracks (*edit))
            if (t->state.hasProperty (stemProperty))
                for (auto c : t->getClips())
                    if (auto part = dynamic_cast<te::AudioClipBase*> (c))
                        set (*part);

    if (track->state.getProperty (kindProperty, kindMine).toString() == kindMine)
        room99::comp::softenCuts (*track);

    markChanged();
    return getState();
}

/** Cuts a recording in two at `seconds` of the song. Both pieces play as before until one is moved or deleted. */
juce::var Session::splitClip (const juce::String& clipId, double seconds)
{
    te::Clip::Ptr clip (te::findClipForID (*edit, te::EditItemID::fromString (clipId)));
    auto track = clip != nullptr ? clip->getClipTrack() : nullptr;

    if (track == nullptr || track->state.getProperty (kindProperty, kindMine).toString() != kindMine
         || ! std::isfinite (seconds) || ! canChangeStructure())
        return getState();

    if (isRecording())
    {
        toast (text ("Termina de grabar antes de cortar una toma."));
        return getState();
    }

    const auto at = te::TimePosition::fromSeconds (seconds);
    const auto range = clip->getEditTimeRange();

    if (seconds < range.getStart().inSeconds() + 0.05 || seconds > range.getEnd().inSeconds() - 0.05)
        return getState();

    edit->getUndoManager().beginNewTransaction();

    if (auto piece = track->splitClip (*clip, at))
        piece->state.setProperty (trimmedProperty, piece->getPosition().getOffset().inSeconds(), &edit->getUndoManager());

    room99::comp::softenCuts (*track);
    markChanged();
    return getState();
}

/** From `start` to `end` (seconds of the song) this take sounds and the others of its track don't.
    The rest stays as it was, and every take keeps its audio. */
juce::var Session::chooseTake (const juce::String& clipId, double start, double end)
{
    te::Clip::Ptr clip (te::findClipForID (*edit, te::EditItemID::fromString (clipId)));
    auto track = clip != nullptr ? clip->getClipTrack() : nullptr;

    if (track == nullptr || track->state.getProperty (kindProperty, kindMine).toString() != kindMine
         || ! std::isfinite (start) || ! std::isfinite (end) || ! canChangeStructure())
        return getState();

    if (isRecording())
    {
        toast (text ("Termina de grabar antes de escoger una toma."));
        return getState();
    }

    edit->getUndoManager().beginNewTransaction();

    if (room99::comp::choose (*track, *clip, start, end))
        markChanged();

    return getState();
}

void Session::backup()
{
    if (edit != nullptr && ! edit->hasChangedSinceSaved())
        backupFolder (sessionFolder);
}

juce::var Session::listBackups (const juce::String& project)
{
    const juce::File root (ROOM99_SESSIONS_DIR);
    auto folder = root.getChildFile (juce::File::createLegalFileName (project));
    juce::Array<juce::var> list;

    if (project.isNotEmpty() && folder.getParentDirectory() == root)
        for (auto& f : backupsOf (folder))
            list.add (makeObject ({ { "file", f.getFileName() },
                                    { "modified", (double) f.getLastModificationTime().toMilliseconds() } }));
    return list;
}

juce::var Session::restoreBackup (const juce::String& project, const juce::String& backupFile)
{
    const juce::File root (ROOM99_SESSIONS_DIR);
    auto folder = root.getChildFile (juce::File::createLegalFileName (project));
    auto source = folder.getChildFile ("respaldos").getChildFile (juce::File::createLegalFileName (backupFile));

    if (project.isEmpty() || folder.getParentDirectory() != root || ! source.existsAsFile())
        return makeObject ({ { "error", text ("No encontré ese respaldo.") } });

    const bool isOpen = folder == sessionFolder;
    if (isOpen && ! canSwitchProject())
        return makeObject ({ { "error", text ("Ahora no se puede restaurar.") } });

    if (isOpen)
        closeSession();

    // The chosen copy goes aside first: backing up what's there now (it can be brought back too)
    // keeps the last 20, and the one it drops may be this one.
    juce::TemporaryFile chosen (folder.getChildFile ("sesion.tracktionedit"));
    bool copied = source.copyFileTo (chosen.getFile());

    if (copied)
    {
        backupFolder (folder);
        copied = chosen.overwriteTargetFileWithTemporary();
    }

    if (isOpen)
    {
        openSession (folder);
        emit ("lyrics", getLyrics());
    }

    if (! copied)
        return makeObject ({ { "error", text ("No se pudo restaurar el respaldo.") } });

    return makeObject ({ { "list", listBackups (project) }, { "state", getState() } });
}

//==============================================================================
bool Session::canChangeStructure()
{
    if (exporting)
    {
        toast (text ("Espera a que termine la exportación."));
        return false;
    }

    if (importing)
    {
        toast (text ("Espera a que terminen de copiarse las pistas."));
        return false;
    }

    if (cleaning)
    {
        toast (text ("Espera a que termine de procesarse la voz."));
        return false;
    }

    if (separating)
    {
        toast (text ("Espera a que la IA termine de separar la batería."));
        return false;
    }

    return true;
}

void Session::importOriginals (std::function<void (juce::var)> done)
{
    // One file chooser at a time; a second call just gets the state back.
    if (choosingFiles || ! canChangeStructure())
    {
        done (getState());
        return;
    }

    choosingFiles = true;
    chooser = std::make_unique<juce::FileChooser> (text ("Elige las pistas de la canción original"),
                                                   juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                   engine.getAudioFileFormatManager().readFormatManager.getWildcardForAllFormats()
                                                       + ";*.m4a;*.mp4;*.aac");

    auto flags = juce::FileBrowserComponent::openMode
               | juce::FileBrowserComponent::canSelectFiles
               | juce::FileBrowserComponent::canSelectMultipleItems;

    // The chooser is owned by this Session, so its callback can't outlive it.
    chooser->launchAsync (flags, [this, done] (const juce::FileChooser& fc)
    {
        choosingFiles = false;
        auto files = fc.getResults();

        if (files.isEmpty() || ! canChangeStructure())
        {
            done (getState());
            return;
        }

        // Copy into the session (so it keeps working if the originals move) off the message
        // thread: stems are big, and playback and the UI must keep going meanwhile.
        importing = true;
        auto folder = sessionFolder.getChildFile ("originales");

        ioPool.addJob ([files, folder, done, weak = juce::WeakReference<Session> (this)]
        {
            juce::Array<juce::File> copies;

            for (auto& source : files)
            {
                const bool decode = room99::needsDecoding (source);
                auto dest = folder.getNonexistentChildFile (source.getFileNameWithoutExtension(),
                                                            decode ? juce::String (".wav") : source.getFileExtension(), false);

                // If it can't be decoded, dest doesn't exist and addOriginal says so.
                if (decode)
                {
                    auto error = room99::decodeToWav (source, dest);
                    juce::Logger::writeToLog ("Import: decoded " + source.getFileName() + (error.isEmpty() ? " to WAV" : ": " + error));
                    copies.add (dest);
                }
                else
                {
                    copies.add (source.copyFileTo (dest) ? dest : source);
                }
            }

            juce::MessageManager::callAsync ([files, copies, done, weak]
            {
                if (auto* s = weak.get())
                {
                    s->importing = false;
                    s->finishImport (files, copies);
                    done (s->getState());
                }
            });
        });
    });
}

void Session::finishImport (const juce::Array<juce::File>& sources, const juce::Array<juce::File>& copies)
{
    for (int i = 0; i < sources.size(); ++i)
        addOriginal (sources.getReference (i), copies[i]);

    edit->state.removeProperty (songProperty, nullptr);   // another song: its map has to be worked out again

    save();
}

void Session::addOriginal (const juce::File& source, const juce::File& file)
{
    te::AudioFile audioFile (engine, file);

    if (! audioFile.isValid())
    {
        if (file != source)
            file.deleteFile();

        toast ("No pude abrir " + source.getFileName(), true);
        return;
    }

    auto all = te::getAudioTracks (*edit);
    auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, all.getLast()), nullptr);

    if (t == nullptr)
        return;

    t->setName (source.getFileNameWithoutExtension());
    t->state.setProperty (kindProperty, kindOriginal, nullptr);
    if (auto clip = t->insertWaveClip (t->getName(), file,
                                       { { {}, te::TimeDuration::fromSeconds (audioFile.getLength()) }, {} },
                                       false))
    {
        auto [pitch, speed] = originalSettings();
        applyOriginalSettings (*clip, pitch, speed);
    }
}

void Session::getPeaks (const juce::String& clipId, int numPoints, double from, double seconds,
                        std::function<void (juce::var)> done)
{
    auto clip = edit != nullptr ? dynamic_cast<te::WaveAudioClip*> (te::findClipForID (*edit, te::EditItemID::fromString (clipId)))
                                : nullptr;

    if (clip == nullptr || isShutDown)
    {
        done (juce::Array<juce::var>());
        return;
    }

    auto file   = clip->getOriginalFile();
    auto pos    = clip->getPosition();
    auto ratio  = clip->getSpeedRatio();   // seconds of file per second of song
    from        = juce::jlimit (0.0, pos.getLength().inSeconds(), from);
    auto length = pos.getLength().inSeconds() - from;
    if (seconds > 0) length = std::min (length, seconds);
    auto offset = (pos.getOffset().inSeconds() + from) * ratio;
    length *= ratio;
    auto points = juce::jlimit (8, 6000, numPoints);
    auto& formats = engine.getAudioFileFormatManager().readFormatManager;

    // The answer goes back through the message thread, and only if the Session is still there:
    // the completion talks to the browser, which goes away first when quitting. It leaves when the
    // job is destroyed, so a job dropped by closeSession answers too (with void: the UI asks again).
    struct Answer
    {
        std::function<void (juce::var)> done;
        juce::WeakReference<Session> session;
        juce::var peaks;

        ~Answer()
        {
            juce::MessageManager::callAsync ([done = std::move (done), session = session, peaks = peaks]
            {
                if (session != nullptr && ! session->isShutDown)
                    done (peaks);
            });
        }
    };

    auto answer = std::make_shared<Answer>();
    answer->done = std::move (done);
    answer->session = this;

    peakPool.addJob ([file, offset, length, points, &formats, answer]
    {
        auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();
        juce::Array<juce::var> peaks;
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

        if (reader != nullptr && reader->sampleRate > 0)
        {
            auto start = std::max ((juce::int64) 0, (juce::int64) (offset * reader->sampleRate));
            auto total = std::min ((juce::int64) (length * reader->sampleRate), reader->lengthInSamples - start);
            auto numChannels = juce::jmin (2, (int) reader->numChannels);
            peaks.ensureStorageAllocated (points);

            for (int i = 0; i < points; ++i)
            {
                if (job != nullptr && job->shouldExit())
                    return;

                float peak = 0.0f;

                if (total > 0)
                {
                    juce::Range<float> ranges[2];
                    const auto a = i * total / points, b = std::max (a + 1, (i + 1) * total / points);   // never drifts from the ruler
                    reader->readMaxLevels (start + a, b - a, ranges, numChannels);

                    for (int ch = 0; ch < numChannels; ++ch)
                        peak = juce::jmax (peak, ranges[ch].getEnd(), -ranges[ch].getStart());
                }

                peaks.add (juce::jlimit (0.0f, 1.0f, peak));
            }
        }

        answer->peaks = peaks;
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

void Session::exportWav (bool mp3, std::function<void (juce::var)> done)
{
    runExport (std::move (done), [mp3] (te::Edit& e, const juce::String& name, auto progress, auto finished)
    {
        room99::exporter::exportWav (e, name, mp3, std::move (progress), std::move (finished));
    });
}

void Session::exportClip (const juce::var& o, std::function<void (juce::var)> done)
{
    room99::clip::Options opts;
    opts.start = std::max (0.0, (double) o["start"]);
    opts.end = (double) o["end"];
    opts.title = o["title"].toString().trim();
    opts.subtitle = o["subtitle"].toString().trim();

    if (auto path = o["photo"].toString(); juce::File::isAbsolutePath (path))
        opts.photo = juce::File (path);

    if (opts.end - opts.start < 3.0 || opts.end - opts.start > 90.5)
    {
        done (makeObject ({ { "error", text ("El clip debe durar entre 3 y 90 segundos.") } }));
        return;
    }

    runExport (std::move (done), [opts] (te::Edit& e, const juce::String& name, auto progress, auto finished)
    {
        room99::exporter::exportClip (e, name, opts, std::move (progress), std::move (finished));
    });
}

void Session::pickPhoto (std::function<void (juce::var)> done)
{
    if (choosingFiles)
    {
        done ({});
        return;
    }

    choosingFiles = true;
    chooser = std::make_unique<juce::FileChooser> (text ("Elige la foto de fondo del clip"),
                                                   juce::File::getSpecialLocation (juce::File::userPicturesDirectory),
                                                   "*.jpg;*.jpeg;*.png");

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, done] (const juce::FileChooser& fc)
    {
        choosingFiles = false;
        auto f = fc.getResult();
        done (f.existsAsFile() ? makeObject ({ { "path", f.getFullPathName() }, { "name", f.getFileName() } }) : juce::var());
    });
}

juce::var Session::setMaster (const juce::var& changes)
{
    if (edit->isRendering())
        return makeObject ({ { "error", text ("Espera a que termine de medir o exportar.") } });

    room99::master::set (*edit, changes);
    markChanged();
    return getState();
}

void Session::calibrateMaster (bool choosePreset, std::function<void (juce::var)> done)
{
    if (edit->getTransport().isRecording() || importing || exporting)
    {
        done (makeObject ({ { "error", text ("Ahorita no se puede analizar: termina de grabar o exportar.") } }));
        return;
    }

    if (hasDrums (*edit) && room99::drums::kitProgress() < 1.0f)
    {
        done (makeObject ({ { "error", text ("Espera a que termine de cargar la batería.") } }));
        return;
    }

    // The renders use the Edit on another thread, like an export.
    exporting = true;
    auto weak = juce::WeakReference<Session> (this);

    room99::master::calibrate (*edit, choosePreset, [weak, done = std::move (done)] (juce::var result)
    {
        if (auto* s = weak.get())
        {
            s->exporting = false;
            s->markChanged();
            auto r = s->getState();
            r.getDynamicObject()->setProperty ("result", result);
            done (r);
        }
    });
}

void Session::runExport (std::function<void (juce::var)> done, const Starter& start)
{
    auto& tc = edit->getTransport();

    if (hasDrums (*edit) && room99::drums::kitProgress() < 1.0f)
    {
        done (makeObject ({ { "error", text ("Espera a que termine de cargar la batería.") } }));
        return;
    }

    if (tc.isRecording())
    {
        done (makeObject ({ { "error", "Termina de grabar antes de exportar." } }));
        return;
    }

    if (importing)
    {
        done (makeObject ({ { "error", text ("Espera a que terminen de copiarse las pistas.") } }));
        return;
    }

    tc.stop (false, false);
    save();

    // The export renders on another thread that uses the Edit, so quitting (and changing the
    // Edit's tracks) waits for it: see isExporting and canChangeStructure.
    exporting = true;
    auto weak = juce::WeakReference<Session> (this);

    start (*edit, sessionFolder.getFileName(),
                                 [weak] (double progress)
                                 {
                                     if (auto* s = weak.get())
                                         s->emit (ids::exportProgress, makeObject ({ { "progress", progress } }));
                                 },
                                 [weak, done = std::move (done)] (juce::var result)
                                 {
                                     // Without the Session, the page that asked is gone too.
                                     if (auto* s = weak.get())
                                     {
                                         s->exporting = false;
                                         done (result);
                                     }
                                 });
}

//==============================================================================
void Session::toast (const juce::String& message, bool isError)
{
    auto payload = makeObject ({ { "message", message }, { "kind", isError ? "error" : "info" } });

    if (uiReady)
        emit (ids::toast, payload);
    else
        pendingToasts.add (payload);
}

void Session::flushPendingToasts()
{
    for (auto& t : pendingToasts)
        emit (ids::toast, t);

    pendingToasts.clear();
}

void Session::save()
{
    if (edit == nullptr)
        return;

    te::EditFileOperations (*edit).save (false, true, false, [weak = juce::WeakReference<Session> (this)] (bool ok)
    {
        if (! ok)
            if (auto* s = weak.get())
                s->toast (text ("No se pudo guardar la sesión. ¿Hay espacio en el disco?"), true);
    });
}

void Session::saveNow (std::function<void (juce::var)> done)
{
    if (edit == nullptr || isRecording() || exporting)
    {
        done (makeObject ({ { "error", text ("Termina de grabar o exportar y guarda después.") } }));
        return;
    }

    te::EditFileOperations (*edit).save (false, true, false, [weak = juce::WeakReference<Session> (this), done = std::move (done)] (bool ok)
    {
        auto* s = weak.get();
        if (s == nullptr)
            return;

        const auto file = s->sessionFolder.getChildFile ("sesion.tracktionedit");
        if (! ok || ! file.existsAsFile())
        {
            done (makeObject ({ { "error", text ("No se pudo guardar el proyecto. ¿Hay espacio en el disco?") } }));
            return;
        }

        backupFolder (s->sessionFolder);
        done (makeObject ({ { "saved", (double) juce::Time::currentTimeMillis() } }));
    });
}

void Session::markChanged()
{
    for (auto t : te::getAudioTracks (*edit))   // a take with fades, or with the spotlight, may have just arrived
        if (room99::fx::FadePlugin::ensureOn (*t))
            holdUndoStep();   // one step with the change that asked for it

    ticksUntilSave = 60; // save about 2 s after the last change
}

void Session::requestState (int ticksFromNow)
{
    ticksUntilStateEmit = ticksUntilStateEmit < 0 ? ticksFromNow : std::min (ticksUntilStateEmit, ticksFromNow);
}

void Session::updateMeterClients()
{
    te::LevelMeasurer* input = nullptr;

    if (auto w = findWaveInput (currentInput))
        input = &w->levelMeasurer;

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

/** 30 times a second: the tick (reusing one object, no state building), a pending "state",
    and the autosave. */
void Session::timerCallback()
{
    if (edit == nullptr)
        return;

    updateMeterClients();

    float inputDb = -100.0f;

    for (int ch = 0; ch < inputMeterClient.getNumChannelsUsed(); ++ch)
        inputDb = std::max (inputDb, inputMeterClient.getAndClearAudioLevel (ch).dB);

    auto outL = outputMeterClient.getAndClearAudioLevel (0).dB;
    auto outR = outputMeterClient.getNumChannelsUsed() > 1 ? outputMeterClient.getAndClearAudioLevel (1).dB : outL;

    auto& tc = edit->getTransport();
    const bool playing = tc.isPlaying();
    auto position = tc.getPosition();

    // While playing, read the playhead itself: the transport only copies it 50 times a second,
    // which would make the 30 Hz position stutter.
    if (playing)
        if (auto ctx = tc.getCurrentPlaybackContext())
            position = ctx->getPosition();

    const auto loop = tc.getLoopRange();

    tickObject->setProperty (ids::playing,   playing);
    tickObject->setProperty (ids::recording, tc.isRecording());
    tickObject->setProperty (ids::position,  position.inSeconds());
    tickObject->setProperty (ids::looping,   (bool) tc.looping.get());
    tickObject->setProperty (ids::loopStart, loop.getStart().inSeconds());
    tickObject->setProperty (ids::loopEnd,   loop.getEnd().inSeconds());
    tickObject->setProperty (ids::inputDb,   inputDb);
    tickObject->setProperty (ids::outL,      outL);
    tickObject->setProperty (ids::outR,      outR);
    tickObject->setProperty ("master",       room99::master::meter (*edit));
    tickObject->setProperty ("kit",          hasDrums (*edit) ? juce::var (room99::drums::kitProgress()) : juce::var());

    emit (ids::tick, tickPayload);

    if (tuner.isEnabled())
    {
        tuner.setInput (currentInput);   // cheap; also follows device changes
        emit ("tuner", tuner.getReading());
    }

    if (ticksUntilStateEmit >= 0 && ticksUntilStateEmit-- == 0)
        emit (ids::state, getState());

    // Changes that don't come through markChanged (a pedal's own window, say) mark the Edit.
    if (--ticksUntilChangeCheck <= 0)
    {
        ticksUntilChangeCheck = 90;

        if (ticksUntilSave < 0 && edit->hasChangedSinceSaved())
            ticksUntilSave = 0;
    }

    // Never while recording (the take isn't in the Edit yet) or exporting; a save that comes
    // due then just waits.
    if (--ticksUntilBackup <= 0 && ! tc.isRecording() && ! exporting)
    {
        ticksUntilBackup = 30 * 60 * 10;   // every 10 minutes, if anything was saved since
        backup();
    }

    if (ticksUntilSave > 0)
        --ticksUntilSave;
    else if (ticksUntilSave == 0 && ! tc.isRecording() && ! exporting)
    {
        ticksUntilSave = -1;
        save();
    }
}

//==============================================================================
juce::String Session::deviceSignature() const
{
    auto& adm = engine.getDeviceManager().deviceManager;

    if (auto* d = adm.getCurrentAudioDevice())
        return d->getTypeName() + "|" + d->getName() + "|" + juce::String (d->getCurrentSampleRate())
                 + "|" + juce::String (d->getCurrentBufferSizeSamples());

    return {};
}

void Session::logAudioDevice() const
{
    auto& adm = engine.getDeviceManager().deviceManager;
    auto* d = adm.getCurrentAudioDevice();
    juce::String line ("Audio: tipo=" + adm.getCurrentAudioDeviceType()
                       + " dispositivo=" + (d != nullptr ? d->getName() : juce::String ("ninguno")));

    if (d != nullptr)
    {
        const auto sr = d->getCurrentSampleRate();
        const auto ms = [sr] (int samples) { return juce::String (sr > 0 ? 1000.0 * samples / sr : 0.0, 1); };

        line << " frecuencia=" << sr << " bufer=" << d->getCurrentBufferSizeSamples()
             << " latencia entrada=" << ms (d->getInputLatencyInSamples())
             << " ms salida=" << ms (d->getOutputLatencyInSamples()) << " ms";
    }

    line << " entradas=" << engine.getDeviceManager().getNumWaveInDevices();
    juce::Logger::writeToLog (line);
}

/** The juce::AudioDeviceManager changed: a device was opened, closed, unplugged or plugged in. */
void Session::audioDeviceChanged()
{
    const auto signature = deviceSignature();

    if (signature != lastDeviceSignature)
    {
        const bool hadDevice = lastDeviceSignature.isNotEmpty();
        lastDeviceSignature = signature;

        // Tracktion is about to rebuild its inputs, and that throws away a take in progress:
        // stop it first, which keeps it.
        if (isRecording())
            edit->getTransport().stop (false, false);

        logAudioDevice();

        auto* d = engine.getDeviceManager().deviceManager.getCurrentAudioDevice();

        if (d == nullptr)
            toast (text ("Se desconectó el dispositivo de audio. Conéctalo de nuevo o elige otro en la configuración de audio."), true);
        else if (! hadDevice)
            toast (text ("Audio listo: ") + d->getName());

        requestState (3);
    }

    reconnectPreferredDevice();
}

/** If the device the user chose (say, the USB mixer) was unplugged, JUCE falls back to another
    one. When the chosen one is plugged in again, go back to it. Only tried when the list of
    devices changes, so a device that refuses to open isn't retried in a loop. */
void Session::reconnectPreferredDevice()
{
    auto& adm = engine.getDeviceManager().deviceManager;
    auto xml = adm.createStateXml();

    if (xml == nullptr)
        return;

    const auto typeName = xml->getStringAttribute ("deviceType");
    juce::AudioIODeviceType* type = nullptr;

    for (auto* t : adm.getAvailableDeviceTypes())
        if (t->getTypeName() == typeName)
            type = t;

    if (type == nullptr)
        return;

    const auto outputs = type->getDeviceNames (false), inputs = type->getDeviceNames (true);
    const auto list = outputs.joinIntoString ("|") + "#" + inputs.joinIntoString ("|");

    if (list == lastDeviceList)
        return;

    lastDeviceList = list;

    const auto out = xml->getStringAttribute ("audioOutputDeviceName");
    const auto in  = xml->getStringAttribute ("audioInputDeviceName");
    const auto setup = adm.getAudioDeviceSetup();

    const bool usingIt = adm.getCurrentAudioDevice() != nullptr && adm.getCurrentAudioDeviceType() == typeName
                          && setup.outputDeviceName == out && setup.inputDeviceName == in;
    const bool available = (out.isEmpty() || outputs.contains (out)) && (in.isEmpty() || inputs.contains (in));

    if (usingIt || ! available || (out.isEmpty() && in.isEmpty()))
        return;

    juce::Logger::writeToLog ("Audio: the chosen device is back, reopening it");

    if (isRecording())
        edit->getTransport().stop (false, false);

    const auto numChannels = te::DeviceManager::defaultNumChannelsToOpen;
    adm.closeAudioDevice();
    adm.initialise (numChannels, numChannels, xml.get(), true);
}

void Session::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (edit == nullptr || isShutDown)
        return;

    auto& dm = engine.getDeviceManager();

    if (source == &dm.deviceManager)
    {
        audioDeviceChanged();
    }
    else if (source == &dm)
    {
        // Tracktion rebuilt its wave devices (new device, channels split, ...).
        splitInputsToMono();
        prepareInputs();
        restoreArmedTrack();
        requestState (3);
    }
}

/** Called once the take's file is closed and its clip is in the Edit. */
void Session::recordingFinished (te::InputDeviceInstance&, te::EditItemID, const juce::ReferenceCountedArray<te::Clip>& clips)
{
    for (auto c : clips)
        if (auto wc = dynamic_cast<te::WaveAudioClip*> (c))
            wc->setName (wc->getOriginalFile().getFileNameWithoutExtension());   // "Mi voz - toma 3"

    for (auto c : clips)
        if (auto track = c->getClipTrack())
            room99::comp::play (*track, *c);

    requestState (0);

    if (! clips.isEmpty())
        ticksUntilSave = 0;
}
