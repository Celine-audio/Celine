#pragma once

#include "Schematic/SchematicBuilder.h"

#include <juce_core/juce_core.h>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

/** Offline audio file rendering through a freshly built copy of the current schematic.

    Nothing here touches the running real-time plugin: the circuit is built from a copy of
    the schematic with the strip's knob positions stamped in, processed at the chosen
    oversampling factor with latency alignment, optional input/output gain and cabinet IR
    convolution, and written atomically to the requested format. */
namespace OfflineRender
{
    enum class OutputFormat
    {
        wav24 = 0,
        wav32f,
        wav16,
        aiff24,
        aiff16,
        flac24,
        flac16,
        ogg
    };

    inline constexpr int numOutputFormats = 8;

    enum class ChannelLayout
    {
        left = 0,    ///< Input L -> 1 circuit -> mono file
        right,       ///< Input R (or ch 0 if mono) -> 1 circuit -> mono file
        monoSum,     ///< (L + R) / 2 -> 1 circuit -> mono file
        stereo       ///< Input L & R -> 2 circuits (mono duplicated) -> stereo file
    };

    inline constexpr int numChannelLayouts = 4;

    struct FormatSpec
    {
        OutputFormat format;
        const char* label;
        const char* shortLabel;
        const char* extension;
        int bitsPerSample;
        bool floatingPoint;
    };

    const FormatSpec& formatSpec(OutputFormat format) noexcept;
    const std::array<FormatSpec, numOutputFormats>& allFormats() noexcept;

    /** Supported oversampling factors, matching the live plugin. */
    inline constexpr std::array<int, 5> oversamplingFactors { 1, 2, 4, 8, 16 };

    /** Supported target sample rates (0.0 means keep the input file's native rate). */
    inline constexpr std::array<double, 6> sampleRateChoices { 0.0, 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };

    /** Output channel count for a layout (1 for mono modes, 2 for stereo). */
    inline constexpr int outputChannelsFor(ChannelLayout layout) noexcept
    {
        return layout == ChannelLayout::stereo ? 2 : 1;
    }

    struct Settings
    {
        OutputFormat format = OutputFormat::wav24;
        ChannelLayout channelLayout = ChannelLayout::stereo;
        int oversamplingFactor = 4;
        double targetSampleRate = 0.0; ///< 0 = match input file rate
        double inputGainDb = 0.0;
        double outputGainDb = 0.0;
        bool applyGains = true;
        bool includeCabinet = true;
        double tailSeconds = 0.0;
    };

    /** Compact min/max waveform envelope for fast UI drawing without retaining full PCM. */
    struct WaveformOverview
    {
        static constexpr int maxColumns = 600;

        int channels = 0;
        int columns = 0;
        int filledColumns = 0;
        std::vector<std::array<float, 2>> ch0; ///< {min, max} per column
        std::vector<std::array<float, 2>> ch1; ///< {min, max} per column (stereo only)
        float peakLinear = 0.0f;
        float rmsLinear = 0.0f;

        bool empty() const noexcept { return columns <= 0 || filledColumns <= 0 || ch0.empty(); }
    };

    /** Metadata and waveform summary of a loaded source audio file. */
    struct SourceInfo
    {
        juce::File file;
        juce::String error;
        double sampleRate = 0.0;
        int numChannels = 0;
        int bitsPerSample = 0;
        juce::int64 lengthInSamples = 0;
        double durationSeconds = 0.0;
        juce::String formatName;
        WaveformOverview overview;

        bool ok() const noexcept { return error.isEmpty() && lengthInSamples > 0 && sampleRate > 0.0; }
    };

    /** Thread-safe live preview buffer written by render() and polled by the UI timer. */
    struct LiveOverview
    {
        std::mutex lock;
        WaveformOverview overview;

        void reset(int numChannels, int totalColumns);
        void publish(const WaveformOverview& snapshot);
        WaveformOverview copy();
    };

    /** Final outcome of an offline render run. */
    struct Result
    {
        juce::File outputFile;
        juce::String error;
        bool cancelled = false;

        double sampleRate = 0.0;
        int outputChannels = 0;
        int oversamplingFactor = 1;
        OutputFormat format = OutputFormat::wav24;
        ChannelLayout channelLayout = ChannelLayout::stereo;
        juce::int64 framesWritten = 0;
        double durationSeconds = 0.0;
        double elapsedSeconds = 0.0;
        int heldSamples = 0;
        float peakDb = -144.0f;
        float rmsDb = -144.0f;
        bool clipped = false;
        bool peakOverZero = false;
        bool cabinetApplied = false;
        juce::String cabinetWarning;
        uint32_t builtCount = 0;
        WaveformOverview outputOverview;

        bool ok() const noexcept { return error.isEmpty() && ! cancelled && framesWritten > 0; }
    };

    /** Session state kept on PluginProcessor across editor close/reopen, not saved in documents. */
    struct SessionState
    {
        Settings settings;
        juce::File outputDirectory;
        std::shared_ptr<const SourceInfo> source;
        std::shared_ptr<const Result> lastResult;
    };

    /** Decodes metadata and a compact waveform overview of `file`. Safe on any thread. */
    SourceInfo inspectAudioFile(const juce::File& file, std::function<bool()> shouldStop = {});

    /** Suggests a clean default output filename like `<stem>_<preset>.<ext>`. */
    juce::File suggestOutputFile(const juce::File& inputFile,
                                 const juce::File& preferredDirectory,
                                 const juce::String& circuitName,
                                 OutputFormat format);

    /** Renders `inputFile` through a fresh build of `schematic` (with `positions` applied as
        in Bench::setControls) into `outputFile`.

        Writes atomically via TemporaryFile so cancellation or failure never corrupts an
        existing file. Safe on any thread. */
    Result render(const SchematicModel::Schematic& schematic,
                  const std::vector<float>& positions,
                  const juce::File& inputFile,
                  const juce::File& outputFile,
                  const Settings& settings,
                  std::atomic<float>* progress = nullptr,
                  std::function<bool()> shouldStop = {},
                  LiveOverview* liveOverview = nullptr);
} // namespace OfflineRender
