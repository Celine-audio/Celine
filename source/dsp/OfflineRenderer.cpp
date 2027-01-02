#include "OfflineRenderer.h"

#include "Bench.h"
#include "CabinetIrLoader.h"
#include "InputFilePlayer.h"
#include "PartitionedConvolver.h"

#include <CelineEngine/Components/Finite.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

#if ! JUCE_WINDOWS
 #include <cerrno>
 #include <unistd.h>
#endif

namespace OfflineRender
{
    namespace
    {
        constexpr int renderBlockSize = 2048;
        constexpr int resampleReadChunk = 65536;
        constexpr double minSampleRate = 1000.0;
        constexpr double maxSampleRate = 768000.0;
        constexpr double maxResampleDurationSeconds = 3600.0;
        constexpr juce::int64 maxAudioFrames = 200'000'000;

        bool isValidSampleRate(double rate) noexcept
        {
            return CircuitComponents::Finite::isFinite(rate)
                && rate >= minSampleRate && rate <= maxSampleRate;
        }

        int normaliseOversampling(int factor) noexcept
        {
            for (const int allowed : oversamplingFactors)
                if (factor == allowed)
                    return allowed;
            return 1;
        }

        float linearToDb(float linear) noexcept
        {
            if (! CircuitComponents::Finite::isFinite(linear) || linear <= 1.0e-7f)
                return -144.0f;
            return 20.0f * std::log10(linear);
        }

        void sanitiseSamples(juce::AudioBuffer<float>& buffer, int numChannels,
                             int startSample, int numSamples) noexcept
        {
            for (int ch = 0; ch < numChannels; ++ch)
            {
                auto* samples = buffer.getWritePointer(ch) + startSample;
                for (int i = 0; i < numSamples; ++i)
                    if (! CircuitComponents::Finite::isFinite(samples[i]))
                        samples[i] = 0.0f;
            }
        }

        std::unique_ptr<juce::AudioFormatReader> openValidatedReader(const juce::File& file,
                                                                     juce::AudioFormatManager& formats,
                                                                     const char* openErrorSuffix,
                                                                     const char* emptyErrorSuffix,
                                                                     juce::String& errorOut)
        {
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if (reader == nullptr)
            {
                errorOut = file.getFileName() + openErrorSuffix;
                return nullptr;
            }

            if (! isValidSampleRate(reader->sampleRate)
                || reader->numChannels < 1 || reader->lengthInSamples < 1
                || reader->lengthInSamples > maxAudioFrames)
            {
                errorOut = file.getFileName() + emptyErrorSuffix;
                return nullptr;
            }

            return reader;
        }

        /** Loads the sheet's active cabinet IR into `convolver` if enabled on the first Output terminal. */
        bool prepareCabinet(const SchematicModel::Schematic& schematic,
                            int numOutChannels,
                            double sampleRate,
                            PartitionedConvolver& convolver,
                            juce::String& warningOut)
        {
            const SchematicModel::Element* output = nullptr;
            for (const auto& element : schematic.getElements())
            {
                if (element.type == SchematicModel::ElementType::Output)
                {
                    output = &element;
                    break;
                }
            }

            if (output == nullptr || ! output->cabEnabled || output->cabFile.isEmpty())
                return false;

            if (! juce::File::isAbsolutePath(output->cabFile))
            {
                warningOut = "Cabinet IR not found (" + output->cabFile + "); rendered without cabinet.";
                return false;
            }

            const juce::File file(output->cabFile);
            if (! file.existsAsFile())
            {
                warningOut = "Cabinet IR not found (" + file.getFileName() + "); rendered without cabinet.";
                return false;
            }

            auto loaded = CabinetIrLoader::loadImpulseResponse(file, sampleRate, numOutChannels == 1);
            if (! loaded.ok())
            {
                warningOut = "Cabinet IR unreadable (" + file.getFileName() + "); rendered without cabinet.";
                return false;
            }

            convolver.prepare(numOutChannels, juce::jmax(1, loaded.impulse.getNumSamples()));
            convolver.setImpulseResponse(loaded.impulse, true);
            return true;
        }

