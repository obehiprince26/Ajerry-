#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <string>

namespace AjerryParameters
{
    inline constexpr auto gateThreshold = "gate.threshold";
    inline constexpr auto gateRange = "gate.range";
    inline constexpr auto gateBypass = "gate.bypass";

    inline constexpr auto spotAmount = "spot.amount";
    inline constexpr auto spotSpeed = "spot.speed";
    inline constexpr auto spotKey = "spot.key";
    inline constexpr auto spotScale = "spot.scale";
    inline constexpr auto spotLock = "spot.lock";
    inline constexpr auto spotBypass = "spot.bypass";
    inline constexpr auto spotRange = "spot.range";

    enum class SpotRangeMode { LiveVocal, Extended };

    inline constexpr double getSpotMinFrequencyHz(SpotRangeMode mode) noexcept
    {
        return mode == SpotRangeMode::Extended ? 45.0 : 105.0;
    }

    inline juce::StringArray getSpotRangeChoices()
    {
        return { "Live Vocal (105 Hz)", "Extended (45 Hz)" };
    }

    inline constexpr auto eqHighPass = "eq.hp";
    inline constexpr auto eqLowPass = "eq.lp";
    inline constexpr auto eqBypass = "eq.bypass";

    inline constexpr auto compThreshold = "comp.threshold";
    inline constexpr auto compRatio = "comp.ratio";
    inline constexpr auto compGain = "comp.gain";
    inline constexpr auto compBypass = "comp.bypass";

    inline constexpr auto softenAmount = "soften.amount";
    inline constexpr auto softenMode = "soften.mode";
    inline constexpr auto softenBypass = "soften.bypass";

    inline constexpr auto doublerMix = "doubler.mix";
    inline constexpr auto doublerMode = "doubler.mode";
    inline constexpr auto doublerBypass = "doubler.bypass";

    inline constexpr auto delayTime = "delay.time";
    inline constexpr auto delayAmount = "delay.amount";
    inline constexpr auto delayBypass = "delay.bypass";

    inline constexpr auto reverbRoom = "reverb.room";
    inline constexpr auto reverbAmount = "reverb.amount";
    inline constexpr auto reverbBypass = "reverb.bypass";

    inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        using namespace juce;
        AudioProcessorValueTreeState::ParameterLayout layout;

        const auto addFloat = [&layout](const char* id, const char* name,
                                        NormalisableRange<float> range, float initial)
        {
            layout.add(std::make_unique<AudioParameterFloat>(ParameterID{id, 1}, name, range, initial));
        };
        const auto addBool = [&layout](const char* id, const char* name)
        {
            layout.add(std::make_unique<AudioParameterBool>(ParameterID{id, 1}, name, false));
        };

        addFloat(gateThreshold, "Gate Threshold", {-60.0f, 0.0f, 1.0f}, 0.0f);
        addFloat(gateRange, "Gate Range", {-60.0f, 0.0f, 1.0f}, 0.0f);
        addBool(gateBypass, "Gate Bypass");

        addFloat(spotAmount, "SPOT Amount", {0.0f, 100.0f, 1.0f}, 0.0f);
        addFloat(spotSpeed, "SPOT Speed", {0.0f, 100.0f, 1.0f}, 0.0f);
        StringArray keys{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        layout.add(std::make_unique<AudioParameterChoice>(ParameterID{spotKey, 1}, "SPOT Key", keys, 0));
        layout.add(std::make_unique<AudioParameterChoice>(ParameterID{spotScale, 1}, "SPOT Scale",
                                                           StringArray{"Major", "Minor", "Chromatic"}, 0));
        addBool(spotLock, "SPOT Lock Key");
        addBool(spotBypass, "SPOT Bypass");
        layout.add(std::make_unique<AudioParameterChoice>(ParameterID{spotRange, 1}, "SPOT Range",
                                                           getSpotRangeChoices(), 0));

        addFloat(eqHighPass, "EQ High Pass", {20.0f, 20000.0f, 1.0f, 0.35f}, 80.0f);
        addFloat(eqLowPass, "EQ Low Pass", {20.0f, 20000.0f, 1.0f, 0.35f}, 16000.0f);
        for (const auto* band : {"low", "lowmid", "mid", "high"})
        {
            const auto gainId = std::string("eq.") + band + ".gain";
            const auto freqId = std::string("eq.") + band + ".freq";
            const auto qId = std::string("eq.") + band + ".q";
            addFloat(gainId.c_str(), (std::string(band) + " Gain").c_str(), {-12.0f, 12.0f, 0.1f}, 0.0f);
            addFloat(freqId.c_str(), (std::string(band) + " Frequency").c_str(), {20.0f, 20000.0f, 1.0f, 0.35f}, 1000.0f);
            addFloat(qId.c_str(), (std::string(band) + " Q").c_str(), {0.1f, 10.0f, 0.1f}, 0.8f);
        }
        addBool(eqBypass, "EQ Bypass");

        addFloat(compThreshold, "Compressor Threshold", {-60.0f, 0.0f, 1.0f}, -18.0f);
        addFloat(compRatio, "Compressor Ratio", {1.0f, 20.0f, 0.1f}, 4.0f);
        addFloat(compGain, "Compressor Gain Normal", {-12.0f, 12.0f, 0.1f}, 4.0f);
        addBool(compBypass, "Compressor Bypass");

        addFloat(softenAmount, "Soften Amount", {0.0f, 100.0f, 1.0f}, 50.0f);
        layout.add(std::make_unique<AudioParameterChoice>(ParameterID{softenMode, 1}, "Soften Mode",
                                                           StringArray{"Guitar", "Vocals", "Mix Bus"}, 1));
        addBool(softenBypass, "Soften Bypass");

        addFloat(doublerMix, "Doubler Mix", {0.0f, 100.0f, 1.0f}, 60.0f);
        layout.add(std::make_unique<AudioParameterChoice>(ParameterID{doublerMode, 1}, "Doubler Mode",
                                                           StringArray{"Verse", "Chorus", "Rap", "Trap", "Hook"}, 1));
        addBool(doublerBypass, "Doubler Bypass");

        addFloat(delayTime, "Delay Time", {10.0f, 1000.0f, 1.0f}, 300.0f);
        addFloat(delayAmount, "Delay Amount", {0.0f, 100.0f, 1.0f}, 30.0f);
        addBool(delayBypass, "Delay Bypass");

        layout.add(std::make_unique<AudioParameterChoice>(ParameterID{reverbRoom, 1}, "Reverb Room",
                                                           StringArray{"Small Room", "Studio", "Hall", "Cathedral"}, 2));
        addFloat(reverbAmount, "Reverb Amount", {0.0f, 100.0f, 1.0f}, 40.0f);
        addBool(reverbBypass, "Reverb Bypass");

        return layout;
    }
}
