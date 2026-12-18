#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <atomic>
#include <memory>
#include <vector>

namespace room99
{

/**
    Chromatic tuner ("Afinador") for one input of the audio device.

    How it works
    - While enabled, the tuner adds itself as an extra juce::AudioIODeviceCallback on the
      engine's juce::AudioDeviceManager (next to Tracktion's own DeviceManager). It does not
      depend on the Edit, on arming a track or on the playback context, so it keeps working
      while stopped, playing, recording or exporting.
    - The audio callback copies the channel(s) of the chosen WaveInputDevice (same channel
      mapping Tracktion uses to record: ChannelIndex::indexInDevice) into a lock-free
      single-reader/single-writer FIFO, and writes silence to its own output buffers (JUCE sums
      every callback's output). Nothing is allocated or locked there.
    - A background thread ("Room99 afinador") drains the FIFO ~30 times per second, filters
      (40 Hz high-pass, 5 kHz low-pass, decimation to ~44-48 kHz), applies an RMS gate, runs
      YIN with multi-period refinement (60-1500 Hz) and smooths the result (median of 5
      frames, light exponential smoothing, note hysteresis, short hold).
    - getReading() only copies the latest published result and turns it into a juce::var.

    Threading
    - Constructor, destructor, setInput, setEnabled, setReferenceHz, getReading: message thread.
    - The audio thread only touches atomics and the FIFO. getReading takes a mutex shared with
      the analysis thread only (held for a struct copy), never with the audio thread.
    - setEnabled (false) blocks until the current audio callback returns and the analysis thread
      stops (a few ms at most).
    - The tuner must be destroyed before the te::Engine (declare it after the engine).

    Reading (juce::var, see docs/AFINADOR.md):
      { active, note: "La", octave: 4, noteName: "A4", cents: -12.3, hz: 438.2, inTune, reference: 440 }
*/
class Tuner  : private juce::AudioIODeviceCallback,
               private juce::Thread
{
public:
    explicit Tuner (tracktion::Engine&);
    ~Tuner() override;

    /** Chooses the input to listen to, by WaveInputDevice name (e.g. "Mixer 1").
        Cheap and idempotent: it re-resolves the device channels every call, so calling it on
        every UI tick also follows device changes. */
    void setInput (const juce::String& inputName);

    /** Starts or stops listening. While off it costs nothing (no audio callback, no thread). */
    void setEnabled (bool shouldBeEnabled);
    bool isEnabled() const noexcept                 { return enabled; }

    /** Concert pitch for A4, clamped to 430..450 Hz (default 440). */
    void setReferenceHz (double hz);
    double getReferenceHz() const noexcept          { return referenceHz.load (std::memory_order_relaxed); }

    /** Latest reading, for the "tuner" event (~30 Hz). */
    juce::var getReading() const;

    /** Pitch detection and smoothing, defined in Tuner.cpp. */
    struct Analysis;

private:
    //==============================================================================
    tracktion::Engine& engine;
    juce::String inputName;
    bool enabled = false;

    std::unique_ptr<Analysis> analysis;

    // Audio thread -> analysis thread
    juce::AbstractFifo fifo { 1 << 16 };
    std::vector<float> fifoData;
    std::atomic<int> channelPair { 0 };   // (first + 1) | (second + 1) << 16, device channel indexes; 0 = none
    std::atomic<double> deviceRate { 0.0 };
    std::atomic<bool> deviceRestarted { false };
    std::atomic<double> referenceHz { 440.0 };

    void resolveChannels();

    void run() override;

    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Tuner)
};

} // namespace room99
