#include "Clip.h"
#include "Export.h"
#include "BuildPaths.h"
#include <juce_audio_formats/juce_audio_formats.h>

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#pragma comment (lib, "mfplat.lib")
#pragma comment (lib, "mfreadwrite.lib")
#pragma comment (lib, "mfuuid.lib")

namespace room99::clip
{
namespace
{
    using Microsoft::WRL::ComPtr;

    constexpr int W = 1080, H = 1920, fps = 30, numBars = 48;
    constexpr LONGLONG second = 10000000;   // Media Foundation time unit: 100 ns

    const juce::Colour ochre (0xffbb7935), cream (0xffecd8b8), heath (0xff59150e), oil (0xff261b15),
                       night (0xff08080a), muted (0xffa8957a);

    juce::Font font (const char* name, float height, bool bold = false, float kerning = 0.0f)
    {
        return juce::Font (juce::FontOptions (name, height, bold ? juce::Font::bold : juce::Font::plain).withKerningFactor (kerning));
    }

    juce::String mmss (double seconds)
    {
        const int s = (int) seconds;
        return juce::String (s / 60) + ":" + juce::String (s % 60).paddedLeft ('0', 2);
    }

    /** Everything that doesn't move: background, title, pedal and the mark. */
    juce::Image drawBackground (const Options& o, juce::Drawable* logo)
    {
        juce::Image img (juce::Image::ARGB, W, H, true);
        juce::Graphics g (img);
        const auto photo = o.photo.existsAsFile() ? juce::ImageFileFormat::loadFrom (o.photo) : juce::Image();

        g.fillAll (night);

        if (photo.isValid())
        {
            g.drawImage (photo, juce::Rectangle<float> (0, 0, W, H), juce::RectanglePlacement::fillDestination);

            // Darker towards the bottom, so the title and the wave read on any photo.
            juce::ColourGradient shade (night.withAlpha (0.2f), 0, 0, night.withAlpha (0.94f), 0, H, false);
            shade.addColour (0.42, night.withAlpha (0.32f));
            g.setGradientFill (shade);
            g.fillAll();
        }
        else
        {
            juce::ColourGradient glow (heath, W / 2.0f, H * 0.18f, night, W / 2.0f, H * 0.18f + 1500.0f, true);
            glow.addColour (0.5, oil);
            g.setGradientFill (glow);
            g.fillAll();

            if (logo != nullptr)
                logo->drawWithin (g, { W / 2.0f - 190.0f, 520.0f, 380.0f, 420.0f }, juce::RectanglePlacement::centred, 0.95f);
        }

        // Title and the line under it: at the top on the Room 99 background, low over a photo.
        const float titleY = photo.isValid() ? 900.0f : 100.0f;
        g.setColour (cream);
        g.setFont (font ("Cooper Black", 100.0f));
        g.drawFittedText (o.title, juce::Rectangle<int> (60, (int) titleY, W - 120, 130), juce::Justification::centred, 1, 0.55f);
        g.setColour (ochre);
        g.setFont (font ("Rockwell", 38.0f, false, 0.25f));
        g.drawFittedText (o.subtitle.toUpperCase(), juce::Rectangle<int> (60, (int) titleY + 135, W - 120, 50), juce::Justification::centred, 1, 0.6f);

        // ROOM 99, bottom right
        const auto markFont = font ("Rockwell", 38.0f, true, 0.08f);
        const auto textW = juce::GlyphArrangement::getStringWidth (markFont, "ROOM 99");
        const float right = W - 55.0f, bottom = H - 75.0f;
        g.setColour (cream.withAlpha (0.88f));
        g.setFont (markFont);
        g.drawText ("ROOM 99", juce::Rectangle<float> (right - textW, bottom - 60.0f, textW, 60.0f), juce::Justification::centredRight);

        if (logo != nullptr)
            logo->drawWithin (g, { right - textW - 72.0f, bottom - 62.0f, 56.0f, 64.0f }, juce::RectanglePlacement::centred, 0.88f);

        return img;
    }

