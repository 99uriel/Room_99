#pragma once
#include <filesystem>
#include <memory>
#include <string>

/*  A Neural Amp Modeler profile (.nam) ready to play, kept apart from JUCE so the NAM, Eigen
    and resampler headers (which pull in <windows.h>) never meet JUCE's.

    load() reads the file, resamples to the model's rate when the device runs at another one,
    and settles the model with silence: do it off the audio thread. process() is real-time safe
    for blocks up to the maxBlock given to load() (longer blocks are split).
*/
namespace room99::nam
{
    class Profile
    {
    public:
        static std::unique_ptr<Profile> load (const std::filesystem::path&, double sampleRate, int maxBlock, std::string& error);
        ~Profile();

        void process (float* inOut, int numSamples);   // mono, in place
        float normalisingGain() const;                  // brings the profile's loudness to -18 dB, 1 if unknown

    private:
        Profile();
        struct Impl;
        std::unique_ptr<Impl> impl;
    };
}