        /** Decodes and resamples an entire audio reader to `outRate`, checking `shouldStop`
            both during chunked file reading and inside the sinc resampler. */
        bool decodeAndResampleSource(juce::AudioFormatReader& reader,
                                     double outRate,
                                     const std::function<bool()>& shouldStop,
                                     juce::AudioBuffer<float>& outBuffer,
                                     bool& cancelledOut,
                                     juce::String& errorOut)
        {
            const auto stopped = [&]() -> bool { return shouldStop && shouldStop(); };
            const double sourceRate = reader.sampleRate;
            const double sourceDuration = static_cast<double>(reader.lengthInSamples) / sourceRate;
            if (! CircuitComponents::Finite::isFinite(sourceDuration)
                || sourceDuration > maxResampleDurationSeconds
                || reader.lengthInSamples > maxAudioFrames
                || reader.lengthInSamples > static_cast<juce::int64>(std::numeric_limits<int>::max()))
            {
                errorOut = "Input file is too long to resample offline (limit: 60 minutes).";
                return false;
            }

            const int srcCh = juce::jmin(2, static_cast<int>(reader.numChannels));
            const int totalFrames = static_cast<int>(reader.lengthInSamples);
            juce::AudioBuffer<float> raw(srcCh, totalFrames);
            raw.clear();

            for (int pos = 0; pos < totalFrames; pos += resampleReadChunk)
            {
                if (stopped())
                {
                    cancelledOut = true;
                    return false;
                }

                const int toRead = juce::jmin(resampleReadChunk, totalFrames - pos);
                if (! reader.read(&raw, pos, toRead, pos, true, srcCh > 1))
                {
                    errorOut = "Failed while reading input audio for resampling.";
                    return false;
                }
            }

            sanitiseSamples(raw, srcCh, 0, totalFrames);

            if (stopped())
            {
                cancelledOut = true;
                return false;
            }

            outBuffer = InputFilePlayer::resample(raw, sourceRate, outRate, shouldStop);
            if (stopped())
            {
                cancelledOut = true;
                return false;
            }

            if (outBuffer.getNumSamples() <= 0)
            {
                errorOut = "Resampling failed.";
                return false;
            }

            return true;
        }

        /** Builds one primary circuit at the oversampled rate, stamps control positions,
            re-solves its DC operating point & output offset so pots away from 5.0 start
            settled with zero turn-on DC thump, then clones for stereo when needed. */
        SchematicModel::BuildResult buildSettledCircuits(const SchematicModel::Schematic& schematic,
                                                         const std::vector<float>& positions,
                                                         double oversampledRate,
                                                         int numOutChannels)
        {
            auto built = SchematicModel::buildCircuits(schematic, oversampledRate, 1);
            if (! built.isValid() || built.circuits.empty())
                return built;

            Bench::setControls(built, *built.circuits[0], schematic, positions);
            built.circuits[0]->reset();
            built.circuits[0]->setOutputOffsetToOperatingPoint();

            for (int ch = 1; ch < numOutChannels; ++ch)
                built.circuits.push_back(std::make_unique<Circuit>(*built.circuits[0]));

            return built;
        }

