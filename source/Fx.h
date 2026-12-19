#pragma once
#include <tracktion_engine/tracktion_engine.h>

/*  Room 99's own pedals: an amp simulator (with cabinet) for guitar and bass played direct,
    and a noise gate. Register them before any Edit loads. */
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

    class GatePlugin  : public te::Plugin
    {
    public:
        GatePlugin (te::PluginCreationInfo);
        ~GatePlugin() override;

        static const char* xmlTypeName;
        static const char* getPluginName()                  { return "Puerta de ruido"; }

        juce::String getName() const override               { return "Puerta de ruido"; }
        juce::String getPluginType() override               { return xmlTypeName; }
        juce::String getShortName (int) override            { return "Puerta"; }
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
}
