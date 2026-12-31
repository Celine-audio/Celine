#include "PartitionedConvolver.h"

#include <algorithm>

#if defined (_MSC_VER)
    #define CELINE_DSP_RESTRICT __restrict
#elif defined (__GNUC__) || defined (__clang__)
    #define CELINE_DSP_RESTRICT __restrict__
#else
    #define CELINE_DSP_RESTRICT
#endif

namespace
{
    /** Number of running totals in the dot product: 16 independent sums (four NEON
        vectors) let the compiler vectorise without -ffast-math and keep the units busy. */
    constexpr int accumulators = 16;

    /** Pairwise reduction of 16 independent accumulators: fixed summation order, shallow tree. */
    inline float reduceAccumulators (float sums[accumulators]) noexcept
    {
        for (int width = accumulators / 2; width > 0; width /= 2)
            for (int j = 0; j < width; ++j)
                sums[j] += sums[j + width];

        return sums[0];
    }

    /** Dot product of two runs of floats. */
    float dotProduct (const float* CELINE_DSP_RESTRICT a, const float* CELINE_DSP_RESTRICT b, int numValues) noexcept
    {
        float sums[accumulators] = {};

        int k = 0;

        for (; k + accumulators <= numValues; k += accumulators)
            for (int j = 0; j < accumulators; ++j)
                sums[j] += a[k + j] * b[k + j];

        // Never runs while partitionSize is a multiple of `accumulators`; kept so a change to
        // either doesn't drop values.
        auto remainder = 0.0f;

        for (; k < numValues; ++k)
            remainder += a[k] * b[k];

        return reduceAccumulators (sums) + remainder;
    }

    /** Four consecutive sliding dot products against the same taps, loading each tap once
        and keeping the exact same 16-accumulator pairwise summation order per sample. */
    inline void dotProduct4 (const float* CELINE_DSP_RESTRICT window, const float* CELINE_DSP_RESTRICT taps,
                             int numValues, float& out0, float& out1, float& out2, float& out3) noexcept
    {
        float s0[accumulators] = {};
        float s1[accumulators] = {};
        float s2[accumulators] = {};
        float s3[accumulators] = {};

        int k = 0;

        for (; k + accumulators <= numValues; k += accumulators)
        {
            for (int j = 0; j < accumulators; ++j)
            {
                const auto t = taps[k + j];
                s0[j] += window[k + j] * t;
                s1[j] += window[k + j + 1] * t;
                s2[j] += window[k + j + 2] * t;
                s3[j] += window[k + j + 3] * t;
            }
        }

        float r0 = 0.0f, r1 = 0.0f, r2 = 0.0f, r3 = 0.0f;

        for (; k < numValues; ++k)
        {
            const auto t = taps[k];
            r0 += window[k] * t;
            r1 += window[k + 1] * t;
            r2 += window[k + 2] * t;
            r3 += window[k + 3] * t;
        }

        out0 = reduceAccumulators (s0) + r0;
        out1 = reduceAccumulators (s1) + r1;
        out2 = reduceAccumulators (s2) + r2;
        out3 = reduceAccumulators (s3) + r3;
    }

    /** Two dot products against the same input window (used during head crossfades), reading
        each window sample once with the exact same summation order. */
    inline void dotProductPair (const float* CELINE_DSP_RESTRICT window,
                                const float* CELINE_DSP_RESTRICT tapsA,
                                const float* CELINE_DSP_RESTRICT tapsB,
                                int numValues, float& outA, float& outB) noexcept
    {
        float sumsA[accumulators] = {};
        float sumsB[accumulators] = {};

        int k = 0;

        for (; k + accumulators <= numValues; k += accumulators)
        {
            for (int j = 0; j < accumulators; ++j)
            {
                const auto w = window[k + j];
                sumsA[j] += w * tapsA[k + j];
                sumsB[j] += w * tapsB[k + j];
            }
        }

        float remA = 0.0f, remB = 0.0f;

        for (; k < numValues; ++k)
        {
            const auto w = window[k];
            remA += w * tapsA[k];
            remB += w * tapsB[k];
        }

        outA = reduceAccumulators (sumsA) + remA;
        outB = reduceAccumulators (sumsB) + remB;
    }

