#pragma once

#include "../PluginProcessor.h"
#include "../dsp/OfflineRenderer.h"
#include "Lean.h"
#include "Motion.h"

#include <atomic>
#include <memory>

namespace Celine
{
    //==========================================================================
    /** RENDER: offline audio file renderer in LEAN grammar, matching BENCH's visual
        language and slide-in behaviour beside the schematic pane.

        Loads any supported audio file (via button or drag-and-drop), shows its waveform
        with channel-selection awareness, lets the user configure output format, sample
        rate, oversampling, channel layout (L, R, L+R sum, or Stereo), tail length, gain
        staging, and cabinet IR, and renders asynchronously with live progress and waveform
        reveal animations. */
    class RenderPage : public juce::Component,
                       public juce::FileDragAndDropTarget,
                       private juce::Timer
    {
       public:
        explicit RenderPage (PluginProcessor&);
        ~RenderPage() override;

        /** Cancels and joins any running background inspect or render worker. */
        void stop();

        /** The schematic was rebuilt or replaced: refresh cabinet availability and staleness. */
        void sheetChanged();

        /** Triggers the subtle entrance settle animation when the RENDER tab is opened. */
        void triggerLaunchAnimation();

        /** Loads an audio file asynchronously (also used by tests and drag-and-drop). */
        void loadAudioFile (const juce::File& file);

        /** Starts rendering to `outputFile` directly without opening a dialog (also for tests). */
        void startRenderToFile (const juce::File& outputFile);

        bool isRendering() const noexcept { return renderWorker != nullptr; }
        bool isLoadingFile() const noexcept { return inspectWorker != nullptr; }

        const OfflineRender::Settings& getSettings() const noexcept { return processorRef.renderState.settings; }

        /** What the top-bar status line currently reads. */
        const juce::String& getStatusText() const noexcept { return status; }

        void paint (juce::Graphics&) override;
        void paintOverChildren (juce::Graphics&) override;
        void resized() override;
        void visibilityChanged() override;
        void lookAndFeelChanged() override;

        // FileDragAndDropTarget
        bool isInterestedInFileDrag (const juce::StringArray& files) override;
        void fileDragEnter (const juce::StringArray& files, int x, int y) override;
        void fileDragExit (const juce::StringArray& files) override;
        void filesDropped (const juce::StringArray& files, int x, int y) override;

       private:
        struct InspectWorker;
        struct RenderWorker;

        void timerCallback() override;
        void browseForInputFile();
        void browseAndRender();
        void cancelRender();
        void inspectFinished (std::shared_ptr<const OfflineRender::SourceInfo>, uint64_t generation);
        void renderFinished (std::shared_ptr<const OfflineRender::Result>, uint64_t generation);

        void syncControlsFromState();
        void refreshCabinetToggle();
        void refreshStatus();
        void refreshActionStates();

        bool hasActiveCabinet (juce::String* filenameOut = nullptr) const;
        juce::String channelRoutingSummary() const;
        juce::String outputSpecSummary() const;

        void drawKpiBar (juce::Graphics&, juce::Rectangle<int> area) const;
        void drawEmptyDropZone (juce::Graphics&, juce::Rectangle<int> area) const;
        void drawWaveformPane (juce::Graphics&,
                               juce::Rectangle<int> area,
                               const OfflineRender::WaveformOverview& overview,
                               juce::Colour colour,
                               bool isInput,
                               float revealProgress,
                               float sweepProgress) const;

        PluginProcessor& processorRef;

        // Top-bar actions
        juce::TextButton renderButton { "RENDER" };
        juce::TextButton revealButton { "REVEAL" };

        // Source controls
        juce::TextButton loadButton { "LOAD AUDIO FILE" };
        juce::TextButton dropChooseButton { "CHOOSE AUDIO FILE" };

        // Output & signal controls
        juce::ComboBox formatBox;
        juce::ComboBox sampleRateBox;
        Ui::Segments oversamplingSegments;
        Ui::Segments channelSegments;
        Ui::NumberBox tailBox;
        Ui::Toggle gainsToggle { "Apply plugin gains" };
        Ui::Toggle cabinetToggle { "Include cabinet IR" };

        std::unique_ptr<juce::FileChooser> fileChooser;

        // Background workers
        std::unique_ptr<InspectWorker> inspectWorker;
        std::unique_ptr<RenderWorker> renderWorker;
        uint64_t inspectGeneration = 0;
        uint64_t renderGeneration = 0;

        std::atomic<float> renderProgress { 0.0f };
        OfflineRender::LiveOverview liveOverview;
        OfflineRender::WaveformOverview cachedLiveOverview;

        // Motion / animations
        Motion::Tween launchTween { 1.0f };
        Motion::Tween inputRevealTween { 1.0f };
        Motion::Tween outputRevealTween { 1.0f };
        Motion::Tween dropHoverTween { 0.0f };
        float displayProgress = 0.0f;
        bool draggingFiles = false;
        double renderStartMs = 0.0;

        // Status text
        enum class StatusTone { normal, warning, danger };
        juce::String status;
        StatusTone statusTone = StatusTone::normal;
        bool cabinetAvailable = false;
        juce::String cabinetFileName;

        // Layout geometry
        juce::Rectangle<int> topBar, titleArea, statusArea;
        juce::Rectangle<int> leftRail, kpiBar, mainWell;
        juce::Rectangle<int> sourceHeader, fileMetaArea;
        juce::Rectangle<int> outputHeader, formatRow, rateRow, osLabelRow, osRow, channelLabelRow, channelRow, channelNoteRow;
        juce::Rectangle<int> signalHeader, tailRow, gainsRow, gainsNoteRow, cabinetRow;
        juce::Rectangle<int> inputHeader, inputPlotArea, outputHeaderBar, outputPlotArea;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RenderPage)
    };
} // namespace Celine