        std::unique_ptr<juce::dsp::Oversampling<float>> createOversampler(int numOutChannels,
                                                                          int osFactor,
                                                                          int& latencyOut)
        {
            latencyOut = 0;
            if (osFactor <= 1)
                return nullptr;

            const auto stages = static_cast<size_t>(
                juce::findHighestSetBit(static_cast<juce::uint32>(osFactor)));
            auto oversampler = std::make_unique<juce::dsp::Oversampling<float>>(
                static_cast<size_t>(numOutChannels), stages,
                juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
            oversampler->initProcessing(static_cast<size_t>(renderBlockSize));
            oversampler->reset();
            latencyOut = juce::roundToInt(oversampler->getLatencyInSamples());
            return oversampler;
        }

        void runCircuitsBlock(const SchematicModel::BuildResult& built,
                              juce::dsp::AudioBlock<float>& block,
                              int numOutChannels,
                              int& heldSamplesOut)
        {
            const int samples = static_cast<int>(block.getNumSamples());
            for (int ch = 0; ch < numOutChannels; ++ch)
            {
                auto& circuit = *built.circuits[static_cast<size_t>(ch)];
                auto* data = block.getChannelPointer(static_cast<size_t>(ch));
                const int heldBefore = circuit.getNonConvergenceCount();

                for (int s = 0; s < samples; ++s)
                {
                    const float y = circuit.process(data[s]);
                    data[s] = CircuitComponents::Finite::isFinite(y) ? y : 0.0f;
                }

                heldSamplesOut += juce::jmax(0, circuit.getNonConvergenceCount() - heldBefore);
            }
        }

        /** Incrementally populates a WaveformOverview as blocks arrive. */
        struct OverviewAccumulator
        {
            WaveformOverview overview;
            juce::int64 totalFrames = 0;
            juce::int64 framesSeen = 0;
            double sumSquares = 0.0;
            juce::int64 sampleCount = 0;

            void begin(int channels, juce::int64 frames)
            {
                totalFrames = juce::jmax<juce::int64>(1, frames);
                framesSeen = 0;
                sumSquares = 0.0;
                sampleCount = 0;

                overview.channels = juce::jlimit(1, 2, channels);
                overview.columns = static_cast<int>(juce::jmin<juce::int64>(WaveformOverview::maxColumns, totalFrames));
                overview.filledColumns = 0;
                overview.peakLinear = 0.0f;
                overview.rmsLinear = 0.0f;
                overview.ch0.assign(static_cast<size_t>(overview.columns), { 0.0f, 0.0f });
                if (overview.channels > 1)
                    overview.ch1.assign(static_cast<size_t>(overview.columns), { 0.0f, 0.0f });
                else
                    overview.ch1.clear();
            }

            void push(const juce::AudioBuffer<float>& buffer, int startSample, int numSamples)
            {
                if (numSamples <= 0 || overview.columns <= 0)
                    return;

                const int numCh = juce::jmin(overview.channels, buffer.getNumChannels());
                const auto* p0 = buffer.getReadPointer(0) + startSample;
                const auto* p1 = numCh > 1 ? buffer.getReadPointer(1) + startSample : nullptr;

                for (int i = 0; i < numSamples; ++i)
                {
                    const juce::int64 idx = framesSeen + i;
                    const int col = static_cast<int>(
                        juce::jmin<juce::int64>(overview.columns - 1,
                                                (idx * overview.columns) / totalFrames));

                    const float s0 = CircuitComponents::Finite::isFinite(p0[i]) ? p0[i] : 0.0f;
                    auto& c0 = overview.ch0[static_cast<size_t>(col)];
                    if (col >= overview.filledColumns)
                    {
                        c0 = { s0, s0 };
                        if (p1 != nullptr)
                        {
                            const float s1 = CircuitComponents::Finite::isFinite(p1[i]) ? p1[i] : 0.0f;
                            overview.ch1[static_cast<size_t>(col)] = { s1, s1 };
                        }
                        overview.filledColumns = col + 1;
                    }
                    else
                    {
                        c0[0] = juce::jmin(c0[0], s0);
                        c0[1] = juce::jmax(c0[1], s0);
                    }

                    overview.peakLinear = juce::jmax(overview.peakLinear, std::abs(s0));
                    sumSquares += static_cast<double>(s0) * static_cast<double>(s0);
                    ++sampleCount;

                    if (p1 != nullptr)
                    {
                        const float s1 = CircuitComponents::Finite::isFinite(p1[i]) ? p1[i] : 0.0f;
                        auto& c1 = overview.ch1[static_cast<size_t>(col)];
                        c1[0] = juce::jmin(c1[0], s1);
                        c1[1] = juce::jmax(c1[1], s1);

                        overview.peakLinear = juce::jmax(overview.peakLinear, std::abs(s1));
                        sumSquares += static_cast<double>(s1) * static_cast<double>(s1);
                        ++sampleCount;
                    }
                }

                framesSeen += numSamples;
                overview.rmsLinear = sampleCount > 0
                                         ? static_cast<float>(std::sqrt(sumSquares / static_cast<double>(sampleCount)))
                                         : 0.0f;
            }
        };

        /** Creates the appropriate JUCE AudioFormat and writer for `spec`. */
        std::unique_ptr<juce::AudioFormatWriter> createWriter(const FormatSpec& spec,
                                                              std::unique_ptr<juce::OutputStream>& stream,
                                                              double sampleRate,
                                                              int numChannels,
                                                              std::unique_ptr<juce::AudioFormat>& formatHolder,
                                                              juce::String& errorOut)
        {
            juce::AudioFormatWriterOptions options;
            options = options.withSampleRate(sampleRate)
                             .withNumChannels(numChannels)
                             .withBitsPerSample(spec.bitsPerSample);

            switch (spec.format)
            {
                case OutputFormat::wav16:
                case OutputFormat::wav24:
                    formatHolder = std::make_unique<juce::WavAudioFormat>();
                    options = options.withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::integral);
                    break;

                case OutputFormat::wav32f:
                    formatHolder = std::make_unique<juce::WavAudioFormat>();
                    options = options.withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
                    break;

                case OutputFormat::aiff16:
                case OutputFormat::aiff24:
                    formatHolder = std::make_unique<juce::AiffAudioFormat>();
                    break;

                case OutputFormat::flac16:
                case OutputFormat::flac24:
                    formatHolder = std::make_unique<juce::FlacAudioFormat>();
                    options = options.withQualityOptionIndex(5);
                    break;

                case OutputFormat::ogg:
                    formatHolder = std::make_unique<juce::OggVorbisAudioFormat>();
                    options = options.withQualityOptionIndex(8); // 256 kbps
                    break;
            }

            auto writer = formatHolder->createWriterFor(stream, options);
            if (writer == nullptr)
            {
                errorOut = juce::String("Could not initialise ") + spec.label + " writer at "
                         + juce::String(juce::roundToInt(sampleRate)) + " Hz.";
            }
            return writer;
        }