    void drawMoving (juce::Graphics& g, const std::vector<float>& levels, double played, double total)
    {
        const float left = 90.0f, width = W - 180.0f, gap = 7.0f, centreY = 1295.0f;
        const float barW = (width - gap * (numBars - 1)) / numBars;
        const float p = total > 0.0 ? (float) (played / total) : 0.0f;

        for (int i = 0; i < numBars; ++i)
        {
            const float h = 20.0f + levels[(size_t) i] * 280.0f;
            g.setColour ((i + 0.5f) / numBars <= p ? ochre : cream.withAlpha (0.33f));
            g.fillRoundedRectangle (left + i * (barW + gap), centreY - h / 2, barW, h, 6.0f);
        }

        g.setColour (cream.withAlpha (0.2f));
        g.fillRoundedRectangle (left, 1540.0f, width, 10.0f, 5.0f);
        g.setColour (ochre);
        g.fillRoundedRectangle (left, 1540.0f, juce::jmax (10.0f, width * p), 10.0f, 5.0f);

        g.setColour (muted);
        g.setFont (font ("Rockwell", 35.0f));
        g.drawText (mmss (played), juce::Rectangle<float> (left, 1570.0f, 300.0f, 50.0f), juce::Justification::centredLeft);
        g.drawText (mmss (total), juce::Rectangle<float> (left + width - 300.0f, 1570.0f, 300.0f, 50.0f), juce::Justification::centredRight);
    }

    bool ok (HRESULT hr) { return SUCCEEDED (hr); }

    ComPtr<IMFMediaType> audioType (const GUID& subtype, UINT32 rate, UINT32 avgBytes)
    {
        ComPtr<IMFMediaType> t;
        if (! ok (MFCreateMediaType (&t))
            || ! ok (t->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio))
            || ! ok (t->SetGUID (MF_MT_SUBTYPE, subtype))
            || ! ok (t->SetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, 16))
            || ! ok (t->SetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, rate))
            || ! ok (t->SetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, 2))
            || ! ok (t->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, avgBytes)))
            return {};

        if (subtype == MFAudioFormat_PCM && ! ok (t->SetUINT32 (MF_MT_AUDIO_BLOCK_ALIGNMENT, 4)))
            return {};

        return t;
    }

    ComPtr<IMFMediaType> videoType (const GUID& subtype)
    {
        ComPtr<IMFMediaType> t;
        if (! ok (MFCreateMediaType (&t))
            || ! ok (t->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Video))
            || ! ok (t->SetGUID (MF_MT_SUBTYPE, subtype))
            || ! ok (t->SetUINT32 (MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive))
            || ! ok (MFSetAttributeSize (t.Get(), MF_MT_FRAME_SIZE, W, H))
            || ! ok (MFSetAttributeRatio (t.Get(), MF_MT_FRAME_RATE, fps, 1))
            || ! ok (MFSetAttributeRatio (t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1)))
            return {};

        if (subtype == MFVideoFormat_H264 && ! ok (t->SetUINT32 (MF_MT_AVG_BITRATE, 8000000)))
            return {};

        if (subtype == MFVideoFormat_RGB32 && ! ok (t->SetUINT32 (MF_MT_DEFAULT_STRIDE, (UINT32) (W * 4))))
            return {};

        return t;
    }

    bool writeBytes (IMFSinkWriter* writer, DWORD stream, const void* data, DWORD bytes, LONGLONG time, LONGLONG duration)
    {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        BYTE* dest = nullptr;

        if (! ok (MFCreateMemoryBuffer (bytes, &buffer)) || ! ok (buffer->Lock (&dest, nullptr, nullptr)))
            return false;

        std::memcpy (dest, data, bytes);
        buffer->Unlock();
        buffer->SetCurrentLength (bytes);

        return ok (MFCreateSample (&sample)) && ok (sample->AddBuffer (buffer.Get()))
            && ok (sample->SetSampleTime (time)) && ok (sample->SetSampleDuration (duration))
            && ok (writer->WriteSample (stream, sample.Get()));
    }
}

