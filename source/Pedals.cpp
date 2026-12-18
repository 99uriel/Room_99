#include "Pedals.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <type_traits>
#include <utility>
#include <vector>

#if ! JUCE_PLUGINHOST_VST3
 #error "Room 99 pedals host VST3 plugins: compile with JUCE_PLUGINHOST_VST3=1"
#endif

namespace room99::pedals
{

namespace
{

constexpr const char* vst3Prefix = "vst3:";
constexpr size_t maxExternalKnobs = 3;

//==============================================================================
// Built-in pedal types. Tracktion has no built-in noise gate, so there is no "gate" pedal.
struct BuiltInType
{
    const char* type;     // contract type id, e.g. "eq"
    const char* name;     // name shown in the UI
    const char* xmlType;  // Tracktion's xmlTypeName for the plugin
};

const std::array<BuiltInType, 6>& builtInTypes()
{
    // Function-local so the xmlTypeName pointers (defined in Tracktion's sources) are read after start-up.
    static const std::array<BuiltInType, 6> types
    {{
        { "eq",         "EQ",        te::EqualiserPlugin::xmlTypeName },
        { "compressor", "Compresor", te::CompressorPlugin::xmlTypeName },
        { "reverb",     "Reverb",    te::ReverbPlugin::xmlTypeName },
        { "delay",      "Delay",     te::DelayPlugin::xmlTypeName },
        { "chorus",     "Chorus",    te::ChorusPlugin::xmlTypeName },
        { "phaser",     "Phaser",    te::PhaserPlugin::xmlTypeName },
    }};

    return types;
}

const BuiltInType* findBuiltInByType (const juce::String& type)
{
    for (auto& builtIn : builtInTypes())
        if (type == builtIn.type)
            return &builtIn;

    return nullptr;
}

const BuiltInType* findBuiltInFor (te::Plugin& plugin)
{
    const auto xmlType = plugin.getPluginType();

    for (auto& builtIn : builtInTypes())
        if (xmlType == builtIn.xmlType)
            return &builtIn;

    return nullptr;
}

//==============================================================================
/** One knob of a pedal. Backed either by an AutomatableParameter or, for built-ins that
    don't expose one (chorus, phaser, delay time), by the plugin's own CachedValue property.
*/
struct Knob
{
    juce::String id, name;
    juce::NormalisableRange<float> range;
    bool inverted = false;  // true when a higher raw value means "less" (the compressor stores 1/ratio)
    std::function<float()> get;
    std::function<void (float)> set;
    std::function<juce::String()> text;
};

Knob parameterKnob (te::AutomatableParameter& param, const juce::String& name, bool inverted = false)
{
    Knob knob;
    knob.id = param.paramID;
    knob.name = name;
    knob.range = param.valueRange;
    knob.inverted = inverted;
    knob.get = [&param] { return param.getCurrentValue(); };
    knob.set = [&param] (float value) { param.setParameter (value, juce::sendNotification); };
    knob.text = [&param] { return param.getCurrentValueAsStringWithLabel(); };
    return knob;
}

template <typename ValueType>
Knob stateKnob (juce::CachedValue<ValueType>& value, const juce::String& name,
                juce::NormalisableRange<float> range, std::function<juce::String (float)> format)
{
    Knob knob;
    knob.id = value.getPropertyID().toString();
    knob.name = name;
    knob.range = std::move (range);
    knob.get = [&value] { return static_cast<float> (value.get()); };

    // The plugin's CachedValues write through the Edit's UndoManager, so this is undoable and saved.
    knob.set = [&value] (float newValue)
    {
        if constexpr (std::is_integral_v<ValueType>)
            value = juce::roundToInt (newValue);
        else
            value = newValue;
    };

    knob.text = [&value, format = std::move (format)] { return format (static_cast<float> (value.get())); };
    return knob;
}

std::vector<Knob> knobsFor (te::Plugin& plugin)
{
    const auto percent = [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; };
    const auto hertz   = [] (float v) { return juce::String (v, 2) + " Hz"; };

    if (auto* eq = dynamic_cast<te::EqualiserPlugin*> (&plugin))
        return { parameterKnob (*eq->loGain,   "Graves"),       // low shelf, 80 Hz by default
                 parameterKnob (*eq->midGain1, "Presencia"),    // mid band, 3 kHz by default
                 parameterKnob (*eq->hiGain,   "Brillo") };     // high shelf

    if (auto* compressor = dynamic_cast<te::CompressorPlugin*> (&plugin))
        return { parameterKnob (compressor->thresholdGain.getParameter(), "Umbral"),
                 parameterKnob (compressor->ratio.getParameter(),         "Ratio", true),
                 parameterKnob (compressor->outputDb.getParameter(),      "Ganancia") };

    if (auto* reverb = dynamic_cast<te::ReverbPlugin*> (&plugin))
        return { parameterKnob (*reverb->roomSizeParam, "Sala"),
                 parameterKnob (*reverb->wetParam,      "Mezcla") };

    if (auto* delay = dynamic_cast<te::DelayPlugin*> (&plugin))
        return { stateKnob (delay->lengthMs, "Tiempo", { 10.0f, 1000.0f },
                            [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }),
                 parameterKnob (*delay->feedbackDb,    "Repeticiones"),
                 parameterKnob (*delay->mixProportion, "Mezcla") };

    if (auto* chorus = dynamic_cast<te::ChorusPlugin*> (&plugin))
        return { stateKnob (chorus->mixProportion, "Mezcla", { 0.0f, 1.0f }, percent),
                 stateKnob (chorus->depthMs, "Profundidad", { 0.5f, 10.0f },
                            [] (float v) { return juce::String (v, 1) + " ms"; }),
                 stateKnob (chorus->speedHz, "Velocidad", { 0.1f, 5.0f }, hertz) };

    if (auto* phaser = dynamic_cast<te::PhaserPlugin*> (&plugin))
        return { stateKnob (phaser->depth, "Profundidad", { 1.0f, 10.0f },   // sweep range in octaves
                            [] (float v) { return juce::String (v, 1) + " oct"; }),
                 stateKnob (phaser->rate,         "Velocidad",  { 0.05f, 4.0f }, hertz),
                 stateKnob (phaser->feedbackGain, "Resonancia", { 0.0f, 0.95f }, percent) };

    if (auto* external = dynamic_cast<te::ExternalPlugin*> (&plugin))
    {
        std::vector<Knob> knobs;

        for (auto* param : external->getAutomatableParameters())
        {
            // Tracktion puts its own dry/wet parameters in front of the plugin's ones.
            if (param == external->dryGain.get() || param == external->wetGain.get())
                continue;

            knobs.push_back (parameterKnob (*param, param->getParameterName()));

            if (knobs.size() == maxExternalKnobs)
                break;
        }

        return knobs;
    }

    return {};
}

double normalisedValue (const Knob& knob)
{
    const auto proportion = knob.range.convertTo0to1 (knob.get());
    return static_cast<double> (knob.inverted ? 1.0f - proportion : proportion);
}

void setNormalisedValue (const Knob& knob, double normalised)
{
    auto proportion = static_cast<float> (juce::jlimit (0.0, 1.0, normalised));

    if (knob.inverted)
        proportion = 1.0f - proportion;

    knob.set (knob.range.convertFrom0to1 (proportion));
}

//==============================================================================
bool isUserPedal (te::Plugin& plugin)
{
    if (auto* external = dynamic_cast<te::ExternalPlugin*> (&plugin))
        return ! external->isSynth();

    return findBuiltInFor (plugin) != nullptr;
}

std::vector<te::Plugin*> userPedals (te::AudioTrack& track)
{
    std::vector<te::Plugin*> pedals;

    for (auto* plugin : track.pluginList)
        if (isUserPedal (*plugin))
            pedals.push_back (plugin);

    return pedals;
}

te::Plugin* findPedal (te::AudioTrack& track, const juce::String& pedalId)
{
    const auto id = te::EditItemID::fromString (pedalId);

    for (auto* plugin : userPedals (track))
        if (plugin->itemID == id)
            return plugin;

    return nullptr;
}

juce::var emptyList()
{
    return juce::Array<juce::var>();
}

juce::var toVar (te::Plugin& plugin)
{
    juce::String type, name;
    auto* external = dynamic_cast<te::ExternalPlugin*> (&plugin);

    if (external != nullptr)
    {
        type = vst3Prefix + external->desc.createIdentifierString();
        name = external->getName();
    }
    else if (auto* builtIn = findBuiltInFor (plugin))
    {
        type = builtIn->type;
        name = builtIn->name;
    }

    juce::Array<juce::var> params;

    for (auto& knob : knobsFor (plugin))
    {
        juce::DynamicObject::Ptr param (new juce::DynamicObject());
        param->setProperty ("id", knob.id);
        param->setProperty ("name", knob.name);
        param->setProperty ("value", normalisedValue (knob));
        param->setProperty ("text", knob.text());
        params.add (juce::var (param.get()));
    }

    juce::DynamicObject::Ptr pedal (new juce::DynamicObject());
    pedal->setProperty ("id", plugin.itemID.toString());
    pedal->setProperty ("type", type);
    pedal->setProperty ("name", name);
    pedal->setProperty ("enabled", plugin.isEnabled());
    pedal->setProperty ("isExternal", external != nullptr);
    pedal->setProperty ("params", params);
    return juce::var (pedal.get());
}

juce::var toPedalType (const juce::String& type, const juce::String& name, const char* category)
{
    juce::DynamicObject::Ptr pedalType (new juce::DynamicObject());
    pedalType->setProperty ("type", type);
    pedalType->setProperty ("name", name);
    pedalType->setProperty ("category", category);
    return juce::var (pedalType.get());
}

/** Creates (but doesn't insert) the plugin for a PedalType string, or returns nullptr. */
te::Plugin::Ptr createPedal (te::Edit& edit, const juce::String& type)
{
    if (type.startsWith (vst3Prefix))
    {
        auto desc = edit.engine.getPluginManager().knownPluginList
                        .getTypeForIdentifierString (type.fromFirstOccurrenceOf (vst3Prefix, false, false));

        if (desc == nullptr || desc->pluginFormatName != juce::VST3PluginFormat::getFormatName())
            return {};

        // VST3s are instantiated synchronously here. One that fails to load still gives an
        // empty ExternalPlugin, which is left out; the PluginCache then deletes it.
        auto plugin = edit.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, *desc);
        auto* external = dynamic_cast<te::ExternalPlugin*> (plugin.get());

        if (external == nullptr || external->getAudioPluginInstance() == nullptr)
            return {};

        return plugin;
    }

