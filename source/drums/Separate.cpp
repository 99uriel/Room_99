#include "Separate.h"
#include "BuildPaths.h"

namespace room99::drums
{
namespace
{
    juce::File pythonExe()  { return juce::File (ROOM99_ROOT_DIR).getSiblingFile ("herramientas").getChildFile ("demucs/venv/Scripts/python.exe"); }
    juce::File script()     { return juce::File (ROOM99_ROOT_DIR).getChildFile ("tools/separar.py"); }
    juce::String u8 (const char* s) { return juce::String::fromUTF8 (s); }
}

bool separatorInstalled()
{
    return pythonExe().existsAsFile() && script().existsAsFile();
}

juce::String separateDrums (const juce::File& source, const juce::File& dest,
                            std::function<bool()> shouldStop, std::function<void (double)> progress)
{
    if (! separatorInstalled())
        return u8 ("No encuentro la IA que separa la batería (Demucs) en la carpeta herramientas.");

    auto prog = juce::File::getSpecialLocation (juce::File::tempDirectory)
                  .getNonexistentChildFile ("room99-separar", ".txt", false);
    dest.deleteFile();

    juce::ChildProcess proc;
    if (! proc.start (juce::StringArray { pythonExe().getFullPathName(), "-I", script().getFullPathName(),
                                          source.getFullPathName(), dest.getFullPathName(), prog.getFullPathName() }, 0))
        return u8 ("No pude arrancar la IA que separa la batería.");

    const auto deadline = juce::Time::getMillisecondCounter() + 45u * 60u * 1000u;
    juce::String last;

    while (proc.isRunning())
    {
        if ((shouldStop && shouldStop()) || juce::Time::getMillisecondCounter() > deadline)
        {
            proc.kill();
            prog.deleteFile();
            dest.deleteFile();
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
    prog.deleteFile();

    if (result == "OK" && dest.existsAsFile())
        return {};

    dest.deleteFile();
    juce::Logger::writeToLog ("separar.py: " + result + " (exit " + juce::String ((int) proc.getExitCode()) + ")");
    return u8 ("La IA no pudo separar la batería") + (result.startsWith ("ERR") ? ": " + result.substring (4) : juce::String ("."));
}
}
