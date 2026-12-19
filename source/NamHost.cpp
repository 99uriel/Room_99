#include "NamHost.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "NAM/dsp.h"
#include "NAM/get_dsp.h"
// The resampler comes from iPlug2 and expects two of its constants.
namespace iplug { constexpr double PI = 3.14159265358979323846; }
constexpr int DEFAULT_BLOCK_SIZE = 512;
#include "dsp/ResamplingContainer/ResamplingContainer.h"

namespace room99::nam
{
struct Profile::Impl
{
    std::unique_ptr<::nam::DSP> model;
    std::unique_ptr<::dsp::ResamplingContainer<float, 1, 12>> resampler;
    std::vector<float> out;
    int maxBlock = 0;
    float gain = 1.0f;

    void run (float* inOut, int n)
    {
        float* in[] = { inOut };
        float* o[] = { out.data() };

        if (resampler != nullptr)
            resampler->ProcessBlock (in, o, n, [this] (float** i, float** x, int k) { model->process (i, x, k); });
        else
            model->process (in, o, n);

        std::copy (out.begin(), out.begin() + n, inOut);
    }
};

Profile::Profile() : impl (std::make_unique<Impl>()) {}
Profile::~Profile() = default;

std::unique_ptr<Profile> Profile::load (const std::filesystem::path& file, double sampleRate, int maxBlock, std::string& error)
{
    try
    {
        auto model = ::nam::get_dsp (file, ::nam::DspLoadOptions { false });

        if (model == nullptr || model->NumInputChannels() != 1 || model->NumOutputChannels() != 1)
        {
            error = "El perfil no es de un canal (mono)";
            return nullptr;
        }

        std::unique_ptr<Profile> p (new Profile());
        auto& d = *p->impl;
        d.maxBlock = std::max (32, maxBlock);
        d.out.resize ((size_t) d.maxBlock);

        const auto modelRate = model->GetExpectedSampleRate();
        auto modelBlock = d.maxBlock;

        if (modelRate > 0 && std::abs (modelRate - sampleRate) > 1.0 && ! model->SupportsArbitrarySampleRate())
        {
            d.resampler = std::make_unique<::dsp::ResamplingContainer<float, 1, 12>> (modelRate);
            d.resampler->Reset (sampleRate, d.maxBlock);
            // Generous room for what the resampler hands the model per block.
            modelBlock = (int) std::ceil (d.maxBlock * modelRate / sampleRate) * 2 + 64;
            model->ResetAndPrewarm (modelRate, modelBlock);
        }
        else
        {
            model->ResetAndPrewarm (sampleRate, modelBlock);
        }

        if (model->HasLoudness())
            d.gain = (float) std::pow (10.0, (-18.0 - model->GetLoudness()) / 20.0);

        d.model = std::move (model);
        return p;
    }
    catch (const std::exception& e)
    {
        error = e.what();
    }
    catch (...)
    {
        error = "No se pudo leer el perfil";
    }

    return nullptr;
}

void Profile::process (float* inOut, int numSamples)
{
    for (int start = 0; start < numSamples; start += impl->maxBlock)
        impl->run (inOut + start, std::min (impl->maxBlock, numSamples - start));
}

float Profile::normalisingGain() const    { return impl->gain; }
}
