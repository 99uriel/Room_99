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
}