    if (auto* builtIn = findBuiltInByType (type))
        return edit.getPluginCache().createNewPlugin (builtIn->xmlType, {});

    return {};
}

//==============================================================================
// VST3 scanning

/** Callbacks waiting for the scan in progress (message thread only). */
std::vector<std::function<void (juce::var)>>& scanCallbacks()
{
    static std::vector<std::function<void (juce::var)>> callbacks;
    return callbacks;
}

/** Runs on the message thread once a scan ends: answers every caller that was waiting for it. */
void finishScan (const te::Engine::WeakRef& engineRef)
{
    const auto callbacks = std::exchange (scanCallbacks(), {});
    auto* engine = engineRef.get();

    if (engine == nullptr)
        return;

    const auto types = available (*engine);

    for (auto& callback : callbacks)
        if (callback != nullptr)
            callback (types);
}

/** Scans the standard VST3 folders on one of the engine's background threads.

    Running it as an engine background job means the Engine stops it (between two plugins) before
    it destroys the PluginManager. Plugins that fail to load are skipped by the scanner; one that
    crashes the app is recorded in the dead-man's-pedal file and blacklisted on the next scan.
*/
class Vst3ScanJob final : public te::ThreadPoolJobWithProgress
{
public:
    Vst3ScanJob (te::Engine& e, juce::AudioPluginFormat& vst3Format, juce::File deadMansPedalFile)
        : ThreadPoolJobWithProgress ("Room 99 VST3 scan"),
          engine (e), format (vst3Format), deadMansPedal (std::move (deadMansPedalFile)),
          engineRef (&e)
    {
    }

