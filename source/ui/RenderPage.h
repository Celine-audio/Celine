#pragma once

#include "../PluginProcessor.h"
#include "../dsp/OfflineRenderer.h"
#include "Lean.h"
#include "Motion.h"

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace Celine
{
    //==========================================================================
    /** RENDER: full-page offline audio renderer in LEAN grammar (matching PLAY's full-window
        footprint).

        Everything lives on a single page with no sub-tabs:
        - Left rail: audio file source, output format / sample rate / oversampling / channel
          routing, signal options (tail, IN / OUT unit, cabinet IR), and an inline build-status
          warning card whenever the circuit has unbuilt changes or failed to build.
        - Right column: 4-cell KPI strip over an editable parameter matrix (supporting single
          values, comma lists, and stepped ranges such as "5-9-.5" across knobs, switches, and
          gains) directly above the live Input / Rendered Output waveform visualiser. */
    class RenderPage : public juce::Component,
                       public juce::FileDragAndDropTarget,
                       private juce::Timer
    {
       public:
        explicit RenderPage (PluginProcessor&);
        ~RenderPage() override;

        /** Cancels and joins any running background inspect, single-render, or batch worker. */
        void stop();

        /** The schematic was rebuilt or replaced: refresh cabinet availability and matrix
            columns. When `newSheet` is true (a different preset or blank sheet loaded), resets
            the parameter matrix to one row matching the new circuit's live controls. */
        void sheetChanged (bool newSheet = false);

        /** Synchronises the matrix columns and initial row with the live circuit when entering
            the RENDER page. */
        void refreshFromCircuit();

        /** Updates the inline build-status warning card at the bottom of the left rail. */
        void setBuildNotice (bool failed, bool pending, const juce::String& detail);

        /** Shared horizontal geometry keeping input and rendered output waveforms aligned across
            channel-layout changes (stereo/mono) and non-zero tail durations. */
        struct WaveformAlignment
        {
            float labelWidth = 0.0f;
            float inputWidthFraction = 1.0f;
            float outputWidthFraction = 1.0f;
        };

        static WaveformAlignment computeWaveformAlignment (bool inputStereo, bool outputStereo,
                                                           double inputDurationSeconds,
                                                           double outputDurationSeconds) noexcept;

        /** Loads an audio file asynchronously (also used by tests and drag-and-drop). */
        void loadAudioFile (const juce::File& file);

        /** Matrix editing API (used by UI buttons and tests). */
        void addLiveRow (const juce::String& customLabel = {});
        void duplicateRow (size_t rowIndex);
        void removeRow (size_t rowIndex);
        void resetTableToLive();

        /** Programmatically sets one cell's text: col -1 = label, 0..N-1 = live control index,
            N = input gain, N+1 = output gain (in the active LevelUnit). */
        void setCellText (size_t rowIndex, int columnIndex, const juce::String& text);

        /** Switches the IN/OUT calibration unit (dBFS or dBu) and converts existing table cells. */
        void setLevelUnit (OfflineRender::LevelUnit unit);

        /** Selects which expanded output item (0..N-1) is displayed in the waveform visualiser. */
        void selectOutput (int outputIndex, bool scrollIntoView = false);

        /** Jumps to and selects the next rendered output that exceeded 0 dBFS. */
        void selectNextClippedOutput();

        /** Selects the first rendered output belonging to `rowIndex` (and optional `runIndex`). */
        void selectPreview (int rowIndex, int runIndex = 0);

        /** Starts a single-file render directly without opening a dialog (also for tests). */
        void startSingleRenderToFile (const juce::File& outputFile);

        /** Starts a multi-run render directly into `directory` without opening a dialog. */
        void startBatchRenderToDirectory (const juce::File& directory);

        bool isRendering() const noexcept { return renderWorker != nullptr || batchWorker != nullptr; }
        bool isLoadingFile() const noexcept { return inspectWorker != nullptr; }
        int getTotalPlannedRuns() const noexcept { return totalPlannedRuns; }
        int getOutputsCount() const noexcept { return static_cast<int> (plannedEntries.size()); }
        int getSelectedOutputIndex() const noexcept { return processorRef.renderState.selectedOutputIndex; }
        int getClippedOutputsCount() const noexcept;
        int getOutputFileColumnWidth() const noexcept;
        int getResultColumnWidth() const noexcept;
        bool hasInvalidRows() const noexcept { return ! firstValidationError.isEmpty(); }

        const OfflineRender::Settings& getSettings() const noexcept { return processorRef.renderState.settings; }
        const juce::String& getStatusText() const noexcept { return status; }

        void paint (juce::Graphics&) override;
        void paintOverChildren (juce::Graphics&) override;
        void resized() override;
        void visibilityChanged() override;
        void lookAndFeelChanged() override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

        // FileDragAndDropTarget
        bool isInterestedInFileDrag (const juce::StringArray& files) override;
        void fileDragEnter (const juce::StringArray& files, int x, int y) override;
        void fileDragExit (const juce::StringArray&) override;
        void filesDropped (const juce::StringArray& files, int x, int y) override;

       private:
        struct InspectWorker;
        struct RenderWorker;
        struct BatchWorker;
        struct MatrixLayout;
        class SyncViewport;
        class MatrixHeader;
        class MatrixRow;
        class MatrixContent;
        class OutputsListContent;
        class SyntaxHelpContent;

        void timerCallback() override;
        void browseForInputFile();
        void triggerPrimaryRender();
        void browseAndRenderSingle (const OfflineRender::BatchEntry& entry);
        void browseAndRenderBatch();
        void cancelRender();

        void inspectFinished (std::shared_ptr<const OfflineRender::SourceInfo>, uint64_t generation);
        void singleRenderFinished (size_t rowIndex, std::shared_ptr<const OfflineRender::Result>, uint64_t generation);
        void batchItemFinished (size_t runIndex, std::shared_ptr<const OfflineRender::Result>, uint64_t generation);
        void batchFinished (std::shared_ptr<const OfflineRender::BatchResult>, uint64_t generation);

        OfflineRender::TableRow makeLiveRow (const juce::String& customLabel = {}) const;
        void ensureAtLeastOneRow();
        void recomputeExpansions();
        void clearMatrixFocus();
        void syncMatrixViewport (bool rebuild);
        void rebuildMatrix();
        void refreshMatrixColumnWidths();
        void commitMatrixMutation (bool selectCurrentRow);
        void syncOutputsList();
        void showSyntaxHelp();
        void syncControlsFromState();
        void refreshCabinetToggle();
        void refreshPreviewButtons();
        void refreshActionStates();
        void refreshStatus();
        void moveFocusFromCell (size_t rowIndex, int colIndex, bool backwards);
        void setActiveCellPreview (const juce::String& text, bool isError = false);
        void applyDeferredCircuitRefresh();

        double liveGainDb (bool isInput) const noexcept;
        std::vector<float> readFullLivePositions() const;
        float liveControlPosition (size_t controlIndex, const std::vector<float>& livePos) const;
        std::unique_ptr<SchematicModel::Schematic> snapshotSchematicForRender (uint32_t& builtCountOut) const;
        bool hasActiveCabinet (juce::String* filenameOut = nullptr) const;
        juce::String defaultOutputBaseName() const;
        juce::String channelRoutingSummary() const;
        juce::String outputSpecSummary() const;
        std::shared_ptr<const OfflineRender::Result> currentPreviewResult() const;
        juce::String currentPreviewLabel() const;

        static juce::String formatDuration (double seconds);
        static juce::String formatRate (double hz);
        static juce::String formatPeakDb (float db);
        static juce::String formatLinearPeakDb (float linear);

        void drawKpiBar (juce::Graphics&, juce::Rectangle<int> area) const;
        void drawBuildNoticeCard (juce::Graphics&, juce::Rectangle<int> area) const;
        void drawEmptyDropZone (juce::Graphics&, juce::Rectangle<int> area) const;
        void drawWaveformPane (juce::Graphics&,
                               juce::Rectangle<int> area,
                               const OfflineRender::WaveformOverview& overview,
                               juce::Colour colour,
                               bool isInput,
                               bool floatingPointFormat,
                               float sharedLabelWidth,
                               float widthFraction,
                               float revealProgress,
                               float sweepProgress) const;

        PluginProcessor& processorRef;

        // Top-bar primary RENDER / CANCEL button
        juce::TextButton renderButton { "RENDER" };

        // Left-rail source controls
        juce::TextButton loadButton { "LOAD AUDIO FILE" };
        juce::TextButton dropChooseButton { "CHOOSE AUDIO FILE" };

        // Matrix toolbar controls
        juce::TextButton addRowButton { "+ ROW" };
        juce::TextButton resetRowsButton { "RESET" };
        juce::TextButton batchRevealButton { "OPEN FOLDER" };
        juce::TextButton syntaxHelpButton { "?" };

        // Waveform output reveal + right-side outputs list panel
        juce::TextButton revealButton { "REVEAL" };
        juce::TextButton jumpClippedButton;
        juce::Viewport outputsViewport;
        std::unique_ptr<OutputsListContent> outputsList;

        // Matrix sticky header + scrollable table body
        std::unique_ptr<MatrixHeader> matrixHeader;
        std::unique_ptr<MatrixContent> matrixContent;
        std::unique_ptr<SyncViewport> matrixViewport;

        // Output & signal controls (left rail)
        juce::ComboBox formatBox;
        juce::ComboBox sampleRateBox;
        Ui::Segments oversamplingSegments;
        Ui::Segments channelSegments;
        Ui::NumberBox tailBox;
        Ui::Segments levelUnitSegments;
        Ui::Toggle cabinetToggle { "Include cabinet IR" };

        std::unique_ptr<juce::FileChooser> fileChooser;
        juce::Component::SafePointer<juce::CallOutBox> syntaxHelpCallout;

        // Cached control list & row expansions
        std::vector<SchematicModel::LiveControl> cachedControls;
        std::vector<OfflineRender::RowExpansion> rowExpansions;
        std::vector<OfflineRender::BatchEntry> plannedEntries;
        int totalPlannedRuns = 0;
        juce::String firstValidationError;
        juce::String activeCellHint;
        bool activeCellHintIsError = false;
        bool pendingCircuitRefresh = false;
        bool pendingSheetReset = false;

        // Build warning notice (bottom of left rail when pending or failed)
        bool buildFailed = false;
        bool buildPending = false;
        juce::String buildNoticeDetail;
        std::unique_ptr<juce::Drawable> noticeIcon;

        // Background workers
        std::unique_ptr<InspectWorker> inspectWorker;
        std::unique_ptr<RenderWorker> renderWorker;
        std::unique_ptr<BatchWorker> batchWorker;
        uint64_t inspectGeneration = 0;
        uint64_t renderGeneration = 0;
        uint64_t batchGeneration = 0;

        std::atomic<float> renderProgress { 0.0f };
        std::atomic<int> batchActiveIndex { -1 };
        std::atomic<float> batchItemProgress { 0.0f };
        std::vector<size_t> activeRunToRow;
        std::vector<juce::String> activeRunNames;
        OfflineRender::LiveOverview liveOverview;
        OfflineRender::WaveformOverview cachedLiveOverview;

        // Motion / animations
        Motion::Tween inputRevealTween { 1.0f };
        Motion::Tween outputRevealTween { 1.0f };
        Motion::Tween dropHoverTween { 0.0f };
        float displayProgress = 0.0f;
        float displayBatchItemProgress = 0.0f;
        bool draggingFiles = false;
        double renderStartMs = 0.0;

        // Status text
        enum class StatusTone { normal, warning, danger };
        juce::String status;
        StatusTone statusTone = StatusTone::normal;
        bool cabinetAvailable = false;
        juce::String cabinetFileName;

        // Layout geometry
        juce::Rectangle<int> topBar;
        juce::Rectangle<int> leftRail, kpiBar, matrixCard, waveformWell;
        juce::Rectangle<int> sourceHeader, fileMetaArea;
        juce::Rectangle<int> outputHeader, formatRow, rateRow, osLabelRow, osRow, channelLabelRow, channelRow, channelNoteRow;
        juce::Rectangle<int> signalHeader, tailRow, levelUnitLabelRow, levelUnitRow, cabinetRow, buildNoticeArea;
        juce::Rectangle<int> matrixToolbar, matrixHeaderArea, matrixBodyArea, matrixFooter;
        juce::Rectangle<int> inputHeader, inputPlotArea, outputHeaderBar, outputPlotArea;
        juce::Rectangle<int> outputsPanel, outputsHeader, outputsBodyArea;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RenderPage)
    };
} // namespace Celine
