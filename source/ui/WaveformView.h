#pragma once

#include "../PluginProcessor.h"
#include "../dsp/Waveform.h"
#include "Lean.h"
#include "RangeBar.h"

#include <array>
#include <memory>
#include <optional>

namespace Celine
{
    //==========================================================================
    /** A few cycles of what went into the circuit and what came out, against time, in
        volts on one axis so their sizes compare: the input in the ink, the output in the
        accent, either taken off the screen by its switch. */
    class WaveformPlot : public juce::Component
    {
       public:
        void setResult (std::shared_ptr<const Bench::WaveformResult>);
        void setShown (bool input, bool output);

        /** The part of the time axis shown, as fractions of the cycles read. */
        void setTimeView (double lo, double hi);

        /** The part of the volts axis shown, as fractions of the range fitted to the traces
            shown: 0 its bottom, 1 its top. */
        void setValueView (double lo, double hi);

        double getVisibleLow() const noexcept { return low; }
        double getVisibleHigh() const noexcept { return high; }
        bool isInputShown() const noexcept { return showInput; }
        bool isOutputShown() const noexcept { return showOutput; }

        juce::Rectangle<float> getPlotArea() const;

        /** The reading cursor: the sample nearest `seconds` into the cycles shown, pointed
            at by the mouse or set here; a negative time takes it away. */
        void setCursor (double seconds);

        struct Reading
        {
            double seconds = 0.0, input = 0.0, output = 0.0;
        };

        /** What the cursor reads, snapped to a sample, or nothing with no cursor or no result. */
        std::optional<Reading> getReading() const;

        std::function<void()> onCursorMoved;

        void paint (juce::Graphics&) override;
        void mouseMove (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;

       private:
        void fit();
        double secondsAt (float x) const;
        void drawCursor (juce::Graphics&, juce::Rectangle<float> area) const;
        float xFor (double seconds) const;
        float yFor (double volts) const;

        std::shared_ptr<const Bench::WaveformResult> result;
        bool showInput = true, showOutput = true;
        double cursorSeconds = -1.0;
        double timeLo = 0.0, timeHi = 1.0, valueLo = 0.0, valueHi = 1.0;
        double fullLow = -1.0, fullHigh = 1.0, low = -1.0, high = 1.0, step = 0.5;
    };

    /** Whether `c` and everything it sits in are visible: what BENCH's Live mode asks before
        it works anything out. Not isShowing(), which also needs a window on the desktop, and so
        is never true in a test. */
    inline bool isShownOnPage (const juce::Component& c) noexcept
    {
        for (const auto* p = &c; p != nullptr; p = p->getParentComponent())
            if (! p->isVisible())
                return false;

        return true;
    }

    //==========================================================================
    /** BENCH's WAVEFORM tab: a sine, square, triangle or saw at a chosen frequency and level,
        played through the sheet (Bench::playWaveform, offline, on a thread of its own), and
        the input and output drawn together. In Live mode (`PluginProcessor::benchLive`) it
        plays again by itself a moment after a setting changes or as a knob moves, so turning
        the frequency up shows what the circuit does there; RUN plays it again by hand, and is
        the only thing that does with Live mode off. Built in the sweep's grammar: a
        settings rail on the left, the plot in a well beside it, a time bar under it and a
        scale bar at its right. */
    class WaveformView : public juce::Component,
                         private juce::Timer
    {
       public:
        explicit WaveformView (PluginProcessor&);
        ~WaveformView() override;

        /** Plays the signal through the circuit as last built: what is heard, not the
            drawing being edited (`PluginProcessor::copyBuiltSchematic`). */
        void run();

        /** What is shown was played on an earlier build: Rebuild was pressed since (or the
            host restored a sheet, or the oversampling changed), and it is of another circuit
            until it plays again. */
        bool isStale() const noexcept;
        void stop();
        void clear();
        bool isRunning() const noexcept { return runner != nullptr; }
        bool hasResult() const noexcept { return result != nullptr; }
        std::shared_ptr<const Bench::WaveformResult> getResult() const noexcept { return result; }

        /** The level's unit changed (the processor's benchLevelUnit). */
        void refreshLevelUnit();

        /** What to say in the bench's status line, and whether it is a warning. */
        juce::String getStatus() const;
        bool isStatusError() const noexcept;
        std::function<void()> onStatusChanged;

        /** Where the level's unit switch goes, on the settings heading's right. */
        juce::Rectangle<int> getUnitArea() const noexcept { return unitArea; }

        void setShape (Bench::Shape);
        Bench::Shape getShape() const noexcept { return settings.shape; }
        const Bench::WaveformSettings& getSettings() const noexcept { return settings; }

        void paint (juce::Graphics&) override;
        void resized() override;
        void visibilityChanged() override;
        void syncKnobWatch();

       private:
        void timerCallback() override;
        void settingsChanged();

        /** Watches the knobs while the tab is on screen and Live mode is on: when they have
            moved since the last play, it plays again, as soon as the one under way ends, so
            turning a knob shows what it does while it turns. The host's automation moves
            them too. */
        struct KnobWatch : juce::Timer
        {
            explicit KnobWatch (WaveformView& v) : view (v) {}
            void timerCallback() override;
            WaveformView& view;
        };

        std::vector<float> playedPositions;
        uint32_t playedBuild = 0;
        void finished (std::shared_ptr<const Bench::WaveformResult>, uint64_t generation);

        struct Runner;

        PluginProcessor& processorRef;
        Bench::WaveformSettings settings;

        std::array<std::unique_ptr<Ui::Toggle>, 4> shapeToggles;
        Ui::NumberBox levelBox, frequencyBox, cyclesBox;
        Ui::Toggle inputToggle { "Show the input" }, outputToggle { "Show the output" };

        WaveformPlot plot;
        RangeBar timeBar { false }, scaleBar { true };

        std::shared_ptr<const Bench::WaveformResult> result;
        std::unique_ptr<Runner> runner;
        uint64_t runGeneration = 0;
        bool runAgain = false;

        juce::Rectangle<int> rail, well, settingsHeader, unitArea, showHeader, readoutHeader, readoutArea,
            cursorReadoutHeader, cursorReadoutArea, plotHeader;
        std::array<juce::Rectangle<int>, 3> settingRows;
        juce::Rectangle<int> shapeRow;

        /** Declared last so the timer stops before any child or state is destroyed. */
        KnobWatch knobWatch { *this };

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WaveformView)
    };
} // namespace Celine
