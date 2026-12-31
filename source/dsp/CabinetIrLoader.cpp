#include "CabinetIrLoader.h"

#include <CelineEngine/Components/Finite.h>

#include <cmath>
#include <limits>
#include <memory>

namespace CabinetIrLoader
{
    namespace
    {
        constexpr double minSampleRate = 1000.0;
        constexpr double maxSampleRate = 768000.0;

        void sanitiseNonFinite (juce::AudioBuffer<float>& buffer) noexcept
        {
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                auto* samples = buffer.getWritePointer (ch);
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    if (! CircuitComponents::Finite::isFinite (samples[i]))
                        samples[i] = 0.0f;
            }
        }

        juce::AudioBuffer<float> resampleCapped (const juce::AudioBuffer<float>& source,
                                                 double sourceRate,
                                                 double destinationRate,
                                                 int maxOutputTaps)
        {
            if (sourceRate <= 0.0 || destinationRate <= 0.0
                || juce::approximatelyEqual (sourceRate, destinationRate))
                return source;

            const double ratio = sourceRate / destinationRate;
            const double rawLength = std::round (static_cast<double> (source.getNumSamples()) / ratio);
            if (! CircuitComponents::Finite::isFinite (rawLength) || rawLength < 1.0)
                return {};

            const int length = juce::jlimit (1, juce::jmax (1, maxOutputTaps),
                                             static_cast<int> (std::min (rawLength, static_cast<double> (maxOutputTaps))));

            juce::AudioBuffer<float> original = source;
            juce::MemoryAudioSource memory (original, false);
            juce::ResamplingAudioSource resampler (&memory, false, source.getNumChannels());

            resampler.setResamplingRatio (ratio);
            resampler.prepareToPlay (length, sourceRate);

            juce::AudioBuffer<float> result (source.getNumChannels(), length);
            result.clear();
            resampler.getNextAudioBlock ({ &result, 0, result.getNumSamples() });
            return result;
        }

        void normaliseRms (juce::AudioBuffer<float>& buffer) noexcept
        {
            double loudest = 0.0;

            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            {
                const auto* samples = buffer.getReadPointer (channel);
                double sum = 0.0;

                for (int i = 0; i < buffer.getNumSamples(); ++i)
                {
                    const double s = static_cast<double> (samples[i]);
                    if (CircuitComponents::Finite::isFinite (s))
                        sum += s * s;
                }

                if (CircuitComponents::Finite::isFinite (sum))
                    loudest = juce::jmax (loudest, sum);
            }

            if (! CircuitComponents::Finite::isFinite (loudest) || loudest < 1.0e-8)
                return;

            const double gain = 0.125 / std::sqrt (loudest);
            if (CircuitComponents::Finite::isFinite (gain) && gain > 0.0)
                buffer.applyGain (static_cast<float> (gain));
        }
    } // namespace

    int targetTapCount (double targetSampleRate) noexcept
    {
        const double rate = CircuitComponents::Finite::isFinite (targetSampleRate)
                                ? juce::jlimit (minSampleRate, maxSampleRate, targetSampleRate)
                                : referenceSampleRate;
        return juce::jlimit (1, maximumTaps,
                             juce::roundToInt (static_cast<double> (referenceImpulseSamples) * rate / referenceSampleRate));
    }

    Result loadImpulseResponse (const juce::File& file, double targetSampleRate, bool mixToMono)
    {
        Result out;

        if (! file.existsAsFile())
        {
            out.error = "Cab impulse response not found: " + file.getFullPathName()
                      + " -- the switch is still on, and audio passes through without it.";
            return out;
        }

        const double dstRate = CircuitComponents::Finite::isFinite (targetSampleRate)
                                   ? juce::jlimit (minSampleRate, maxSampleRate, targetSampleRate)
                                   : referenceSampleRate;

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr
            || ! CircuitComponents::Finite::isFinite (reader->sampleRate)
            || reader->sampleRate < minSampleRate || reader->sampleRate > maxSampleRate
            || reader->numChannels < 1 || reader->lengthInSamples < 1)
        {
            out.error = file.getFileName() + " is not an audio file this build can read.";
            return out;
        }

        const int taps = targetTapCount (dstRate);
        const auto neededSource = static_cast<juce::int64> (
            std::ceil (static_cast<double> (taps) * reader->sampleRate / dstRate)) + 32;
        const auto maxSourceFrames = juce::jlimit<juce::int64> (1, 65536, neededSource);
        const int framesToRead = static_cast<int> (juce::jmin (reader->lengthInSamples, maxSourceFrames));
        const int channels = juce::jlimit (1, 2, static_cast<int> (reader->numChannels));

        juce::AudioBuffer<float> response (channels, framesToRead);
        response.clear();

        if (! reader->read (&response, 0, framesToRead, 0, true, reader->numChannels > 1))
        {
            out.error = "Could not read audio from " + file.getFileName() + ".";
            return out;
        }

        sanitiseNonFinite (response);
        response = resampleCapped (response, reader->sampleRate, dstRate, taps);
        if (response.getNumSamples() <= 0 || response.getNumChannels() <= 0)
        {
            out.error = file.getFileName() + " could not be resampled to this sample rate.";
            return out;
        }

        if (response.getNumSamples() > taps)
            response.setSize (response.getNumChannels(), taps, true, true, true);

        if (mixToMono && response.getNumChannels() > 1)
        {
            juce::AudioBuffer<float> mono (1, response.getNumSamples());
            const auto* l = response.getReadPointer (0);
            const auto* r = response.getReadPointer (1);
            auto* dst = mono.getWritePointer (0);
            for (int i = 0; i < response.getNumSamples(); ++i)
                dst[i] = 0.5f * (l[i] + r[i]);
            response = std::move (mono);
        }

        sanitiseNonFinite (response);
        normaliseRms (response);

        out.impulse = std::move (response);
        return out;
    }
} // namespace CabinetIrLoader
