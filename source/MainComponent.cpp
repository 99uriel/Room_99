#include "MainComponent.h"
#include "Pedals.h"
#include "assistant/Assistant.h"
#include "BuildPaths.h"

namespace
{
    using Args = juce::Array<juce::var>;
    using Completion = juce::WebBrowserComponent::NativeFunctionCompletion;

    juce::var argAt (const Args& args, int index)
    {
        return juce::isPositiveAndBelow (index, args.size()) ? args.getReference (index) : juce::var();
    }

    juce::String mimeTypeFor (const juce::String& extension)
    {
        static const std::map<juce::String, juce::String> types {
            { ".html", "text/html" },          { ".css",  "text/css" },
            { ".js",   "text/javascript" },    { ".mjs",  "text/javascript" },
            { ".json", "application/json" },   { ".svg",  "image/svg+xml" },
            { ".png",  "image/png" },          { ".jpg",  "image/jpeg" },
            { ".woff2", "font/woff2" },        { ".ttf",  "font/ttf" },
            { ".ico",  "image/x-icon" } };

        auto it = types.find (extension.toLowerCase());
        return it != types.end() ? it->second : juce::String ("application/octet-stream");
    }

    juce::File findUiFolder()
    {
        // Development: straight from the source tree, so the UI can change without recompiling.
        juce::File dev (ROOM99_UI_DIR);

        if (dev.getChildFile ("index.html").existsAsFile())
            return dev;

        // Packaged: a "ui" folder next to the executable.
        return juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                 .getParentDirectory().getChildFile ("ui");
    }
}

//==============================================================================
MainComponent::MainComponent()
    : uiFolder (findUiFolder())
{
    session = std::make_unique<Session> ([this] (const juce::Identifier& id, const juce::var& v) { emitToUi (id, v); });

    browser = std::make_unique<Browser> (createBrowserOptions());
    addAndMakeVisible (*browser);
    browser->goToURL (Browser::getResourceProviderRoot());

    setSize (1440, 900);
}

MainComponent::~MainComponent()
{
    // Stop the session's timer and background jobs first, so nothing answers or emits to the
    // page while it goes. The browser calls into the session, so it goes before the session.
    session->shutdown();
    browser = nullptr;
    session = nullptr;
}

void MainComponent::resized()
{
    if (browser != nullptr)
        browser->setBounds (getLocalBounds());
}

bool MainComponent::canQuit()
{
    if (session != nullptr && session->isExporting())
    {
        session->toast (juce::String::fromUTF8 ("Espera a que termine la exportación para cerrar."));
        return false;
    }

    if (session != nullptr && session->isImporting())
    {
        session->toast (juce::String::fromUTF8 ("Espera a que terminen de copiarse las pistas para cerrar."));
        return false;
    }

    return true;
}

void MainComponent::emitToUi (const juce::Identifier& eventId, const juce::var& payload)
{
    if (browser == nullptr)
        return;

    // Nobody sees meters or the playhead in a minimised window: skip the 30 Hz tick there.
    if (eventId == tickEvent)
        if (auto* peer = getPeer(); peer != nullptr && peer->isMinimised())
            return;

    browser->emitEventIfBrowserIsVisible (eventId, payload);
}

//==============================================================================
std::optional<MainComponent::Browser::Resource> MainComponent::getResource (const juce::String& url) const
{
    auto path = juce::URL::removeEscapeChars (url.upToFirstOccurrenceOf ("?", false, false)
                                                 .upToFirstOccurrenceOf ("#", false, false))
                    .trimCharactersAtStart ("/");

    if (path.isEmpty())
        path = "index.html";

    auto file = uiFolder.getChildFile (path);

    if (! file.existsAsFile() || ! file.isAChildOf (uiFolder))
        return std::nullopt;

    juce::MemoryBlock data;

    if (! file.loadFileAsData (data))
        return std::nullopt;

    std::vector<std::byte> bytes (data.getSize());
    std::memcpy (bytes.data(), data.getData(), data.getSize());

    return Browser::Resource { std::move (bytes), mimeTypeFor (file.getFileExtension()) };
}