    ~Vst3ScanJob() override
    {
        prepareForJobDeletion();
    }

    float getCurrentTaskProgress() override     { return progress; }

    JobStatus runJob() override
    {
        {
            juce::PluginDirectoryScanner scanner (engine.getPluginManager().knownPluginList, format,
                                                  format.getDefaultLocationsToSearch(), true, deadMansPedal);
            juce::String pluginBeingScanned;

            // Files already in the list and unchanged since are not loaded again.
            while (! shouldExit() && scanner.scanNextFile (true, pluginBeingScanned))
                progress = scanner.getProgress();
        }   // the scanner's destructor tells the KnownPluginList the scan has finished

        juce::MessageManager::callAsync ([ref = engineRef] { finishScan (ref); });
        return jobHasFinished;
    }

private:
    te::Engine& engine;
    juce::AudioPluginFormat& format;
    const juce::File deadMansPedal;
    const te::Engine::WeakRef engineRef;    // created on the message thread, only dereferenced there
    std::atomic<float> progress { 0.0f };
};

//==============================================================================
// VST3 editor windows

/** A window hosting a plugin's editor, created through UIBehaviour::createPluginWindow.
    Based on Tracktion's examples/common/PluginWindow.h.
*/
class PluginEditorWindow final : public juce::DocumentWindow
{
public:
    explicit PluginEditorWindow (te::Plugin& p)
        : DocumentWindow (p.getName() + " " + juce::String::charToString (0x2014) + " Room 99",
                          juce::Colour (0xff261b15), DocumentWindow::closeButton),
          plugin (p)
    {
        recreateEditor();

        // Reopen where the user left it last time (saved with the Edit), or near the focused window.
        setBoundsConstrained (getLocalBounds() + plugin.windowState->choosePositionForPluginWindow());
        updateStoredBounds = true;
    }

