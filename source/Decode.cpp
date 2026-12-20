#include "Decode.h"
#include <juce_audio_formats/juce_audio_formats.h>

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#pragma comment (lib, "mfplat.lib")
#pragma comment (lib, "mfreadwrite.lib")
#pragma comment (lib, "mfuuid.lib")

namespace room99
{
using Microsoft::WRL::ComPtr;

bool needsDecoding (const juce::File& audio)
{
    juce::FileInputStream in (audio);
    unsigned char b[4] = {};

    if (! in.openedOk() || in.read (b, 4) != 4)
        return false;

    for (auto* magic : { "RIFF", "RF64", "FORM", "fLaC", "OggS" })
        if (std::memcmp (b, magic, 4) == 0)
            return false;

    const bool mp3 = std::memcmp (b, "ID3", 3) == 0
                      || (b[0] == 0xff && (b[1] & 0xe0) == 0xe0 && (b[1] & 0x06) != 0);   // layer 0 is AAC
    return ! mp3;
}

static juce::String decode (const juce::File& audio, const juce::File& wav)
{
    const auto error = juce::String::fromUTF8 ("Windows no pudo leer este audio.");
    const auto stream = (DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM;

    ComPtr<IMFSourceResolver> resolver;
    ComPtr<IUnknown> object;
    ComPtr<IMFMediaSource> source;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> wanted, actual;
    MF_OBJECT_TYPE objectType = MF_OBJECT_INVALID;
    UINT32 rate = 0, channels = 0;

    if (FAILED (MFCreateSourceResolver (&resolver))
        || FAILED (resolver->CreateObjectFromURL (audio.getFullPathName().toWideCharPointer(),
                                                  MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE,
                                                  nullptr, &objectType, &object))
        || FAILED (object.As (&source))
        || FAILED (MFCreateSourceReaderFromMediaSource (source.Get(), nullptr, &reader))
        || FAILED (reader->SetStreamSelection ((DWORD) MF_SOURCE_READER_ALL_STREAMS, FALSE))
        || FAILED (reader->SetStreamSelection (stream, TRUE))
        || FAILED (MFCreateMediaType (&wanted))
        || FAILED (wanted->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio))
        || FAILED (wanted->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_Float))
        || FAILED (reader->SetCurrentMediaType (stream, nullptr, wanted.Get()))
        || FAILED (reader->GetCurrentMediaType (stream, &actual))
        || FAILED (actual->GetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate))
        || FAILED (actual->GetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, &channels))
        || rate == 0 || channels == 0)
        return error;

    juce::WavAudioFormat format;
    std::unique_ptr<juce::OutputStream> out (wav.createOutputStream());

    if (out == nullptr)
        return juce::String::fromUTF8 ("No se pudo escribir en la carpeta del proyecto.");

    auto writer = format.createWriterFor (out, juce::AudioFormatWriterOptions{}.withSampleRate (rate)
                                                                              .withNumChannels ((int) channels)
                                                                              .withBitsPerSample (24));
    if (writer == nullptr)
        return error;

    juce::AudioBuffer<float> block;
    juce::int64 total = 0;

    for (;;)
    {
        ComPtr<IMFSample> sample;
        ComPtr<IMFMediaBuffer> buffer;
        DWORD flags = 0, bytes = 0;
        BYTE* data = nullptr;

        if (FAILED (reader->ReadSample (stream, 0, nullptr, &flags, nullptr, &sample)) || (flags & MF_SOURCE_READERF_ERROR) != 0)
            return error;

        if (sample != nullptr)
        {
            if (FAILED (sample->ConvertToContiguousBuffer (&buffer)) || FAILED (buffer->Lock (&data, nullptr, &bytes)))
                return error;

            const int frames = (int) (bytes / (sizeof (float) * channels));
            block.setSize ((int) channels, frames, false, false, true);
            auto* interleaved = reinterpret_cast<const float*> (data);

            for (int ch = 0; ch < (int) channels; ++ch)
                for (int i = 0; i < frames; ++i)
                    block.setSample (ch, i, interleaved[i * (int) channels + ch]);

            buffer->Unlock();
            total += frames;

            if (! writer->writeFromAudioSampleBuffer (block, 0, frames))
                return juce::String::fromUTF8 ("No hay espacio para guardar la canción.");
        }

        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
            return total > 0 ? juce::String() : error;
    }
}

juce::String decodeToWav (const juce::File& audio, const juce::File& wav)
{
    const bool comOk = SUCCEEDED (CoInitializeEx (nullptr, COINIT_MULTITHREADED));
    const bool mfOk = SUCCEEDED (MFStartup (MF_VERSION, MFSTARTUP_LITE));

    auto error = mfOk ? decode (audio, wav) : juce::String::fromUTF8 ("Windows no tiene activo su lector de audio.");

    if (error.isNotEmpty())
        wav.deleteFile();

    if (mfOk)  MFShutdown();
    if (comOk) CoUninitialize();
    return error;
}
}
