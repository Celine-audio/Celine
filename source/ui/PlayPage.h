#pragma once

#include "../PluginProcessor.h"
#include "ControlStrip.h"
#include "LeanControls.h"

#include <functional>
#include <memory>
#include <vector>

namespace Celine
{
    //==========================================================================
    /** PLAY: the sheet as an amp to play, the way an amp plugin is played. An amp head in the
        middle wears the circuit's own controls, the knobs the strip has, larger; INPUT and
        OUTPUT stand beside it as faders, CHANNELS under INPUT; under the head, the cabinet:
        the impulse response the sheet's Output terminal names, switched on and off, stepped
        through its folder, and its response drawn.

        Everything here is the plugin's own state, the same parameters and the same Output
        terminal the DESIGN page edits; nothing is kept twice. */
    class PlayPage : public juce::Component
    {
       public:
        explicit PlayPage(PluginProcessor&);
        ~PlayPage() override;

        /** The circuit's controls changed (a rebuild, a preset): rebuild the knobs. */
        void refreshControls(bool forceAdoptFromSchematic = false);

        /** Re-reads the cabinet from the sheet and redraws its response. */
        void refreshCabinet(const juce::String& errorMessage = {});

        /** Syncs the oversampling selector and amp footer to the processor's current factor. */
        void syncOversampling();

        /** Updates the knobs' switches and standby lamp from their parameters; from the editor's timer. */
        void syncToggles();

        /** Pushes a part's position to its knob, as the band's strip does. */
        void pushPositionFor(int elementId) { strip.pushPositionFor(elementId); }

        /** The name on the head's plate, and what it is. */
        void setSheetName(const juce::String& name, const juce::String& kind);

        /** Updates the build-status warning banner shown above the amp head when the circuit
            was modified since the last build or the last build failed. */
        void setBuildNotice(bool failed, bool pending, const juce::String& detail);

        bool hasBuildNotice() const noexcept { return buildFailed || buildPending; }
        bool isBuildNoticeFailed() const noexcept { return buildFailed; }
        juce::Rectangle<int> getBuildNoticeBounds() const noexcept { return buildNoticeArea; }

        /** Footer wording for the active oversampling factor on PLAY. */
        static juce::String oversamplingFooterText(int factor);

        /** Updates INPUT and OUTPUT readouts for dB gain or dBu calibration. */
        void applyLevelReadouts(bool inDbu);

        /** A knob moved: the parts it works, and where to. */
        std::function<void(const std::vector<int>& elementIds, float position)> onControlMoved;

        /** The Output terminal's cabinet changed here (switched, or another file). */
        std::function<void()> onCabinetChanged;

        /** The user picked a new oversampling factor from PLAY's selector. */
        std::function<void(int factor)> onOversamplingChanged;

        /** Computed cabinet frequency response (20 Hz to 20 kHz, peak-normalised to 0 dB). */
        struct CabinetAnalysis
        {
            std::vector<float> frequencies;
            std::vector<float> levelsDb; // relative to peak (max == 0 dB)
            float peakHz = 0.0f;
            double sampleRate = 0.0;
            double durationMs = 0.0;
            bool silent = false;
        };

        /** Analyses a mono impulse response buffer for the PLAY cabinet display. */
        static CabinetAnalysis analyseImpulseResponse(const float* samples, int numSamples, double sampleRate);

        void paint(juce::Graphics&) override;
        void resized() override;
        void visibilityChanged() override;
        void lookAndFeelChanged() override;

       private:
        /** STANDBY: a field reading PLAY, lit, while the amp plays, STANDBY while bypassed. */
        struct StandbySwitch : juce::Button
        {
            StandbySwitch() : juce::Button("Standby") { setClickingTogglesState(true); }
            void paintButton(juce::Graphics&, bool highlighted, bool down) override;
        };

        /** The cabinet's response: the impulse response's magnitude on a log axis with hover readout. */
        struct ResponsePlot : juce::Component
        {
            CabinetAnalysis analysis;
            bool hasFile = false;
            bool bypassed = false;
            juce::String errorMessage;
            int hoveredIndex = -1;

            juce::Rectangle<float> plotArea() const noexcept;
            void paint(juce::Graphics&) override;
            void mouseMove(const juce::MouseEvent&) override;
            void mouseExit(const juce::MouseEvent&) override;
        };

        void analyseCabinetPlotIfNeeded();
        void refreshNoticeIcon();
        void drawBuildNoticeCard(juce::Graphics& g, juce::Rectangle<int> area) const;
        SchematicModel::Element* outputTerminal() const;
        void stepCabinet(int direction);
        void chooseCabinet();
        juce::File cabinetFile() const;

        PluginProcessor& processorRef;

        ControlStrip strip;

        std::unique_ptr<LeanFader> inputFader, outputFader;
        std::unique_ptr<LeanLevelField> inputReadout, outputReadout;
        juce::ComboBox channelsBox, oversamplingBox;
        HeadingLabel inputHeading { {}, "INPUT" }, outputHeading { {}, "OUTPUT" }, channelsHeading { {}, "CHANNELS" },
            oversamplingHeading { {}, "OVERSAMPLING" }, standbyHeading { {}, "STANDBY" }, powerHeading { {}, "POWER" };

        StandbySwitch standby;
        bool lastStandbyState = false;
        juce::ToggleButton cabinetOn;
        juce::TextButton previousIr { juce::String::fromUTF8("\xe2\x80\xb9") }, nextIr { juce::String::fromUTF8("\xe2\x80\xba") },
            irName, loadIr { "LOAD" };
        ResponsePlot response;

        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> channelsAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> standbyAttachment;

        std::unique_ptr<juce::FileChooser> chooser;

        juce::String sheetName, sheetKind;
        bool buildFailed = false;
        bool buildPending = false;
        juce::String buildNoticeDetail;
        std::unique_ptr<juce::Drawable> noticeIcon;

        juce::File analysedCabinetFile;
        juce::Time analysedCabinetStamp;
        juce::int64 analysedCabinetSize = -1;
        uint64_t analysedCabinetRevision = 0;
        bool cabinetPlotDirty = true;

        // Layout, worked out in resized() and drawn in paint().
        juce::Rectangle<int> buildNoticeArea, inputColumn, channelsColumn, outputColumn, oversamplingColumn, head, grille, plate, panel, jack, foot,
            cabinet, cabinetHeader, lamp;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PlayPage)
    };
} // namespace Celine
