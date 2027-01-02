#include "InputFilePlayer.h"

#include <CelineEngine/Components/Finite.h>

#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

namespace
{
    constexpr int zeroCrossings = 64;

    /** Kernel table resolution, in steps per zero crossing (linearly interpolated). */
    constexpr int tableSteps = 1024;

    /** Kaiser's rule for 90 dB attenuation: 0.1102 (A - 8.7). */
    constexpr double kaiserBeta = 9.0;

    /** Cutoff as a fraction of the lower Nyquist. */
    constexpr double rolloff = 0.95;

    double besselI0 (double x)
    {
        // Power series for I0; about 25 terms at beta = 9.
        double sum = 1.0, term = 1.0;
        const double quarterSquare = 0.25 * x * x;

        for (int k = 1; k < 200; ++k)
        {
            term *= quarterSquare / (double (k) * double (k));
            sum += term;

            if (term < sum * 1.0e-17)
                break;
        }

        return sum;
    }

    /** The windowed sinc from 0 to `zeroCrossings`, plus a guard entry for interpolation.
        Built once, on first use. */
    const std::vector<double>& kernelTable()
    {
        static const std::vector<double> table = []
        {
            std::vector<double> t (static_cast<size_t> (zeroCrossings * tableSteps + 2), 0.0);
            const double norm = 1.0 / besselI0 (kaiserBeta);

            for (int i = 0; i <= zeroCrossings * tableSteps; ++i)
            {
                const double x = double (i) / tableSteps;
                const double r = x / zeroCrossings;
                const double sinc = i == 0 ? 1.0 : std::sin (juce::MathConstants<double>::pi * x)
                                                     / (juce::MathConstants<double>::pi * x);
                const double window = besselI0 (kaiserBeta * std::sqrt (juce::jmax (0.0, 1.0 - r * r))) * norm;

                t[static_cast<size_t> (i)] = sinc * window;
            }

            return t;
        }();

        return table;
    }
    template <typename CancelCheck>
    juce::AudioBuffer<float> resampleImpl (const juce::AudioBuffer<float>& source,
                                           double sourceRate, double destinationRate,
                                           CancelCheck&& isCancelled)
    {
        if (! CircuitComponents::Finite::isFinite (sourceRate)
            || ! CircuitComponents::Finite::isFinite (destinationRate)
            || sourceRate <= 0.0 || destinationRate <= 0.0
            || juce::exactlyEqual (sourceRate, destinationRate)
            || source.getNumSamples() == 0 || source.getNumChannels() <= 0)
            return source;

        const auto& table = kernelTable();
        const auto inLength = source.getNumSamples();
        const double rawOutLength = std::round ((double) inLength * destinationRate / sourceRate);

        if (! CircuitComponents::Finite::isFinite (rawOutLength)
            || rawOutLength > (double) std::numeric_limits<int>::max() / 2.0)
            return {};

        const auto outLength = juce::jmax (1, (int) rawOutLength);

        // Source samples per output sample, and the cutoff relative to the source rate.
        const double step = sourceRate / destinationRate;
        const double scale = juce::jmin (1.0, destinationRate / sourceRate) * rolloff;
        const double reach = zeroCrossings / scale;
        const double tableScale = scale * tableSteps;

        const auto channels = source.getNumChannels();
        juce::AudioBuffer<float> result (channels, outLength);

        // Hoisted once: the channel pointers don't change during the call, and going through
        // the buffer's own pointer arrays skips a lookup per output sample per channel.
        const auto* const src = source.getArrayOfReadPointers();
        auto* const dst = result.getArrayOfWritePointers();

        // Weights depend only on the output sample's fractional position, so they are shared
        // by all channels: each tap's weight is computed once and applied to every channel in
        // the same loop, instead of being stored and reloaded per channel.
        std::vector<double> sums (static_cast<size_t> (juce::jmax (1, channels)), 0.0);

        // Hoisted once: the kernel table doesn't change during the call.
        const auto* const tab = table.data();
        const auto tabSize = table.size();

        for (int n = 0; n < outLength; ++n)
        {
            if ((n & 4095) == 0 && isCancelled())
                return {};

            const double t = n * step;
            const double loD = std::clamp (std::ceil (t - reach), 0.0, static_cast<double> (inLength));
            const double hiD = std::clamp (std::floor (t + reach), -1.0, static_cast<double> (inLength - 1));
            const int first = static_cast<int> (loD);
            const int last = static_cast<int> (hiD);
            const int taps = juce::jmax (0, last - first + 1);

            // The tap weight, identical for every channel.
            const auto weightAt = [&] (int j) -> double
            {
                const double tablePosition = std::abs (t - (first + j)) * tableScale;
                const auto index = (size_t) tablePosition;

                // Rounding can step just past the table at the edge; the kernel is zero there.
                if (index + 1 >= tabSize)
                    return 0.0;

                const double fraction = tablePosition - (double) index;
                return (tab[index] + (tab[index + 1] - tab[index]) * fraction) * scale;
            };

            // One accumulator per channel, each fed in ascending j order exactly as before;
            // mono and stereo keep them in registers. The tap loop is unrolled two at a time,
            // which changes nothing about the order each accumulator sees.
            if (channels == 2)
            {
                const auto* in0 = src[0] + first;
                const auto* in1 = src[1] + first;
                double sum0 = 0.0, sum1 = 0.0;

                int j = 0;

                for (; j + 2 <= taps; j += 2)
                {
                    const auto w0 = weightAt (j);
                    const auto w1 = weightAt (j + 1);
                    sum0 += in0[j] * w0;
                    sum0 += in0[j + 1] * w1;
                    sum1 += in1[j] * w0;
                    sum1 += in1[j + 1] * w1;
                }

                for (; j < taps; ++j)
                {
                    const auto weight = weightAt (j);
                    sum0 += in0[j] * weight;
                    sum1 += in1[j] * weight;
                }

                dst[0][n] = (float) sum0;
                dst[1][n] = (float) sum1;
            }
            else if (channels == 1)
            {
                const auto* in0 = src[0] + first;
                double sum0 = 0.0;

                int j = 0;

                for (; j + 2 <= taps; j += 2)
                {
                    const auto w0 = weightAt (j);
                    const auto w1 = weightAt (j + 1);
                    sum0 += in0[j] * w0;
                    sum0 += in0[j + 1] * w1;
                }

                for (; j < taps; ++j)
                    sum0 += in0[j] * weightAt (j);

                dst[0][n] = (float) sum0;
            }
            else
            {
                for (int channel = 0; channel < channels; ++channel)
                    sums[(size_t) channel] = 0.0;

                for (int j = 0; j < taps; ++j)
                {
                    const auto weight = weightAt (j);

                    for (int channel = 0; channel < channels; ++channel)
                        sums[(size_t) channel] += src[channel][first + j] * weight;
                }

                for (int channel = 0; channel < channels; ++channel)
                    dst[channel][n] = (float) sums[(size_t) channel];
            }
        }

        return result;
    }
}