juce::String makeVideo (const juce::File& renderedWav, const juce::File& mp4, const Options& o, std::atomic<double>& progress)
{
    auto fail = [] (const char* what) { return juce::String::fromUTF8 ("Windows no pudo crear el video (") + what + ")."; };

    //==============================================================================
    // The audio: fades, then the level social apps play at.
    juce::WavAudioFormat wavFormat;
    std::unique_ptr<juce::AudioFormatReader> reader (wavFormat.createReaderFor (renderedWav.createInputStream().release(), true));

    if (reader == nullptr || reader->lengthInSamples <= 0)
        return juce::String::fromUTF8 ("No se pudo leer el audio del clip.");

    const auto rate = (UINT32) reader->sampleRate;
    const int n = (int) reader->lengthInSamples;
    juce::AudioBuffer<float> audio (2, n);
    reader->read (&audio, 0, n, 0, true, true);
    reader.reset();

    if (const auto loud = room99::exporter::measure (renderedWav); loud.lufs > -99.0)
        audio.applyGain ((float) juce::Decibels::decibelsToGain (std::min (-14.0 - loud.lufs, -1.0 - loud.truePeakDb)));

    const int fade = std::min (n / 2, (int) (0.5 * rate));
    audio.applyGainRamp (0, fade, 0.0f, 1.0f);
    audio.applyGainRamp (n - fade, fade, 1.0f, 0.0f);

    std::vector<float> levels ((size_t) numBars);
    float loudest = 0.0f;

    for (int i = 0; i < numBars; ++i)
    {
        const int a = (int) ((juce::int64) n * i / numBars), len = std::max (1, (int) ((juce::int64) n * (i + 1) / numBars) - a);
        levels[(size_t) i] = 0.5f * (audio.getRMSLevel (0, a, len) + audio.getRMSLevel (1, a, len));
        loudest = std::max (loudest, levels[(size_t) i]);
    }

    for (auto& l : levels)
        l = loudest > 0.0f ? std::pow (l / loudest, 0.7f) : 0.0f;

    //==============================================================================
    auto logo = juce::Drawable::createFromSVGFile (juce::File (ROOM99_UI_DIR).getChildFile ("logo.svg"));
    const auto background = drawBackground (o, logo.get());
    juce::Image frame (juce::Image::ARGB, W, H, true);

    const double total = (double) n / rate;
    const int numFrames = std::max (1, (int) std::ceil (total * fps));
    std::vector<int16_t> pcm;
    constexpr int audioBlock = 1024;
    int audioPos = 0;

    const bool comOk = ok (CoInitializeEx (nullptr, COINIT_MULTITHREADED));
    const bool mfOk = ok (MFStartup (MF_VERSION));
    juce::String error;

    {
        ComPtr<IMFSinkWriter> writer;
        DWORD videoStream = 0, audioStream = 0;
        auto vOut = videoType (MFVideoFormat_H264), vIn = videoType (MFVideoFormat_RGB32);
        auto aOut = audioType (MFAudioFormat_AAC, rate, 192000 / 8), aIn = audioType (MFAudioFormat_PCM, rate, rate * 4);

        if (! mfOk || ! vOut || ! vIn || ! aOut || ! aIn)
            error = fail ("formato");
        else if (! ok (MFCreateSinkWriterFromURL (mp4.getFullPathName().toWideCharPointer(), nullptr, nullptr, &writer)))
            error = fail ("archivo");
        else if (! ok (writer->AddStream (vOut.Get(), &videoStream)) || ! ok (writer->SetInputMediaType (videoStream, vIn.Get(), nullptr)))
            error = fail ("video");
        else if (! ok (writer->AddStream (aOut.Get(), &audioStream)) || ! ok (writer->SetInputMediaType (audioStream, aIn.Get(), nullptr)))
            error = fail ("audio");
        else if (! ok (writer->BeginWriting()))
            error = fail ("inicio");

        auto writeAudioUntil = [&] (int endSample)
        {
            while (error.isEmpty() && audioPos < std::min (endSample, n))
            {
                const int count = std::min (audioBlock, n - audioPos);
                pcm.resize ((size_t) count * 2);

                for (int i = 0; i < count; ++i)
                    for (int ch = 0; ch < 2; ++ch)
                        pcm[(size_t) (i * 2 + ch)] = (int16_t) juce::roundToInt (juce::jlimit (-1.0f, 1.0f, audio.getSample (ch, audioPos + i)) * 32767.0f);

                if (! writeBytes (writer.Get(), audioStream, pcm.data(), (DWORD) count * 4,
                                  (LONGLONG) audioPos * second / rate, (LONGLONG) count * second / rate))
                    error = fail ("audio");

                audioPos += count;
            }
        };

        std::vector<uint8_t> bytes ((size_t) W * H * 4);

        for (int f = 0; f < numFrames && error.isEmpty(); ++f)
        {
            {
                juce::Graphics g (frame);
                g.drawImageAt (background, 0, 0);
                drawMoving (g, levels, std::min (total, (double) f / fps), total);
            }

            // ARGB images are B, G, R, A in memory: what RGB32 wants, row by row from the top.
            {
                const juce::Image::BitmapData data (frame, juce::Image::BitmapData::readOnly);
                for (int y = 0; y < H; ++y)
                    std::memcpy (bytes.data() + (size_t) y * W * 4, data.getLinePointer (y), (size_t) W * 4);
            }

            if (! writeBytes (writer.Get(), videoStream, bytes.data(), (DWORD) bytes.size(), (LONGLONG) f * second / fps, second / fps))
                error = fail ("cuadro");

            writeAudioUntil ((int) ((juce::int64) (f + 1) * rate / fps));
            progress = (double) (f + 1) / numFrames;
        }

        writeAudioUntil (n);

        if (error.isEmpty() && ! ok (writer->Finalize()))
            error = fail ("final");
    }

    if (mfOk)  MFShutdown();
    if (comOk) CoUninitialize();
    return error;
}
}
