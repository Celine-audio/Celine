#include "OfflineRenderer.h"

#include "Bench.h"
#include "InputFilePlayer.h"
#include "PartitionedConvolver.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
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

        /** Sanitises one human-readable filename component (keeping spaces, hyphens, dots,
            plus signs, and parentheses; mapping ':' to '_' and stripping illegal path chars). */
        juce::String sanitiseReadablePart(const juce::String& raw)
        {
            juce::String out;
            bool lastSpace = false;

            for (int i = 0; i < raw.length(); ++i)
            {
                const auto c = raw[i];
                if (c == ':')
                {
                    out << '_';
                    lastSpace = false;
                }
                else if (juce::CharacterFunctions::isLetterOrDigit(c)
                         || c == '-' || c == '_' || c == '+' || c == '.' || c == '(' || c == ')')
                {
                    out << juce::String::charToString(c);
                    lastSpace = false;
                }
                else if (juce::CharacterFunctions::isWhitespace(c)
                         || c == '/' || c == '\\' || c == '|' || c == ',' || c == ';')
                {
                    if (! lastSpace && out.isNotEmpty())
                    {
                        out << ' ';
                        lastSpace = true;
                    }
                }
            }

            return out.trim().trimCharactersAtEnd(".");
        }

        juce::String sanitiseFileStem(const juce::String& raw, bool keepDots = false)
        {
            juce::String out;
            bool lastUnderscore = false;

            for (int i = 0; i < raw.length(); ++i)
            {
                const auto c = raw[i];
                if (juce::CharacterFunctions::isLetterOrDigit(c) || c == '-' || c == '_' || c == '+'
                    || (keepDots && c == '.'))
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

            return out.trimCharactersAtEnd("_.");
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

    //==========================================================================
    namespace
    {
        constexpr int maxStepsPerCell = 101;

        void skipSpaces(const juce::String& s, int& pos) noexcept
        {
            while (pos < s.length() && juce::CharacterFunctions::isWhitespace(s[pos]))
                ++pos;
        }

        bool matchWordCI(const juce::String& s, int& pos, const char* word)
        {
            const int start = pos;
            int i = 0;
            while (word[i] != '\0')
            {
                if (pos >= s.length()
                    || juce::CharacterFunctions::toLowerCase(s[pos]) != static_cast<juce::juce_wchar>(word[i]))
                {
                    pos = start;
                    return false;
                }
                ++pos;
                ++i;
            }

            if (pos < s.length() && juce::CharacterFunctions::isLetter(s[pos]))
            {
                pos = start;
                return false;
            }

            return true;
        }

        bool parseSignedNumber(const juce::String& s, int& pos, double& valueOut, bool allowPercent,
                               double minVal, double maxVal)
        {
            skipSpaces(s, pos);
            const int start = pos;
            if (pos >= s.length())
                return false;

            if (s[pos] == '+' || s[pos] == '-')
                ++pos;

            bool hasDigits = false;
            while (pos < s.length() && juce::CharacterFunctions::isDigit(s[pos]))
            {
                hasDigits = true;
                ++pos;
            }

            if (pos < s.length() && s[pos] == '.'
                && ! (pos + 1 < s.length() && s[pos + 1] == '.'))
            {
                ++pos;
                while (pos < s.length() && juce::CharacterFunctions::isDigit(s[pos]))
                {
                    hasDigits = true;
                    ++pos;
                }
            }

            if (! hasDigits)
            {
                pos = start;
                return false;
            }

            const std::string slice = s.substring(start, pos).toStdString();
            char* endPtr = nullptr;
            const double parsed = std::strtod(slice.c_str(), &endPtr);
            if (endPtr == slice.c_str() || ! std::isfinite(parsed))
            {
                pos = start;
                return false;
            }

            if (allowPercent && pos < s.length() && s[pos] == '%')
            {
                ++pos;
                valueOut = minVal + (parsed / 100.0) * (maxVal - minVal);
            }
            else
            {
                valueOut = parsed;
            }

            return true;
        }

        double cleanFloat(double v) noexcept
        {
            const double rounded = std::round(v * 1.0e6) / 1.0e6;
            return std::abs(rounded) < 1.0e-9 ? 0.0 : rounded;
        }

        juce::String formatCompactNumber(double v)
        {
            const double c = cleanFloat(v);
            if (std::abs(c - std::round(c)) < 1.0e-5)
                return juce::String(static_cast<int>(std::llround(c)));

            juce::String s(c, 2);
            while (s.containsChar('.') && (s.endsWithChar('0') || s.endsWithChar('.')))
                s = s.dropLastCharacters(1);
            return s;
        }

        juce::StringArray computeControlTags(const std::vector<SchematicModel::LiveControl>& controls)
        {
            struct ParsedName
            {
                juce::String letters;
                juce::String suffix;
            };

            std::vector<ParsedName> parsed;
            parsed.reserve(controls.size());

            for (const auto& control : controls)
            {
                const auto raw = control.name.trim();
                int digitEnd = raw.length();
                int digitStart = digitEnd;
                while (digitStart > 0 && juce::CharacterFunctions::isDigit(raw[digitStart - 1]))
                    --digitStart;

                const auto suffix = raw.substring(digitStart, digitEnd);
                const auto head = raw.substring(0, digitStart);

                juce::String letters;
                for (int i = 0; i < head.length(); ++i)
                    if (juce::CharacterFunctions::isLetter(head[i]))
                        letters << juce::String::charToString(juce::CharacterFunctions::toUpperCase(head[i]));

                if (letters.isEmpty())
                    letters = control.kind == SchematicModel::LiveControl::Kind::Pot ? "K" : "S";

                parsed.push_back({ std::move(letters), std::move(suffix) });
            }

            std::vector<int> prefixLen(parsed.size(), 1);
            for (int len = 1; len < 4; ++len)
            {
                std::vector<bool> collides(parsed.size(), false);
                bool any = false;

                for (size_t i = 0; i < parsed.size(); ++i)
                {
                    const auto tagI = parsed[i].letters.substring(0, prefixLen[i]) + parsed[i].suffix;
                    for (size_t j = i + 1; j < parsed.size(); ++j)
                    {
                        const auto tagJ = parsed[j].letters.substring(0, prefixLen[j]) + parsed[j].suffix;
                        if (tagI == tagJ)
                        {
                            collides[i] = true;
                            collides[j] = true;
                            any = true;
                        }
                    }
                }

                if (! any)
                    break;

                for (size_t i = 0; i < parsed.size(); ++i)
                    if (collides[i] && prefixLen[i] < parsed[i].letters.length())
                        ++prefixLen[i];
            }

            juce::StringArray tags;
            for (size_t i = 0; i < parsed.size(); ++i)
                tags.add(parsed[i].letters.substring(0, prefixLen[i]) + parsed[i].suffix);
            return tags;
        }

        juce::String formatSingleControlToken(const SchematicModel::LiveControl& control,
                                              const juce::String& tag,
                                              float pos)
        {
            const float clamped = juce::jlimit(0.0f, 1.0f, pos);
            const bool needsSep = tag.isNotEmpty()
                               && juce::CharacterFunctions::isDigit(tag[tag.length() - 1]);

            if (control.kind == SchematicModel::LiveControl::Kind::Pot)
            {
                const juce::String val = formatCompactNumber(static_cast<double>(clamped) * 10.0);
                return needsSep ? (tag + ":" + val) : (tag + val);
            }

            if (control.positions <= 2)
                return tag + ":" + (clamped >= 0.5f ? "ON" : "OFF");

            const int index = juce::jlimit(0, control.positions - 1,
                                           juce::roundToInt(clamped * static_cast<float>(control.positions - 1)));
            return tag + ":" + juce::String(index + 1);
        }
    } // namespace

    ParsedValues parseNumericRangeSpec(const juce::String& text,
                                       double minVal,
                                       double maxVal,
                                       double defaultValue,
                                       double defaultStep,
                                       bool allowPercent)
    {
        ParsedValues out;
        const auto trimmed = text.trim();
        if (trimmed.isEmpty())
        {
            out.values.push_back(cleanFloat(juce::jlimit(minVal, maxVal, defaultValue)));
            return out;
        }

        const auto rangeDesc = formatCompactNumber(minVal) + " to " + formatCompactNumber(maxVal);
        juce::StringArray parts;
        parts.addTokens(trimmed, ",;", "");

        for (const auto& rawPart : parts)
        {
            const auto part = rawPart.trim();
            if (part.isEmpty())
                continue;

            int pos = 0;
            double first = 0.0;
            if (! parseSignedNumber(part, pos, first, allowPercent, minVal, maxVal))
            {
                out.error = "Invalid value '" + part + "'";
                out.values.clear();
                return out;
            }

            skipSpaces(part, pos);
            if (pos >= part.length())
            {
                if (first < minVal - 1.0e-6 || first > maxVal + 1.0e-6)
                {
                    out.error = "Value " + formatCompactNumber(first) + " out of range (" + rangeDesc + ")";
                    out.values.clear();
                    return out;
                }

                if (static_cast<int>(out.values.size()) >= maxStepsPerCell)
                {
                    out.error = "Too many values in one cell (max " + juce::String(maxStepsPerCell) + ")";
                    out.values.clear();
                    return out;
                }

                out.values.push_back(cleanFloat(juce::jlimit(minVal, maxVal, first)));
                continue;
            }

            // Parse range separator: "..", "-", or "to".
            bool matchedRangeSep = false;
            if (pos + 1 < part.length() && part[pos] == '.' && part[pos + 1] == '.')
            {
                pos += 2;
                matchedRangeSep = true;
            }
            else if (part[pos] == '-')
            {
                ++pos;
                matchedRangeSep = true;
            }
            else if (matchWordCI(part, pos, "to"))
            {
                matchedRangeSep = true;
            }

            if (! matchedRangeSep)
            {
                out.error = "Invalid range syntax in '" + part + "' (use start-end-step, e.g. 5-9-.5)";
                out.values.clear();
                return out;
            }

            double second = 0.0;
            if (! parseSignedNumber(part, pos, second, allowPercent, minVal, maxVal))
            {
                out.error = "Expected range end in '" + part + "'";
                out.values.clear();
                return out;
            }

            double step = defaultStep > 0.0 ? defaultStep : 1.0;
            skipSpaces(part, pos);
            if (pos < part.length())
            {
                bool matchedStepSep = false;
                if (part[pos] == '-' || part[pos] == ':' || part[pos] == '/')
                {
                    ++pos;
                    matchedStepSep = true;
                }
                else if (matchWordCI(part, pos, "step"))
                {
                    matchedStepSep = true;
                }

                if (! matchedStepSep)
                {
                    out.error = "Invalid step separator in '" + part + "'";
                    out.values.clear();
                    return out;
                }

                if (! parseSignedNumber(part, pos, step, allowPercent, 0.0, maxVal - minVal))
                {
                    out.error = "Expected step size in '" + part + "'";
                    out.values.clear();
                    return out;
                }

                skipSpaces(part, pos);
                if (pos < part.length())
                {
                    out.error = "Unexpected text in '" + part + "'";
                    out.values.clear();
                    return out;
                }
            }

            if (! std::isfinite(step) || step <= 1.0e-9)
            {
                out.error = "Step must be greater than 0";
                out.values.clear();
                return out;
            }

            if (first < minVal - 1.0e-6 || first > maxVal + 1.0e-6
                || second < minVal - 1.0e-6 || second > maxVal + 1.0e-6)
            {
                out.error = "Range out of bounds (" + rangeDesc + ")";
                out.values.clear();
                return out;
            }

            const double span = std::abs(second - first);
            const double dir = second >= first ? 1.0 : -1.0;
            const auto count = static_cast<long long>(std::floor((span + 1.0e-6 * step) / step)) + 1;

            if (count <= 0 || count + static_cast<long long>(out.values.size()) > maxStepsPerCell)
            {
                out.error = "Too many steps in one cell (max " + juce::String(maxStepsPerCell) + ")";
                out.values.clear();
                return out;
            }

            for (long long k = 0; k < count; ++k)
            {
                const double dist = static_cast<double>(k) * step;
                const double v = (k == count - 1 && std::abs(span - dist) <= 1.0e-5 * step)
                                     ? second
                                     : (first + dir * dist);
                out.values.push_back(cleanFloat(juce::jlimit(minVal, maxVal, v)));
            }
        }

        if (out.values.empty())
            out.error = "Empty value list";

        return out;
    }

    ParsedValues parseSwitchSpec(const juce::String& text,
                                 int numPositions,
                                 int defaultPositionIndex,
                                 int offPosition)
    {
        ParsedValues out;
        const int count = juce::jmax(2, numPositions);
        const auto trimmed = text.trim();

        if (trimmed.isEmpty())
        {
            out.values.push_back(static_cast<double>(juce::jlimit(0, count - 1, defaultPositionIndex)));
            return out;
        }

        const auto parseSingleSwitchAtom = [count, offPosition] (const juce::String& atom) -> int
        {
            const auto up = atom.trim().toUpperCase();
            if (count == 2)
            {
                if (up == "OFF" || up == "0" || up == "FALSE" || up == "OPEN")
                    return 0;
                if (up == "ON" || up == "1" || up == "TRUE" || up == "CLOSED")
                    return 1;
                return -1;
            }

            if (up == "OFF" && offPosition >= 0 && offPosition < count)
                return offPosition;

            if (up.containsOnly("0123456789") && up.isNotEmpty())
            {
                const int oneBased = up.getIntValue();
                if (oneBased >= 1 && oneBased <= count)
                    return oneBased - 1;
            }
            return -1;
        };

        juce::StringArray parts;
        parts.addTokens(trimmed, ",;", "");

        for (const auto& rawPart : parts)
        {
            const auto part = rawPart.trim();
            if (part.isEmpty())
                continue;

            const auto up = part.toUpperCase();
            if (up == "ALL" || up == "*" || (count == 2 && up == "BOTH"))
            {
                for (int i = 0; i < count; ++i)
                    out.values.push_back(static_cast<double>(i));
                continue;
            }

            const int single = parseSingleSwitchAtom(part);
            if (single >= 0)
            {
                out.values.push_back(static_cast<double>(single));
                continue;
            }

            // Check for range like "OFF-ON", "0-1", "1-3", "1..3".
            int sepIdx = part.indexOf("..");
            int sepLen = 2;
            if (sepIdx < 0)
            {
                sepIdx = part.indexOfChar('-');
                sepLen = 1;
            }

            if (sepIdx > 0 && sepIdx + sepLen < part.length())
            {
                const int a = parseSingleSwitchAtom(part.substring(0, sepIdx));
                const int b = parseSingleSwitchAtom(part.substring(sepIdx + sepLen));
                if (a >= 0 && b >= 0)
                {
                    const int step = b >= a ? 1 : -1;
                    for (int p = a; ; p += step)
                    {
                        out.values.push_back(static_cast<double>(p));
                        if (p == b)
                            break;
                    }
                    continue;
                }
            }

            out.error = count == 2
                            ? ("Invalid switch '" + part + "' (use OFF, ON, or ALL)")
                            : ("Invalid position '" + part + "' (use 1-" + juce::String(count) + " or ALL)");
            out.values.clear();
            return out;
        }

        if (out.values.empty())
            out.error = "Empty switch list";

        return out;
    }

    juce::String formatControlValueForCell(const SchematicModel::LiveControl& control, float position)
    {
        const float clamped = juce::jlimit(0.0f, 1.0f, position);
        if (control.kind == SchematicModel::LiveControl::Kind::Pot)
            return formatCompactNumber(static_cast<double>(clamped) * 10.0);

        if (control.positions <= 2)
            return clamped >= 0.5f ? "ON" : "OFF";

        const int idx = juce::jlimit(0, control.positions - 1,
                                     juce::roundToInt(clamped * static_cast<float>(control.positions - 1)));
        return juce::String(idx + 1);
    }

    double fullScaleSineDbu() noexcept
    {
        return -10.0 * std::log10(1.2);
    }

    double gainDbToUnit(double gainDb, bool isInput, LevelUnit unit) noexcept
    {
        const double clamped = juce::jlimit(-40.0, 40.0, gainDb);
        if (unit == LevelUnit::dbu)
            return isInput ? (fullScaleSineDbu() + clamped) : (fullScaleSineDbu() - clamped);
        return clamped;
    }

    double unitToGainDb(double value, bool isInput, LevelUnit unit) noexcept
    {
        if (unit == LevelUnit::dbu)
        {
            const double db = isInput ? (value - fullScaleSineDbu()) : (fullScaleSineDbu() - value);
            return juce::jlimit(-40.0, 40.0, db);
        }
        return juce::jlimit(-40.0, 40.0, value);
    }

    std::pair<double, double> gainUnitBounds(LevelUnit unit) noexcept
    {
        if (unit == LevelUnit::dbu)
            return { fullScaleSineDbu() - 40.05, fullScaleSineDbu() + 40.05 };
        return { -40.0, 40.0 };
    }

    juce::String levelUnitLabel(LevelUnit unit)
    {
        return unit == LevelUnit::dbu ? "dBu" : "dBFS";
    }

    juce::String formatGainInUnit(double gainDb, bool isInput, LevelUnit unit, bool includeUnitSuffix)
    {
        const double v = gainDbToUnit(gainDb, isInput, unit);
        const double tenths = std::round(v * 10.0) / 10.0;
        const double clean = std::abs(tenths) < 0.05 ? 0.0 : tenths;
        const juce::String sign = clean > 0.0 ? "+" : "";
        const juce::String num = sign + formatCompactNumber(clean);
        return includeUnitSuffix ? (num + levelUnitLabel(unit)) : num;
    }

    juce::String convertGainSpecBetweenUnits(const juce::String& spec,
                                             bool isInput,
                                             LevelUnit fromUnit,
                                             LevelUnit toUnit,
                                             double fallbackGainDb)
    {
        if (fromUnit == toUnit)
            return spec;

        if (spec.trim().isEmpty())
            return {};

        const auto [lo, hi] = gainUnitBounds(fromUnit);
        const double defaultInFrom = gainDbToUnit(fallbackGainDb, isInput, fromUnit);
        const auto parsed = parseNumericRangeSpec(spec, lo, hi, defaultInFrom, 3.0, false);
        if (! parsed.ok())
            return formatGainInUnit(fallbackGainDb, isInput, toUnit, false);

        juce::StringArray converted;
        for (const double val : parsed.values)
        {
            const double db = unitToGainDb(val, isInput, fromUnit);
            converted.add(formatGainInUnit(db, isInput, toUnit, false));
        }
        return converted.joinIntoString(", ");
    }

    juce::File appendSettingsToFile(const juce::File& chosenFile,
                                    const juce::String& settingsTag,
                                    OutputFormat format)
    {
        if (chosenFile == juce::File{})
            return chosenFile;

        const auto& spec = formatSpec(format);
        const auto dir = chosenFile.getParentDirectory();
        auto stem = sanitiseReadablePart(chosenFile.getFileNameWithoutExtension());
        const auto cleanTag = sanitiseReadablePart(settingsTag);

        if (cleanTag.isNotEmpty()
            && ! stem.endsWithIgnoreCase(" - " + cleanTag)
            && ! stem.equalsIgnoreCase(cleanTag))
        {
            stem = stem.isNotEmpty() ? (stem + " - " + cleanTag) : cleanTag;
        }

        if (stem.isEmpty())
            stem = "Celine";

        return dir.getChildFile(stem + spec.extension);
    }

    juce::File uniqueOutputFileFromStem(const juce::File& outputDirectory,
                                        const juce::String& rawStem,
                                        OutputFormat format,
                                        std::set<juce::String>& usedNamesLower)
    {
        const auto& spec = formatSpec(format);
        const auto base = sanitiseReadablePart(rawStem);
        const auto safeBase = base.isNotEmpty() ? base : juce::String("Celine");

        juce::String candidate = safeBase + spec.extension;
        int suffix = 2;
        while (usedNamesLower.count(candidate.toLowerCase()) > 0)
            candidate = safeBase + " (" + juce::String(suffix++) + ")" + spec.extension;

        usedNamesLower.insert(candidate.toLowerCase());
        const auto dir = outputDirectory != juce::File{}
                             ? outputDirectory
                             : juce::File::getCurrentWorkingDirectory();
        return dir.getChildFile(candidate);
    }

    juce::String formatGainForCell(double db)
    {
        return formatGainInUnit(db, true, LevelUnit::dbfs, false);
    }

    RowExpansion expandTableRow(const TableRow& row,
                                size_t rowIndex,
                                const std::vector<SchematicModel::LiveControl>& controls,
                                const std::vector<float>& livePositions,
                                double liveInputGainDb,
                                double liveOutputGainDb,
                                bool applyGains,
                                int maxRunsPerRow,
                                LevelUnit levelUnit,
                                const juce::String& defaultSchematicName)
    {
        RowExpansion expansion;
        const size_t numControls = controls.size();
        std::vector<std::vector<float>> controlGrid(numControls);

        for (size_t c = 0; c < numControls; ++c)
        {
            const auto& ctrl = controls[c];
            const float livePos = c < livePositions.size() ? juce::jlimit(0.0f, 1.0f, livePositions[c]) : 0.5f;
            const auto it = row.controlSpecs.find(ctrl.primaryElementId());
            const juce::String specText = it != row.controlSpecs.end() ? it->second : juce::String();

            if (ctrl.kind == SchematicModel::LiveControl::Kind::Pot)
            {
                const auto parsed = parseNumericRangeSpec(specText, 0.0, 10.0,
                                                          static_cast<double>(livePos) * 10.0, 1.0, true);
                if (! parsed.ok())
                {
                    expansion.error = ctrl.name + ": " + parsed.error;
                    expansion.errorColumn = static_cast<int>(c);
                    return expansion;
                }

                controlGrid[c].reserve(parsed.values.size());
                for (const double v : parsed.values)
                    controlGrid[c].push_back(static_cast<float>(juce::jlimit(0.0, 1.0, v / 10.0)));
            }
            else
            {
                const int defaultIdx = SchematicModel::Element::positionForValue(livePos, ctrl.positions);
                const auto parsed = parseSwitchSpec(specText, ctrl.positions, defaultIdx, ctrl.offPosition);
                if (! parsed.ok())
                {
                    expansion.error = ctrl.name + ": " + parsed.error;
                    expansion.errorColumn = static_cast<int>(c);
                    return expansion;
                }

                const int top = juce::jmax(1, ctrl.positions - 1);
                controlGrid[c].reserve(parsed.values.size());
                for (const double idx : parsed.values)
                    controlGrid[c].push_back(static_cast<float>(idx) / static_cast<float>(top));
            }
        }

        std::vector<double> inGains { 0.0 };
        std::vector<double> outGains { 0.0 };

        if (applyGains)
        {
            const auto [lo, hi] = gainUnitBounds(levelUnit);
            const auto unitLbl = levelUnitLabel(levelUnit);

            const auto parsedIn = parseNumericRangeSpec(
                row.inputGainSpec, lo, hi, gainDbToUnit(liveInputGainDb, true, levelUnit), 3.0, false);
            if (! parsedIn.ok())
            {
                expansion.error = "IN " + unitLbl + ": " + parsedIn.error;
                expansion.errorColumn = static_cast<int>(numControls);
                return expansion;
            }
            inGains.clear();
            inGains.reserve(parsedIn.values.size());
            for (const double v : parsedIn.values)
                inGains.push_back(unitToGainDb(v, true, levelUnit));

            const auto parsedOut = parseNumericRangeSpec(
                row.outputGainSpec, lo, hi, gainDbToUnit(liveOutputGainDb, false, levelUnit), 3.0, false);
            if (! parsedOut.ok())
            {
                expansion.error = "OUT " + unitLbl + ": " + parsedOut.error;
                expansion.errorColumn = static_cast<int>(numControls) + 1;
                return expansion;
            }
            outGains.clear();
            outGains.reserve(parsedOut.values.size());
            for (const double v : parsedOut.values)
                outGains.push_back(unitToGainDb(v, false, levelUnit));
        }

        // Check total Cartesian product count before allocating.
        long long total = 1;
        const int cap = juce::jmax(1, maxRunsPerRow);
        for (const auto& vals : controlGrid)
        {
            total *= static_cast<long long>(vals.size());
            if (total > cap)
            {
                expansion.error = "Row exceeds " + juce::String(cap) + " combinations";
                return expansion;
            }
        }
        total *= static_cast<long long>(inGains.size());
        if (total > cap)
        {
            expansion.error = "Row exceeds " + juce::String(cap) + " combinations";
            return expansion;
        }
        total *= static_cast<long long>(outGains.size());
        if (total > cap)
        {
            expansion.error = "Row exceeds " + juce::String(cap) + " combinations";
            return expansion;
        }

        const auto tags = computeControlTags(controls);
        const auto customLabel = row.label.trim();
        const auto baseLabel = customLabel.isNotEmpty()
                                   ? customLabel
                                   : (defaultSchematicName.trim().isNotEmpty() ? defaultSchematicName.trim()
                                                                               : juce::String("Celine"));
        const bool isMultiRun = total > 1;
        const auto unitStr = levelUnitLabel(levelUnit);

        expansion.entries.reserve(static_cast<size_t>(total));

        std::vector<float> currentPos(numControls, 0.5f);
        auto emit = [&] (double inDb, double outDb)
        {
            BatchEntry entry;
            entry.sourceRowIndex = rowIndex;
            entry.inputGainDb = inDb;
            entry.outputGainDb = outDb;

            for (size_t c = 0; c < numControls; ++c)
                for (const int elId : controls[c].elementIds)
                    entry.controlValues.emplace_back(elId, currentPos[c]);

            const double effInDb = applyGains ? inDb : 0.0;
            const double effOutDb = applyGains ? outDb : 0.0;
            const juce::String inTag = "IN" + formatGainInUnit(effInDb, true, levelUnit, true);
            const juce::String outTag = "OUT" + formatGainInUnit(effOutDb, false, levelUnit, true);
            const juce::String levelsTag = inTag + " " + outTag;

            // 1. All knob/switch values (always included in the filename).
            juce::StringArray knobTokens;
            for (size_t c = 0; c < numControls; ++c)
                knobTokens.add(sanitiseReadablePart(formatSingleControlToken(controls[c], tags[static_cast<int>(c)], currentPos[c])));
            const juce::String knobsTag = knobTokens.joinIntoString(" ");

            // 2. Settings portion: "<KNOBS> - <IN/OUT>" (or "<IN/OUT>" when no controls).
            entry.settingsTag = knobsTag.isNotEmpty()
                                    ? (knobsTag + " - " + levelsTag)
                                    : levelsTag;

            // 3. Complete filename stem: "<SchematicName|Custom> - <KNOBS> - <IN/OUT>" always.
            entry.fileStem = sanitiseReadablePart(baseLabel) + " - " + entry.settingsTag;

            // 4. Concise display title for the Outputs list.
            juce::StringArray displayParts;
            if (customLabel.isNotEmpty())
                displayParts.add(customLabel);

            const bool onlyVaried = customLabel.isNotEmpty() && isMultiRun;
            if (customLabel.isEmpty() || isMultiRun)
            {
                for (size_t c = 0; c < numControls; ++c)
                    if (! onlyVaried || controlGrid[c].size() > 1)
                        displayParts.add(formatSingleControlToken(controls[c], tags[static_cast<int>(c)], currentPos[c]));

                if (applyGains && ((! onlyVaried && std::abs(inDb) >= 0.05) || inGains.size() > 1))
                    displayParts.add(inTag);
                if (applyGains && ((! onlyVaried && std::abs(outDb) >= 0.05) || outGains.size() > 1))
                    displayParts.add(outTag);
            }

            if (displayParts.isEmpty())
                displayParts.add(baseLabel);

            entry.name = displayParts.joinIntoString(" ");

            // 5. Readable per-capture settings summary line in the selected unit.
            juce::StringArray summaryParts;
            for (size_t c = 0; c < numControls; ++c)
                summaryParts.add(controls[c].name + " " + formatControlValueForCell(controls[c], currentPos[c]));
            summaryParts.add("IN " + formatGainInUnit(effInDb, true, levelUnit, false) + " " + unitStr);
            summaryParts.add("OUT " + formatGainInUnit(effOutDb, false, levelUnit, false) + " " + unitStr);

            entry.summary = summaryParts.joinIntoString(juce::String::fromUTF8("  \xc2\xb7  "));
            expansion.entries.push_back(std::move(entry));
        };

        std::function<void(size_t)> recurse = [&] (size_t col)
        {
            if (col == numControls)
            {
                for (const double inDb : inGains)
                    for (const double outDb : outGains)
                        emit(inDb, outDb);
                return;
            }

            for (const float p : controlGrid[col])
            {
                currentPos[col] = p;
                recurse(col + 1);
            }
        };

        recurse(0);
        return expansion;
    }

    //==========================================================================
    juce::String formatControlSnapshot(const std::vector<SchematicModel::LiveControl>& controls,
                                       const std::vector<float>& positions)
    {
        if (controls.empty())
            return {};

        const auto tags = computeControlTags(controls);
        juce::StringArray tokens;
        for (size_t i = 0; i < controls.size(); ++i)
        {
            const float pos = i < positions.size()
                                  ? juce::jlimit(0.0f, 1.0f, positions[i])
                                  : 0.5f;
            tokens.add(formatSingleControlToken(controls[i], tags[static_cast<int>(i)], pos));
        }

        return tokens.joinIntoString(" ");
    }

    juce::File uniqueBatchOutputFile(const juce::File& inputFile,
                                     const juce::File& outputDirectory,
                                     const juce::String& entryName,
                                     OutputFormat format,
                                     std::set<juce::String>& usedNamesLower)
    {
        const auto& spec = formatSpec(format);
        const auto dir = outputDirectory != juce::File{}
                             ? outputDirectory
                             : inputFile.getParentDirectory();
        const auto stem = (inputFile != juce::File{} && inputFile.getFileNameWithoutExtension().isNotEmpty())
                              ? inputFile.getFileNameWithoutExtension()
                              : juce::String("render");
        const auto tag = sanitiseFileStem(entryName, true);
        const auto base = tag.isNotEmpty() ? (stem + "_" + tag) : (stem + "_setting");

        juce::String candidate = base + spec.extension;
        int suffix = 2;
        while (usedNamesLower.count(candidate.toLowerCase()) > 0)
            candidate = base + "_" + juce::String(suffix++) + spec.extension;

        usedNamesLower.insert(candidate.toLowerCase());
        return dir.getChildFile(candidate);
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

        const auto baseTree = baseSchematic.toValueTree();
        std::set<juce::String> usedNames;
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

            auto res = render(copy, {}, inputFile, outFile, itemSettings,
                              activeItemProgress, shouldStop, liveOverview);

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