//==============================================================================
juce::AudioBuffer<float> InputFilePlayer::resample (const juce::AudioBuffer<float>& source,
                                                    double sourceRate, double destinationRate,
                                                    const std::atomic<bool>* cancel)
{
    return resampleImpl (source, sourceRate, destinationRate, [cancel] () noexcept
    {
        return cancel != nullptr && cancel->load (std::memory_order_relaxed);
    });
}

juce::AudioBuffer<float> InputFilePlayer::resample (const juce::AudioBuffer<float>& source,
                                                    double sourceRate, double destinationRate,
                                                    std::function<bool()> shouldStop)
{
    return resampleImpl (source, sourceRate, destinationRate, [&shouldStop]
    {
        return shouldStop && shouldStop();
    });
}

//==============================================================================
InputFilePlayer::InputFilePlayer() = default;

InputFilePlayer::~InputFilePlayer()
{
    // Makes a running decode or resample give up quickly, and drops queued jobs.
    cancelled.store (true, std::memory_order_release);

    if (worker != nullptr)
        worker->removeAllJobs (true, -1);

    worker.reset();
}

void InputFilePlayer::startJob()
{
    // Called with stateLock held so lazy worker creation and job queueing cannot race
    // between load() and prepare().
    if (worker == nullptr)
        worker = std::make_unique<juce::ThreadPool> (juce::ThreadPoolOptions{}
                                                         .withThreadName ("Celine file input")
                                                         .withNumberOfThreads (1));

    ++jobsPending;
    worker->addJob ([this]
    {
        bringUpToDate();
        --jobsPending;
    });
}

