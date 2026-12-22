#include "Export.h"
#include "Mp3.h"
#include "Clip.h"
#include <optional>
#include <juce_dsp/juce_dsp.h>

namespace room99::exporter
{
namespace
{
    constexpr double silenceDb = -100.0;

    /** Non-ASCII literals (accents) must go through fromUTF8, or JUCE asserts. */
    juce::String text (const char* utf8)
    {
        return juce::String::fromUTF8 (utf8);
    }

    //==============================================================================
    /** Transposed direct form II biquad on doubles (a0 normalised to 1). */
    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double s1 = 0.0, s2 = 0.0;

        double process (double x) noexcept
        {
            const auto y = b0 * x + s1;
            s1 = b1 * x - a1 * y + s2;
            s2 = b2 * x - a2 * y;
            return y;
        }
    };

    /** The BS.1770-4 K-weighting filter: the "head" high shelf followed by the RLB high-pass,
        designed for any sample rate from the analog prototypes behind the spec's 48 kHz table
        (the same derivation libebur128 uses). At 48 kHz it gives the table's coefficients:
        shelf b = 1.53512485958697, -2.69169618940638, 1.19839281085285, a = -1.69065929318241, 0.73248077421585;
        high-pass b = 1, -2, 1, a = -1.99004745483398, 0.99007225036621. */
    struct KWeighting
    {
        explicit KWeighting (double sampleRate)
        {
            const auto pi = juce::MathConstants<double>::pi;

            {
                const double f0 = 1681.974450955533, gainDb = 3.999843853973347, q = 0.7071752369554196;
                const auto k  = std::tan (pi * f0 / sampleRate);
                const auto vh = std::pow (10.0, gainDb / 20.0);
                const auto vb = std::pow (vh, 0.4996667741545416);
                const auto a0 = 1.0 + k / q + k * k;

                shelf.b0 = (vh + vb * k / q + k * k) / a0;
                shelf.b1 = 2.0 * (k * k - vh) / a0;
                shelf.b2 = (vh - vb * k / q + k * k) / a0;
                shelf.a1 = 2.0 * (k * k - 1.0) / a0;
                shelf.a2 = (1.0 - k / q + k * k) / a0;
            }

            {
                const double f0 = 38.13547087602444, q = 0.5003270373238773;
                const auto k  = std::tan (pi * f0 / sampleRate);
                const auto a0 = 1.0 + k / q + k * k;

                highPass.b0 = 1.0;
                highPass.b1 = -2.0;
                highPass.b2 = 1.0;
                highPass.a1 = 2.0 * (k * k - 1.0) / a0;
                highPass.a2 = (1.0 - k / q + k * k) / a0;
            }
        }

        double process (double x) noexcept    { return highPass.process (shelf.process (x)); }

        Biquad shelf, highPass;
    };

