#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace room99::keydetect
{
    /** One piece of audio to analyse: a clip of a file placed on the timeline. */
    struct ClipSource
    {
        juce::File file;
        double offsetSeconds = 0.0;  // where the clip starts inside the file
        double lengthSeconds = 0.0;  // clip length; <= 0 means "to the end of the file"
        double startSeconds  = 0.0;  // where the clip sits on the timeline
        float gain = 1.0f;           // linear
    };

    /**
        "Detector de tonalidad": guesses the musical key of a song (e.g. "La menor").

        It mixes the given clips to mono at ~11 kHz, builds a tuned chromagram (FFT peaks
        weighted by how much they stand out from the local spectrum, folded onto 12 pitch
        classes with sub-harmonic summation), and correlates it with the Krumhansl-Kessler
        major/minor profiles for the 24 keys. It also looks at ~20 s windows to report
        sections when the song modulates. The result is the juce::var described in
        docs/TONALIDAD.md (KeyResult), or { error } / { cancelled: true }.

        Threading and lifetime:
        - Create, call and destroy it on the message thread.
        - analyse() returns at once; the work runs on the detector's own background thread.
          `progress` (0..1, throttled) and `done` are always called on the message thread.
        - Starting a new analysis, or cancel(), resolves the running one with { cancelled: true }.
        - The destructor cancels and waits (briefly) for the background thread; pending
          callbacks are then dropped without being called, so it is safe to destroy the
          owner (the Session) in the middle of an analysis. The worker never touches the
          Edit or the engine: it only reads the files listed in the ClipSources, with the
          detector's own AudioFormatManager.
    */
    class KeyDetector
    {
    public:
        using Done      = std::function<void (juce::var result)>;
        using Progress  = std::function<void (double progress)>;
        /** Called from the analysing thread with progress 0..1; return false to stop. */
        using KeepGoing = std::function<bool (double progress)>;

        KeyDetector();
        ~KeyDetector();

        void analyse (std::vector<ClipSource> sources, Done done, Progress progress = {});
        void cancel();
        bool isBusy() const noexcept        { return current != nullptr; }

        //==============================================================================
        /** Synchronous versions, callable from any thread (used by analyse() and by tests).
            They return the KeyResult var, { error }, or { cancelled: true }. */
        static juce::var analyseClips (const std::vector<ClipSource>&, juce::AudioFormatManager&,
                                       const KeepGoing& keepGoing = {});

        static juce::var analyseSignal (const float* mono, juce::int64 numSamples, double sampleRate,
                                        const KeepGoing& keepGoing = {});

    private:
        struct Job
        {
            std::atomic<bool> cancelled { false };
            std::atomic<juce::uint32> lastProgressMs { 0 };
        };

        std::shared_ptr<juce::AudioFormatManager> formats;
        std::shared_ptr<Job> current;
        Done currentDone;
        Progress currentProgress;

        juce::ThreadPool pool { juce::ThreadPoolOptions{}.withThreadName ("Room 99 tonalidad")
                                                         .withNumberOfThreads (1)
                                                         .withDesiredThreadPriority (juce::Thread::Priority::low) };

        void finish (const std::shared_ptr<Job>&, juce::var result);
        void report (const std::shared_ptr<Job>&, double progress);

        JUCE_DECLARE_WEAK_REFERENCEABLE (KeyDetector)
        JUCE_DECLARE_NON_COPYABLE (KeyDetector)
    };
}
