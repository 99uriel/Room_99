#include "Mp3.h"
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

juce::String encodeMp3 (const juce::File& wav, const juce::File& mp3)
{
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (wav.createInputStream().release(), true));

    if (reader == nullptr)
        return juce::String::fromUTF8 ("No se pudo leer el audio para el MP3.");

    const auto rate = (UINT32) reader->sampleRate;
    const auto channels = (UINT32) juce::jlimit (1, 2, (int) reader->numChannels);

    if (rate != 32000 && rate != 44100 && rate != 48000)
        return juce::String::fromUTF8 ("El MP3 necesita audio a 44.1 o 48 kHz.");

    const bool comOk = SUCCEEDED (CoInitializeEx (nullptr, COINIT_MULTITHREADED));
    const bool mfOk = SUCCEEDED (MFStartup (MF_VERSION, MFSTARTUP_LITE));
    juce::String error;

    auto fail = [&error] (const char* what) { error = juce::String::fromUTF8 ("Windows no pudo crear el MP3 (") + what + ")."; };

    {
        ComPtr<IMFAttributes> attrs;
        ComPtr<IMFSinkWriter> writer;
        ComPtr<IMFMediaType> out, in;
        DWORD stream = 0;

        if (! mfOk
            || FAILED (MFCreateAttributes (&attrs, 1))
            || FAILED (attrs->SetGUID (MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MP3))
            || FAILED (MFCreateSinkWriterFromURL (mp3.getFullPathName().toWideCharPointer(), nullptr, attrs.Get(), &writer)))
        {
            fail ("archivo");
        }
        else if (FAILED (MFCreateMediaType (&out))
                 || FAILED (out->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio))
                 || FAILED (out->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_MP3))
                 || FAILED (out->SetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, rate))
                 || FAILED (out->SetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, channels))
                 || FAILED (out->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 320000 / 8))
                 || FAILED (writer->AddStream (out.Get(), &stream)))
        {
            fail ("formato");
        }
        else if (FAILED (MFCreateMediaType (&in))
                 || FAILED (in->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio))
                 || FAILED (in->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_PCM))
                 || FAILED (in->SetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, 16))
                 || FAILED (in->SetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, rate))
                 || FAILED (in->SetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, channels))
                 || FAILED (in->SetUINT32 (MF_MT_AUDIO_BLOCK_ALIGNMENT, channels * 2))
                 || FAILED (in->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, rate * channels * 2))
                 || FAILED (writer->SetInputMediaType (stream, in.Get(), nullptr))
                 || FAILED (writer->BeginWriting()))
        {
            fail ("codificador");
        }
        else
        {
            constexpr int block = 4096;
            juce::AudioBuffer<float> buffer ((int) channels, block);

            for (juce::int64 pos = 0; pos < reader->lengthInSamples && error.isEmpty(); pos += block)
            {
                const int n = (int) std::min<juce::int64> (block, reader->lengthInSamples - pos);
                reader->read (&buffer, 0, n, pos, true, channels > 1);

                ComPtr<IMFMediaBuffer> mb;
                ComPtr<IMFSample> sample;
                BYTE* data = nullptr;
                const DWORD bytes = (DWORD) n * channels * 2;

                if (FAILED (MFCreateMemoryBuffer (bytes, &mb)) || FAILED (mb->Lock (&data, nullptr, nullptr)))
                {
                    fail ("memoria");
                    break;
                }

                auto* pcm = reinterpret_cast<int16_t*> (data);
                for (int i = 0; i < n; ++i)
                    for (int ch = 0; ch < (int) channels; ++ch)
                        *pcm++ = (int16_t) juce::roundToInt (juce::jlimit (-1.0f, 1.0f, buffer.getSample (ch, i)) * 32767.0f);

                mb->Unlock();
                mb->SetCurrentLength (bytes);

                if (FAILED (MFCreateSample (&sample)) || FAILED (sample->AddBuffer (mb.Get()))
                    || FAILED (sample->SetSampleTime (pos * 10000000 / rate))
                    || FAILED (sample->SetSampleDuration ((LONGLONG) n * 10000000 / rate))
                    || FAILED (writer->WriteSample (stream, sample.Get())))
                    fail ("escritura");
            }

            if (error.isEmpty() && FAILED (writer->Finalize()))
                fail ("final");
        }
    }

    if (mfOk)  MFShutdown();
    if (comOk) CoUninitialize();
    return error;
}
}