        void routeChannels(const juce::AudioBuffer<float>& src, int srcOffset,
                           juce::AudioBuffer<float>& dst, int numSamples,
                           ChannelLayout layout) noexcept
        {
            const int inCh = src.getNumChannels();
            const auto* inL = src.getReadPointer(0) + srcOffset;
            const auto* inR = inCh >= 2 ? src.getReadPointer(1) + srcOffset : inL;

            auto* out0 = dst.getWritePointer(0);

            switch (layout)
            {
                case ChannelLayout::left:
                    std::copy_n(inL, numSamples, out0);
                    break;

                case ChannelLayout::right:
                    std::copy_n(inR, numSamples, out0);
                    break;

                case ChannelLayout::monoSum:
                    if (inCh >= 2)
                    {
                        for (int i = 0; i < numSamples; ++i)
                            out0[i] = 0.5f * (inL[i] + inR[i]);
                    }
                    else
                    {
                        std::copy_n(inL, numSamples, out0);
                    }
                    break;

                case ChannelLayout::stereo:
                {
                    auto* out1 = dst.getWritePointer(1);
                    std::copy_n(inL, numSamples, out0);
                    std::copy_n(inR, numSamples, out1);
                    break;
                }
            }
        }

        /** Moves `tempFile` into `targetFile` without overwriting any pre-existing file.
            If `targetFile` already exists (or appears concurrently during rendering), picks
            the next unused numbered sibling (`stem (2).ext`, `stem (3).ext`, ...) and updates
            `targetFile` to the actual written path. */
        bool finalizeTempFileNoOverwrite(juce::TemporaryFile& tempFile,
                                         juce::File& targetFile,
                                         const juce::String& extension)
        {
            const auto dir = targetFile.getParentDirectory();
            const auto baseStem = targetFile.getFileNameWithoutExtension();
            const auto src = tempFile.getFile();

            for (int attempt = 0; attempt < 10000; ++attempt)
            {
                const auto candidate = attempt == 0
                                           ? targetFile
                                           : dir.getChildFile(baseStem + " (" + juce::String(attempt + 1) + ")" + extension);

                if (candidate.exists())
                    continue;

               #if ! JUCE_WINDOWS
                const auto srcPath = src.getFullPathName().toStdString();
                const auto dstPath = candidate.getFullPathName().toStdString();
                if (::link(srcPath.c_str(), dstPath.c_str()) == 0)
                {
                    ::unlink(srcPath.c_str());
                    targetFile = candidate;
                    return true;
                }

                if (errno == EEXIST)
                    continue;

                // Filesystems without hardlink support (e.g. FAT32/exFAT): fall back to move.
                if (errno == EXDEV || errno == ENOTSUP || errno == EPERM || errno == EACCES || errno == ENOSYS)
                {
                    if (! candidate.exists() && src.moveFileTo(candidate))
                    {
                        targetFile = candidate;
                        return true;
                    }
                    if (candidate.exists())
                        continue;
                }
                return false;
               #else
                if (src.moveFileTo(candidate))
                {
                    targetFile = candidate;
                    return true;
                }
                if (candidate.exists())
                    continue;
                return false;
               #endif
            }

            return false;
        }

