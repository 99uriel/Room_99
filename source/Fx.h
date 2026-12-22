#pragma once
#include <tracktion_engine/tracktion_engine.h>
#include "NamHost.h"

/*  Room 99's own pedals: an amp simulator (with cabinet) for guitar and bass played direct,
    a Neural Amp Modeler player for .nam amp profiles, and a noise gate. Register them before any Edit loads. */
namespace room99::fx
{
    namespace te = tracktion;

    void registerPlugins (te::Engine&);

    class AmpPlugin  : public te::Plugin
    {
    public:
        AmpPlugin (te::PluginCreationInfo);
        ~AmpPlugin() override;

        static const char* xmlTypeName;
        static const char* getPluginName()                  { return "Ampli 99"; }
        static juce::StringArray modelNames();              // Limpio, Crunch, Distorsión, Bajo

        juce::String getName() const override               { return "Ampli 99"; }
        juce::String getPluginType() override               { return xmlTypeName; }
        juce::String getShortName (int) override            { return "Ampli"; }
        juce::String getSelectableDescription() override    { return getName(); }
        int getNumOutputChannelsGivenInputs (int) override  { return 2; }
        BusLayout getBusses() const override                { return BusLayout::singleStereoInOut(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;

        juce::CachedValue<float> modelValue, gainValue, toneValue;
        te::AutomatableParameter::Ptr model, gain, tone;

    private:
        double sampleRate = 48000.0;
        int lastModel = -1;
        float lastTone = -1.0f;
        static constexpr int maxCh = 2;
        juce::IIRFilter inHp[maxCh], pre[maxCh], lowShelf[maxCh], highShelf[maxCh], scoop[maxCh],
                        cabHp[maxCh], cabRes[maxCh], cabMid[maxCh], cabLp1[maxCh], cabLp2[maxCh];
        void updateFilters (int m, float t);
    };


    /*  Ampli NAM: plays a Neural Amp Modeler profile (.nam) picked from the perfiles/ folder.
        The profile is chosen by file name (state property "profile"); it is loaded on the
        message thread and swapped in under a lock, so playback never waits for it. */
    class NamPlugin  : public te::Plugin
    {
    public:
        NamPlugin (te::PluginCreationInfo);
        ~NamPlugin() override;

        static const char* xmlTypeName;
        static const char* getPluginName()                  { return "Ampli NAM"; }
        static juce::File profilesFolder();
        static juce::Array<juce::File> profileFiles();      // *.nam in profilesFolder(), sorted by name

        juce::String getName() const override               { return "Ampli NAM"; }
        juce::String getPluginType() override               { return xmlTypeName; }
        juce::String getShortName (int) override            { return "NAM"; }
        juce::String getSelectableDescription() override    { return getName(); }
        int getNumOutputChannelsGivenInputs (int) override  { return 2; }
        BusLayout getBusses() const override                { return BusLayout::singleStereoInOut(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;

        juce::String status() const                         { return statusText; }   // profile name, or why it didn't load

        juce::CachedValue<juce::String> profileValue;
        juce::CachedValue<float> inputValue, outputValue, cabValue;
        te::AutomatableParameter::Ptr input, output, cab;

    private:
        juce::SpinLock lock;
        std::unique_ptr<room99::nam::Profile> profile;
        juce::String statusText, loadedName;
        double loadedRate = 0.0;
        int loadedBlock = 0;
        juce::IIRFilter cabHp, cabRes, cabMid, cabLp1, cabLp2;

        void reload();
        void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    };

    class GatePlugin  : public te::Plugin
    {
    public:
        GatePlugin (te::PluginCreationInfo);
        ~GatePlugin() override;

        static const char* xmlTypeName;
        static const char* getPluginName()                  { return "Noise Gate"; }

        juce::String getName() const override               { return "Noise Gate"; }
        juce::String getPluginType() override               { return xmlTypeName; }
        juce::String getShortName (int) override            { return "Gate"; }
        juce::String getSelectableDescription() override    { return getName(); }
        int getNumOutputChannelsGivenInputs (int) override  { return 2; }
        BusLayout getBusses() const override                { return BusLayout::singleStereoInOut(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;

        juce::CachedValue<float> thresholdValue, releaseValue;
        te::AutomatableParameter::Ptr threshold, release;

    private:
        double sampleRate = 48000.0;
        float env = 0.0f, gainNow = 0.0f;
        int holdLeft = 0;
        bool open = false;
    };

    /*  Doblador: two late copies of the track, one on each side, as if it had been sung three times.
        Each copy drifts a little in time (and so in pitch) on its own, so they never sound like an echo. */
    class DoublerPlugin  : public te::Plugin
    {
    public:
        DoublerPlugin (te::PluginCreationInfo);
        ~DoublerPlugin() override;

        static const char* xmlTypeName;
        static const char* getPluginName()                  { return "Doblador"; }

        juce::String getName() const override               { return "Doblador"; }
        juce::String getPluginType() override               { return xmlTypeName; }
        juce::String getShortName (int) override            { return "Doble"; }
        juce::String getSelectableDescription() override    { return getName(); }
        int getNumOutputChannelsGivenInputs (int) override  { return 2; }
        BusLayout getBusses() const override                { return BusLayout::singleStereoInOut(); }
        double getTailLength() const override               { return 0.07; }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;

        juce::CachedValue<float> levelValue, delayValue, widthValue, centreValue;
        te::AutomatableParameter::Ptr level, delay, width, centre;

    private:
        double sampleRate = 48000.0;
        std::vector<float> line;        // the last moments of the track, in mono
        int writePos = 0;
        double phase[4] {};             // two slow drifts per copy
        float bodyState[2] {};
        juce::SmoothedValue<float> levelNow, delayNow, widthNow, centreNow;
        float copyAt (float samplesAgo) const;
    };

    /*  "Que protagonice": while one take plays, the rest of the song steps back. The take keeps how much
        (dB, 0 or less) in its state, so it moves, splits and undoes with it. */
    struct Spotlight
    {
        double start, end;
        juce::String track;                                     // the one in front: it doesn't duck
        double mine = 0, voice = 0, guitars = 0, band = 0;      // my other tracks, the original's voice, its guitars, the rest

        static const juce::Identifier property;                 // on the clip: JSON { mine, voice, guitars, band }
        static std::vector<Spotlight> all (te::Edit&);          // of the takes that sound
        double depthFor (te::AudioTrack&) const;                // dB for that track; 0 = untouched
        static double decibelsAt (double seconds, double start, double end, double depth);   // eased in and out
    };

    /*  The takes' fades, once more after the pedals. A clip's own fade goes into the pedals, and a
        distorted amp or a compressor flattens it. It sits after the track's volume, it isn't a pedal
        (the user never sees it) and it reads the fades from the track's clips.
        It also lowers the track while another one has the spotlight. */
    class FadePlugin  : public te::Plugin
    {
    public:
        FadePlugin (te::PluginCreationInfo);
        ~FadePlugin() override;

        static const char* xmlTypeName;
        static const char* getPluginName()                  { return "Fundidos"; }
        /** Puts one on a track that has a take with fades, or that steps back for a spotlight. True if it had to. */
        static bool ensureOn (te::AudioTrack&);

        juce::String getName() const override               { return getPluginName(); }
        juce::String getPluginType() override               { return xmlTypeName; }
        juce::String getSelectableDescription() override    { return getName(); }
        int getNumOutputChannelsGivenInputs (int n) override { return n; }
        BusLayout getBusses() const override                { return BusLayout::singleStereoInOut(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void applyToBuffer (const te::PluginRenderContext&) override;

    private:
        struct Take { double start, end, in, out; };
        struct Ride { double start, end, depth; };
        std::vector<Take> takes;        // guarded by lock
        std::vector<Ride> rides;        // guarded by lock
        juce::SpinLock lock;
        float last = 1.0f;
        double lastEnd = -1.0;

        void readTakes();
        float gainAt (double seconds, bool recording) const;

        /** Hears the song's clips change. Its own object: te::Plugin already listens to its own state. */
        struct Watcher  : juce::ValueTree::Listener, juce::AsyncUpdater
        {
            explicit Watcher (FadePlugin& p) : owner (p) {}
            ~Watcher() override                             { cancelPendingUpdate(); song.removeListener (this); }
            void changed (const juce::ValueTree& v)         { if (te::Clip::isClipState (v)) triggerAsyncUpdate(); }
            void handleAsyncUpdate() override               { owner.readTakes(); }
            void valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier&) override { changed (v); }
            void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree& v) override             { changed (v); }
            void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree& v, int) override      { changed (v); }

            FadePlugin& owner;
            juce::ValueTree song;
        };

        Watcher watcher { *this };
    };
}
