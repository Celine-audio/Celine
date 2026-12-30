#include "OfflineRenderer.h"

#include "Bench.h"
#include "InputFilePlayer.h"
#include "PartitionedConvolver.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace OfflineRender
{
    namespace
    {
        constexpr int renderBlockSize = 2048;
        constexpr int cabinetImpulseSamples = 2048;
        constexpr double cabinetReferenceRate = 48000.0;
        constexpr double maxResampleDurationSeconds = 3600.0;

        int normaliseOversampling(int factor) noexcept
        {
            for (const int allowed : oversamplingFactors)
                if (factor == allowed)
                    return allowed;
            return 1;
        }

        float linearToDb(float linear) noexcept
        {
            if (! std::isfinite(linear) || linear <= 1.0e-7f)
                return -144.0f;
            return 20.0f * std::log10(linear);
        }

        juce::String sanitiseFileStem(const juce::String& raw)
        {
            juce::String out;
            bool lastUnderscore = false;

            for (int i = 0; i < raw.length(); ++i)
            {
                const auto c = raw[i];
                if (juce::CharacterFunctions::isLetterOrDigit(c) || c == '-' || c == '_')
                {
                    out << juce::String::charToString(c);
                    lastUnderscore = false;
                }
                else if (! lastUnderscore && out.isNotEmpty())
                {
                    out << '_';
                    lastUnderscore = true;
                }
            }

            return out.trimCharactersAtEnd("_");
        }

        /** Normalises a cabinet IR to match PluginProcessor::refreshCabinet() / JUCE Convolution. */
        void normaliseCabinetIr(juce::AudioBuffer<float>& buffer)
        {
            float loudest = 0.0f;

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                const auto* samples = buffer.getReadPointer(ch);
                float sum = 0.0f;
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    sum += samples[i] * samples[i];
                loudest = juce::jmax(loudest, sum);
            }

            if (loudest < 1.0e-8f)
                return;

            buffer.applyGain(0.125f / std::sqrt(loudest));
        }

        /** Resamples an IR using JUCE's ResamplingAudioSource to match PluginProcessor::refreshCabinet(). */
        juce::AudioBuffer<float> resampleCabinetIr(const juce::AudioBuffer<float>& source,
                                                   double sourceRate, double destinationRate)
        {
            if (sourceRate <= 0.0 || destinationRate <= 0.0
                || juce::exactlyEqual(sourceRate, destinationRate))
                return source;

            const double ratio = sourceRate / destinationRate;
            juce::AudioBuffer<float> original = source;
            juce::MemoryAudioSource memory(original, false);
            juce::ResamplingAudioSource resampler(&memory, false, source.getNumChannels());

            const int length = juce::roundToInt(juce::jmax(1.0, source.getNumSamples() / ratio));
            resampler.setResamplingRatio(ratio);
            resampler.prepareToPlay(length, sourceRate);

            juce::AudioBuffer<float> out(source.getNumChannels(), length);
            resampler.getNextAudioBlock({ &out, 0, out.getNumSamples() });
            return out;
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

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));

            if (reader == nullptr || ! std::isfinite(reader->sampleRate) || reader->sampleRate <= 0.0
                || reader->numChannels < 1 || reader->lengthInSamples < 1)
            {
                warningOut = "Cabinet IR unreadable (" + file.getFileName() + "); rendered without cabinet.";
                return false;
            }

            const int maxTaps = juce::jlimit(
                1,
                static_cast<int>(cabinetImpulseSamples * 192000.0 / cabinetReferenceRate),
                juce::roundToInt(cabinetImpulseSamples * sampleRate / cabinetReferenceRate));

            const auto maxSourceFrames = juce::jlimit<juce::int64>(
                maxTaps, 65536,
                static_cast<juce::int64>(std::ceil(static_cast<double>(cabinetImpulseSamples)
                                                   * reader->sampleRate / cabinetReferenceRate))
                    + 16);

            juce::AudioBuffer<float> ir(juce::jlimit(1, 2, static_cast<int>(reader->numChannels)),
                                        static_cast<int>(juce::jmin(reader->lengthInSamples, maxSourceFrames)));
            reader->read(&ir, 0, ir.getNumSamples(), 0, true, reader->numChannels > 1);

            ir = resampleCabinetIr(ir, reader->sampleRate, sampleRate);
            if (ir.getNumSamples() > maxTaps)
                ir.setSize(ir.getNumChannels(), maxTaps, true, true, true);

            // If rendering mono with a stereo IR, mix the IR channels to mono so both sides contribute.
            if (numOutChannels == 1 && ir.getNumChannels() > 1)
            {
                juce::AudioBuffer<float> monoIr(1, ir.getNumSamples());
                const auto* l = ir.getReadPointer(0);
                const auto* r = ir.getReadPointer(1);
                auto* dst = monoIr.getWritePointer(0);
                for (int i = 0; i < ir.getNumSamples(); ++i)
                    dst[i] = 0.5f * (l[i] + r[i]);
                ir = std::move(monoIr);
            }

            normaliseCabinetIr(ir);
            convolver.prepare(numOutChannels, juce::jmax(1, ir.getNumSamples()));
            convolver.setImpulseResponse(ir, true);
            return true;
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

                    const float s0 = std::isfinite(p0[i]) ? p0[i] : 0.0f;
                    auto& c0 = overview.ch0[static_cast<size_t>(col)];
                    if (col >= overview.filledColumns)
                    {
                        c0 = { s0, s0 };
                        if (p1 != nullptr)
                        {
                            const float s1 = std::isfinite(p1[i]) ? p1[i] : 0.0f;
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
                        const float s1 = std::isfinite(p1[i]) ? p1[i] : 0.0f;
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
    juce::File suggestOutputFile(const juce::File& inputFile,
                                 const juce::File& preferredDirectory,
                                 const juce::String& circuitName,
                                 OutputFormat format)
    {
        const auto& spec = formatSpec(format);
        const auto dir = preferredDirectory.isDirectory() ? preferredDirectory
                       : inputFile.existsAsFile()         ? inputFile.getParentDirectory()
                                                          : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);

        const auto stem = inputFile.existsAsFile() ? inputFile.getFileNameWithoutExtension() : juce::String("render");
        const auto tag = sanitiseFileStem(circuitName);
        const auto suffix = tag.isNotEmpty() ? ("_" + tag) : juce::String("_celine");

        return dir.getChildFile(stem + suffix + spec.extension);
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
        formats.registerBasicFormats();

        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader == nullptr)
        {
            info.error = file.getFileName() + " is not a supported audio file.";
            return info;
        }

        if (! std::isfinite(reader->sampleRate) || reader->sampleRate <= 0.0
            || reader->numChannels < 1 || reader->lengthInSamples < 1)
        {
            info.error = file.getFileName() + " contains no readable audio.";
            return info;
        }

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
            reader->read(&scratch, 0, toRead, pos, true, previewCh > 1);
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

        // 1. Open input audio file.
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(inputFile));

        if (reader == nullptr)
        {
            result.error = inputFile.getFileName() + " could not be opened as an audio file.";
            return result;
        }

        if (! std::isfinite(reader->sampleRate) || reader->sampleRate <= 0.0
            || reader->numChannels < 1 || reader->lengthInSamples < 1)
        {
            result.error = inputFile.getFileName() + " contains no audio frames.";
            return result;
        }

        const double sourceRate = reader->sampleRate;
        const double outRate = (std::isfinite(settings.targetSampleRate) && settings.targetSampleRate > 0.0)
                                   ? settings.targetSampleRate
                                   : sourceRate;
        const int numOutChannels = outputChannelsFor(settings.channelLayout);
        const int osFactor = result.oversamplingFactor;

        result.sampleRate = outRate;
        result.outputChannels = numOutChannels;

        // 2. Build circuit(s) at the oversampled rate.
        auto built = SchematicModel::buildCircuits(schematic, outRate * osFactor, numOutChannels);
        if (! built.isValid())
        {
            result.error = built.error;
            return result;
        }

        for (auto& circuit : built.circuits)
            Bench::setControls(built, *circuit, schematic, positions);

        if (stopped())
        {
            result.cancelled = true;
            return result;
        }

        // 3. Prepare oversampler and measure group delay so output aligns sample-for-sample.
        std::unique_ptr<juce::dsp::Oversampling<float>> oversampler;
        int osLatency = 0;

        if (osFactor > 1)
        {
            const auto stages = static_cast<size_t>(
                juce::findHighestSetBit(static_cast<juce::uint32>(osFactor)));
            oversampler = std::make_unique<juce::dsp::Oversampling<float>>(
                static_cast<size_t>(numOutChannels), stages,
                juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
            oversampler->initProcessing(static_cast<size_t>(renderBlockSize));
            oversampler->reset();
            osLatency = juce::roundToInt(oversampler->getLatencyInSamples());
        }

        // 4. Optional cabinet IR convolver at output sample rate.
        PartitionedConvolver cabinet;
        if (settings.includeCabinet)
            result.cabinetApplied = prepareCabinet(schematic, numOutChannels, outRate, cabinet, result.cabinetWarning);

        // 5. If resampling is needed, decode and resample first using InputFilePlayer's sinc resampler.
        const bool needsResample = ! juce::exactlyEqual(sourceRate, outRate);
        juce::AudioBuffer<float> resampledSource;
        juce::int64 inputFramesAtOutRate = reader->lengthInSamples;

        if (needsResample)
        {
            const double sourceDuration = static_cast<double>(reader->lengthInSamples) / sourceRate;
            if (sourceDuration > maxResampleDurationSeconds)
            {
                result.error = "Input file is too long to resample offline (limit: 60 minutes).";
                return result;
            }

            const int srcCh = juce::jmin(2, static_cast<int>(reader->numChannels));
            juce::AudioBuffer<float> raw(srcCh, static_cast<int>(reader->lengthInSamples));
            reader->read(&raw, 0, raw.getNumSamples(), 0, true, srcCh > 1);

            if (stopped())
            {
                result.cancelled = true;
                return result;
            }

            std::atomic<bool> cancelFlag { false };
            resampledSource = InputFilePlayer::resample(raw, sourceRate, outRate, &cancelFlag);
            if (stopped() || resampledSource.getNumSamples() <= 0)
            {
                result.cancelled = stopped();
                if (! result.cancelled)
                    result.error = "Resampling failed.";
                return result;
            }

            inputFramesAtOutRate = resampledSource.getNumSamples();
            setProgress(0.10f);
        }

        const double clampedTail = std::isfinite(settings.tailSeconds)
                                       ? juce::jlimit(0.0, 10.0, settings.tailSeconds)
                                       : 0.0;
        const juce::int64 tailFrames = static_cast<juce::int64>(std::llround(clampedTail * outRate));
        const juce::int64 totalOutputFrames = inputFramesAtOutRate + tailFrames;
        const juce::int64 totalProcessFrames = totalOutputFrames + osLatency;

        // 6. Open atomic temporary output file and format writer.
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

        // 7. Process block-by-block.
        const float inGain = settings.applyGains
                                 ? juce::Decibels::decibelsToGain(static_cast<float>(settings.inputGainDb))
                                 : 1.0f;
        const float outGain = settings.applyGains
                                  ? juce::Decibels::decibelsToGain(static_cast<float>(settings.outputGainDb))
                                  : 1.0f;

        const int readCh = juce::jmin(2, static_cast<int>(reader->numChannels));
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

            // Fill input region (remaining tail + latency flush stays zero).
            if (processed < inputFramesAtOutRate)
            {
                const int active = static_cast<int>(
                    juce::jmin<juce::int64>(count, inputFramesAtOutRate - processed));

                if (needsResample)
                {
                    routeChannels(resampledSource, static_cast<int>(processed), workBuffer, active, settings.channelLayout);
                }
                else
                {
                    reader->read(&readBuffer, 0, active, processed, true, readCh > 1);
                    routeChannels(readBuffer, 0, workBuffer, active, settings.channelLayout);
                }
            }

            // Input gain at output rate before oversampling.
            if (! juce::exactlyEqual(inGain, 1.0f))
                workBuffer.applyGain(0, count, inGain);

            // Run circuit(s) — oversampled or native.
            auto runCircuits = [&](juce::dsp::AudioBlock<float>& block)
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
                        data[s] = std::isfinite(y) ? y : 0.0f;
                    }

                    result.heldSamples += juce::jmax(0, circuit.getNonConvergenceCount() - heldBefore);
                }
            };

            juce::dsp::AudioBlock<float> block(workBuffer);
            auto subBlock = block.getSubBlock(0, static_cast<size_t>(count));

            if (oversampler == nullptr)
            {
                runCircuits(subBlock);
            }
            else
            {
                auto upsampled = oversampler->processSamplesUp(subBlock);
                runCircuits(upsampled);
                oversampler->processSamplesDown(subBlock);
            }

            // Output gain after downsampling, before cabinet IR.
            if (! juce::exactlyEqual(outGain, 1.0f))
                workBuffer.applyGain(0, count, outGain);

            // Cabinet IR convolution at output rate (zero-latency).
            if (result.cabinetApplied)
            {
                juce::AudioBuffer<float> view(workBuffer.getArrayOfWritePointers(), numOutChannels, count);
                cabinet.process(view);
            }

            // Drop initial oversampler group delay so rendered audio lines up with input.
            int writeStart = 0;
            int writeCount = count;
            if (latencyToSkip > 0)
            {
                const int skip = juce::jmin(latencyToSkip, writeCount);
                writeStart += skip;
                writeCount -= skip;
                latencyToSkip -= skip;
            }

            // Never exceed totalOutputFrames.
            if (written + writeCount > totalOutputFrames)
                writeCount = static_cast<int>(totalOutputFrames - written);

            if (writeCount > 0)
            {
                // Clamp non-finite values defensively before encoding.
                for (int ch = 0; ch < numOutChannels; ++ch)
                {
                    auto* p = workBuffer.getWritePointer(ch) + writeStart;
                    for (int i = 0; i < writeCount; ++i)
                        if (! std::isfinite(p[i]))
                            p[i] = 0.0f;
                }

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

        if (! tempFile.overwriteTargetFileWithTemporary())
        {
            result.error = "Could not save rendered file to " + outputFile.getFullPathName() + ".";
            return result;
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
} // namespace OfflineRender
