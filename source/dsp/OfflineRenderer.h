#pragma once

#include "Schematic/SchematicBuilder.h"

#include <juce_core/juce_core.h>

#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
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

    /** Unit used to display, enter, and stamp INPUT / OUTPUT levels in filenames. */
    enum class LevelUnit
    {
        dbfs = 0, ///< Gain / level in dBFS (-40 to +40 dBFS)
        dbu = 1   ///< Calibration level in dBu (-40.8 to +39.2 dBu)
    };

    inline constexpr int numLevelUnits = 2;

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
        LevelUnit levelUnit = LevelUnit::dbfs;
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

    /** One concrete render run produced from a matrix row (or single capture): control
        positions keyed by element id, input/output gain snapshot, display label, originating
        table row index, and its most recent render outcome. */
    struct BatchEntry
    {
        enum class State { queued, running, done, failed, cancelled };

        juce::String name;        ///< Short display title in the Outputs list
        juce::String fileStem;    ///< Complete filename stem: <Schematic|Custom> - <Knobs> - <IN/OUT>
        juce::String settingsTag; ///< Settings portion: <Knobs> - <IN/OUT> (or just <IN/OUT>)
        juce::String summary;
        std::vector<std::pair<int, float>> controlValues; ///< { elementId, position [0..1] }
        double inputGainDb = 0.0;
        double outputGainDb = 0.0;
        size_t sourceRowIndex = 0;
        State state = State::queued;
        std::shared_ptr<const Result> result;
    };

    /** Result of parsing one table cell expression (single value, comma list, or range). */
    struct ParsedValues
    {
        std::vector<double> values;
        juce::String error;

        bool ok() const noexcept { return error.isEmpty() && ! values.empty(); }
    };

    /** One editable row in the RENDER parameter matrix. Cell strings may contain single
        values ("5", "ON"), comma lists ("2, 5, 8"), or stepped ranges ("5-9-.5", "-12-12-6"). */
    struct TableRow
    {
        juce::String label;
        std::map<int, juce::String> controlSpecs; ///< keyed by LiveControl::primaryElementId()
        juce::String inputGainSpec { "0" };
        juce::String outputGainSpec { "0" };

        /** Rendered outputs produced by this row's most recent run (1 for fixed rows, N for ranges). */
        std::vector<std::shared_ptr<const Result>> runResults;
    };

    /** Expanded runs (or validation error) for a single TableRow. */
    struct RowExpansion
    {
        std::vector<BatchEntry> entries;
        juce::String error;
        int errorColumn = -1; ///< -1 = none, 0..N-1 = control index, N = input gain, N+1 = output gain

        bool ok() const noexcept { return error.isEmpty() && ! entries.empty(); }
    };

    /** Aggregate outcome of a completed or cancelled batch render run. */
    struct BatchResult
    {
        juce::File outputDirectory;
        std::vector<Result> itemResults;
        int succeeded = 0;
        int failed = 0;
        int overZeroCount = 0;
        bool cancelled = false;
        double totalElapsedSeconds = 0.0;
        juce::String error;

        bool ok() const noexcept { return error.isEmpty() && ! cancelled && failed == 0 && succeeded > 0; }
    };

    /** Session state kept on PluginProcessor across editor close/reopen, not saved in documents. */
    struct SessionState
    {
        Settings settings;
        juce::File outputDirectory;
        juce::File batchOutputDirectory;
        std::shared_ptr<const SourceInfo> source;
        std::shared_ptr<const Result> lastResult;
        std::shared_ptr<const BatchResult> lastBatchResult;
        std::vector<TableRow> tableRows;
        bool matrixEditedByUser = false;
        int selectedRowIndex = 0;
        int selectedRunIndex = 0;
        int selectedOutputIndex = 0;
    };

    /** Level conversion helpers matching PluginProcessor::inputGainToDbu / outputGainToDbu
        and LevelUnit.h (0 dBFS = 1 V peak = -10 log10(1.2) ≈ -0.79 dBu at 0 dB gain). */
    double fullScaleSineDbu() noexcept;
    double gainDbToUnit(double gainDb, bool isInput, LevelUnit unit) noexcept;
    double unitToGainDb(double value, bool isInput, LevelUnit unit) noexcept;
    std::pair<double, double> gainUnitBounds(LevelUnit unit) noexcept;
    juce::String levelUnitLabel(LevelUnit unit);
    juce::String formatGainInUnit(double gainDb, bool isInput, LevelUnit unit, bool includeUnitSuffix = false);

    /** Converts a matrix gain expression from one LevelUnit to another while preserving the
        underlying physical gains (handles single values, lists, and ranges). */
    juce::String convertGainSpecBetweenUnits(const juce::String& spec,
                                             bool isInput,
                                             LevelUnit fromUnit,
                                             LevelUnit toUnit,
                                             double fallbackGainDb);

    /** Ensures `chosenFile` ends with ` - <settingsTag>.<ext>` without duplicating it
        if the filename already ends with that settings tag. */
    juce::File appendSettingsToFile(const juce::File& chosenFile,
                                    const juce::String& settingsTag,
                                    OutputFormat format);

    /** Builds a unique output file inside `outputDirectory` from an already-formatted stem
        (such as `<Schematic|Custom> - <Knobs> - <IN/OUT>`), deduplicating case-insensitively. */
    juce::File uniqueOutputFileFromStem(const juce::File& outputDirectory,
                                        const juce::String& stem,
                                        OutputFormat format,
                                        std::set<juce::String>& usedNamesLower);

    /** Parses a numeric cell expression supporting single values ("5"), comma/semicolon lists
        ("2, 5, 8"), and stepped ranges ("5-9-.5", "0-10-2", "-12-12-6", "5..9:.5", "5 to 9 step .5").
        Empty text resolves to `defaultValue`. When `allowPercent` is true, values ending in "%"
        map 0..100% linearly onto [minVal, maxVal]. */
    ParsedValues parseNumericRangeSpec(const juce::String& text,
                                       double minVal,
                                       double maxVal,
                                       double defaultValue,
                                       double defaultStep = 1.0,
                                       bool allowPercent = false);

    /** Parses a switch cell expression: "ON"/"OFF"/"0"/"1"/"ALL"/"*" for 2-position switches,
        or "1".."N"/"1-3"/"ALL"/"*" (and "OFF" if `offPosition >= 0`) for multi-position switches.
        Returns 0-based position indices in [0, numPositions - 1]. */
    ParsedValues parseSwitchSpec(const juce::String& text,
                                 int numPositions,
                                 int defaultPositionIndex,
                                 int offPosition = -1);

    /** Formats a live control's [0..1] position for display in a table cell (pots as 0..10,
        2-pos switches as ON/OFF, multi-pos switches as 1..N). */
    juce::String formatControlValueForCell(const SchematicModel::LiveControl& control, float position);

    /** Formats a dB gain value concisely for a table cell ("0", "+6", "-3.5"). */
    juce::String formatGainForCell(double db);

    /** Expands one TableRow into concrete BatchEntry render jobs (Cartesian product across
        columns). Caps expansion at `maxRunsPerRow` to guard against accidental huge grids. */
    RowExpansion expandTableRow(const TableRow& row,
                                size_t rowIndex,
                                const std::vector<SchematicModel::LiveControl>& controls,
                                const std::vector<float>& livePositions,
                                double liveInputGainDb,
                                double liveOutputGainDb,
                                bool applyGains,
                                int maxRunsPerRow = 256,
                                LevelUnit levelUnit = LevelUnit::dbfs,
                                const juce::String& defaultSchematicName = {});

    /** Formats a live control list and corresponding [0..1] positions into a compact label
        such as "V5 T2 D7.3" (matching Bench's sweep naming convention). */
    juce::String formatControlSnapshot(const std::vector<SchematicModel::LiveControl>& controls,
                                       const std::vector<float>& positions);

    /** Builds a unique output file path inside `outputDirectory` for a batch entry, appending
        _2, _3, ... if another entry in the same run would collide case-insensitively. */
    juce::File uniqueBatchOutputFile(const juce::File& inputFile,
                                     const juce::File& outputDirectory,
                                     const juce::String& entryName,
                                     OutputFormat format,
                                     std::set<juce::String>& usedNamesLower);

    /** Renders `inputFile` through `baseSchematic` once per entry in `entries`, stamping each
        entry's captured control positions and gains into a fresh copy of the schematic and
        writing all resulting files into `outputDirectory`. Safe on any thread. */
    BatchResult renderBatch(const SchematicModel::Schematic& baseSchematic,
                            const juce::File& inputFile,
                            const juce::File& outputDirectory,
                            const Settings& baseSettings,
                            const std::vector<BatchEntry>& entries,
                            std::atomic<int>* activeIndex = nullptr,
                            std::atomic<float>* activeItemProgress = nullptr,
                            std::function<void(size_t index, const Result&)> onItemFinished = {},
                            std::function<bool()> shouldStop = {},
                            LiveOverview* liveOverview = nullptr);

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
