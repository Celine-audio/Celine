#pragma once

#include "../PluginProcessor.h"
#include "../dsp/Bench.h"
#include "../dsp/OperatingPoint.h"
#include "Lean.h"
#include "TabBar.h"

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

        Kind kind;
        std::shared_ptr<const Bench::Result> result;
        unsigned shown = 0xff;
        double cursorHz = 0.0;
        double low = -60.0, high = 40.0, step = 20.0;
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

        void paint (juce::Graphics&) override;
        void resized() override;

       private:
        struct Content : public juce::Component
        {
            void paint (juce::Graphics&) override;
            std::shared_ptr<const Bench::OperatingPointResult> result;
            Mode mode = Mode::devices;
            bool warningsOnly = false;
        };

        void updateContentSize();

        Mode mode;
        bool warningsOnly = false;
        juce::Viewport viewport;
        Content content;
        std::shared_ptr<const Bench::OperatingPointResult> result;
    };

    //==========================================================================
    /** TEST: the bench. Built in strict LEAN grammar:

        - SWEEP: linear magnitude & phase response via synchronised swept-sine;
        - HAMMERSTEIN: harmonic responses H1..Hn & THD% at cursor;
        - OPERATING POINT: full-width DC bias bench with a 6-KPI summary strip and two
          aligned side-by-side tables (Active Devices & Electrolytics + Rails & Nodes). */
    class TestPage : public juce::Component,
                     private juce::Timer
    {
       public:
        explicit TestPage (PluginProcessor&);
        ~TestPage() override;

        void paint (juce::Graphics&) override;
        void resized() override;

        void stop();
        void sheetChanged();

       private:
        enum class Tab
        {
            sweep = 0,
            hammerstein = 1,
            operatingPoint = 2
        };

        void timerCallback() override;
        void run();
        void runOperatingPoint();
        void finished (std::shared_ptr<const Bench::Result> r, Tab tab);
        void showTab (Tab);
        void refreshReadouts();

        PluginProcessor& processorRef;
        Tab tab = Tab::sweep;

        // Top sub-bar.
        TabBar tabBar;
        juce::TextButton runButton { "RUN" };

        // Left rail: Sweep & Hammerstein settings (exact LEAN NumberBoxes).
        Bench::Settings currentSettings { -10.0, 20.0, 20000.0, 2.0, 5 };
        Ui::NumberBox levelBox, fromBox, toBox, lengthBox, ordersBox;
        std::array<std::unique_ptr<Ui::Toggle>, 8> orderToggles;

        // Operating Point inline filter tabs (ALL | WARNINGS).
        TabBar opFilterBar;

        // Main views.
        BenchPlot magnitude { BenchPlot::Kind::magnitude };
        BenchPlot phase { BenchPlot::Kind::phase };
        BenchPlot harmonics { BenchPlot::Kind::harmonics };
        OperatingPointTable opDevicesTable { OperatingPointTable::Mode::devices };
        OperatingPointTable opNodesTable { OperatingPointTable::Mode::nodes };

        std::array<std::shared_ptr<const Bench::Result>, 2> results;
        std::shared_ptr<const Bench::OperatingPointResult> opResult;
        unsigned ordersShown = 0xff;

        struct Runner;
        std::unique_ptr<Runner> runner;
        std::atomic<float> progress { 0.0f };

        juce::String status;
        bool statusIsError = false;

        // Cached layout rects.
        juce::Rectangle<int> topBar, statusArea, leftRail, mainWell;
        juce::Rectangle<int> settingsHeader, readoutHeader, readoutArea, harmonicsHeader, harmonicsGrid;
        juce::Rectangle<int> magHeader, phaseHeader, harmHeader;
        juce::Rectangle<int> opKpiBar, opDevicesPane, opDevicesHeader, opNodesPane, opNodesHeader;
        std::array<juce::Rectangle<int>, 5> settingRows;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TestPage)
    };
} // namespace Celine
