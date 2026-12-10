#include "BypassFade.h"

#include <cstring>

namespace
{
    /** Copies `count` samples out of a ring of mask + 1 floats into `destination`,
        starting at `start` (any integer; it is wrapped) and wrapping as needed. */
    void readRing (const std::vector<float>& ring, int mask, int start, float* destination, int count) noexcept
    {
        auto offset = start & mask;

        while (count > 0)
        {
            const auto chunk = juce::jmin (count, mask + 1 - offset);
            std::memcpy (destination, ring.data() + offset, (size_t) chunk * sizeof (float));
            destination += chunk;
            count -= chunk;
            offset = (offset + chunk) & mask;
        }
    }

    /** Copies `count` samples from `source` into the ring, starting at `start` and wrapping. */
    void writeRing (std::vector<float>& ring, int mask, int start, const float* source, int count) noexcept
    {
        auto offset = start & mask;

        while (count > 0)
        {
            const auto chunk = juce::jmin (count, mask + 1 - offset);
            std::memcpy (ring.data() + offset, source, (size_t) chunk * sizeof (float));
            source += chunk;
            count -= chunk;
            offset = (offset + chunk) & mask;
        }
    }
}

void BypassFade::prepare (int numChannels, int maxBlockSize, int maxDelaySamples, double sampleRate)
{
    const auto channels = juce::jmax (1, numChannels);

    dry.setSize (channels, juce::jmax (1, maxBlockSize));

    // Power of two so the read position wraps with a mask, and one longer than the
    // longest delay.
    const auto length = juce::nextPowerOfTwo (juce::jmax (1, maxDelaySamples) + 1);
    delayLines.assign ((size_t) channels, std::vector<float> ((size_t) length, 0.0f));
    mask = length - 1;
    writeIndex = 0;
    dryChannels = 0;
    currentDelay = -1;
    previousDelay = 0;
    delayFadeRemaining = 0;

    delayFadeLength = juce::jmax (1, juce::roundToInt (fadeSeconds * sampleRate));

    wet.reset (sampleRate, fadeSeconds);
}

void BypassFade::reset (bool bypassed)
{
    for (auto& line : delayLines)
        std::fill (line.begin(), line.end(), 0.0f);

    writeIndex = 0;
    currentDelay = -1;
    previousDelay = 0;
    delayFadeRemaining = 0;
    wet.setCurrentAndTargetValue (bypassed ? 0.0f : 1.0f);
}

void BypassFade::pushDry (const juce::AudioBuffer<float>& input, int latencySamples,
                          bool needDryCopy) noexcept
{
    const auto numSamples = juce::jmin (input.getNumSamples(), dry.getNumSamples());
    const auto delay = juce::jlimit (0, mask, latencySamples);

    if (currentDelay < 0)
    {
        currentDelay = delay;
    }
    else if (delay != currentDelay)
    {
        // A change during a fade restarts it from the delay it was heading for.
        previousDelay = currentDelay;
        currentDelay = delay;
        delayFadeRemaining = delayFadeLength;
    }

    dryChannels = juce::jmin (input.getNumChannels(), dry.getNumChannels());

    if (delayFadeRemaining == 0)
    {
        // No latency crossfade running, so the delayed read is a plain copy of past
        // input: output sample i is the input currentDelay samples earlier. The first
        // currentDelay of them are still in the ring from earlier blocks, and are read
        // before this block's input overwrites anything; the rest are this block's own.
        const auto fromRing = juce::jmin (currentDelay, numSamples);
        const auto ringLength = mask + 1;
        const auto ringSkip = juce::jmax (0, numSamples - ringLength);
        const auto ringWriteCount = numSamples - ringSkip;
        const auto ringWriteStart = (writeIndex + ringSkip) & mask;

        for (int ch = 0; ch < dryChannels; ++ch)
        {
            auto& line = delayLines[(size_t) ch];
            const auto* in = input.getReadPointer (ch);

            if (needDryCopy)
            {
                auto* out = dry.getWritePointer (ch);
                readRing (line, mask, writeIndex - currentDelay, out, fromRing);

                if (numSamples > fromRing)
                    std::memcpy (out + fromRing, in, (size_t) (numSamples - fromRing) * sizeof (float));
            }

            writeRing (line, mask, ringWriteStart, in + ringSkip, ringWriteCount);
        }

        writeIndex = (writeIndex + numSamples) & mask;
        return;
    }

    for (int ch = 0; ch < dryChannels; ++ch)
    {
        auto& line = delayLines[(size_t) ch];
        const auto* in = input.getReadPointer (ch);
        auto* out = dry.getWritePointer (ch);
        auto write = writeIndex;

        auto remaining = delayFadeRemaining;

        for (int i = 0; i < numSamples; ++i)
        {
            line[(size_t) write] = in[i];
            const auto now = line[(size_t) ((write - currentDelay) & mask)];

            if (remaining > 0)
            {
                const auto before = line[(size_t) ((write - previousDelay) & mask)];
                const auto oldWeight = (float) remaining / (float) delayFadeLength;
                out[i] = now + oldWeight * (before - now);
                --remaining;
            }
            else
            {
                out[i] = now;
            }

            write = (write + 1) & mask;
        }
    }

    writeIndex = (writeIndex + numSamples) & mask;
    delayFadeRemaining = juce::jmax (0, delayFadeRemaining - numSamples);
}

void BypassFade::mix (juce::AudioBuffer<float>& processed, bool bypassed) noexcept
{
    wet.setTargetValue (bypassed ? 0.0f : 1.0f);

    const auto numSamples = juce::jmin (processed.getNumSamples(), dry.getNumSamples());
    const auto channels = juce::jmin (processed.getNumChannels(), dryChannels);

    if (! wet.isSmoothing())
    {
        // Settled: all processed needs nothing, all dry is the copy.
        if (! bypassed)
            return;

        for (int ch = 0; ch < channels; ++ch)
            processed.copyFrom (ch, 0, dry, ch, 0, numSamples);

        return;
    }

    const auto* const drySamples = dry.getArrayOfReadPointers();
    auto* const processedSamples = processed.getArrayOfWritePointers();

    for (int i = 0; i < numSamples; ++i)
    {
        const auto amount = wet.getNextValue();

        for (int ch = 0; ch < channels; ++ch)
        {
            const auto d = drySamples[ch][i];
            processedSamples[ch][i] = d + amount * (processedSamples[ch][i] - d);
        }
    }
}

void BypassFade::substituteDry (juce::AudioBuffer<float>& processed, bool bypassed) noexcept
{
    wet.setTargetValue (bypassed ? 0.0f : 1.0f);

    const auto numSamples = juce::jmin (processed.getNumSamples(), dry.getNumSamples());
    const auto channels = juce::jmin (processed.getNumChannels(), dryChannels);

    wet.skip (numSamples);

    for (int ch = 0; ch < channels; ++ch)
        processed.copyFrom (ch, 0, dry, ch, 0, numSamples);
}