//==============================================================================
MainComponent::Browser::Options MainComponent::createBrowserOptions()
{
    auto& s = *session;

    // Runs fn with the track named by the first argument, or completes with void if it's gone.
    auto withTrack = [&s] (const Args& args, Completion& done, auto&& fn)
    {
        if (auto t = s.findTrack (argAt (args, 0).toString()))
            done (fn (*t));
        else
            done (juce::var());
    };

    // Owned by the browser's lambdas: destroyed with the browser (before the session), cancelling any analysis.
    auto assistant = std::make_shared<room99::assistant::Assistant> (s, [this] (const juce::Identifier& id, const juce::var& v) { emitToUi (id, v); });
    auto busyError = [] { auto* o = new juce::DynamicObject(); o->setProperty ("error", juce::String::fromUTF8 ("Espera a que termine el Asistente.")); return juce::var (o); };

    auto webView2 = Browser::Options::WinWebView2{}
                        .withUserDataFolder (juce::File (ROOM99_DATA_DIR).getChildFile ("webview2"))
                        .withBackgroundColour (juce::Colour (0xff08080a))
                        .withStatusBarDisabled();

    return Browser::Options{}
        .withBackend (Browser::Options::Backend::webview2)
        .withWinWebView2Options (webView2)
        .withNativeIntegrationEnabled()
        .withKeepPageLoadedWhenBrowserIsHidden()
        .withResourceProvider ([this] (const juce::String& url) { return getResource (url); })

        // Session
        .withNativeFunction ("getState", [&s] (const Args&, Completion done) { done (s.getState()); })
        .withNativeFunction ("transport", [&s] (const Args& a, Completion done)
        {
            done (s.transport (argAt (a, 0).toString(), argAt (a, 1), argAt (a, 2), argAt (a, 3)));
        })
        .withNativeFunction ("setTrack", [&s] (const Args& a, Completion done)
        {
            done (s.setTrack (argAt (a, 0).toString(), argAt (a, 1).toString(), argAt (a, 2)));
        })
        .withNativeFunction ("addTrack", [&s] (const Args& a, Completion done) { done (s.addTrack (argAt (a, 0).toString())); })
        .withNativeFunction ("removeTrack", [&s] (const Args& a, Completion done) { done (s.removeTrack (argAt (a, 0).toString())); })
        .withNativeFunction ("importOriginals", [&s] (const Args&, Completion done) { s.importOriginals (std::move (done)); })
        .withNativeFunction ("getPeaks", [&s] (const Args& a, Completion done)
        {
            s.getPeaks (argAt (a, 0).toString(), (int) argAt (a, 1), (double) argAt (a, 2), (double) argAt (a, 3), std::move (done));
        })
        .withNativeFunction ("setInput", [&s] (const Args& a, Completion done) { done (s.setInput (argAt (a, 0).toString())); })
        .withNativeFunction ("getOutputs", [&s] (const Args&, Completion done) { done (s.getOutputs()); })
        .withNativeFunction ("setOutput", [&s] (const Args& a, Completion done) { done (s.setOutput (argAt (a, 0).toString())); })
        .withNativeFunction ("listProjects", [&s] (const Args&, Completion done) { done (s.listProjects()); })
        .withNativeFunction ("openProject", [&s, assistant, busyError] (const Args& a, Completion done)
            { done (assistant->isBusy() ? busyError() : s.openProject (argAt (a, 0).toString())); })
        .withNativeFunction ("newProject", [&s, assistant, busyError] (const Args& a, Completion done)
            { done (assistant->isBusy() ? busyError() : s.newProject (argAt (a, 0).toString())); })
        .withNativeFunction ("renameProject", [&s, assistant, busyError] (const Args& a, Completion done)
            { done (assistant->isBusy() ? busyError() : s.renameProject (argAt (a, 0).toString(), argAt (a, 1).toString())); })
        .withNativeFunction ("deleteProject", [&s] (const Args& a, Completion done) { done (s.deleteProject (argAt (a, 0).toString())); })
        .withNativeFunction ("assistantAnalyze", [assistant] (const Args&, Completion done) { assistant->analyse (std::move (done)); })
        .withNativeFunction ("assistantApply",   [assistant] (const Args& a, Completion done) { done (assistant->apply (argAt (a, 0))); })
        .withNativeFunction ("assistantCancel",  [assistant] (const Args&, Completion done) { assistant->cancel(); done (juce::var()); })
        .withNativeFunction ("setTuner", [&s] (const Args& a, Completion done)
            { s.getTuner().setEnabled ((bool) argAt (a, 0)); done (s.getTuner().getReading()); })
        .withNativeFunction ("setTunerReference", [&s] (const Args& a, Completion done)
            { s.getTuner().setReferenceHz ((double) argAt (a, 0)); done (s.getTuner().getReading()); })
        .withNativeFunction ("getLyrics", [&s] (const Args&, Completion done) { done (s.getLyrics()); })
        .withNativeFunction ("setLyrics", [&s] (const Args& a, Completion done) { s.setLyrics (argAt (a, 0).toString()); done (juce::var()); })
        .withNativeFunction ("detectKey", [&s] (const Args& a, Completion done) { s.detectKey (argAt (a, 0), std::move (done)); })
        .withNativeFunction ("setSingMode", [&s] (const Args& a, Completion done) { done (s.setSingMode ((bool) argAt (a, 0))); })
        .withNativeFunction ("audioSettings", [&s] (const Args&, Completion done) { s.showAudioSettings(); done (juce::var()); })
        .withNativeFunction ("exportWav", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else s.exportWav (argAt (a, 0).toString() == "mp3", std::move (done)); })
        .withNativeFunction ("exportClip", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else s.exportClip (argAt (a, 0), std::move (done)); })
        .withNativeFunction ("pickPhoto", [&s] (const Args&, Completion done) { s.pickPhoto (std::move (done)); })
        .withNativeFunction ("undo", [&s, assistant, busyError] (const Args&, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.undo (false)); })
        .withNativeFunction ("redo", [&s, assistant, busyError] (const Args&, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.undo (true)); })
        .withNativeFunction ("setMetronome", [&s] (const Args& a, Completion done) { done (s.setMetronome (argAt (a, 0))); })
        .withNativeFunction ("setMaster", [&s] (const Args& a, Completion done) { done (s.setMaster (argAt (a, 0))); })
        .withNativeFunction ("calibrateMaster", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else s.calibrateMaster ((bool) argAt (a, 0), std::move (done)); })
        .withNativeFunction ("setOriginal", [&s] (const Args& a, Completion done) { done (s.setOriginal (argAt (a, 0))); })
        .withNativeFunction ("cleanVoice", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else s.cleanVoice (argAt (a, 0).toString(), argAt (a, 1), std::move (done)); })
        .withNativeFunction ("tuneVoice", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else s.tuneVoice (argAt (a, 0).toString(), argAt (a, 1), std::move (done)); })
        .withNativeFunction ("keepTake", [&s] (const Args& a, Completion done) { done (s.keepTake (argAt (a, 0).toString())); })
        .withNativeFunction ("discardCleaned", [&s] (const Args& a, Completion done)
            { done (s.discardCleaned (argAt (a, 0).toString(), argAt (a, 1).toString())); })
        .withNativeFunction ("addDrumTrack", [&s] (const Args&, Completion done) { done (s.addDrumTrack()); })
        .withNativeFunction ("getDrumBar", [&s] (const Args& a, Completion done)
            { done (s.getDrumBar (argAt (a, 0).toString(), (int) argAt (a, 1))); })
        .withNativeFunction ("setDrumHit", [&s] (const Args& a, Completion done)
            { done (s.setDrumHit (argAt (a, 0).toString(), (int) argAt (a, 1), (int) argAt (a, 2), (int) argAt (a, 3), (int) argAt (a, 4))); })
        .withNativeFunction ("copyDrumBar", [&s] (const Args& a, Completion done)
            { done (s.copyDrumBar (argAt (a, 0).toString(), (int) argAt (a, 1), (int) argAt (a, 2))); })
        .withNativeFunction ("setDrumPlan", [&s] (const Args& a, Completion done)
            { done (s.setDrumPlan (argAt (a, 0).toString(), argAt (a, 1).toString())); })
        .withNativeFunction ("writeDrumBars", [&s] (const Args& a, Completion done)
            { auto st = argAt (a, 4); done (s.writeDrumBars (argAt (a, 0).toString(), (int) argAt (a, 1), argAt (a, 2), argAt (a, 3),
                                                             st.isDouble() || st.isInt() ? (double) st : -1.0)); })
        .withNativeFunction ("analyzeSong", [&s] (const Args&, Completion done) { s.analyzeSong (std::move (done)); })
        .withNativeFunction ("setSong", [&s] (const Args& a, Completion done) { done (s.setSong (argAt (a, 0))); })
        .withNativeFunction ("separateSong", [&s] (const Args&, Completion done) { s.separateSong (std::move (done)); })
        .withNativeFunction ("removeStems",  [&s] (const Args&, Completion done) { done (s.removeStems()); })
        .withNativeFunction ("setDrumBrushes", [&s] (const Args& a, Completion done)
            { done (s.setDrumBrushes (argAt (a, 0).toString(), (bool) argAt (a, 1))); })
        .withNativeFunction ("selectTake", [&s] (const Args& a, Completion done) { done (s.selectTake (argAt (a, 0).toString())); })
        .withNativeFunction ("chooseTake", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.chooseTake (argAt (a, 0).toString(), (double) argAt (a, 1), (double) argAt (a, 2))); })
        .withNativeFunction ("removeClip", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.removeClip (argAt (a, 0).toString())); })
        .withNativeFunction ("moveClip", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.moveClip (argAt (a, 0).toString(), (double) argAt (a, 1), argAt (a, 2).toString())); })
        .withNativeFunction ("moveTrack", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.moveTrack (argAt (a, 0).toString(), argAt (a, 1).toString())); })
        .withNativeFunction ("saveNow", [&s] (const Args&, Completion done) { s.saveNow ([done] (juce::var r) { done (r); }); })
        .withNativeFunction ("listChains", [] (const Args&, Completion done) { done (room99::pedals::listChains()); })
        .withNativeFunction ("deleteChain", [] (const Args& a, Completion done) { done (room99::pedals::deleteChain (argAt (a, 0).toString())); })
        .withNativeFunction ("saveChain", [withTrack] (const Args& a, Completion done)
            { withTrack (a, done, [&] (te::AudioTrack& t) { return room99::pedals::saveChain (t, argAt (a, 1).toString(), (bool) argAt (a, 2)); }); })
        .withNativeFunction ("loadChain", [withTrack, &s] (const Args& a, Completion done)
        {
            withTrack (a, done, [&] (te::AudioTrack& t)
            {
                if (! s.canChangeStructure())
                    return room99::pedals::list (t);

                auto r = room99::pedals::loadChain (t, argAt (a, 1).toString());
                s.save();
                return r;
            });
        })
        .withNativeFunction ("trimClip", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.trimClip (argAt (a, 0).toString(), (double) argAt (a, 1), (double) argAt (a, 2))); })
        .withNativeFunction ("setSpotlight", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.setSpotlight (argAt (a, 0).toString(), argAt (a, 1))); })
        .withNativeFunction ("setFades", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.setFades (argAt (a, 0).toString(), (double) argAt (a, 1), (double) argAt (a, 2))); })
        .withNativeFunction ("splitClip", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.splitClip (argAt (a, 0).toString(), (double) argAt (a, 1))); })
        .withNativeFunction ("listBackups", [&s] (const Args& a, Completion done) { done (s.listBackups (argAt (a, 0).toString())); })
        .withNativeFunction ("restoreBackup", [&s, assistant, busyError] (const Args& a, Completion done)
            { if (assistant->isBusy()) done (busyError()); else done (s.restoreBackup (argAt (a, 0).toString(), argAt (a, 1).toString())); })
        .withNativeFunction ("reloadUi", [this] (const Args&, Completion done)
        {
            done (juce::var());
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)]
            {
                if (safe != nullptr && safe->browser != nullptr)
                    safe->browser->refresh();
            });
        })

        // Pedals (effects chain of a track)
        .withNativeFunction ("getPedals", [withTrack] (const Args& a, Completion done)
        {
            withTrack (a, done, [] (te::AudioTrack& t) { return room99::pedals::list (t); });
        })
        .withNativeFunction ("getAvailablePedals", [&s] (const Args&, Completion done)
        {
            done (room99::pedals::available (s.getEngine()));
        })
        // Adding, removing or moving a pedal changes the graph an export may be rendering: wait for it.
        .withNativeFunction ("addPedal", [withTrack, &s] (const Args& a, Completion done)
        {
            withTrack (a, done, [&] (te::AudioTrack& t)
            {
                if (! s.canChangeStructure())
                    return room99::pedals::list (t);

                auto r = room99::pedals::add (t, argAt (a, 1).toString());
                s.save();
                return r;
            });
        })
        .withNativeFunction ("setPedalParam", [withTrack, &s] (const Args& a, Completion done)
        {
            withTrack (a, done, [&] (te::AudioTrack& t)
            {
                s.markChanged();
                return room99::pedals::setParam (t, argAt (a, 1).toString(), argAt (a, 2).toString(), (double) argAt (a, 3));
            });
        })
        .withNativeFunction ("setPedalEnabled", [withTrack, &s] (const Args& a, Completion done)
        {
            withTrack (a, done, [&] (te::AudioTrack& t)
            {
                s.markChanged();
                return room99::pedals::setEnabled (t, argAt (a, 1).toString(), (bool) argAt (a, 2));
            });
        })
        .withNativeFunction ("removePedal", [withTrack, &s] (const Args& a, Completion done)
        {
            withTrack (a, done, [&] (te::AudioTrack& t)
            {
                if (! s.canChangeStructure())
                    return room99::pedals::list (t);

                s.markChanged();
                return room99::pedals::remove (t, argAt (a, 1).toString());
            });
        })
        .withNativeFunction ("applyChain", [withTrack, &s] (const Args& a, Completion done)
        {
            withTrack (a, done, [&] (te::AudioTrack& t)
            {
                if (! s.canChangeStructure())
                    return room99::pedals::list (t);

                auto r = room99::pedals::applyChain (t, argAt (a, 1).toString());
                s.save();
                return r;
            });
        })
        .withNativeFunction ("movePedal", [withTrack, &s] (const Args& a, Completion done)
        {
            withTrack (a, done, [&] (te::AudioTrack& t)
            {
                if (! s.canChangeStructure())
                    return room99::pedals::list (t);

                s.markChanged();
                return room99::pedals::move (t, argAt (a, 1).toString(), (int) argAt (a, 2));
            });
        })
        .withNativeFunction ("openPedalEditor", [withTrack] (const Args& a, Completion done)
        {
            withTrack (a, done, [&] (te::AudioTrack& t) { room99::pedals::openEditor (t, argAt (a, 1).toString()); return juce::var(); });
        })
        .withNativeFunction ("scanPlugins", [&s] (const Args&, Completion done)
        {
            room99::pedals::scanVst3 (s.getEngine(), std::move (done));
        });
}