    /** acc += a * b over complex numbers. Written out because std::complex's operator*
        handles NaN/infinity cases and won't vectorise; same result for finite values. */
    void multiplyAccumulate (std::complex<float>* CELINE_DSP_RESTRICT acc,
                             const std::complex<float>* CELINE_DSP_RESTRICT a,
                             const std::complex<float>* CELINE_DSP_RESTRICT b, int count) noexcept
    {
        // Layout-compatible with float[2] ([complex.numbers.general]).
        auto* CELINE_DSP_RESTRICT out = reinterpret_cast<float*> (acc);
        const auto* CELINE_DSP_RESTRICT left = reinterpret_cast<const float*> (a);
        const auto* CELINE_DSP_RESTRICT right = reinterpret_cast<const float*> (b);

        for (int i = 0; i < count; ++i)
        {
            const auto ar = left[i * 2], ai = left[i * 2 + 1];
            const auto br = right[i * 2], bi = right[i * 2 + 1];

            out[i * 2]     += ar * br - ai * bi;
            out[i * 2 + 1] += ar * bi + ai * br;
        }
    }
}

void PartitionedConvolver::prepare (int channelCount, int maximumIrLength)
{
    const std::scoped_lock dl (designLock);
    const juce::SpinLock::ScopedLockType sl (swapLock);

    numChannels = juce::jmax (1, channelCount);

    // The first partition is the head; the rest is the tail.
    const auto tailLength = juce::jmax (0, maximumIrLength - partitionSize);
    numPartitions = (tailLength + partitionSize - 1) / partitionSize;

    // Overlap-save: each frame is transformed with the one before it; the second half of
    // the result is free of wrap-around.
    fftSize = partitionSize * 2;
    const auto fftOrder = juce::roundToInt (std::log2 ((double) fftSize));
    fft = std::make_unique<juce::dsp::FFT> (fftOrder);
    designFft = std::make_unique<juce::dsp::FFT> (fftOrder);

    channels.clear();
    channels.resize ((size_t) numChannels);

    for (auto& channel : channels)
    {
        // Each sample is stored in both halves, so the latest partitionSize samples are
        // contiguous.
        channel.ring.assign ((size_t) partitionSize * 2, 0.0f);
        channel.previous.assign ((size_t) partitionSize, 0.0f);
        channel.tailFifo.assign ((size_t) partitionSize, 0.0f);
        channel.fdl.assign ((size_t) juce::jmax (1, numPartitions) * (size_t) fftSize, Complex {});
    }

    timeScratch.assign ((size_t) fftSize, Complex {});
    freqScratch.assign ((size_t) fftSize, Complex {});
    accumulator.assign ((size_t) fftSize, Complex {});

    designTime.assign ((size_t) fftSize, Complex {});

    const auto headSize = (size_t) (numChannels * partitionSize);
    designHead.assign (headSize, 0.0f);
    headActive.assign (headSize, 0.0f);
    headTarget.assign (headSize, 0.0f);
    headPending.assign (headSize, 0.0f);

    const auto tailSize = (size_t) numChannels * (size_t) numPartitions * (size_t) fftSize;
    designTail.assign (tailSize, Complex {});
    tailActive.assign (tailSize, Complex {});
    tailTarget.assign (tailSize, Complex {});
    tailPending.assign (tailSize, Complex {});

    pendingReady.store (false, std::memory_order_relaxed);
    pendingDiscardFlag.store (false, std::memory_order_relaxed);
    loaded.store (false, std::memory_order_relaxed);
    clearHistoryRequested.store (false, std::memory_order_relaxed);

    pendingPartitions = 0;
    pendingDiscardsHistory = false;
    activePartitions = 0;
    targetPartitions = 0;

    rampFramesLeft = 0;
    headRampLeft = 0;
    applied = false;
    writeIndex = 0;
    framePosition = 0;
}

void PartitionedConvolver::clearHistory() noexcept
{
    for (auto& channel : channels)
    {
        std::fill (channel.ring.begin(), channel.ring.end(), 0.0f);
        std::fill (channel.previous.begin(), channel.previous.end(), 0.0f);
        std::fill (channel.tailFifo.begin(), channel.tailFifo.end(), 0.0f);
        std::fill (channel.fdl.begin(), channel.fdl.end(), Complex {});
    }
}

void PartitionedConvolver::reset()
{
    clearHistory();

    writeIndex = 0;
    framePosition = 0;
}