    ~PluginEditorWindow() override
    {
        updateStoredBounds = false;
        plugin.edit.flushPluginStateIfNeeded (plugin);
        setEditor (nullptr);
    }

    /** Returns nullptr if the plugin has no editor to show (built-ins, or a VST3 that didn't load). */
    static std::unique_ptr<juce::Component> create (te::Plugin& p)
    {
        if (auto* external = dynamic_cast<te::ExternalPlugin*> (&p))
            if (external->getAudioPluginInstance() == nullptr)
                return {};

        auto window = std::make_unique<PluginEditorWindow> (p);

        if (window->editor == nullptr)
            return {};

        return window;
    }

    /** Used when the plugin asks for its editor to be rebuilt (e.g. after a full re-initialise). */
    void recreateEditorAsync()
    {
        setEditor (nullptr);

        juce::Timer::callAfterDelay (50, [safeThis = SafePointer<PluginEditorWindow> (this)]
        {
            if (safeThis != nullptr)
                safeThis->recreateEditor();
        });
    }

private:
    te::Plugin& plugin;
    std::unique_ptr<te::Plugin::EditorComponent> editor;
    bool updateStoredBounds = false;

    void recreateEditor()
    {
        setEditor (nullptr);  // plugins usually allow a single editor, so drop the old one first
        setEditor (plugin.createEditor());
    }

    void setEditor (std::unique_ptr<te::Plugin::EditorComponent> newEditor)
    {
        clearContentComponent();
        setConstrainer (nullptr);
        editor = std::move (newEditor);

        if (editor != nullptr)
            setContentNonOwned (editor.get(), true);

        const bool canResize = editor != nullptr && editor->allowWindowResizing();
        setResizable (canResize, false);

        if (canResize)
            setConstrainer (editor->getBoundsConstrainer());
    }

    void moved() override
    {
        DocumentWindow::moved();

        if (updateStoredBounds)
        {
            plugin.windowState->lastWindowBounds = getBounds();
            plugin.edit.pluginChanged (plugin);
        }
    }

    void closeButtonPressed() override
    {
        plugin.windowState->closeWindowExplicitly();  // deletes this window
    }

    // Plugin editors handle their own DPI scaling, so JUCE's global scale isn't applied on top.
    float getDesktopScaleFactor() const override    { return 1.0f; }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginEditorWindow)
};

class Room99UIBehaviour final : public te::UIBehaviour
{
public:
    std::unique_ptr<juce::Component> createPluginWindow (te::PluginWindowState& windowState) override
    {
        if (auto* pluginWindowState = dynamic_cast<te::Plugin::WindowState*> (&windowState))
            return PluginEditorWindow::create (pluginWindowState->plugin);

        return {};
    }

    void recreatePluginWindowContentAsync (te::Plugin& p) override
    {
        // The default deletes the window and only re-opens it for "auto-showing" windows, which we don't use.
        if (auto* window = dynamic_cast<PluginEditorWindow*> (p.windowState->pluginWindow.get()))
            window->recreateEditorAsync();
        else
            UIBehaviour::recreatePluginWindowContentAsync (p);
    }
};

} // namespace

//==============================================================================
std::unique_ptr<te::UIBehaviour> makeUIBehaviour()
{
    return std::make_unique<Room99UIBehaviour>();
}

juce::var list (te::AudioTrack& track)
{
    juce::Array<juce::var> pedals;

    for (auto* plugin : userPedals (track))
        pedals.add (toVar (*plugin));

    return pedals;
}

