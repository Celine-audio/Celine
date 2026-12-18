#pragma once

#include "../PluginProcessor.h"
#include "../dsp/Bench.h"
#include "../dsp/OperatingPoint.h"
#include "Lean.h"
#include "TabBar.h"
#include "RangeBar.h"
#include "SweepResponses.h"
#include "LevelUnit.h"
#include "OperatingPointInspector.h"
#include "WaveformView.h"

#include <array>
#include <atomic>
#include <memory>

namespace Celine
{
    //==========================================================================
    /** A plot of the bench's curves against frequency on a log axis: dB (or degrees for
        phase), a LEAN grid, and a crosshair reading cursor that follows the pointer. */
    class BenchPlot : public juce::Component
    {
       public:
        enum class Kind
        {
            magnitude,
            phase,
            harmonics
        };

        explicit BenchPlot (Kind k) : kind (k) {}

        void setResult (std::shared_ptr<const Bench::Result> r);

        /** Curves kept from earlier sweeps, drawn under the live one in their own colours
            and counted in the fitted range. Without a live result, the first sets the axis. */
        struct Overlay
        {
            std::shared_ptr<const Bench::Result> result;
            juce::Colour colour;
        };

        void setOverlays (std::vector<Overlay>);
        size_t getOverlayCount() const noexcept { return overlays.size(); }
        bool hasResult() const noexcept { return result != nullptr; }

        /** Whether the live result's curves are drawn and counted in the fitted range, as the
            latest run's row switches them. Hidden, it still sets the frequency axis, and the
            range when nothing else is drawn. */
        void setLiveShown (bool);
        bool isLiveShown() const noexcept { return liveShown; }

        /** The part of the frequency axis shown, as fractions of its log span: 0 the sweep's
            bottom, 1 its top. */
        void setFrequencyView (double lo, double hi);

        /** The part of the value axis shown (dB, or degrees for phase), as fractions of the
            range fitted to the result: 0 its bottom, 1 its top. */
        void setValueView (double lo, double hi);

        /** What is shown now, for tests and the reading cursor. */
        double getVisibleFromHz() const noexcept;
        double getVisibleToHz() const noexcept;
        double getVisibleLow() const noexcept { return low; }
        double getVisibleHigh() const noexcept { return high; }

        /** Where the plot's own area is, so the bars beside it can line up with it. */
        juce::Rectangle<float> getPlotArea() const { return plotArea(); }
        void setOrdersShown (unsigned mask) { shown = mask; repaint(); }
        double getCursor() const noexcept { return cursorHz; }

        std::function<void (double hz)> onCursorMoved;
        void setCursor (double hz);

        static juce::Colour colourFor (int order);

        void paint (juce::Graphics&) override;
        void mouseMove (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;

       private:
        juce::Rectangle<float> plotArea() const;
        float xFor (double hz) const;
        double hzAt (float x) const;
        float yFor (double value) const;
        void fitRange();
        void fitFullRange();
        void applyValueView();
        std::vector<double> frequencyTicks() const;

        /** The result the frequency axis is set by: the live one, else the first overlay. */
        const Bench::Result* axisResult() const noexcept;

        Kind kind;
        std::shared_ptr<const Bench::Result> result;
        bool liveShown = true;
        std::vector<Overlay> overlays;
        unsigned shown = 0xff;
        double cursorHz = 0.0;
        double low = -60.0, high = 40.0, step = 20.0;
        double fullLow = -60.0, fullHigh = 40.0;
        double frequencyLo = 0.0, frequencyHi = 1.0, valueLo = 0.0, valueHi = 1.0;
    };

    //==========================================================================
    /** Scrollable LEAN tabular grid for either active/polarised devices or solved circuit
        nodes & supply rails on the Operating Point bench. */
    class OperatingPointTable : public juce::Component
    {
       public:
        enum class Mode
        {
            devices,
            nodes
        };

        explicit OperatingPointTable (Mode m = Mode::devices);

        void setResult (std::shared_ptr<const Bench::OperatingPointResult> r);
        void setWarningsOnly (bool only);

        /** What to point out on the sheet now: the row under the pointer, else the row
            clicked, else nothing. A device's row is its part; a net's, every part on it and its
            wires. */
        std::function<void (const Bench::OnSheet&)> onPoint;

        /** A row was clicked: show it on the sheet. It stays pointed out until another row is
            clicked, or it is clicked again. */
        std::function<void (const Bench::OnSheet&)> onChoose;

        /** Forgets the clicked row, as when one in the other table is clicked. */
        void clearChoice();

        /** Makes a row the clicked one, as a pick on the sheet does, and scrolls it into view,
            without reporting it: the caller already knows. -1 forgets it. */
        void chooseRow (int row);
        int getChosenRow() const noexcept { return content.chosen; }