void InputFilePlayer::load (const juce::File& file, bool switchToFileWhenLoaded)
{
    const juce::ScopedLock lock (stateLock);
    wantedFile = file;
    forceReload = true;
    switchToFileOnLoad.store (switchToFileWhenLoaded);
    requestGeneration.fetch_add (1, std::memory_order_release);
    startJob();
}

void InputFilePlayer::prepare (double sampleRate)
{
    if (! CircuitComponents::Finite::isFinite (sampleRate) || sampleRate <= 0.0)
        return;

    std::unique_ptr<juce::AudioBuffer<float>> old;

    {
        const juce::ScopedLock lock (stateLock);
        wantedRate = sampleRate;
        audioSampleRate.store (sampleRate, std::memory_order_relaxed);

        // Dropped now, while the audio thread is stopped, so it is never played at the wrong
        // pitch. Under the lock with the rate, so a worker can't install in between.
        if (installedRate > 0.0 && ! juce::exactlyEqual (installedRate, sampleRate))
        {
            installedRate = 0.0;
            installedFile = juce::File{};
            installedSourceRate = 0.0;
            installedTruncated = false;
            old = install (nullptr);
        }

        // Also when nothing is installed: a load running at the old rate will decline to
        // install.
        if (wantedFile != juce::File{} && ! juce::exactlyEqual (installedRate, sampleRate))
        {
            requestGeneration.fetch_add (1, std::memory_order_release);
            startJob();
        }
    }

    // Freed outside both locks.
    old.reset();
}

std::unique_ptr<juce::AudioBuffer<float>> InputFilePlayer::install (std::unique_ptr<juce::AudioBuffer<float>> fresh)
{
    const auto samples = fresh != nullptr ? (juce::int64) fresh->getNumSamples() : 0;

    {
        // Held only for a swap. The audio thread only try-locks.
        const juce::SpinLock::ScopedLockType lock (bufferLock);
        std::swap (current, fresh);
        position.store (0);
        length.store (samples);
        rewindPending.store (false);
        stopRewindPending.store (false);
        playing.store (false);
        transportGain = 0.0f;
    }

    return fresh;
}

