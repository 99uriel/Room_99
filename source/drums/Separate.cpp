#include "Separate.h"
#include "BuildPaths.h"

namespace room99::drums
{
namespace
{
    juce::File pythonExe()  { return juce::File (ROOM99_ROOT_DIR).getSiblingFile ("herramientas").getChildFile ("demucs/venv/Scripts/python.exe"); }
    juce::File script()     { return juce::File (ROOM99_ROOT_DIR).getChildFile ("tools/separar.py"); }
    juce::String u8 (const char* s) { return juce::String::fromUTF8 (s); }

    // Demucs can't open every MP3, so the song goes to it as a plain WAV decoded by JUCE
    bool decode (juce::AudioFormatManager& fm, const juce::File& src, const juce::File& wav)
    {
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (src));
        if (r == nullptr || r->lengthInSamples <= 0)
            return false;

        wav.deleteFile();
        std::unique_ptr<juce::OutputStream> os (wav.createOutputStream());
        if (os == nullptr)
            return false;

        juce::WavAudioFormat fmt;
        const auto chans = (int) juce::jlimit (1u, 2u, r->numChannels);
        auto opts = juce::AudioFormatWriterOptions().withSampleRate (r->sampleRate).withNumChannels (chans).withBitsPerSample (32)
                      .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
        auto w = fmt.createWriterFor (os, opts);
        return w != nullptr && w->writeFromAudioReader (*r, 0, r->lengthInSamples);
    }
}

bool separatorInstalled()
{
    return pythonExe().existsAsFile() && script().existsAsFile();
}

juce::String separateSong (juce::AudioFormatManager& fm, const juce::File& source, const juce::File& outDir,
                           std::function<bool()> shouldStop, std::function<void (double)> progress)
{
    if (! separatorInstalled())
        return u8 ("No encuentro la IA que separa la canción (Demucs) en la carpeta herramientas.");

    outDir.createDirectory();
    auto wav = outDir.getChildFile ("cancion.tmp.wav");
    auto prog = outDir.getChildFile ("avance.txt");
    auto cleanup = [&] { wav.deleteFile(); prog.deleteFile(); };

    if (! decode (fm, source, wav))
    {
        cleanup();
        return u8 ("No pude leer la canción para separarla.");
    }

    juce::ChildProcess proc;
    if (! proc.start (juce::StringArray { pythonExe().getFullPathName(), "-I", script().getFullPathName(),
                                          wav.getFullPathName(), outDir.getFullPathName(), prog.getFullPathName() }, 0))
    {
        cleanup();
        return u8 ("No pude arrancar la IA que separa la canción.");
    }

    const auto deadline = juce::Time::getMillisecondCounter() + 60u * 60u * 1000u;
    juce::String last;

    while (proc.isRunning())
    {
        if ((shouldStop && shouldStop()) || juce::Time::getMillisecondCounter() > deadline)
        {
            proc.kill();
            cleanup();
            return shouldStop && shouldStop() ? juce::String() : u8 ("La separación tardó demasiado.");
        }

        if (auto now = prog.loadFileAsString().trim(); now != last && now.containsOnly ("0123456789."))
        {
            last = now;
            if (progress && now.isNotEmpty()) progress (now.getDoubleValue());
        }

        juce::Thread::sleep (200);
    }

    auto result = prog.loadFileAsString().trim();
    cleanup();

    if (result == "OK" && outDir.getChildFile ("info.json").existsAsFile())
        return {};

    juce::Logger::writeToLog ("separar.py: " + result + " (exit " + juce::String ((int) proc.getExitCode()) + ")");
    return u8 ("La IA no pudo separar la canción") + (result.startsWith ("ERR") ? ": " + result.substring (4) : juce::String ("."));
}
}
