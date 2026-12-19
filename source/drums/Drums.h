#pragma once
#include <tracktion_engine/tracktion_engine.h>

/*  The virtual drummer's instrument: the DRS Kit (DrumGizmo, CC-BY-4.0) played by a small
    sampler. Each hit was recorded with 13 mics; the first time, every hit is mixed down to
    stereo and cached next to the kit, so later starts only read the cache.

    Notes are General MIDI drums (36 kick, 38 snare, 42 closed hi-hat, ...). */
namespace room99::drums
{
    namespace te = tracktion;

    struct Piece { int note; const char* id; const char* name; const char* sticks; const char* brushes; };
    const std::vector<Piece>& pieces();

    void registerPlugin (te::Engine&);

    /** 0..1 while the kit loads, 1 when ready; -1 if the kit isn't installed. Starts loading if needed. */
    float kitProgress();
    juce::File kitFolder();

    class DrumPlugin  : public te::Plugin
    {
    public:
        DrumPlugin (te::PluginCreationInfo);
        ~DrumPlugin() override;

        static const char* xmlTypeName;
        static const char* getPluginName()                  { return "Bateria Room 99"; }

        juce::String getName() const override               { return juce::String::fromUTF8 ("Batería Room 99"); }
        juce::String getPluginType() override               { return xmlTypeName; }
        juce::String getShortName (int) override            { return "Drums"; }
        juce::String getSelectableDescription() override    { return getName(); }
        bool isSynth() override                             { return true; }
        bool takesMidiInput() override                      { return true; }
        bool takesAudioInput() override                     { return false; }
        bool producesAudioWhenNoAudioInput() override       { return true; }
        int getNumOutputChannelsGivenInputs (int) override  { return 2; }
        BusLayout getBusses() const override                { return BusLayout::singleStereoInOut(); }
        double getTailLength() const override               { return 4.0; }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override {}
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;

        juce::CachedValue<bool> brushes;   // escobillas en vez de baquetas

    private:
        struct Voice;
        std::vector<Voice> voices;
        double sampleRate = 48000.0;
        juce::Random random;
        std::array<int, 128> lastHit {};
        void start (int note, float velocity, int offset);
    };
}