void PartitionedConvolver::setImpulseResponse (const juce::AudioBuffer<float>& ir,
                                               bool discardHistory)
{
    const std::scoped_lock dl (designLock);
    if (designFft == nullptr || ir.getNumChannels() <= 0)
        return;

    // The partitions this response reaches; the rest are written as zeros, which the old
    // response fades out to. Everything is prepared into message-thread staging buffers
    // off swapLock so the audio thread's try-lock only ever contends with a pointer swap.
    const auto reachedTail = juce::jmax (0, ir.getNumSamples() - partitionSize);
    const auto reachedPartitions = juce::jlimit (0, numPartitions,
                                                 (reachedTail + partitionSize - 1) / partitionSize);

    for (int channel = 0; channel < numChannels; ++channel)
    {
        // A mono response is used for every channel.
        const auto* taps = ir.getReadPointer (juce::jmin (channel, ir.getNumChannels() - 1));
        const auto numTaps = ir.getNumSamples();

        const auto tapAt = [&] (int index) { return index < numTaps ? taps[index] : 0.0f; };

        // Head, time-reversed so process() reads forwards.
        auto* head = designHead.data() + (size_t) (channel * partitionSize);

        for (int i = 0; i < partitionSize; ++i)
            head[i] = tapAt (partitionSize - 1 - i);

        // Tail, starting one partition in, matching the engine's one-frame delay.
        for (int partition = 0; partition < reachedPartitions; ++partition)
        {
            std::fill (designTime.begin(), designTime.end(), Complex {});

            // Zero-padded to the full frame so the circular convolution is linear.
            for (int i = 0; i < partitionSize; ++i)
                designTime[(size_t) i] = Complex { tapAt (partitionSize + partition * partitionSize + i), 0.0f };

            auto* dest = designTail.data()
                       + (size_t) ((channel * numPartitions + partition) * fftSize);
            designFft->perform (designTime.data(), dest, false);
        }

        // Partitions past the response are all zero in frequency domain too.
        if (reachedPartitions < numPartitions)
        {
            auto* zeroStart = designTail.data()
                            + (size_t) ((channel * numPartitions + reachedPartitions) * fftSize);
            auto* zeroEnd = designTail.data()
                          + (size_t) ((channel * numPartitions + numPartitions) * fftSize);
            std::fill (zeroStart, zeroEnd, Complex {});
        }
    }

    {
        const juce::SpinLock::ScopedLockType sl (swapLock);
        headPending.swap (designHead);
        tailPending.swap (designTail);
        pendingPartitions = reachedPartitions;
        pendingDiscardsHistory = discardHistory;
        pendingDiscardFlag.store (discardHistory, std::memory_order_relaxed);
        pendingReady.store (true, std::memory_order_release);
    }

    loaded.store (true, std::memory_order_release);
}

void PartitionedConvolver::processFrame (int channelIndex) noexcept
{
    if (numPartitions <= 0)
        return;

    auto& channel = channels[(size_t) channelIndex];

    // [previous frame | this frame]; this frame is the ring's first half, just written by
    // convolveHead().
    for (int i = 0; i < partitionSize; ++i)
    {
        timeScratch[(size_t) i] = Complex { channel.previous[(size_t) i], 0.0f };
        timeScratch[(size_t) (partitionSize + i)] = Complex { channel.ring[(size_t) i], 0.0f };
    }

    std::copy (channel.ring.begin(), channel.ring.begin() + partitionSize,
               channel.previous.begin());

    // The newest spectrum goes directly into the FDL at writeIndex; partition k pairs
    // with the spectrum k frames older.
    auto* fdlSlot = channel.fdl.data() + (size_t) writeIndex * (size_t) fftSize;
    fft->perform (timeScratch.data(), fdlSlot, false);

    // A response that fits in the head has no tail. The transform above is still needed,
    // for the history.
    if (activePartitions <= 0)
    {
        std::fill (channel.tailFifo.begin(), channel.tailFifo.end(), 0.0f);
        return;
    }

    // Real inputs give conjugate-symmetric spectra, so only the lower half is multiplied;
    // the rest is mirrored afterwards.
    const auto half = fftSize / 2;

    std::fill (accumulator.begin(), accumulator.begin() + half + 1, Complex {});

    const auto* filter = tailActive.data() + (size_t) (channelIndex * numPartitions * fftSize);

    for (int partition = 0; partition < activePartitions; ++partition)
    {
        // Modulo the prepared count: the history ring spans every prepared partition.
        int slot = writeIndex - partition;
        if (slot < 0)
            slot += numPartitions;

        const auto* history = channel.fdl.data() + (size_t) (slot * fftSize);
        const auto* taps = filter + (size_t) (partition * fftSize);

        multiplyAccumulate (accumulator.data(), history, taps, half + 1);
    }

    for (int bin = 1; bin < half; ++bin)
        accumulator[(size_t) (fftSize - bin)] = std::conj (accumulator[(size_t) bin]);

    fft->perform (accumulator.data(), freqScratch.data(), true);

    // The first half has wrap-around; the second half is the output.
    for (int i = 0; i < partitionSize; ++i)
        channel.tailFifo[(size_t) i] = freqScratch[(size_t) (partitionSize + i)].real();
}

