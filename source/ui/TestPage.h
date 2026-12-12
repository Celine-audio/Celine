#pragma once

#include "../PluginProcessor.h"
#include "../dsp/Bench.h"
#include "ControlStrip.h"

#include <array>
#include <atomic>
#include <memory>

namespace Celine
{
    //==========================================================================
    /** A plot of the bench's curves against frequency on a log axis: dB (or degrees for
        phase), a grid, and a reading cursor that follows the pointer. */
    class BenchPlot : public juce::Component
    {
       public:
        enum class Kind
        {
            magnitude,
            phase,
            harmonics
        };

        explicit BenchPlot(Kind k) : kind(k) {}

        /** The curves to draw; null for none yet. */
        void setResult(std::shared_ptr<const Bench::Result> r);

        /** Orders shown (harmonics only); bit n-1 for order n. */
        void setOrdersShown(unsigned mask) { shown = mask; repaint(); }

        /** The frequency under the pointer, or 0. */
        double getCursor() const noexcept { return cursorHz; }

        /** The pointer moved over another frequency, or left. Sent to every plot of the tab, so
            they read together. */
        std::function<void(double hz)> onCursorMoved;
        void setCursor(double hz);

        /** One colour per order: the accent for the fundamental, then white, then the trace
            hues. */
        static juce::Colour colourFor(int order);

        void paint(juce::Graphics&) override;
        void mouseMove(const juce::MouseEvent&) override;
        void mouseExit(const juce::MouseEvent&) override;

       private:
        juce::Rectangle<float> plotArea() const;
        float xFor(double hz) const;
        double hzAt(float x) const;
        float yFor(double value) const;

        /** The vertical range, rounded out to the grid. */
        void fitRange();

        Kind kind;
        std::shared_ptr<const Bench::Result> result;
        unsigned shown = 0xff;
        double cursorHz = 0.0;
        double low = -60.0, high = 40.0, step = 20.0;
    };

    //==========================================================================
    /** TEST: the bench. One tab per analysis, each going as deep as that analysis goes:

        - SWEEP, the linear response from input to output, magnitude and phase;
        - HAMMERSTEIN, the harmonic responses, one per order, against the fundamental.

        Both run an exponential sine sweep through a separate build of the sheet with the
        knobs where they are (see Bench.h); the plugin's own audio is untouched. RUN measures
        the tab in front, on a thread of its own. */
    class TestPage : public juce::Component,
                     private juce::Timer
    {
       public:
        explicit TestPage(PluginProcessor&);
        ~TestPage() override;

        void paint(juce::Graphics&) override;
        void resized() override;
        void mouseDown(const juce::MouseEvent&) override;
        void mouseMove(const juce::MouseEvent&) override;

        /** Stops a measurement under way (the window is going, or the sheet changed). */
        void stop();

        /** The sheet was replaced: what was measured is not what is drawn any more. */
        void sheetChanged();

       private:
        enum class Tab
        {
            sweep,
            hammerstein
        };

        struct Field
        {
            HeadingLabel heading;
            juce::Slider value;
        };

        void timerCallback() override;
        void run();
        void finished(std::shared_ptr<const Bench::Result> r, Tab tab);
        void showTab(Tab);
        void refreshReadouts();

        juce::Rectangle<float> tabBounds(int i) const;
        juce::Rectangle<int> chipsArea() const;
        juce::Rectangle<float> chipBounds(int order) const;

        PluginProcessor& processorRef;
        Tab tab = Tab::sweep;

        juce::TextButton runButton { "RUN" };
        Field level, from, to, length, orders;

        BenchPlot magnitude { BenchPlot::Kind::magnitude }, phase { BenchPlot::Kind::phase },
            harmonics { BenchPlot::Kind::harmonics };

        /** Each tab's last result, kept while the window is open. */
        std::array<std::shared_ptr<const Bench::Result>, 2> results;

        /** Orders shown on the harmonic plot. */
        unsigned ordersShown = 0xff;

        // The measurement under way.
        struct Runner;
        std::unique_ptr<Runner> runner;
        std::atomic<float> progress { 0.0f };

        juce::String status;
        bool statusIsError = false;

        // Layout, worked out in resized().
        juce::Rectangle<int> tabsRow, statusArea, magnitudeHeading, phaseHeading, plotHeading, tableArea,
            readoutRow, noteRow;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TestPage)
    };
} // namespace Celine
