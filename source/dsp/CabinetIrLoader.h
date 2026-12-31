#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace CabinetIrLoader
{
    /** Reference IR duration cap: 2048 taps at 48 kHz (~42.7 ms), scaled linearly with
        sample rate up to `maximumTaps`. */
    inline constexpr int referenceImpulseSamples = 2048;
    inline constexpr double referenceSampleRate = 48000.0;
    inline constexpr int maximumTaps = 8192;

    struct Result
    {
        juce::AudioBuffer<float> impulse;
        juce::String error;

        bool ok() const noexcept { return error.isEmpty() && impulse.getNumSamples() > 0 && impulse.getNumChannels() > 0; }
    };

    /** Computes the capped tap length for `targetSampleRate`. */
    int targetTapCount (double targetSampleRate) noexcept;

    /** Loads, validates, sanitises (zeroing any NaN/Inf), resamples to `targetSampleRate`,
        truncates to the tap cap, optionally mixes stereo IRs down to mono (`mixToMono`),
        and RMS-normalises a cabinet impulse response (0.125 / sqrt(E), matching
        juce::dsp::Convolution's Normalise::yes). */
    Result loadImpulseResponse (const juce::File& file, double targetSampleRate, bool mixToMono = false);
} // namespace CabinetIrLoader
