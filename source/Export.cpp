#include "Export.h"
#include "Mp3.h"
#include "Clip.h"
#include <optional>

namespace room99::exporter
{
namespace
{
    /** Non-ASCII literals (accents) must go through fromUTF8, or JUCE asserts. */
    juce::String text (const char* utf8)
    {
        return juce::String::fromUTF8 (utf8);
    }

    //==============================================================================
    juce::var makeError (const juce::String& message)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("error", message);
        return juce::var (o);
    }

    juce::var makeResult (const juce::File& file, const Loudness& loudness)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("file",       file.getFullPathName());
        o->setProperty ("seconds",    loudness.seconds);
        o->setProperty ("lufs",       loudness.lufs);
        o->setProperty ("truePeak",   loudness.truePeakDb);
        o->setProperty ("samplePeak", loudness.samplePeakDb);
        return juce::var (o);
    }

    /** Tracktion's render errors are in English: the ones a user can cause get a Spanish explanation. */
    juce::String describeRenderError (const juce::String& error)
    {
        if (error == juce::translate ("Didn't find any audio to render"))
            return text ("No hay audio que exportar: revisa que haya clips y que no estén todas las pistas silenciadas.");

        if (error == juce::translate ("Couldn't write to target file"))
            return text ("No se pudo escribir el archivo en esa carpeta. Prueba con otra.");

        return text ("No se pudo exportar la canción: ") + error;
    }

    /** What the render thread hands back to the message thread. */
    struct Outcome
    {
        juce::String renderError;   // empty if the render worked
        bool saved = false;         // the rendered file was moved to where the user asked
        Loudness loudness;
    };

    constexpr auto lastFolderKey = "room99LastExportFolder";

    //==============================================================================
    /**
        One export, from the file chooser to `done`. It owns itself (`self`) until it has
        called `done`; every callback reaches it through a weak_ptr, so nothing but `self`
        decides when it goes. Lives and dies on the message thread.
    */
    class ExportJob  : public std::enable_shared_from_this<ExportJob>,
                       private juce::Timer
    {
    public:
        ExportJob (te::Edit& e, juce::String extension, std::optional<clip::Options> clipOptions,
                   std::function<void (double)> onProgress, std::function<void (juce::var)> onDone)
            : edit (e), mp3 (extension == "mp3"), ext (extension), clipOpts (std::move (clipOptions)),
              progress (std::move (onProgress)), done (std::move (onDone))
        {
        }

        void start (const juce::String& sessionName)
        {
            self = shared_from_this();

            auto folder = juce::File (settings().getValue (lastFolderKey));

            if (! folder.isDirectory())
                folder = juce::File::getSpecialLocation (juce::File::userMusicDirectory);

            auto fileName = juce::File::createLegalFileName (sessionName.trim());

            if (fileName.isEmpty())
                fileName = "Room 99";

            if (clipOpts)
                fileName = juce::File::createLegalFileName (clipOpts->title.trim().isNotEmpty() ? clipOpts->title.trim() : fileName) + " (clip)";

            chooser = std::make_unique<juce::FileChooser> (clipOpts ? text ("Guardar el clip para redes")
                                                                    : text ("Exportar la canción a ") + ext.toUpperCase(),
                                                           folder.getChildFile (fileName + "." + ext),
                                                           "*." + ext);

            const auto flags = juce::FileBrowserComponent::saveMode
                             | juce::FileBrowserComponent::canSelectFiles
                             | juce::FileBrowserComponent::warnAboutOverwriting;

            chooser->launchAsync (flags, [weak = weak_from_this()] (const juce::FileChooser& fc)
            {
                if (auto job = weak.lock())
                    job->fileChosen (fc.getResult());
            });
        }

    private:
        te::Edit& edit;
        const bool mp3;
        const juce::String ext;
        const std::optional<clip::Options> clipOpts;
        std::shared_ptr<std::atomic<double>> videoProgress = std::make_shared<std::atomic<double>> (0.0);
        std::function<void (double)> progress;
        std::function<void (juce::var)> done;

        std::shared_ptr<ExportJob> self;
        std::unique_ptr<juce::FileChooser> chooser;
        std::unique_ptr<juce::TemporaryFile> tempFile;
        std::shared_ptr<te::EditRenderer::Handle> renderHandle;
        bool contextWasActive = false;
        double lastProgress = -1.0;

        juce::PropertiesFile& settings()    { return edit.engine.getPropertyStorage().getPropertiesFile(); }

        void fileChosen (juce::File file)
        {
            if (file == juce::File())
            {
                finish ({}); // cancelled
                return;
            }

            if (! file.hasFileExtension (ext))
                file = file.withFileExtension (ext);

            settings().setValue (lastFolderKey, file.getParentDirectory().getFullPathName());
            startRender (file);
        }

        void startRender (const juce::File& destination)
        {
            auto* device = edit.engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
            const auto deviceRate = device != nullptr ? device->getCurrentSampleRate() : 0.0;

            // Render next to the destination and only replace it once the render has worked,
            // so a failed export never destroys a file the user already had there.
            tempFile = std::make_unique<juce::TemporaryFile> (destination.withFileExtension ("wav"));

            te::Renderer::Parameters params (edit);
            params.destFile           = tempFile->getFile();
            params.audioFormat        = edit.engine.getAudioFileFormatManager().getWavFormat();
            params.bitDepth           = mp3 ? 16 : 24;
            params.sampleRateForAudio = deviceRate > 0.0 && ! clipOpts ? deviceRate : 48000.0;
            params.time               = clipOpts ? te::TimeRange (te::TimePosition::fromSeconds (clipOpts->start), te::TimePosition::fromSeconds (clipOpts->end))
                                                 : te::TimeRange (te::TimePosition(), edit.getLength() + te::TimeDuration::fromSeconds (1.0));
            params.useMasterPlugins   = true;  // master volume, fades and plugins, as heard in playback
            params.canRenderInMono    = false; // always a stereo file

            // EditRenderer frees the playback graph for the render and leaves it freed afterwards.
            contextWasActive = edit.getTransport().isPlayContextActive();

            // The callback runs on the render thread: the file work (moving it into place and
            // measuring it) stays there, off the message thread.
            renderHandle = te::EditRenderer::render (std::move (params),
                                                     [weak = weak_from_this(), rendered = tempFile->getFile(), destination, mp3 = mp3, clipOpts = clipOpts, videoProgress = videoProgress]
                                                     (tl::expected<juce::File, std::string> result)
            {
                Outcome outcome;

                if (! result)
                {
                    outcome.renderError = juce::String (result.error());
                }
                else if (clipOpts)
                {
                    juce::TemporaryFile encoded (destination);
                    outcome.renderError = clip::makeVideo (rendered, encoded.getFile(), *clipOpts, *videoProgress);
                    outcome.saved = outcome.renderError.isEmpty() && encoded.overwriteTargetFileWithTemporary();
                    outcome.loudness.seconds = clipOpts->end - clipOpts->start;
                    outcome.loudness.lufs = -14.0;
                }
                else if (mp3)
                {
                    // Measured on the WAV: the MP3 sounds the same, give or take a tenth of a dB.
                    outcome.loudness = measure (rendered);
                    juce::TemporaryFile encoded (destination);
                    outcome.renderError = encodeMp3 (rendered, encoded.getFile());
                    outcome.saved = outcome.renderError.isEmpty() && encoded.overwriteTargetFileWithTemporary();
                }
                else
                {
                    outcome.saved = rendered.replaceFileIn (destination);

                    if (outcome.saved)
                        outcome.loudness = measure (destination);
                }

                juce::MessageManager::callAsync ([weak, destination, outcome]
                {
                    if (auto job = weak.lock())
                        job->renderFinished (destination, outcome);
                });
            });

            startTimerHz (15);
        }

        void timerCallback() override
        {
            // The last 5 % is moving and measuring the file, which happens after the render.
            const auto p = clipOpts ? 0.25 * renderHandle->getProgress() + 0.7 * videoProgress->load()
                                    : 0.95 * renderHandle->getProgress();

            if (p > lastProgress)
            {
                lastProgress = p;
                progress (p);
            }
        }

        void renderFinished (const juce::File& file, const Outcome& outcome)
        {
            stopTimer();

            // The render thread has already called back, so this join is immediate. It also
            // ends the Edit's render status, which has to happen before the graph is rebuilt.
            renderHandle.reset();
            tempFile.reset(); // deletes the temporary file if it wasn't moved into place

            // Bring back playback, input monitoring and the meters.
            if (contextWasActive)
                edit.getTransport().ensureContextAllocated();

            if (outcome.renderError.isNotEmpty())
            {
                finish (makeError (describeRenderError (outcome.renderError)));
            }
            else if (! outcome.saved)
            {
                finish (makeError (text ("No se pudo guardar ") + file.getFullPathName()
                                     + text (". ¿Está abierto en otro programa?")));
            }
            else
            {
                progress (1.0);
                finish (makeResult (file, outcome.loudness));
            }
        }

        void finish (const juce::var& result)
        {
            done (result);

            // Let go of the job on a later turn of the message loop, never from inside one of its
            // own callbacks: when the user cancels, the file chooser is still on the call stack.
            juce::MessageManager::callAsync ([job = std::move (self)] {});
        }

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ExportJob)
    };

    /** The export in progress, if any: one at a time per app. */
    std::weak_ptr<ExportJob> runningJob;
}

static void startExport (te::Edit& edit, const juce::String& sessionName, juce::String ext, std::optional<clip::Options> clipOpts,
                         std::function<void (double)> progress, std::function<void (juce::var)> done)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (! runningJob.expired())
    {
        done (makeError (text ("Ya se está exportando la canción.")));
    }
    else if (edit.getLength() <= te::TimeDuration())
    {
        done (makeError (text ("No hay nada que exportar: la sesión todavía no tiene clips.")));
    }
    else
    {
        auto job = std::make_shared<ExportJob> (edit, ext, std::move (clipOpts), std::move (progress), std::move (done));
        runningJob = job;
        job->start (sessionName);
    }
}

void exportWav (te::Edit& edit, const juce::String& sessionName, bool mp3,
                std::function<void (double)> progress, std::function<void (juce::var)> done)
{
    startExport (edit, sessionName, mp3 ? "mp3" : "wav", std::nullopt, std::move (progress), std::move (done));
}

void exportClip (te::Edit& edit, const juce::String& sessionName, const clip::Options& options,
                 std::function<void (double)> progress, std::function<void (juce::var)> done)
{
    startExport (edit, sessionName, "mp4", options, std::move (progress), std::move (done));
}
}