        Result renderInternal(const SchematicModel::Schematic& schematic,
                              const std::vector<float>& positions,
                              const juce::File& inputFile,
                              const juce::File& outputFile,
                              const Settings& settings,
                              const juce::AudioBuffer<float>* preResampledSource,
                              double preResampledRate,
                              std::atomic<float>* progress,
                              std::function<bool()> shouldStop,
                              LiveOverview* liveOverview,
                              bool allowOverwrite)
        {
            juce::ScopedNoDenormals noDenormals;
            const auto startClock = std::chrono::steady_clock::now();

            Result result;
            result.outputFile = outputFile;
            result.format = settings.format;
            result.channelLayout = settings.channelLayout;
            result.oversamplingFactor = normaliseOversampling(settings.oversamplingFactor);

            const auto setProgress = [progress](float p) noexcept
            {
                if (progress != nullptr)
                    progress->store(juce::jlimit(0.0f, 1.0f, p), std::memory_order_relaxed);
            };
            setProgress(0.0f);

            const auto stopped = [&]() -> bool { return shouldStop && shouldStop(); };

            if (! inputFile.existsAsFile())
            {
                result.error = "Input audio file not found.";
                return result;
            }

            if (outputFile == juce::File{})
            {
                result.error = "No output file chosen.";
                return result;
            }

            // 1. Open input audio file unless the batch runner already decoded & resampled it.
            juce::AudioFormatManager formats;
            std::unique_ptr<juce::AudioFormatReader> reader;
            double sourceRate = preResampledRate;
            int sourceChannels = preResampledSource != nullptr ? preResampledSource->getNumChannels() : 0;
            juce::int64 sourceLength = preResampledSource != nullptr ? preResampledSource->getNumSamples() : 0;

            if (preResampledSource == nullptr)
            {
                reader = openValidatedReader(inputFile, formats,
                                             " could not be opened as an audio file.",
                                             " contains no valid audio frames.",
                                             result.error);
                if (reader == nullptr)
                    return result;

                sourceRate = reader->sampleRate;
                sourceChannels = static_cast<int>(reader->numChannels);
                sourceLength = reader->lengthInSamples;
            }

            double outRate = sourceRate;
            if (! CircuitComponents::Finite::isFinite(settings.targetSampleRate) || settings.targetSampleRate < 0.0)
            {
                result.error = "Target sample rate is out of supported range (1 kHz - 768 kHz).";
                return result;
            }
            if (settings.targetSampleRate > 0.0)
            {
                if (! isValidSampleRate(settings.targetSampleRate))
                {
                    result.error = "Target sample rate is out of supported range (1 kHz - 768 kHz).";
                    return result;
                }
                outRate = settings.targetSampleRate;
            }

            const int numOutChannels = outputChannelsFor(settings.channelLayout);
            const int osFactor = result.oversamplingFactor;
            result.sampleRate = outRate;
            result.outputChannels = numOutChannels;

            // 2. Build and DC-settle circuit(s) at the oversampled rate.
            auto built = buildSettledCircuits(schematic, positions, outRate * osFactor, numOutChannels);
            if (! built.isValid() || built.circuits.empty())
            {
                result.error = built.error;
                return result;
            }

            if (stopped())
            {
                result.cancelled = true;
                return result;
            }

            // 3. Prepare oversampler and optional cabinet IR convolver.
            int osLatency = 0;
            auto oversampler = createOversampler(numOutChannels, osFactor, osLatency);

            PartitionedConvolver cabinet;
            if (settings.includeCabinet)
                result.cabinetApplied = prepareCabinet(schematic, numOutChannels, outRate, cabinet, result.cabinetWarning);

            // 4. Resample input once when needed and not already supplied by renderBatch().
            const bool needsResample = preResampledSource == nullptr && ! juce::exactlyEqual(sourceRate, outRate);
            juce::AudioBuffer<float> resampledSource;
            const juce::AudioBuffer<float>* memorySource = preResampledSource;
            juce::int64 inputFramesAtOutRate = sourceLength;

            if (needsResample)
            {
                if (! decodeAndResampleSource(*reader, outRate, shouldStop, resampledSource,
                                              result.cancelled, result.error))
                    return result;

                memorySource = &resampledSource;
                inputFramesAtOutRate = resampledSource.getNumSamples();
                setProgress(0.10f);
            }

            const double clampedTail = CircuitComponents::Finite::isFinite(settings.tailSeconds)
                                           ? juce::jlimit(0.0, 10.0, settings.tailSeconds)
                                           : 0.0;
            const juce::int64 tailFrames = static_cast<juce::int64>(std::llround(clampedTail * outRate));
            const juce::int64 totalOutputFrames = inputFramesAtOutRate + tailFrames;
            const juce::int64 totalProcessFrames = totalOutputFrames + osLatency;

            // 5. Open atomic temporary output file and format writer.
            const auto parentDir = outputFile.getParentDirectory();
            if (parentDir != juce::File{} && ! parentDir.exists())
                parentDir.createDirectory();

            juce::TemporaryFile tempFile(outputFile);
            std::unique_ptr<juce::OutputStream> stream = tempFile.getFile().createOutputStream();
            if (stream == nullptr)
            {
                result.error = "Could not open " + outputFile.getFullPathName() + " for writing.";
                return result;
            }

            std::unique_ptr<juce::AudioFormat> formatHolder;
            const auto& spec = formatSpec(settings.format);
            auto writer = createWriter(spec, stream, outRate, numOutChannels, formatHolder, result.error);
            if (writer == nullptr)
                return result;

            // 6. Process block-by-block.
            const double safeInDb = CircuitComponents::Finite::isFinite(settings.inputGainDb) ? settings.inputGainDb : 0.0;
            const double safeOutDb = CircuitComponents::Finite::isFinite(settings.outputGainDb) ? settings.outputGainDb : 0.0;
            const float inGain = settings.applyGains
                                     ? juce::Decibels::decibelsToGain(static_cast<float>(safeInDb))
                                     : 1.0f;
            const float outGain = settings.applyGains
                                      ? juce::Decibels::decibelsToGain(static_cast<float>(safeOutDb))
                                      : 1.0f;

            const int readCh = juce::jlimit(1, 2, sourceChannels);
            juce::AudioBuffer<float> readBuffer(readCh, renderBlockSize);
            juce::AudioBuffer<float> workBuffer(numOutChannels, renderBlockSize);

            OverviewAccumulator overviewAccum;
            overviewAccum.begin(numOutChannels, totalOutputFrames);
            if (liveOverview != nullptr)
                liveOverview->reset(numOutChannels, overviewAccum.overview.columns);

            int latencyToSkip = osLatency;
            juce::int64 processed = 0;
            juce::int64 written = 0;
            int lastPublishedColumn = -1;
            const float progressBase = needsResample ? 0.10f : 0.0f;
            const float progressSpan = 1.0f - progressBase;

            while (processed < totalProcessFrames)
            {
                if (stopped())
                {
                    writer.reset();
                    result.cancelled = true;
                    return result;
                }

                const int count = static_cast<int>(
                    juce::jmin<juce::int64>(renderBlockSize, totalProcessFrames - processed));

                workBuffer.clear(0, count);

                if (processed < inputFramesAtOutRate)
                {
                    const int active = static_cast<int>(
                        juce::jmin<juce::int64>(count, inputFramesAtOutRate - processed));

                    if (memorySource != nullptr)
                    {
                        routeChannels(*memorySource, static_cast<int>(processed), workBuffer, active, settings.channelLayout);
                    }
                    else
                    {
                        readBuffer.clear(0, active);
                        if (! reader->read(&readBuffer, 0, active, processed, true, readCh > 1))
                        {
                            writer.reset();
                            result.error = "Failed while reading input audio from " + inputFile.getFileName() + ".";
                            return result;
                        }
                        routeChannels(readBuffer, 0, workBuffer, active, settings.channelLayout);
                    }

                    sanitiseSamples(workBuffer, numOutChannels, 0, active);
                }

                if (! juce::exactlyEqual(inGain, 1.0f))
                    workBuffer.applyGain(0, count, inGain);

                juce::dsp::AudioBlock<float> block(workBuffer);
                auto subBlock = block.getSubBlock(0, static_cast<size_t>(count));

                if (oversampler == nullptr)
                {
                    runCircuitsBlock(built, subBlock, numOutChannels, result.heldSamples);
                }
                else
                {
                    auto upsampled = oversampler->processSamplesUp(subBlock);
                    runCircuitsBlock(built, upsampled, numOutChannels, result.heldSamples);
                    oversampler->processSamplesDown(subBlock);
                }

                if (! juce::exactlyEqual(outGain, 1.0f))
                    workBuffer.applyGain(0, count, outGain);

                if (result.cabinetApplied)
                {
                    juce::AudioBuffer<float> view(workBuffer.getArrayOfWritePointers(), numOutChannels, count);
                    cabinet.process(view);
                }

                int writeStart = 0;
                int writeCount = count;
                if (latencyToSkip > 0)
                {
                    const int skip = juce::jmin(latencyToSkip, writeCount);
                    writeStart += skip;
                    writeCount -= skip;
                    latencyToSkip -= skip;
                }

                if (written + writeCount > totalOutputFrames)
                    writeCount = static_cast<int>(totalOutputFrames - written);

                if (writeCount > 0)
                {
                    sanitiseSamples(workBuffer, numOutChannels, writeStart, writeCount);
                    overviewAccum.push(workBuffer, writeStart, writeCount);

                    if (! writer->writeFromAudioSampleBuffer(workBuffer, writeStart, writeCount))
                    {
                        writer.reset();
                        result.error = "Failed while writing audio data to " + outputFile.getFileName() + ".";
                        return result;
                    }

                    written += writeCount;

                    if (liveOverview != nullptr && overviewAccum.overview.filledColumns >= lastPublishedColumn + 8)
                    {
                        liveOverview->publish(overviewAccum.overview);
                        lastPublishedColumn = overviewAccum.overview.filledColumns;
                    }
                }

                processed += count;
                setProgress(progressBase + progressSpan * static_cast<float>(processed)
                                               / static_cast<float>(totalProcessFrames));
            }

            // Flush and close writer and reader BEFORE moving temp file into place
            // (on Windows an open reader prevents overwriting the same path).
            writer->flush();
            writer.reset();
            reader.reset();

            if (allowOverwrite)
            {
                if (! tempFile.overwriteTargetFileWithTemporary())
                {
                    result.error = "Could not save rendered file to " + outputFile.getFullPathName() + ".";
                    return result;
                }
            }
            else
            {
                auto finalFile = outputFile;
                if (! finalizeTempFileNoOverwrite(tempFile, finalFile, spec.extension))
                {
                    result.error = "Could not save rendered file to " + outputFile.getFullPathName() + ".";
                    return result;
                }
                result.outputFile = finalFile;
            }

            const auto endClock = std::chrono::steady_clock::now();

            result.framesWritten = written;
            result.durationSeconds = static_cast<double>(written) / outRate;
            result.elapsedSeconds = std::chrono::duration<double>(endClock - startClock).count();
            result.peakDb = linearToDb(overviewAccum.overview.peakLinear);
            result.rmsDb = linearToDb(overviewAccum.overview.rmsLinear);
            result.clipped = ! spec.floatingPoint && overviewAccum.overview.peakLinear >= 1.0f;
            result.peakOverZero = overviewAccum.overview.peakLinear > 1.0f || result.clipped;
            result.outputOverview = std::move(overviewAccum.overview);

            if (liveOverview != nullptr)
                liveOverview->publish(result.outputOverview);

            setProgress(1.0f);
            return result;
        }
    } // namespace