juce::var available (te::Engine& engine)
{
    juce::Array<juce::var> types;

    for (auto& builtIn : builtInTypes())
        types.add (toPedalType (builtIn.type, builtIn.name, "interno"));

    auto known = engine.getPluginManager().knownPluginList.getTypes();
    std::sort (known.begin(), known.end(), [] (const juce::PluginDescription& a, const juce::PluginDescription& b)
    {
        return a.name.compareNatural (b.name) < 0;
    });

    // Instruments can't go in an effects chain.
    for (auto& desc : known)
        if (desc.pluginFormatName == juce::VST3PluginFormat::getFormatName() && ! desc.isInstrument)
            types.add (toPedalType (vst3Prefix + desc.createIdentifierString(), desc.name, "vst3"));

    return types;
}

juce::var add (te::AudioTrack& track, const juce::String& type)
{
    if (! track.pluginList.canInsertPlugin())
        return emptyList();

    auto plugin = createPedal (track.edit, type);

    if (plugin == nullptr)
        return emptyList();

    // Before the volume/pan plugin, i.e. last in the chain of pedals (-1 appends if there's none).
    const auto index = track.pluginList.indexOf (track.getVolumePlugin());

    if (track.pluginList.insertPlugin (plugin->state, index) == nullptr)
        return emptyList();

    return list (track);
}

juce::var setParam (te::AudioTrack& track, const juce::String& pedalId, const juce::String& paramId, double normalised)
{
    auto* pedal = findPedal (track, pedalId);

    if (pedal == nullptr)
        return {};

    for (auto& knob : knobsFor (*pedal))
    {
        if (knob.id == paramId)
        {
            setNormalisedValue (knob, normalised);
            return toVar (*pedal);
        }
    }

    return {};
}

juce::var setEnabled (te::AudioTrack& track, const juce::String& pedalId, bool shouldBeEnabled)
{
    auto* pedal = findPedal (track, pedalId);

    if (pedal == nullptr)
        return emptyList();

    pedal->setEnabled (shouldBeEnabled);
    return list (track);
}

juce::var remove (te::AudioTrack& track, const juce::String& pedalId)
{
    te::Plugin::Ptr pedal = findPedal (track, pedalId);

    if (pedal == nullptr)
        return emptyList();

    pedal->deleteFromParent();  // also closes its editor window
    return list (track);
}

juce::var move (te::AudioTrack& track, const juce::String& pedalId, int newIndex)
{
    te::Plugin::Ptr pedal = findPedal (track, pedalId);

    if (pedal == nullptr)
        return emptyList();

    auto others = userPedals (track);
    const auto current = std::find (others.begin(), others.end(), pedal.get());
    const auto currentIndex = static_cast<int> (current - others.begin());
    others.erase (current);

    newIndex = juce::jlimit (0, static_cast<int> (others.size()), newIndex);

    if (newIndex != currentIndex)
    {
        // Take it out first so the list positions below no longer count it, then put it back
        // just before the pedal that will follow it, or just after the last pedal.
        pedal->removeFromParent();

        const auto listIndex = newIndex < static_cast<int> (others.size())
                                 ? track.pluginList.indexOf (others[static_cast<size_t> (newIndex)])
                                 : track.pluginList.indexOf (others.back()) + 1;

        track.pluginList.insertPlugin (pedal->state, listIndex);
    }

    return list (track);
}

void openEditor (te::AudioTrack& track, const juce::String& pedalId)
{
    if (auto* pedal = findPedal (track, pedalId))
        if (dynamic_cast<te::ExternalPlugin*> (pedal) != nullptr)
            pedal->showWindowExplicitly();
}

void scanVst3 (te::Engine& engine, std::function<void (juce::var)> done)
{
    auto& callbacks = scanCallbacks();
    callbacks.push_back (std::move (done));

    if (callbacks.size() > 1)
        return;  // a scan is already running; it will answer this caller too

    for (auto* format : engine.getPluginManager().pluginFormatManager.getFormats())
    {
        if (format->getName() == juce::VST3PluginFormat::getFormatName())
        {
            auto deadMansPedal = engine.getPropertyStorage().getAppPrefsFolder()
                                       .getChildFile ("VST3ScanDeadMansPedal.txt");
            engine.getBackgroundJobs().addJob (new Vst3ScanJob (engine, *format, deadMansPedal), true);
            return;
        }
    }

    // The PluginManager has no VST3 format (not initialised): just answer with what's known.
    juce::MessageManager::callAsync ([ref = te::Engine::WeakRef (&engine)] { finishScan (ref); });
}

} // namespace room99::pedals