void PartitionedConvolver::pickUpPendingFilter() noexcept
{
    if (! pendingReady.load (std::memory_order_acquire))
        return;

    // Try-lock: if the message thread is mid-update, pick up the filter later.
    const juce::SpinLock::ScopedTryLockType sl (swapLock);

    if (! sl.isLocked())
        return;

    const bool freshStart = pendingDiscardsHistory;
    if (pendingDiscardsHistory)
    {
        clearHistory();
        writeIndex = 0;
        framePosition = 0;
        pendingDiscardsHistory = false;
    }

    // Start from wherever the head fade has reached.
    settleHeadRamp();

    headTarget.swap (headPending);
    tailTarget.swap (tailPending);
    targetPartitions = pendingPartitions;
    pendingDiscardFlag.store (false, std::memory_order_relaxed);
    pendingReady.store (false, std::memory_order_relaxed);

    if (applied && ! freshStart)
    {
        // During the crossfade, cover both the old and new responses' partitions.
        activePartitions = juce::jmax (activePartitions, targetPartitions);
        rampFramesLeft = rampFrames;
        headRampLeft = headRampSamples;
        return;
    }

    // First filter or freshly re-enabled with discarded history: install directly so no
    // stale idle impulse response bleeds in.
    headActive.swap (headTarget);
    tailActive.swap (tailTarget);
    activePartitions = targetPartitions;
    rampFramesLeft = 0;
    headRampLeft = 0;
    applied = true;
}

void PartitionedConvolver::settleHeadRamp() noexcept
{
    if (headRampLeft <= 0)
        return;

    const auto reached = 1.0f - (float) headRampLeft / (float) headRampSamples;

    for (size_t i = 0; i < headActive.size(); ++i)
        headActive[i] += (headTarget[i] - headActive[i]) * reached;

    headRampLeft = 0;
}

void PartitionedConvolver::advanceRamp() noexcept
{
    if (rampFramesLeft <= 0)
        return;

    const auto step = 1.0f / (float) rampFramesLeft;
    const auto halfPlusOne = (size_t) (fftSize / 2 + 1);

    // Tail only (the head fades per sample in convolveHead), up to the longer of the two
    // responses. Only the lower half of each spectrum is ever read (the upper half is
    // reconstructed by conjugation in processFrame).
    for (int channel = 0; channel < numChannels; ++channel)
    {
        const auto channelBase = (size_t) channel * (size_t) numPartitions * (size_t) fftSize;

        for (int partition = 0; partition < activePartitions; ++partition)
        {
            const auto first = channelBase + (size_t) partition * (size_t) fftSize;
            auto* CELINE_DSP_RESTRICT active = tailActive.data() + first;
            const auto* CELINE_DSP_RESTRICT target = tailTarget.data() + first;

            for (size_t bin = 0; bin < halfPlusOne; ++bin)
                active[bin] += (target[bin] - active[bin]) * step;
        }
    }

    --rampFramesLeft;

    // Fade done: drop the partitions only the old response reached.
    if (rampFramesLeft == 0)
        activePartitions = targetPartitions;
}

