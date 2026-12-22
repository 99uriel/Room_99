#pragma once
#include <tracktion_engine/tracktion_engine.h>
#include <juce_gui_extra/juce_gui_extra.h>

/*  The "pedals": the effects chain of each track, as described in docs/CONTRATO.md.

    A pedal is a user effect on an AudioTrack: one of the built-in Tracktion effects listed in
    PedalType[] or a VST3. The track's own VolumeAndPan / LevelMeter plugins are never pedals.
    Everything here must be called on the message thread. Functions that receive an id that
    doesn't exist on the track return an empty Pedal (void var) or an empty Pedal[].
*/
namespace room99::pedals
{
    namespace te = tracktion;

    /** UIBehaviour that can show external plugin (VST3) editor windows. The core passes it to te::Engine's constructor. */
    std::unique_ptr<te::UIBehaviour> makeUIBehaviour();

    juce::var list (te::AudioTrack&);                       // Pedal[]  (user pedals only: skip the track's VolumeAndPan and LevelMeter plugins and anything else that is not a user effect)
    juce::var available (te::Engine&);                      // PedalType[]: built-ins + VST3 already known to the engine's KnownPluginList
    juce::var add (te::AudioTrack&, const juce::String& type);              // inserts before the track's volume/pan plugin, returns Pedal[]
    juce::var setParam (te::AudioTrack&, const juce::String& pedalId, const juce::String& paramId, double normalised); // returns Pedal
    juce::var setEnabled (te::AudioTrack&, const juce::String& pedalId, bool); // returns Pedal[]
    juce::var remove (te::AudioTrack&, const juce::String& pedalId);         // returns Pedal[]
    juce::var move (te::AudioTrack&, const juce::String& pedalId, int newIndex); // index among user pedals, returns Pedal[]
    /** Replaces the track's pedals with a ready-made chain: voz, acustica, bajo, bateria, piano,
        or an electric guitar sound and guitar: "w2e:strat", "nbt:lespaul" (strat, lespaul, tele). Returns Pedal[]. */
    juce::var applyChain (te::AudioTrack&, const juce::String& instrument);
    /** The user's own chains, one file each in cadenas/. listChains: [{ name, pedals: [names] }]. */
    juce::var listChains();
    /** Saves the track's pedals as they are. An existing name is only replaced with overwrite. Returns { list }, { exists } or { error }. */
    juce::var saveChain (te::AudioTrack&, const juce::String& name, bool overwrite);
    /** Moves the file to the Recycle Bin. Returns the list. */
    juce::var deleteChain (const juce::String& name);
    /** Replaces the track's pedals with a saved chain. Returns Pedal[] or { error }. */
    juce::var loadChain (te::AudioTrack&, const juce::String& name);
    void openEditor (te::AudioTrack&, const juce::String& pedalId);         // shows the VST3 editor window (no-op for built-ins)
    void scanVst3 (te::Engine&, std::function<void (juce::var)> done);      // scans the standard VST3 folders, then calls done(available(engine)) on the message thread; must not freeze the UI for long
}