    /** Gated integrated loudness (BS.1770-4) from the K-weighted energy of consecutive
        100 ms steps: each 400 ms gating block is four consecutive steps (75 % overlap). */
    double integratedLoudness (const std::vector<double>& stepEnergies, int stepLength)
    {
        std::vector<double> blockPowers;

        for (size_t j = 3; j < stepEnergies.size(); ++j)
            blockPowers.push_back ((stepEnergies[j - 3] + stepEnergies[j - 2] + stepEnergies[j - 1] + stepEnergies[j])
                                     / (4.0 * stepLength));

        // The gates compare loudness, -0.691 + 10 log10 (power). Comparing the powers instead
        // gives the same answer without taking the log of a silent block.
        const auto loudnessOf = [] (double power) { return -0.691 + 10.0 * std::log10 (power); };

        const auto meanPowerAbove = [&blockPowers] (double threshold)
        {
            double sum = 0.0;
            int count = 0;

            for (auto p : blockPowers)
            {
                if (p > threshold)
                {
                    sum += p;
                    ++count;
                }
            }

            return count > 0 ? sum / count : 0.0;
        };

        const auto absoluteGate = std::pow (10.0, (-70.0 + 0.691) / 10.0);
        const auto ungated = meanPowerAbove (absoluteGate);

        if (ungated <= 0.0)
            return silenceDb; // nothing above -70 LUFS, or shorter than one 400 ms block

        const auto relativeGate = ungated / 10.0; // -10 LU below the absolute-gated loudness

        // The loudest block always passes both gates, so this mean is never zero.
        return loudnessOf (meanPowerAbove (std::max (absoluteGate, relativeGate)));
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

    /** The device's rate, except where the format can't take it: MP3 only exists at 32, 44.1 and 48 kHz, and with
        the device at any other (88.2, 96, or a Bluetooth headset's 16) encodeMp3 would refuse the finished render. */
    double renderRate (double deviceRate, bool mp3, bool clip)
    {
        const bool fits = mp3 ? deviceRate == 32000.0 || deviceRate == 44100.0 || deviceRate == 48000.0 : deviceRate > 0.0;
        return fits && ! clip ? deviceRate : 48000.0;
    }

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
            params.sampleRateForAudio = renderRate (deviceRate, mp3, clipOpts.has_value());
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

//==============================================================================
/** True peak (BS.1770-4 Annex 2): each sample plus three points between samples, from a 4x
    polyphase interpolator of 48 taps per phase (Lanczos-windowed sinc). Points between two
    samples that are both under half the peak found so far are skipped: no real signal
    overshoots its neighbours by 6 dB. Several times cheaper than a general oversampler. */
struct TruePeakMeter
{
    static constexpr int taps = 48;
    float phase[3][taps];
    std::vector<std::array<float, taps * 2>> history;   // per channel, doubled so a window is contiguous
    int at = 0;
    float peak = 0.0f;

    explicit TruePeakMeter (int numChannels) : history ((size_t) numChannels)
    {
        const auto sinc = [] (double x) { return std::abs (x) < 1.0e-9 ? 1.0 : std::sin (juce::MathConstants<double>::pi * x) / (juce::MathConstants<double>::pi * x); };

        for (int p = 0; p < 3; ++p)
        {
            const double frac = (p + 1) * 0.25;
            double sum = 0.0;
            double h[taps];

            for (int k = 0; k < taps; ++k)
            {
                const double t = k - (taps / 2 - 1) - frac;   // the point sits between the two middle taps
                h[k] = sinc (t) * sinc (t / (taps / 2));
                sum += h[k];
            }

            for (int k = 0; k < taps; ++k)
                phase[p][k] = (float) (h[k] / sum);
        }

        for (auto& h : history)
            h.fill (0.0f);
    }

    void process (const float* const* data, int numChannels, int numSamples)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            for (int ch = 0; ch < numChannels; ++ch)
            {
                auto& h = history[(size_t) ch];
                h[(size_t) at] = h[(size_t) (at + taps)] = data[ch][i];
                const float* w = h.data() + at + 1;   // the last `taps` samples, oldest first

                if (std::max (std::abs (w[taps / 2 - 1]), std::abs (w[taps / 2])) < 0.5f * peak)
                    continue;

                for (auto& c : phase)
                {
                    float y = 0.0f;
                    for (int k = 0; k < taps; ++k)
                        y += w[k] * c[k];
                    peak = std::max (peak, std::abs (y));
                }
            }

            at = (at + 1) % taps;
        }
    }
};

Loudness measure (const juce::File& audioFile, bool peaks)
{
    // The filters' tails would otherwise decay into (slow) denormals during silence.
    const juce::ScopedNoDenormals noDenormals;

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (audioFile));

    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->numChannels == 0)
        return {};

    const auto sampleRate  = reader->sampleRate;
    const auto numChannels = (int) reader->numChannels;
    constexpr int chunkSize = 16384;

    std::vector<KWeighting> filters ((size_t) numChannels, KWeighting (sampleRate));
    const auto stepLength = std::max (1, juce::roundToInt (sampleRate * 0.1)); // 100 ms
    std::vector<double> stepEnergies;
    double energy = 0.0;
    int samplesInStep = 0;

    juce::AudioBuffer<float> buffer (numChannels, chunkSize);
    float samplePeak = 0.0f;
    TruePeakMeter truePeak (numChannels);

    for (juce::int64 pos = 0; pos < reader->lengthInSamples; pos += chunkSize)
    {
        const auto numSamples = (int) std::min ((juce::int64) chunkSize, reader->lengthInSamples - pos);

        if (! reader->read (buffer.getArrayOfWritePointers(), numChannels, pos, numSamples))
            return {};

        if (peaks)
        {
            samplePeak = std::max (samplePeak, buffer.getMagnitude (0, numSamples));
            truePeak.process (buffer.getArrayOfReadPointers(), numChannels, numSamples);
        }

        const auto* const* data = buffer.getArrayOfReadPointers();

        for (int i = 0; i < numSamples; ++i)
        {
            for (int ch = 0; ch < numChannels; ++ch)
            {
                const auto y = filters[(size_t) ch].process (data[ch][i]);
                energy += y * y;
            }

            // Only complete steps count; a partial one at the very end is dropped, as the spec says.
            if (++samplesInStep == stepLength)
            {
                stepEnergies.push_back (energy);
                energy = 0.0;
                samplesInStep = 0;
            }
        }
    }

    // Push silence through the interpolator so the samples still inside its filters (a few
    // dozen at most) are checked too, including the overshoot right after the last one.
    buffer.clear();
    truePeak.process (buffer.getArrayOfReadPointers(), numChannels, TruePeakMeter::taps);

    Loudness result;
    result.lufs         = integratedLoudness (stepEnergies, stepLength);
    result.truePeakDb   = juce::Decibels::gainToDecibels ((double) std::max (truePeak.peak, samplePeak), silenceDb);
    result.samplePeakDb = juce::Decibels::gainToDecibels ((double) samplePeak, silenceDb);
    result.seconds      = (double) reader->lengthInSamples / sampleRate;
    return result;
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