void InputFilePlayer::bringUpToDate()
{
    juce::File file;
    double rate = 0.0;
    juce::uint64 generation = 0;

    {
        const juce::ScopedLock lock (stateLock);

        if (wantedFile == juce::File{}
            || (! forceReload && wantedFile == installedFile && juce::exactlyEqual (wantedRate, installedRate)))
            return;

        forceReload = false;
        file = wantedFile;
        rate = wantedRate;
        generation = requestGeneration.load (std::memory_order_acquire);
    }

    auto isAborted = [this, generation] () noexcept
    {
        return cancelled.load (std::memory_order_relaxed)
            || requestGeneration.load (std::memory_order_relaxed) != generation;
    };

    // On failure the previous file keeps playing.
    auto fail = [&] (const juce::String& why)
    {
        const juce::ScopedLock lock (stateLock);
        if (isAborted())
            return;

        problem = why;
        ++loadsFinished;

        // Revert to what is loaded, so a later prepare() doesn't reload the failed file.
        if (wantedFile == file)
        {
            switchToFileOnLoad.store (false);
            wantedFile = installedRate > 0.0 ? installedFile : juce::File{};
        }
    };

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

    if (isAborted())
        return;

    if (reader == nullptr)
    {
        fail (file.existsAsFile() ? file.getFileName() + " is not an audio file this build can read."
                                  : "Input file not found: " + file.getFullPathName());
        return;
    }

    if (! CircuitComponents::Finite::isFinite (reader->sampleRate)
        || reader->sampleRate < 1000.0 || reader->sampleRate > 768000.0
        || reader->numChannels < 1 || reader->lengthInSamples < 1)
    {
        fail (file.getFileName() + " has no audio in it.");
        return;
    }

    const auto cap = (juce::int64) std::floor (maximumSeconds * reader->sampleRate);
    const auto frames = juce::jmin (reader->lengthInSamples, cap);

    if (frames < 1)
    {
        fail (file.getFileName() + " has no audio in it.");
        return;
    }

    const auto channels = juce::jlimit (1, 2, (int) reader->numChannels);

    juce::AudioBuffer<float> raw (channels, (int) frames);
    raw.clear();
    constexpr int readChunkFrames = 65536;

    for (juce::int64 offset = 0; offset < frames; offset += readChunkFrames)
    {
        if (isAborted())
            return;

        const auto chunk = (int) juce::jmin ((juce::int64) readChunkFrames, frames - offset);

        if (! reader->read (&raw, (int) offset, chunk, offset, true, channels > 1))
        {
            fail ("Could not read audio from " + file.getFileName() + ".");
            return;
        }
    }

    // Zero any non-finite floats from corrupt 32-bit float WAVs before resampling/bypass.
    for (int ch = 0; ch < raw.getNumChannels(); ++ch)
    {
        auto* samples = raw.getWritePointer (ch);
        for (int i = 0; i < raw.getNumSamples(); ++i)
            if (! CircuitComponents::Finite::isFinite (samples[i]))
                samples[i] = 0.0f;
    }

    auto resampled = resampleImpl (raw, reader->sampleRate, rate, isAborted);

    if (isAborted())
        return;

    if (resampled.getNumSamples() <= 0 || resampled.getNumChannels() <= 0)
    {
        fail (file.getFileName() + " could not be resampled to this sample rate.");
        return;
    }

    raw.setSize (0, 0);

    auto fresh = std::make_unique<juce::AudioBuffer<float>> (std::move (resampled));
    std::unique_ptr<juce::AudioBuffer<float>> old;

    {
        const juce::ScopedLock lock (stateLock);

        // If another file or rate was requested meanwhile, skip installing; the queued job
        // handles it.
        if (wantedFile != file || ! juce::exactlyEqual (wantedRate, rate))
            return;

        old = install (std::move (fresh));

        installedFile = file;
        installedRate = rate;
        installedSourceRate = reader->sampleRate;
        installedTruncated = reader->lengthInSamples > cap;
        problem.clear();
        ++loadsFinished;

        if (switchToFileOnLoad.exchange (false))
            fileMode.store (true);
    }

    // Freed outside both locks.
    old.reset();
}

bool InputFilePlayer::waitUntilLoaded (int timeoutMilliseconds) const
{
    const auto deadline = std::chrono::steady_clock::now()
                        + std::chrono::milliseconds (juce::jmax (0, timeoutMilliseconds));

    while (jobsPending.load() > 0)
    {
        if (std::chrono::steady_clock::now() >= deadline)
            return false;

        juce::Thread::sleep (2);
    }

    return true;
}

//==============================================================================
void InputFilePlayer::setFileMode (bool shouldPlayFile) noexcept
{
    // An explicit choice cancels a pending switch-on-load.
    switchToFileOnLoad.store (false);

    if (! shouldPlayFile)
        stop();

    fileMode.store (shouldPlayFile);
}