    //==========================================================================
    const std::array<FormatSpec, numOutputFormats>& allFormats() noexcept
    {
        static constexpr std::array<FormatSpec, numOutputFormats> specs {{
            { OutputFormat::wav24,  "WAV 24-bit",       "WAV 24",  ".wav",  24, false },
            { OutputFormat::wav32f, "WAV 32-bit float", "WAV 32F", ".wav",  32, true  },
            { OutputFormat::wav16,  "WAV 16-bit",       "WAV 16",  ".wav",  16, false },
            { OutputFormat::aiff24, "AIFF 24-bit",      "AIFF 24", ".aiff", 24, false },
            { OutputFormat::aiff16, "AIFF 16-bit",      "AIFF 16", ".aiff", 16, false },
            { OutputFormat::flac24, "FLAC 24-bit",      "FLAC 24", ".flac", 24, false },
            { OutputFormat::flac16, "FLAC 16-bit",      "FLAC 16", ".flac", 16, false },
            { OutputFormat::ogg,    "OGG Vorbis",       "OGG",     ".ogg",  16, false },
        }};
        return specs;
    }

    const FormatSpec& formatSpec(OutputFormat format) noexcept
    {
        const auto& specs = allFormats();
        const auto index = static_cast<size_t>(format);
        return specs[index < specs.size() ? index : 0];
    }

