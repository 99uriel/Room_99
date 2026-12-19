#pragma once

#include <tracktion_engine/tracktion_engine.h>
#include <juce_gui_extra/juce_gui_extra.h>

class Session;

/*  The "Asistente": a mix & master helper. Rule-based and offline (no cloud, no keys).
    See docs/ASISTENTE.md for the JSON shapes and how it plugs into MainComponent.

    Two halves, kept apart on purpose so an LLM could replace the second one later:
      1. analyse(): listens to the session (renders each audible track solo through its pedals and
         fader with Tracktion's EditRenderer, reads muted tracks straight from their clips' files),
         then measures loudness, peaks, dynamics, spectral balance, balances between tracks and the
         mix bus. Produces the "analysis" JSON.
      2. suggest(analysis): turns that JSON into the "report" JSON (summary + cards + suggestions,
         each suggestion with Spanish text and an `apply` payload). Pure function.
    apply(payload) then performs one suggestion with existing engine operations (track volume/pan,
    built-in pedals, and a built-in EQ + compressor + limiter chain on the Edit's master plugin list).

    Everything public runs on the message thread. The heavy work runs on the render thread and on
    one background thread; the audio thread is never touched beyond what a normal export does.
*/
namespace room99::assistant
{
    namespace te = tracktion;

    class Assistant  : private juce::Timer
    {
    public:
        /** Same signature as Session::Emitter: sends "assistantProgress" { progress, label } to the UI. */
        using Emitter = std::function<void (const juce::Identifier&, const juce::var&)>;

        Assistant (Session&, Emitter);
        ~Assistant() override;   // cancels a running analysis without calling its completion

        /** Analyses the whole session. `done` is called on the message thread with
            { analysis, report }, or { error: "<Spanish>" }, or { cancelled: true }. */
        void analyse (std::function<void (juce::var)> done);

        /** Stops a running analysis (its completion gets { cancelled: true }). */
        void cancel();

        /** True while an analysis is running: the export must not start then (both render the Edit). */
        bool isBusy() const noexcept        { return run != nullptr; }

        /** Applies one `apply` payload (or an array of them) from a suggestion.
            Returns { ok: true, message, undo, state } or { error }. `undo` is another payload. */
        juce::var apply (const juce::var& action);

    private:
        struct Run;

        Session& session;
        Emitter emit;
        std::shared_ptr<Run> run;
        juce::ThreadPool pool { juce::ThreadPoolOptions{}.withNumberOfThreads (4) };
        double lastProgress = 0.0;

        void step();
        void stepFinished (int job);
        void startRender (int trackIndex);   // -1 = the whole song through the master plugins
        void finish();
        void stopRun (bool callCompletion);
        juce::var applyOne (const juce::var& action);
        void timerCallback() override;

        static void continueLater (std::weak_ptr<Run>, int job);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Assistant)
    };

    /** The rule engine: analysis JSON in, report JSON out (see docs/ASISTENTE.md). No side effects. */
    juce::var suggest (const juce::var& analysis);
}