        /** The row a device's part is on (devices), -1 where the filter hides it or it has
            none. A net's row is its index in the result's nodes. */
        int rowOfElement (int elementId) const;

        void paint (juce::Graphics&) override;
        void resized() override;

       private:
        struct Content : public juce::Component
        {
            void paint (juce::Graphics&) override;
            void mouseMove (const juce::MouseEvent&) override;
            void mouseExit (const juce::MouseEvent&) override;
            void mouseDown (const juce::MouseEvent&) override;

            /** What a row is about; empty past the last row. */
            Bench::OnSheet onSheetAt (int row) const;
            int rowAt (int y) const;
            void setHovered (int row);
            void report();

            std::shared_ptr<const Bench::OperatingPointResult> result;
            Mode mode = Mode::devices;
            bool warningsOnly = false;
            int hovered = -1, chosen = -1;
            std::function<void (const Bench::OnSheet&)> onPoint, onChoose;
        };

        void updateContentSize();

        Mode mode;
        bool warningsOnly = false;
        juce::Viewport viewport;
        Content content;
        std::shared_ptr<const Bench::OperatingPointResult> result;
    };

    //==========================================================================
    /** BENCH: the measurement page, built in LEAN grammar:

        - SWEEP: linear magnitude & unwrapped phase response via synchronised swept-sine,
          with zoom bars and saved comparison responses;
        - HAMMERSTEIN: harmonic responses H1..Hn & THD% at cursor;
        - WAVEFORM: band-limited sine, triangle, saw or square played through the circuit;
        - OPERATING POINT: DC bias bench with a 6-KPI summary strip, Devices & Nodes tables,
          and a live part/net inspector synced with the schematic pane. */
    class TestPage : public juce::Component,
                     private juce::Timer
    {
       public:
        explicit TestPage (PluginProcessor&);
        ~TestPage() override;

        void paint (juce::Graphics&) override;
        void paintOverChildren (juce::Graphics&) override;
        void resized() override;

        void stop();
        void sheetChanged();

        /** The last Rebuild failed with `error`, so what BENCH measures is the circuit built
            before it, not the drawing: said in the status line, on every tab, until a build
            goes live. Empty clears it. */
        void setBuildProblem (const juce::String& error);

        /** What the status line beside the tabs says. */
        const juce::String& getStatusText() const noexcept { return status; }

        void visibilityChanged() override;

        /** What the operating point's row under the pointer (or the one clicked) is about,
            empty when there is none: the editor points it out on the sheet. */
        std::function<void (const Bench::OnSheet&)> onHighlight;

        /** An operating point row was clicked: the editor brings it into view on the sheet. */
        std::function<void (const Bench::OnSheet&)> onShow;

        /** On the operating point's tab, a click on the sheet picks what is under it: a part
            (its device row chosen, where it has one) or a wire's net (its row chosen), shown on
            the sheet and in the inspector; anything else, nothing. Elsewhere it does nothing. */
        void pickOnSheet (int elementId, int wireId);

        /** Whether a click on the sheet picks: on the operating point's tab. */
        bool isPicking() const noexcept { return tab == Tab::operatingPoint; }

        /** What the operating point's inspector shows: a part, a net (an index into the
            result's nodes), or neither; always neither off the operating point's tab. */
        struct Inspected
        {
            std::shared_ptr<const Bench::OperatingPointResult> result;
            int elementId = -1;
            int node = -1;

            bool empty() const noexcept { return elementId <= 0 && node < 0; }
        };

        Inspected getInspected() const;

        /** What getInspected() answers changed: picked, unpicked, analysed again, or the tab
            changed. */
        std::function<void()> onInspectedChanged;

        /** What the bench's levels read in, from its dropdown: dBu, dB of full scale or a
            sine's peak volts (`LevelUnit`). One choice for every tab, kept on the processor. */
        void setLevelUnit (LevelUnit::Unit);
        LevelUnit::Unit getLevelUnit() const noexcept;

        /** Live mode, the LIVE switch on WAVEFORM and OPERATING POINT: on, each works itself
            out again on first sight, when the sheet changes, when it is rebuilt, when one of
            its settings changes and when a knob moves; off, only RUN or ANALYSE does. Every
            measurement is of the circuit as last built, what is heard: an edit on DESIGN
            reaches BENCH with Rebuild. One choice for both tabs, kept on the processor
            (`benchLive`). */
        void setLive (bool);
        bool isLive() const noexcept;

       private:
        enum class Tab
        {
            sweep = 0,
            hammerstein = 1,
            waveform = 2,
            operatingPoint = 3
        };

        void timerCallback() override;
        void run();
        void refreshLevelUnit();
        juce::String describeRun (const Bench::Result&) const;
        void refreshStatus();
        /** A manual ANALYSE, Live mode switched on, a new sheet or a rebuild: the new analysis
            replaces what is shown. Only the knob watch keeps a result whose bias is the same. */
        enum class Analysis
        {
            replace,
            keepIfSameBias
        };

        void runOperatingPoint (Analysis);

        /** In Live mode, works the shown tab out again if it has nothing, or was worked out
            on an earlier build or other knobs. */
        void refreshLiveTab();

        /** The build the operating point shown was analysed on (`getBuildCount`). */
        uint32_t analysedBuild = 0;
        bool analysedOnEarlierBuild() const noexcept;

        /** Analyses again in Live mode while the operating point is shown, when a knob has
            moved since the last analysis, or the circuit was rebuilt. A knob that moves no DC
            level (a volume after a coupling capacitor) leaves the result as it was, so the
            tables do not flicker. */
        struct OperatingPointWatch : juce::Timer
        {
            explicit OperatingPointWatch (TestPage& p) : page (p) {}
            void timerCallback() override;
            TestPage& page;
        };

        OperatingPointWatch operatingPointWatch { *this };

        /** The knobs the last analysis was made with. */
        std::vector<float> analysedPositions;
        void finished (std::shared_ptr<const Bench::Result> r, Tab tab, uint64_t generation);
        void showTab (Tab);
        void refreshReadouts();

        PluginProcessor& processorRef;
        Tab tab = Tab::sweep;

        // Top sub-bar.
        TabBar tabBar;
        juce::TextButton runButton { "RUN" };
        Ui::Toggle liveToggle { "Live mode" };

        // Left rail: Sweep & Hammerstein settings (exact LEAN NumberBoxes).
        Bench::Settings currentSettings { -10.0, 20.0, 20000.0, 2.0, 5 };
        Ui::NumberBox levelBox, fromBox, toBox, lengthBox, ordersBox;
        Ui::Chooser unitChooser { "Level unit" };
        std::array<std::unique_ptr<Ui::Toggle>, 8> orderToggles;

        // Operating Point inline filter tabs (ALL | WARNINGS).
        TabBar opFilterBar;

        // Main views.
        // The zoom: one frequency bar under the plots, shared by them all, and a scale bar
        // beside each.
        RangeBar frequencyBar { false }, magnitudeBar { true }, phaseBar { true }, harmonicsBar { true };

        // WAVEFORM: a signal through the sheet, its input and output drawn together.
        WaveformView waveformView { processorRef };

        // SWEEP's kept responses, a section of the rail under its settings.
        ResponsesPanel responsesPanel { processorRef.savedResponses };
        void refreshResponses();

        /** Takes the sweep last run off the plots, as CLEAR does; the kept responses stay. */
        void clearSweep();

        BenchPlot magnitude { BenchPlot::Kind::magnitude };
        BenchPlot phase { BenchPlot::Kind::phase };
        BenchPlot harmonics { BenchPlot::Kind::harmonics };
        OperatingPointTable opDevicesTable { OperatingPointTable::Mode::devices };
        OperatingPointTable opNodesTable { OperatingPointTable::Mode::nodes };

        /** What is picked, read at DC: the column at the right of the tables. */
        OperatingPointInspector opInspector;

        std::array<std::shared_ptr<const Bench::Result>, 2> results;
        std::shared_ptr<const Bench::OperatingPointResult> opResult;

        /** The operating point row last clicked, in either table; empty for none. */
        Bench::OnSheet chosenOnSheet;

        /** What is inspected: a part's id, or a net by the engine's name (kept by name, so a
            new analysis keeps it). */
        int inspectedElement = -1;
        juce::String inspectedNet;

        /** Chooses the rows, and what is pointed out on the sheet, for what is inspected, and
            tells the editor. */
        void applyInspected();

        /** Fills the inspector with what is inspected, and tells the editor. */
        void inspectedChanged();
        unsigned ordersShown = 0xff;

        struct Runner;
        std::unique_ptr<Runner> runner;
        uint64_t runGeneration = 0;
        std::atomic<float> progress { 0.0f };

        juce::String status;
        bool statusIsError = false;

        juce::String buildProblem;
        uint32_t buildProblemOnBuild = 0;

        // Cached layout rects.
        juce::Rectangle<int> topBar, statusArea, leftRail, mainWell;
        juce::Rectangle<int> settingsHeader, readoutHeader, readoutArea, harmonicsHeader, harmonicsGrid;
        juce::Rectangle<int> magHeader, phaseHeader, harmHeader;
        juce::Rectangle<int> opKpiBar, opDevicesPane, opDevicesHeader, opNodesPane, opNodesHeader, opInspectorArea;
        std::array<juce::Rectangle<int>, 5> settingRows;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TestPage)
    };
} // namespace Celine