    //==========================================================================
    void LiveOverview::reset(int numChannels, int totalColumns)
    {
        const std::scoped_lock guard(lock);
        overview.channels = juce::jlimit(1, 2, numChannels);
        overview.columns = juce::jmax(0, totalColumns);
        overview.filledColumns = 0;
        overview.peakLinear = 0.0f;
        overview.rmsLinear = 0.0f;
        overview.ch0.assign(static_cast<size_t>(overview.columns), { 0.0f, 0.0f });
        if (overview.channels > 1)
            overview.ch1.assign(static_cast<size_t>(overview.columns), { 0.0f, 0.0f });
        else
            overview.ch1.clear();
    }

    void LiveOverview::publish(const WaveformOverview& snapshot)
    {
        const std::scoped_lock guard(lock);
        overview = snapshot;
    }

    WaveformOverview LiveOverview::copy()
    {
        const std::scoped_lock guard(lock);
        return overview;
    }

    //==========================================================================
    SourceInfo inspectAudioFile(const juce::File& file, std::function<bool()> shouldStop)
    {
        SourceInfo info;
        info.file = file;

        if (! file.existsAsFile())
        {
            info.error = "Audio file not found.";
            return info;
        }

        juce::AudioFormatManager formats;
        auto reader = openValidatedReader(file, formats,
                                          " is not a supported audio file.",
                                          " contains no readable audio.",
                                          info.error);
        if (reader == nullptr)
            return info;

        info.sampleRate = reader->sampleRate;
        info.numChannels = static_cast<int>(reader->numChannels);
        info.bitsPerSample = static_cast<int>(reader->bitsPerSample);
        info.lengthInSamples = reader->lengthInSamples;
        info.durationSeconds = static_cast<double>(reader->lengthInSamples) / reader->sampleRate;
        info.formatName = reader->getFormatName();

        const int previewCh = juce::jmin(2, info.numChannels);
        OverviewAccumulator accum;
        accum.begin(previewCh, info.lengthInSamples);

        constexpr int chunk = 8192;
        juce::AudioBuffer<float> scratch(previewCh, chunk);

        for (juce::int64 pos = 0; pos < info.lengthInSamples; pos += chunk)
        {
            if (shouldStop && shouldStop())
            {
                info.error = "Cancelled.";
                return info;
            }

            const int toRead = static_cast<int>(juce::jmin<juce::int64>(chunk, info.lengthInSamples - pos));
            scratch.clear(0, toRead);
            if (! reader->read(&scratch, 0, toRead, pos, true, previewCh > 1))
            {
                info.error = "Failed while reading " + file.getFileName() + ".";
                return info;
            }
            accum.push(scratch, 0, toRead);
        }

        info.overview = std::move(accum.overview);
        return info;
    }

    //==========================================================================
    Result render(const SchematicModel::Schematic& schematic,
                  const std::vector<float>& positions,
                  const juce::File& inputFile,
                  const juce::File& outputFile,
                  const Settings& settings,
                  std::atomic<float>* progress,
                  std::function<bool()> shouldStop,
                  LiveOverview* liveOverview)
    {
        return renderInternal(schematic, positions, inputFile, outputFile, settings,
                              nullptr, 0.0, progress, std::move(shouldStop), liveOverview, true);
    }