void PartitionedConvolver::convolveHead (int channelIndex, float* samples, int numSamples,
                                        int rampLeftAtStart) noexcept
{
    auto& channel = channels[(size_t) channelIndex];

    auto* CELINE_DSP_RESTRICT ring = channel.ring.data();
    const auto* CELINE_DSP_RESTRICT tail = channel.tailFifo.data();
    const auto* CELINE_DSP_RESTRICT taps = headActive.data() + (size_t) (channelIndex * partitionSize);

    if (rampLeftAtStart <= 0)
    {
        int i = 0;

        for (; i + 4 <= numSamples; i += 4)
        {
            const auto position = framePosition + i;
            const auto in0 = samples[i];
            const auto in1 = samples[i + 1];
            const auto in2 = samples[i + 2];
            const auto in3 = samples[i + 3];

            // Write the second half first so ring[position + 1 .. position + 3] still hold
            // the previous frame's samples while all four sliding windows read them.
            ring[position + partitionSize]     = in0;
            ring[position + partitionSize + 1] = in1;
            ring[position + partitionSize + 2] = in2;
            ring[position + partitionSize + 3] = in3;

            float h0 = 0.0f, h1 = 0.0f, h2 = 0.0f, h3 = 0.0f;
            dotProduct4 (ring + position + 1, taps, partitionSize, h0, h1, h2, h3);

            ring[position]     = in0;
            ring[position + 1] = in1;
            ring[position + 2] = in2;
            ring[position + 3] = in3;

            samples[i]     = h0 + tail[position];
            samples[i + 1] = h1 + tail[position + 1];
            samples[i + 2] = h2 + tail[position + 2];
            samples[i + 3] = h3 + tail[position + 3];
        }

        for (; i < numSamples; ++i)
        {
            const auto position = framePosition + i;
            const auto input = samples[i];

            // Written to both halves, so the window is contiguous.
            ring[position] = input;
            ring[position + partitionSize] = input;

            // The window runs oldest to newest and the taps are reversed, so a dot product is the
            // convolution.
            const auto head = dotProduct (ring + position + 1, taps, partitionSize);
            samples[i] = head + tail[position];
        }

        return;
    }

    const auto* CELINE_DSP_RESTRICT incoming = headTarget.data() + (size_t) (channelIndex * partitionSize);

    for (int i = 0; i < numSamples; ++i)
    {
        const auto position = framePosition + i;
        const auto input = samples[i];

        ring[position] = input;
        ring[position + partitionSize] = input;

        // During a head fade both filters are convolved and blended per sample.
        float head = 0.0f, targetHead = 0.0f;
        dotProductPair (ring + position + 1, taps, incoming, partitionSize, head, targetHead);

        const auto left = juce::jmax (0, rampLeftAtStart - i);
        const auto reached = 1.0f - (float) left / (float) headRampSamples;

        samples[i] = head + (targetHead - head) * reached + tail[position];
    }
}

void PartitionedConvolver::process (juce::AudioBuffer<float>& buffer) noexcept
{
    if (fft == nullptr || ! loaded.load (std::memory_order_acquire))
        return;

    if (clearHistoryRequested.exchange (false, std::memory_order_acquire))
        clearHistory();

    // Pick up a waiting filter when none is active yet, when sitting right on a frame
    // boundary (keeping head and tail crossfades aligned), or immediately when the filter
    // discards stale history (e.g. cabinet re-enabled mid-frame after being idle).
    if (! applied || framePosition == 0 || pendingDiscardFlag.load (std::memory_order_acquire))
        pickUpPendingFilter();

    if (! applied)
        return;

    const auto numSamples = buffer.getNumSamples();
    const auto channelsToDo = juce::jmin (numChannels, buffer.getNumChannels());

    for (int start = 0; start < numSamples;)
    {
        // Runs stop at frame boundaries, where the coefficients may change.
        const auto run = juce::jmin (numSamples - start, partitionSize - framePosition);

        // Captured once so every channel blends the same.
        const auto rampAtStart = headRampLeft;

        for (int ch = 0; ch < channelsToDo; ++ch)
            convolveHead (ch, buffer.getWritePointer (ch) + start, run, rampAtStart);

        if (headRampLeft > 0)
        {
            headRampLeft = juce::jmax (0, headRampLeft - run);

            // Element-wise copy: never reallocates on the audio thread.
            if (headRampLeft == 0)
                std::copy (headTarget.begin(), headTarget.end(), headActive.begin());
        }

        start += run;
        framePosition += run;

        if (framePosition < partitionSize)
            continue;

        // Frame complete: pick up any waiting filter, advance the fade, transform the frame.
        framePosition = 0;

        pickUpPendingFilter();
        advanceRamp();

        if (numPartitions > 0)
        {
            if (++writeIndex >= numPartitions)
                writeIndex = 0;

            for (int ch = 0; ch < channelsToDo; ++ch)
                processFrame (ch);
        }
    }
}
