#pragma once

#include <tracktion_engine/tracktion_engine.h>
#include <juce_gui_extra/juce_gui_extra.h>

namespace te = tracktion;

/**
    Owns the Tracktion engine and the open cover session (one Edit), and turns
    them into the plain JSON-like values described in docs/CONTRATO.md.

    Everything here runs on the message thread. The only background work is reading
    peaks and copying imported files; their results come back to the message thread
    and are dropped if the Session has gone.
*/
#include "tuner/Tuner.h"
#include "keydetect/KeyDetector.h"

class Session  : private juce::Timer,
                 private juce::ChangeListener,
                 private te::TransportControl::Listener
{
public:
    /** Sends an event to the UI ("tick", "state", "toast", "exportProgress").
        The payload must be used (serialised) before the call returns: the tick object is reused. */
    using Emitter = std::function<void (const juce::Identifier&, const juce::var&)>;

    explicit Session (Emitter);
    ~Session() override;

    /** Stops the timer and cancels background jobs, so nothing calls back into the UI.
        Call it before destroying whatever the Emitter and the completions talk to. */
    void shutdown();

    room99::Tuner& getTuner() noexcept                      { return tuner; }
    void detectKey (const juce::var& trackIds, std::function<void (juce::var)> done);

    const juce::File& getSessionFolder() const noexcept    { return sessionFolder; }
    juce::var getLyrics() const;
    void setLyrics (const juce::String&);

    te::Engine& getEngine() noexcept                        { return engine; }
    te::AudioTrack* findTrack (const juce::String& trackId) const;

    //==============================================================================
    juce::var getState();
    juce::var getTransport();

    juce::var transport (const juce::String& action, const juce::var& a, const juce::var& b, const juce::var& c);
    juce::var setTrack (const juce::String& trackId, const juce::String& prop, const juce::var& value);
    juce::var addTrack (const juce::String& name);
    juce::var removeTrack (const juce::String& trackId);
    juce::var setInput (const juce::String& inputName);
    juce::var getOutputs() const;
    juce::var setOutput (const juce::String& outputName);
    juce::var setSingMode (bool);

    /** Projects are folders in sesiones/ holding sesion.tracktionedit, newest first:
        [{ name, modified (ms), current }]. */
    juce::var listProjects();
    juce::var openProject (const juce::String& name);   // returns state, or { error }
    juce::var newProject (const juce::String& name);    // creates a unique folder and opens it
    juce::var deleteProject (const juce::String& name); // moves it to the Recycle Bin; not the open one
    juce::var renameProject (const juce::String& from, const juce::String& to); // { list, state } or { error }

    /** Ctrl+Z / Ctrl+Y over the Edit's own undo history. Returns state. */
    juce::var undo (bool redo);
    /** { mode: "off"|"rec"|"always", bpm, countIn: 0|1|2 bars }; any key may be missing. Returns state. */
    juce::var setMetronome (const juce::var& settings);
    /** The song's master (see master::set). Returns state. */
    juce::var setMaster (const juce::var& changes);
    /** Renders the song to set the master's gain (and with choosePreset, its preset). done gets state plus { result }. */
    void calibrateMaster (bool choosePreset, std::function<void (juce::var)> done);
    /** { pitch: semitones -6..6, speed: 0.5..1.0 } for every original track. Returns state. */
    juce::var setOriginal (const juce::var& settings);
    /** Cleans a take's voice into a new take over it (the original stays, muted).
        options { noise, echo, level, strength 0..2 }; done gets state plus { clip } or { error }. */
    void cleanVoice (const juce::String& clipId, const juce::var& options, std::function<void (juce::var)> done);
    /** Tunes a take's voice into a new take over it, like cleanVoice.
        options { tonic -1..11 (-1 = every note), minor, tuningCents, strength 0..2 }; done gets state plus
        { clip, result: { step, before, after, centsBefore, centsAfter } } or { error }. */
    void tuneVoice (const juce::String& clipId, const juce::var& options, std::function<void (juce::var)> done);
    /** Keeps the take made by cleanVoice or tuneVoice, as one undo step. Returns state. */
    juce::var keepTake (const juce::String& clipId);
    /** Removes a take made by cleanVoice or tuneVoice and plays the original again. Returns state. */
    juce::var discardCleaned (const juce::String& cleanClipId, const juce::String& originalClipId);
    bool isCleaning() const noexcept                        { return cleaning; }
    /** Virtual drums (docs/CONTRATO.md): a track that plays the DRS Kit from a MIDI clip. */
    juce::var addDrumTrack();
    /** { bar, bars, steps, brushes, cells: [[note, step, velocity]] } for one bar (0-based). */
    juce::var getDrumBar (const juce::String& trackId, int bar);
    /** velocity 0 removes the hit. Returns the bar like getDrumBar. */
    juce::var setDrumHit (const juce::String& trackId, int bar, int step, int note, int velocity);
    juce::var copyDrumBar (const juce::String& trackId, int fromBar, int toBar);
    juce::var setDrumBrushes (const juce::String& trackId, bool brushes);
    /** Listens to the originals for the drummer: tempo, first bar, energy per bar, and a copy
        of the drum stem if there is one (see drums/SongAnalysis.h). Emits "drumProgress". */
    void analyzeSong (std::function<void (juce::var)> done);
    /** The song map the UI worked out (docs/CONTRATO.md, `song`), kept with the project at the song's own speed. Returns state. */
    juce::var setSong (const juce::var& song);
    juce::var songToVar() const;
    /** The maqueta: the song everything is recorded over, pinned at the top of the list. */
    te::AudioTrack* maquetaTrack() const;
    te::WaveAudioClip* maquetaClip() const;
    /** AI (Demucs): splits the maqueta into 7 parts (voz, guitarra rítmica y lead, bajo, batería,
        piano, otros), each an original track (room99Stem) routed into the maqueta, whose own clip
        is then muted. Emits "separateProgress". Returns state plus leadShare (0..1). */
    void separateSong (std::function<void (juce::var)> done);
    /** Back to the whole song: removes the parts and unmutes the maqueta's clip. */
    juce::var removeStems();
    /** The generator's plan (sections, style, locks...), kept as JSON text on the track. */
    juce::var setDrumPlan (const juce::String& trackId, const juce::String& plan);
    /** Sets the clip to totalBars bars, replaces the notes of the listed bars with notes
        ([beat, note, velocity] flattened, beats from the clip's start). One undo step. */
    juce::var writeDrumBars (const juce::String& trackId, int totalBars, const juce::var& bars, const juce::var& notes,
                             double startSeconds = -1.0);
    /** Plays this take and mutes the takes it overlaps on its track. Returns state. */
    juce::var selectTake (const juce::String& clipId);
    /** Plays this take only from start to end, over the others. Returns state. */
    juce::var chooseTake (const juce::String& clipId, double start, double end);
    juce::var removeClip (const juce::String& clipId);
    /** Moves a take in time and, with a track id, to that track (one of the user's own). */
    juce::var moveClip (const juce::String& clipId, double seconds, const juce::String& toTrackId = {});
    /** Puts a track right before another one, or last with an empty id. The maqueta always goes first. */
    juce::var moveTrack (const juce::String& trackId, const juce::String& beforeId);
    /** The save button: writes the project now, with a copy in respaldos/. done gets { saved (ms) } or { error }. */
    void saveNow (std::function<void (juce::var)> done);
    juce::var trimClip (const juce::String& clipId, double start, double end);
    juce::var splitClip (const juce::String& clipId, double seconds);
    juce::var setSpotlight (const juce::String& clipId, const juce::var& amounts);
    juce::var setFades (const juce::String& clipId, double in, double out);
    /** Copies of sesion.tracktionedit in <project>/respaldos, newest first: [{ file, modified }]. */
    juce::var listBackups (const juce::String& project);
    /** Puts a backup back (after backing up the current file). Returns { list, state } or { error }. */
    juce::var restoreBackup (const juce::String& project, const juce::String& backupFile);

    void importOriginals (std::function<void (juce::var)> done);
    void getPeaks (const juce::String& clipId, int numPoints, double from, double seconds,
                   std::function<void (juce::var)> done);
    void showAudioSettings();
    void exportWav (bool mp3, std::function<void (juce::var)> done);
    /** { start, end, title, subtitle, photo } → vertical MP4 for social apps; done like exportWav. */
    void exportClip (const juce::var& options, std::function<void (juce::var)> done);
    /** Open dialog for a jpg/png: { path, name }, or void if cancelled. */
    void pickPhoto (std::function<void (juce::var)> done);

    bool isExporting() const noexcept                       { return exporting; }
    bool isImporting() const noexcept                       { return importing; }

    /** False (after telling the user why) while the Edit mustn't change shape: during an export or an import. */
    bool canChangeStructure();

    void toast (const juce::String& message, bool isError = false);
    void save();

    /** Schedules an autosave a couple of seconds after the last change. */
    void markChanged();

private:
    //==============================================================================
    Emitter emit;
    te::Engine engine;
    room99::Tuner tuner { engine };
    std::unique_ptr<te::Edit> edit;
    juce::File sessionFolder;

    juce::String currentInput;          // Tracktion's device name, e.g. "Input channel 1"
    te::EditItemID armedTrackId;        // the track the user armed, kept across device changes
    bool singMode = false;
    using TakeWork = std::function<juce::String (juce::AudioFormatManager&, const juce::File& source, double offset, double length,
                                                 const juce::File& dest, std::function<bool()> shouldStop, juce::var& result)>;
    void processTake (const juce::String& clipId, const juce::String& suffix, TakeWork, std::function<void (juce::var)> done);
    std::unique_ptr<te::Edit::UndoTransactionInhibitor> takePreview;   // a processed take waiting to be kept or discarded
    void addStems (te::WaveAudioClip&, const juce::File& dir);
    void holdUndoStep();
    bool exporting = false, importing = false, cleaning = false, analysing = false, separating = false, choosingFiles = false, isShutDown = false;

    te::LevelMeasurer::Client inputMeterClient, outputMeterClient;
    juce::WeakReference<te::LevelMeasurer> meteredInput, meteredOutput;

    int ticksUntilStateEmit = -1, ticksUntilSave = -1, ticksUntilChangeCheck = 0;
    juce::DynamicObject::Ptr tickObject { new juce::DynamicObject() };
    juce::var tickPayload { tickObject.get() };

    bool uiReady = false;
    juce::Array<juce::var> pendingToasts;   // toasts raised before the page asked for its first state

    juce::String lastDeviceSignature, lastDeviceList;

    std::unique_ptr<juce::FileChooser> chooser;
    room99::keydetect::KeyDetector keyDetector;
    juce::ThreadPool peakPool { juce::ThreadPoolOptions{}.withThreadName ("Room 99 peaks").withNumberOfThreads (2) };
    juce::ThreadPool ioPool   { juce::ThreadPoolOptions{}.withThreadName ("Room 99 import").withNumberOfThreads (1) };

    //==============================================================================
    int ticksUntilBackup = 0;

    using Starter = std::function<void (te::Edit&, const juce::String& sessionName,
                                        std::function<void (double)> progress, std::function<void (juce::var)> done)>;
    void runExport (std::function<void (juce::var)> done, const Starter&);

    void openSession (const juce::File& folder);
    void backup();
    std::pair<float, double> originalSettings() const;
    void applyOriginalSettings (te::AudioClipBase&, float pitch, double speed);
    juce::var metronomeToVar() const;
    void closeSession();
    bool canSwitchProject();
    void createDefaultTracks();
    void preferLowLatencyDevice();
    void splitInputsToMono();
    void prepareInputs();
    void restoreArmedTrack();
    bool armTrack (te::AudioTrack*);
    bool isArmed (te::AudioTrack&) const;
    bool isRecording() const;
    te::WaveInputDevice* findWaveInput (const juce::String& deviceName) const;
    te::InputDeviceInstance* findInputInstance (const juce::String& deviceName) const;
    void finishImport (const juce::Array<juce::File>& sources, const juce::Array<juce::File>& copies);
    void addOriginal (const juce::File& source, const juce::File& copy);
    void updateMeterClients();
    void requestState (int ticksFromNow);
    void flushPendingToasts();

    void audioDeviceChanged();
    void reconnectPreferredDevice();
    juce::String deviceSignature() const;
    void logAudioDevice() const;

    juce::var trackToVar (te::AudioTrack&) const;
    juce::var deviceToVar() const;
    juce::Array<juce::var> inputNames() const;

    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void recordingFinished (te::InputDeviceInstance&, te::EditItemID, const juce::ReferenceCountedArray<te::Clip>&) override;

    JUCE_DECLARE_WEAK_REFERENCEABLE (Session)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Session)
};