    BatchResult renderBatch(const SchematicModel::Schematic& baseSchematic,
                            const juce::File& inputFile,
                            const juce::File& outputDirectory,
                            const Settings& baseSettings,
                            const std::vector<BatchEntry>& entries,
                            std::atomic<int>* activeIndex,
                            std::atomic<float>* activeItemProgress,
                            std::function<void(size_t index, const Result&)> onItemFinished,
                            std::function<bool()> shouldStop,
                            LiveOverview* liveOverview)
    {
        const auto startClock = std::chrono::steady_clock::now();

        BatchResult batch;
        batch.outputDirectory = outputDirectory;

        if (entries.empty())
        {
            batch.error = "No settings queued for batch rendering.";
            return batch;
        }

        if (! inputFile.existsAsFile())
        {
            batch.error = "Input audio file not found.";
            return batch;
        }

        if (outputDirectory == juce::File{})
        {
            batch.error = "No output folder chosen.";
            return batch;
        }

        if (! outputDirectory.exists() && ! outputDirectory.createDirectory())
        {
            batch.error = "Could not create output folder: " + outputDirectory.getFullPathName();
            return batch;
        }

        if (! outputDirectory.isDirectory())
        {
            batch.error = "Output destination is not a folder: " + outputDirectory.getFullPathName();
            return batch;
        }

        // If resampling is requested, decode & resample the source ONCE and share it across
        // every batch entry instead of re-decoding and re-resampling up to 512 times.
        juce::AudioBuffer<float> sharedResampled;
        const juce::AudioBuffer<float>* preResampledPtr = nullptr;
        double preResampledRate = 0.0;

        if (! CircuitComponents::Finite::isFinite(baseSettings.targetSampleRate) || baseSettings.targetSampleRate < 0.0)
        {
            batch.error = "Target sample rate is out of supported range (1 kHz - 768 kHz).";
            return batch;
        }

        if (baseSettings.targetSampleRate > 0.0)
        {
            if (! isValidSampleRate(baseSettings.targetSampleRate))
            {
                batch.error = "Target sample rate is out of supported range (1 kHz - 768 kHz).";
                return batch;
            }

            juce::AudioFormatManager formats;
            auto reader = openValidatedReader(inputFile, formats,
                                              " could not be opened as an audio file.",
                                              " contains no valid audio frames.",
                                              batch.error);
            if (reader == nullptr)
                return batch;

            if (! juce::exactlyEqual(reader->sampleRate, baseSettings.targetSampleRate))
            {
                if (! decodeAndResampleSource(*reader, baseSettings.targetSampleRate, shouldStop,
                                              sharedResampled, batch.cancelled, batch.error))
                    return batch;

                preResampledPtr = &sharedResampled;
                preResampledRate = baseSettings.targetSampleRate;
            }
        }

        const auto baseTree = baseSchematic.toValueTree();
        std::set<juce::String> usedNames;
        // Never overwrite the source input file or any pre-existing files in the output folder.
        if (outputDirectory == inputFile.getParentDirectory())
            usedNames.insert(inputFile.getFileName().toLowerCase());
        for (const auto& existing : outputDirectory.findChildFiles(juce::File::findFilesAndDirectories, false))
            usedNames.insert(existing.getFileName().toLowerCase());

        batch.itemResults.reserve(entries.size());

        for (size_t i = 0; i < entries.size(); ++i)
        {
            if (shouldStop && shouldStop())
            {
                batch.cancelled = true;
                break;
            }

            if (activeIndex != nullptr)
                activeIndex->store(static_cast<int>(i), std::memory_order_relaxed);
            if (activeItemProgress != nullptr)
                activeItemProgress->store(0.0f, std::memory_order_relaxed);

            const auto& entry = entries[i];

            // Build a clean copy of the schematic with this entry's exact control positions.
            SchematicModel::Schematic copy;
            copy.restoreFromValueTree(baseTree);
            for (const auto& [elementId, pos] : entry.controlValues)
                if (auto* element = copy.findElement(elementId))
                    element->setControlPosition(pos);

            auto itemSettings = baseSettings;
            itemSettings.inputGainDb = entry.inputGainDb;
            itemSettings.outputGainDb = entry.outputGainDb;

            const auto outFile = entry.fileStem.isNotEmpty()
                                     ? uniqueOutputFileFromStem(outputDirectory, entry.fileStem, baseSettings.format, usedNames)
                                     : uniqueBatchOutputFile(inputFile, outputDirectory, entry.name, baseSettings.format, usedNames);

            auto res = renderInternal(copy, {}, inputFile, outFile, itemSettings,
                                      preResampledPtr, preResampledRate,
                                      activeItemProgress, shouldStop, liveOverview, false);

            if (res.outputFile != juce::File{})
                usedNames.insert(res.outputFile.getFileName().toLowerCase());

            if (res.cancelled)
            {
                batch.cancelled = true;
                if (onItemFinished)
                    onItemFinished(i, res);
                batch.itemResults.push_back(std::move(res));
                break;
            }

            if (res.ok())
            {
                ++batch.succeeded;
                if (res.peakOverZero)
                    ++batch.overZeroCount;
            }
            else
            {
                ++batch.failed;
            }

            if (onItemFinished)
                onItemFinished(i, res);

            batch.itemResults.push_back(std::move(res));
        }

        if (activeIndex != nullptr)
            activeIndex->store(-1, std::memory_order_relaxed);

        const auto endClock = std::chrono::steady_clock::now();
        batch.totalElapsedSeconds = std::chrono::duration<double>(endClock - startClock).count();
        return batch;
    }
} // namespace OfflineRender