void InputFilePlayer::play() noexcept
{
    // A finished file restarts. The rewind is stored before `playing`, and render() reads
    // them in the other order.
    if (length.load() > 0 && position.load() >= length.load())
        rewindPending.store (true);

    fileMode.store (true);
    playing.store (true);
}

void InputFilePlayer::stop() noexcept
{
    playing.store (false);
    stopRewindPending.store (true, std::memory_order_release);
}

InputFilePlayer::Status InputFilePlayer::getStatus() const
{
    Status status;
    status.position = (rewindPending.load (std::memory_order_acquire)
                       || stopRewindPending.load (std::memory_order_acquire))
                          ? 0
                          : position.load();
    status.length = length.load();
    status.playing = playing.load();
    status.fileMode = fileMode.load();
    status.looping = looping.load();
    status.loading = jobsPending.load() > 0;

    const juce::ScopedLock lock (stateLock);
    status.file = installedFile;
    status.problem = problem;
    status.sampleRate = installedRate;
    status.sourceRate = installedSourceRate;
    status.truncated = installedTruncated;
    status.loadsFinished = loadsFinished;
    return status;
}

//==============================================================================
bool InputFilePlayer::render (float* const* channels, int numChannels, int numSamples) noexcept
{
    const int fadeSamples = juce::jmax (1, juce::roundToInt (audioSampleRate.load (std::memory_order_relaxed) * transportFadeSeconds));
    const float fadeStep = 1.0f / static_cast<float> (fadeSamples);

    if (! fileMode.load (std::memory_order_relaxed))
    {
        // If switching from active file playback back to live input, smoothly crossfade
        // out the file and in the live buffer over transportFadeSeconds to avoid a click.
        if (transportGain <= 0.0f)
            return false;

        const juce::SpinLock::ScopedTryLockType lock (bufferLock);
        const bool haveFile = lock.isLocked() && current != nullptr && current->getNumSamples() > 0 && current->getNumChannels() > 0;
        const auto total = haveFile ? (juce::int64) current->getNumSamples() : 0;
        const int fileChannels = haveFile ? current->getNumChannels() : 0;
        auto at = position.load (std::memory_order_relaxed);

        for (int i = 0; i < numSamples && transportGain > 0.0f; ++i)
        {
            transportGain = juce::jmax (0.0f, transportGain - fadeStep);
            const float fileMix = transportGain;
            const float liveMix = 1.0f - fileMix;

            for (int c = 0; c < numChannels; ++c)
            {
                if (channels[c] == nullptr)
                    continue;

                float fileSample = 0.0f;
                if (haveFile && at < total)
                {
                    if (fileChannels == 1)
                        fileSample = current->getSample (0, (int) at);
                    else if (numChannels == 1)
                        fileSample = 0.5f * (current->getSample (0, (int) at) + current->getSample (1, (int) at));
                    else
                        fileSample = current->getSample (juce::jmin (c, fileChannels - 1), (int) at);
                }

                channels[c][i] = channels[c][i] * liveMix + fileSample * fileMix;
            }

            if (haveFile && at < total)
                ++at;
        }

        if (transportGain <= 0.0f)
        {
            stopRewindPending.store (false, std::memory_order_release);
            rewindPending.store (false, std::memory_order_release);
            position.store (0, std::memory_order_relaxed);
        }
        else if (haveFile)
        {
            position.store (at, std::memory_order_relaxed);
        }

        return false;
    }

    auto silenceFrom = [&] (int start)
    {
        for (int c = 0; c < numChannels; ++c)
            if (channels[c] != nullptr && start < numSamples)
                juce::FloatVectorOperations::clear (channels[c] + start, numSamples - start);
    };

    const juce::SpinLock::ScopedTryLockType lock (bufferLock);

    if (! lock.isLocked() || current == nullptr)
    {
        silenceFrom (0);
        return true;
    }

    // `playing` first, then the rewind (see play()).
    const bool isPlaying = playing.load();
    auto at = position.load (std::memory_order_relaxed);

    const auto total = (juce::int64) current->getNumSamples();
    const auto fileChannels = current->getNumChannels();

    if (total <= 0 || fileChannels <= 0)
    {
        rewindPending.store (false);
        stopRewindPending.store (false);
        transportGain = 0.0f;
        silenceFrom (0);
        position.store (0, std::memory_order_relaxed);
        return true;
    }

    int written = 0;

    while (written < numSamples)
    {
        // A pending Stop/restart rewind waits until any active signal has faded down to zero
        // so jumping back to sample 0 never produces a step discontinuity.
        const bool pendingStopRewind = stopRewindPending.load (std::memory_order_acquire);
        const bool pendingPlayRewind = rewindPending.load (std::memory_order_acquire);

        if (pendingStopRewind && transportGain <= 0.0f)
        {
            stopRewindPending.store (false, std::memory_order_release);
            at = 0;
            continue;
        }

        if (pendingPlayRewind && transportGain <= 0.0f)
        {
            rewindPending.store (false, std::memory_order_release);
            at = 0;
            continue;
        }

        const bool fadingDown = ! isPlaying || pendingStopRewind || pendingPlayRewind;

        if (fadingDown && transportGain <= 0.0f)
            break;

        if (at >= total)
        {
            if (isPlaying && ! fadingDown && looping.load (std::memory_order_relaxed))
            {
                at = 0;
            }
            else
            {
                // Reached end of file (either naturally or while fading out to stop).
                transportGain = 0.0f;
                if (pendingStopRewind)
                {
                    stopRewindPending.store (false, std::memory_order_release);
                    at = 0;
                }
                break;
            }
        }

        const float nextGain = fadingDown
                                   ? juce::jmax (0.0f, transportGain - fadeStep)
                                   : juce::jmin (1.0f, transportGain + fadeStep);

        // Steady-state fast path when playing at full gain with no pending rewind.
        if (! fadingDown && transportGain >= 1.0f)
        {
            const auto count = (int) juce::jmin ((juce::int64) (numSamples - written), total - at);

            for (int c = 0; c < numChannels; ++c)
            {
                if (channels[c] == nullptr)
                    continue;

                auto* destination = channels[c] + written;

                if (fileChannels == 1)
                {
                    juce::FloatVectorOperations::copy (destination, current->getReadPointer (0, (int) at), count);
                }
                else if (numChannels == 1)
                {
                    juce::FloatVectorOperations::copyWithMultiply (destination, current->getReadPointer (0, (int) at), 0.5f, count);
                    juce::FloatVectorOperations::addWithMultiply (destination, current->getReadPointer (1, (int) at), 0.5f, count);
                }
                else
                {
                    juce::FloatVectorOperations::copy (destination,
                                                       current->getReadPointer (juce::jmin (c, fileChannels - 1), (int) at),
                                                       count);
                }
            }

            at += count;
            written += count;
            continue;
        }

        // Smooth single-sample ramp during Play start or Stop fade-out.
        for (int c = 0; c < numChannels; ++c)
        {
            if (channels[c] == nullptr)
                continue;

            float sample = 0.0f;
            if (fileChannels == 1)
                sample = current->getSample (0, (int) at);
            else if (numChannels == 1)
                sample = 0.5f * (current->getSample (0, (int) at) + current->getSample (1, (int) at));
            else
                sample = current->getSample (juce::jmin (c, fileChannels - 1), (int) at);

            channels[c][written] = sample * nextGain;
        }

        transportGain = nextGain;
        ++at;
        ++written;
    }

    // Report the end on the block it happens, unless the message thread has already
    // requested a restart via play().
    if (isPlaying && at >= total && ! looping.load (std::memory_order_relaxed)
        && ! rewindPending.load (std::memory_order_acquire)
        && ! stopRewindPending.load (std::memory_order_acquire))
    {
        playing.store (false);
        transportGain = 0.0f;
    }

    silenceFrom (written);
    position.store (at, std::memory_order_relaxed);
    return true;
}
