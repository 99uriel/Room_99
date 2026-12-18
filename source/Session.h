#pragma once

#include <tracktion_engine/tracktion_engine.h>
#include <juce_gui_extra/juce_gui_extra.h>

namespace te = tracktion;

/**
    Owns the Tracktion engine and the open cover session (one Edit), and turns
    them into the plain JSON-like values described in docs/CONTRATO.md.

    Everything here runs on the message thread unless noted.
*/
class Session  : private juce::Timer,
                 private juce::ChangeListener
{
public:
    /** Sends an event to the UI ("tick", "state", "toast"). */
    using Emitter = std::function<void (const juce::Identifier&, const juce::var&)>;

    explicit Session (Emitter);
    ~Session() override;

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
    juce::var setSingMode (bool);

    void importOriginals (std::function<void (juce::var)> done);
    void getPeaks (const juce::String& clipId, int numPoints, std::function<void (juce::var)> done);
    void showAudioSettings();
    void exportWav (std::function<void (juce::var)> done);
    bool isExporting() const noexcept                       { return exporting; }

    void toast (const juce::String& message, bool isError = false);
    void save();

private:
    //==============================================================================
    Emitter emit;
    te::Engine engine;
    std::unique_ptr<te::Edit> edit;
    juce::File sessionFolder;

    juce::String currentInput;
    bool singMode = false;
    bool exporting = false;

    te::LevelMeasurer::Client inputMeterClient, outputMeterClient;
    juce::WeakReference<te::LevelMeasurer> meteredInput, meteredOutput;

    bool wasRecording = false;
    int ticksUntilStateEmit = -1, ticksUntilSave = -1;

    std::unique_ptr<juce::FileChooser> chooser;
    juce::ThreadPool peakPool { juce::ThreadPoolOptions{}.withNumberOfThreads (2) };

    //==============================================================================
    void openSession (const juce::File& folder);
    void createDefaultTracks();
    void splitInputsToMono();
    void prepareInputs();
    void armTrack (te::AudioTrack*);
    bool isArmed (te::AudioTrack&) const;
    te::InputDeviceInstance* findInputInstance (const juce::String& name) const;
    void addOriginal (const juce::File&);
    void updateMeterClients();
    void markChanged();

    juce::var trackToVar (te::AudioTrack&) const;
    juce::var deviceToVar() const;
    juce::Array<juce::var> inputNames() const;

    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Session)
};
