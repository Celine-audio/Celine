#include "WaveformView.h"
#include "KnobPositions.h"
#include "LevelUnit.h"
#include "../dsp/OperatingPoint.h"

#include <CelineEngine/Components/Finite.h>
#include <CelineUI/Theme.h>

#include <cmath>

namespace Celine
{
    namespace
    {
        /** A round step that gives about five lines over `span`: 1, 2 or 5 of a power of ten. */
        double niceStep (double span)
        {
            if (! (span > 0.0))
                return 1.0;

            const double raw = span / 5.0;
            const double decade = std::pow (10.0, std::floor (std::log10 (raw)));

            for (const double m : { 1.0, 2.0, 5.0, 10.0 })
                if (raw <= m * decade)
                    return m * decade;

            return 10.0 * decade;
        }

        juce::String voltsText (double volts)
        {
            if (! CircuitComponents::Finite::isFinite (volts))
                return "--";

            if (std::abs (volts) < 1.0)
                return juce::String (volts * 1000.0, std::abs (volts) < 0.01 ? 2 : 1) + " mV";

            return juce::String (volts, std::abs (volts) < 10.0 ? 3 : 2) + " V";
        }

        double peakToPeak (const std::vector<double>& x)
        {
            if (x.empty())
                return 0.0;

            const auto [lo, hi] = std::minmax_element (x.begin(), x.end());
            return *hi - *lo;
        }

        double rms (const std::vector<double>& x)
        {
            if (x.empty())
                return 0.0;

            double mean = 0.0;
            for (const auto v : x)
                mean += v;
            mean /= static_cast<double> (x.size());

            double sum = 0.0;
            for (const auto v : x)
                sum += (v - mean) * (v - mean);

            return std::sqrt (sum / static_cast<double> (x.size()));
        }

        /** A number on an axis with as many decimals as its step needs: "10", "2.5", "0.05". */
        juce::String axisNumber (double v, double step)
        {
            const int decimals = step >= 1.0 ? 0 : juce::jlimit (1, 4, static_cast<int> (std::ceil (-std::log10 (step) - 1.0e-9)));
            if (std::abs (v) < step * 1.0e-6)
                v = 0.0;
            return decimals == 0 ? juce::String (juce::roundToInt (v)) : juce::String (v, decimals);
        }

        constexpr const char* shapeNames[] = { "SINE", "TRI", "SAW", "SQUARE" }; // in Bench::Shape's order
    } // namespace

    //==========================================================================
    void WaveformPlot::setResult (std::shared_ptr<const Bench::WaveformResult> r)
    {
        result = std::move (r);
        fit();
        repaint();
    }

    double WaveformPlot::secondsAt (float x) const
    {
        const auto area = getPlotArea();
        const double total = result != nullptr ? result->seconds() : 0.0;
        const double p = static_cast<double> ((x - area.getX()) / juce::jmax (1.0f, area.getWidth()));
        return total * (timeLo + (timeHi - timeLo) * juce::jlimit (0.0, 1.0, p));
    }

    void WaveformPlot::setCursor (double seconds)
    {
        if (juce::exactlyEqual (seconds, cursorSeconds))
            return;

        cursorSeconds = seconds;
        repaint();

        if (onCursorMoved != nullptr)
            onCursorMoved();
    }

    std::optional<WaveformPlot::Reading> WaveformPlot::getReading() const
    {
        if (cursorSeconds < 0.0 || result == nullptr || ! result->ok() || result->sampleRate <= 0.0)
            return std::nullopt;

        const auto count = juce::jmin (result->input.size(), result->output.size());
        if (count == 0)
            return std::nullopt;

        // A sample, not a point between two: the traces are read where they were computed.
        const auto last = count - 1;
        const auto i = static_cast<size_t> (juce::jlimit (0.0, static_cast<double> (last),
                                                          std::round (cursorSeconds * result->sampleRate)));
        return Reading { static_cast<double> (i) / result->sampleRate, result->input[i], result->output[i] };
    }

    void WaveformPlot::mouseMove (const juce::MouseEvent& e)
    {
        const bool inside = getPlotArea().contains (e.position) && result != nullptr && result->ok();
        setCursor (inside ? secondsAt (e.position.x) : -1.0);
    }

    void WaveformPlot::mouseExit (const juce::MouseEvent&)
    {
        setCursor (-1.0);
    }

    void WaveformPlot::drawCursor (juce::Graphics& g, juce::Rectangle<float> area) const
    {
        const auto reading = getReading();
        if (! reading.has_value())
            return;

        // A hairline through the sample and a dot on each trace shown; the numeric readout
        // sits in the side panel, matching SWEEP and HAMMERSTEIN.
        const float x = xFor (reading->seconds);
        g.setColour (Theme::phInk().withAlpha (0.45f));
        g.fillRect (std::round (x), area.getY(), 1.0f, area.getHeight());

        const auto dot = [&] (double volts, juce::Colour colour)
        {
            if (! CircuitComponents::Finite::isFinite (volts))
                return;
            g.setColour (colour);
            g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ x, yFor (volts) }));
        };

        if (showInput)
            dot (reading->input, Theme::phInk());
        if (showOutput)
            dot (reading->output, Theme::accent());
    }

    void WaveformPlot::setShown (bool input, bool output)
    {
        showInput = input;
        showOutput = output;
        fit();
        repaint();
    }

    void WaveformPlot::setTimeView (double lo, double hi)
    {
        timeLo = juce::jlimit (0.0, 1.0, lo);
        timeHi = juce::jlimit (timeLo, 1.0, hi);
        repaint();
    }

    void WaveformPlot::setValueView (double lo, double hi)
    {
        valueLo = juce::jlimit (0.0, 1.0, lo);
        valueHi = juce::jlimit (valueLo, 1.0, hi);
        fit();
        repaint();
    }

    void WaveformPlot::fit()
    {
        // Symmetric about zero, so zero is the middle line, out to the largest swing shown,
        // rounded up to a step.
        double extent = 0.0;

        if (result != nullptr && result->ok())
        {
            if (showInput)
                for (const auto v : result->input)
                    if (CircuitComponents::Finite::isFinite (v))
                        extent = std::max (extent, std::abs (v));

            if (showOutput)
                for (const auto v : result->output)
                    if (CircuitComponents::Finite::isFinite (v))
                        extent = std::max (extent, std::abs (v));
        }

        if (! (extent > 0.0))
            extent = 1.0;

        const double fullStep = niceStep (2.0 * extent);
        fullHigh = std::ceil (extent / fullStep) * fullStep;
        fullLow = -fullHigh;

        low = fullLow + (fullHigh - fullLow) * valueLo;
        high = fullLow + (fullHigh - fullLow) * valueHi;
        step = niceStep (high - low);
    }

    juce::Rectangle<float> WaveformPlot::getPlotArea() const
    {
        return getLocalBounds().toFloat().withTrimmedLeft (52.0f).withTrimmedRight (14.0f)
                                         .withTrimmedTop (10.0f).withTrimmedBottom (22.0f);
    }

    float WaveformPlot::xFor (double seconds) const
    {
        const auto area = getPlotArea();
        const double total = result != nullptr ? result->seconds() : 1.0;
        const double from = total * timeLo, to = total * timeHi;
        return area.getX() + area.getWidth() * static_cast<float> ((seconds - from) / juce::jmax (1.0e-12, to - from));
    }

    float WaveformPlot::yFor (double volts) const
    {
        const auto area = getPlotArea();
        return area.getY() + area.getHeight() * static_cast<float> ((high - volts) / juce::jmax (1.0e-12, high - low));
    }

    void WaveformPlot::paint (juce::Graphics& g)
    {
        g.setColour (Theme::phWell());
        g.fillRect (getLocalBounds());

        const auto area = getPlotArea();
        if (area.getWidth() < 30.0f || area.getHeight() < 24.0f)
            return;

        const auto mono = Ui::mono (7.4f);

        // The volts: a line on every step, labelled with its unit as the time is, zero a shade
        // brighter.
        g.setColour (Theme::phRule().withAlpha (0.7f));
        for (double v = std::ceil (low / step - 1.0e-6) * step; v <= high + 1.0e-6; v += step)
        {
            const bool zero = std::abs (v) < step * 1.0e-6;
            g.setColour (zero ? Theme::phRule() : Theme::phRule().withAlpha (0.7f));
            g.fillRect (area.getX(), std::round (yFor (v)), area.getWidth(), zero ? 1.5f : 1.0f);
            Ui::text (g, axisNumber (zero ? 0.0 : v, step) + " V",
                      { 0.0f, yFor (v) - 6.0f, area.getX() - 6.0f, 12.0f }, mono, Theme::phLabel(), juce::Justification::centredRight);
        }

        if (result == nullptr || ! result->ok())
        {
            Ui::text (g, result == nullptr ? "Press RUN to play the signal through the sheet." : result->error, area,
                      Ui::medium (8.2f), result == nullptr ? Theme::phLabel() : Theme::error(), juce::Justification::centred);
            return;
        }

        // The time, in milliseconds.
        const double total = result->seconds();
        const double fromMs = total * timeLo * 1000.0, toMs = total * timeHi * 1000.0;
        const double msStep = niceStep (toMs - fromMs);
        for (double ms = std::ceil (fromMs / msStep - 1.0e-6) * msStep; ms <= toMs + 1.0e-6; ms += msStep)
        {
            const float x = xFor (ms / 1000.0);
            g.setColour (Theme::phRule().withAlpha (0.7f));
            g.fillRect (std::round (x), area.getY(), 1.0f, area.getHeight());
            Ui::text (g, axisNumber (ms, msStep) + " ms",
                      { x - 30.0f, area.getBottom() + 4.0f, 60.0f, 14.0f }, mono, Theme::phLabel(), juce::Justification::centred);
        }

        g.saveState();
        g.reduceClipRegion (area.toNearestInt());

        // Each trace a line through every sample, or, where a column holds many, down its
        // swing and on to the next, so nothing between the pixels is lost.
        const auto draw = [&] (const std::vector<double>& values, juce::Colour colour, float thickness)
        {
            const auto n = values.size();
            const double rate = result->sampleRate;
            const auto first = static_cast<size_t> (juce::jlimit (0.0, static_cast<double> (n), std::floor (total * timeLo * rate)));
            const auto last = static_cast<size_t> (juce::jlimit (0.0, static_cast<double> (n), std::ceil (total * timeHi * rate) + 1.0));

            juce::Path path;

            if (last - first <= static_cast<size_t> (area.getWidth() * 2.0f))
            {
                bool drawing = false;
                for (size_t i = first; i < last; ++i)
                {
                    if (! CircuitComponents::Finite::isFinite (values[i]))
                    {
                        drawing = false;
                        continue;
                    }
                    const juce::Point<float> p { xFor (static_cast<double> (i) / rate), yFor (values[i]) };
                    if (! drawing)
                        path.startNewSubPath (p);
                    else
                        path.lineTo (p);
                    drawing = true;
                }
            }
            else
            {
                const int columns = juce::roundToInt (area.getWidth());
                bool drawing = false;
                for (int c = 0; c < columns; ++c)
                {
                    const auto a = first + (last - first) * static_cast<size_t> (c) / static_cast<size_t> (columns);
                    const auto b = juce::jmax (a + 1, first + (last - first) * static_cast<size_t> (c + 1) / static_cast<size_t> (columns));
                    double entry = 0.0, lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
                    bool anyFinite = false;
                    for (size_t i = a; i < b && i < n; ++i)
                    {
                        if (! CircuitComponents::Finite::isFinite (values[i]))
                            continue;
                        if (! anyFinite)
                            entry = values[i];
                        lo = std::min (lo, values[i]);
                        hi = std::max (hi, values[i]);
                        anyFinite = true;
                    }

                    if (! anyFinite)
                    {
                        drawing = false;
                        continue;
                    }

                    const float x = area.getX() + static_cast<float> (c) + 0.5f;
                    if (! drawing)
                        path.startNewSubPath (x, yFor (entry));
                    else
                        path.lineTo (x, yFor (entry));
                    path.lineTo (x, yFor (lo));
                    path.lineTo (x, yFor (hi));
                    drawing = true;
                }
            }

            g.setColour (colour);
            g.strokePath (path, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        };

        if (showInput)
            draw (result->input, Theme::phInk().withAlpha (0.8f), 1.4f);
        if (showOutput)
            draw (result->output, Theme::accent(), 2.0f);

        g.restoreState();

        if (! showInput && ! showOutput)
            Ui::text (g, "Both traces are switched off.", area, Ui::medium (8.2f), Theme::phLabel(), juce::Justification::centred);
        else
            drawCursor (g, area);
    }

    //==========================================================================
    struct WaveformView::Runner : juce::Thread
    {
        /** `s` carries the knobs on its parts (`KnobPositions::stampInto`). */
        Runner (WaveformView& v, uint64_t gen, std::unique_ptr<SchematicModel::Schematic> s, double rate,
                Bench::WaveformSettings set)
            : juce::Thread ("Celine waveform"), view (&v), generation (gen), schematic (std::move (s)),
              sampleRate (rate), settings (set)
        {
        }

        void run() override
        {
            auto played = std::make_shared<const Bench::WaveformResult> (
                Bench::playWaveform (*schematic, {}, sampleRate, settings, [this] { return threadShouldExit(); }));

            if (threadShouldExit())
                return;

            juce::MessageManager::callAsync ([safe = view, played, gen = generation]
            {
                if (safe != nullptr)
                    safe->finished (played, gen);
            });
        }

        juce::Component::SafePointer<WaveformView> view;
        uint64_t generation;
        std::unique_ptr<SchematicModel::Schematic> schematic;
        double sampleRate;
        Bench::WaveformSettings settings;
    };

    //==========================================================================
    WaveformView::WaveformView (PluginProcessor& p) : processorRef (p)
    {
        setWantsKeyboardFocus (false);

        // The shape: four switches, one lit, as the LFO's.
        for (size_t i = 0; i < shapeToggles.size(); ++i)
        {
            auto toggle = std::make_unique<Ui::Toggle> (juce::String ("Shape ") + shapeNames[i]);
            toggle->setGlyph (shapeNames[i]);
            toggle->setClickingTogglesState (false);
            toggle->setWantsKeyboardFocus (false);
            toggle->setTooltip ("Band-limited " + juce::String (shapeNames[i]).toLowerCase().replace ("tri", "triangle") + " wave");
            toggle->onClick = [this, i] { setShape (static_cast<Bench::Shape> (i)); };
            addAndMakeVisible (*toggle);
            shapeToggles[i] = std::move (toggle);
        }

        frequencyBox.setRange (20.0f, 20000.0f, 440.0f, 0, "HZ");
        frequencyBox.setValue (static_cast<float> (settings.hz));
        frequencyBox.setTooltip ("Test signal frequency");
        frequencyBox.onChange = [this] (float v)
        {
            settings.hz = static_cast<double> (v);
            settingsChanged();
        };

        levelBox.onChange = [this] (float v)
        {
            settings.levelDbu = LevelUnit::fromShown (static_cast<double> (v), LevelUnit::fromStored (processorRef.benchLevelUnit));
            settingsChanged();
        };

        cyclesBox.setRange (1.0f, 10.0f, 3.0f, 0, {});
        cyclesBox.setValue (static_cast<float> (settings.cycles));
        cyclesBox.setTooltip ("Number of waveform cycles displayed");
        cyclesBox.onChange = [this] (float v)
        {
            settings.cycles = juce::roundToInt (v);
            settingsChanged();
        };

        for (auto* box : { &levelBox, &frequencyBox, &cyclesBox })
            addAndMakeVisible (*box);

        // Which traces are drawn: switching one off fits the scale to the other.
        for (auto* toggle : { &inputToggle, &outputToggle })
        {
            toggle->setGlyph (toggle == &inputToggle ? "INPUT" : "OUTPUT");
            toggle->setClickingTogglesState (true);
            toggle->setToggleState (true, juce::dontSendNotification);
            toggle->setWantsKeyboardFocus (false);
            toggle->onClick = [this]
            {
                plot.setShown (inputToggle.getToggleState(), outputToggle.getToggleState());
                repaint();
            };
            addAndMakeVisible (*toggle);
        }

        inputToggle.setTooltip ("Show input waveform");
        outputToggle.setTooltip ("Show output waveform");

        plot.onCursorMoved = [this] { repaint (cursorReadoutArea); };
        addAndMakeVisible (plot);

        timeBar.setTooltip ("Time range shown");
        timeBar.onChange = [this] (double lo, double hi) { plot.setTimeView (lo, hi); };
        scaleBar.setTooltip ("Voltage range shown");
        scaleBar.onChange = [this] (double lo, double hi) { plot.setValueView (lo, hi); };
        addAndMakeVisible (timeBar);
        addAndMakeVisible (scaleBar);

        refreshLevelUnit();
        setShape (Bench::Shape::sine);

        syncKnobWatch();
    }

    WaveformView::~WaveformView()
    {
        knobWatch.stopTimer();
        stop();
    }

    void WaveformView::visibilityChanged()
    {
        syncKnobWatch();
    }

    void WaveformView::syncKnobWatch()
    {
        if (isVisible() && processorRef.benchLive)
        {
            if (! knobWatch.isTimerRunning())
                knobWatch.startTimerHz (15);
        }
        else
        {
            knobWatch.stopTimer();
        }
    }

    void WaveformView::setShape (Bench::Shape shape)
    {
        const bool changed = shape != settings.shape;
        settings.shape = shape;

        for (size_t i = 0; i < shapeToggles.size(); ++i)
            shapeToggles[i]->setToggleState (static_cast<size_t> (shape) == i, juce::dontSendNotification);

        if (changed)
            settingsChanged();
    }

    void WaveformView::refreshLevelUnit()
    {
        const auto unit = LevelUnit::fromStored (processorRef.benchLevelUnit);
        LevelUnit::setRangeOf (levelBox, unit);
        levelBox.setValue (static_cast<float> (LevelUnit::shown (settings.levelDbu, unit)));
        levelBox.setTooltip ("Test signal peak level, in " + LevelUnit::spoken (unit));
        repaint();
    }

    void WaveformView::settingsChanged()
    {
        // In Live mode, played again a moment after the last change, not on every step of a
        // drag; otherwise when RUN is pressed.
        if (processorRef.benchLive && (result != nullptr || isRunning()))
            startTimer (250);
    }

    void WaveformView::timerCallback()
    {
        stopTimer();
        run();
    }

    void WaveformView::run()
    {
        stopTimer();

        // One run at a time: a change while one plays is played once it ends.
        if (isRunning())
        {
            runAgain = true;
            return;
        }

        auto built = processorRef.copyBuiltSchematic();
        auto copy = std::make_unique<SchematicModel::Schematic>();
        copy->restoreFromValueTree (built.drawing);
        playedPositions = KnobPositions::stampInto (processorRef, *copy);
        playedBuild = built.build;

        const double hostRate = processorRef.getSampleRate() > 0.0 ? processorRef.getSampleRate() : 48000.0;
        const double rate = hostRate * processorRef.oversamplingFactor;

        runAgain = false;
        const uint64_t gen = ++runGeneration;
        runner = std::make_unique<Runner> (*this, gen, std::move (copy), rate, settings);
        runner->startThread();

        if (onStatusChanged != nullptr)
            onStatusChanged();
    }

    void WaveformView::KnobWatch::timerCallback()
    {
        // Only while it is looked at, and only once it has played: a knob turned on another
        // tab is played when the tab is opened again. A rebuild while it is shown (the host
        // restoring a sheet, the oversampling changed) is played too.
        if (! isShownOnPage (view) || view.result == nullptr || ! view.processorRef.benchLive)
            return;

        if (view.isStale() || KnobPositions::movedFrom (view.processorRef, view.playedPositions))
            view.run();
    }

    bool WaveformView::isStale() const noexcept
    {
        return result != nullptr && playedBuild != processorRef.getBuildCount();
    }

    void WaveformView::stop()
    {
        ++runGeneration;
        stopTimer();
        runAgain = false;

        if (runner != nullptr)
        {
            runner->stopThread (2000);
            runner.reset();
        }
    }

    void WaveformView::clear()
    {
        stop();
        result.reset();
        plot.setResult (nullptr);
        repaint();

        if (onStatusChanged != nullptr)
            onStatusChanged();
    }

    void WaveformView::finished (std::shared_ptr<const Bench::WaveformResult> played, uint64_t generation)
    {
        if (generation != runGeneration)
            return;

        if (runner != nullptr)
        {
            runner->stopThread (1000);
            runner.reset();
        }

        result = std::move (played);
        plot.setResult (result);
        repaint();

        if (onStatusChanged != nullptr)
            onStatusChanged();

        if (runAgain)
            run();
    }

    juce::String WaveformView::getStatus() const
    {
        if (isRunning())
            return "PLAYING";

        if (result == nullptr)
            return {};

        if (! result->ok())
            return result->error;

        // Short: the status line shares the bar with four tabs and two buttons. What was played,
        // as it would be said: "2.700 V SINE AT 3453 HZ".
        static constexpr const char* spoken[] = { "SINE", "TRIANGLE", "SAW", "SQUARE" }; // Bench::Shape's order
        const auto shape = juce::jlimit (0, 3, static_cast<int> (result->settings.shape));
        juce::String text = LevelUnit::format (result->settings.levelDbu, LevelUnit::fromStored (processorRef.benchLevelUnit))
                          + " " + spoken[shape] + " AT "
                          + juce::String (result->settings.hz, result->settings.hz < 100.0 ? 1 : 0) + " HZ";

        if (result->heldSamples > 0)
            text << "  |  " << result->heldSamples << " HELD";

        return text;
    }

    bool WaveformView::isStatusError() const noexcept
    {
        return result != nullptr && ! isRunning() && (! result->ok() || result->heldSamples > 0);
    }

    void WaveformView::resized()
    {
        // The sweep's grammar: the bench's rail, the well beside it.
        auto area = getLocalBounds();
        rail = area.removeFromLeft (Theme::benchRailWidth);
        area.removeFromLeft (Ui::Space::gutter);
        well = area;

        auto r = rail.reduced (Ui::Space::inner);
        settingsHeader = r.removeFromTop (Ui::Space::sectionHeader);
        {
            auto units = settingsHeader.withTrimmedBottom (4);
            unitArea = units.removeFromRight (100).withSizeKeepingCentre (100, juce::jmin (20, units.getHeight()));
        }
        r.removeFromTop (6);

        // The shape, four across.
        shapeRow = r.removeFromTop (22);
        {
            auto row = shapeRow;
            const int w = (row.getWidth() - 3 * 4) / 4;
            for (auto& toggle : shapeToggles)
            {
                toggle->setBounds (row.removeFromLeft (w));
                row.removeFromLeft (4);
            }
        }
        r.removeFromTop (8);

        Ui::NumberBox* boxes[] = { &frequencyBox, &levelBox, &cyclesBox };
        for (size_t i = 0; i < settingRows.size(); ++i)
        {
            settingRows[i] = r.removeFromTop (Ui::Space::row);
            boxes[i]->setBounds (settingRows[i].withTrimmedLeft (settingRows[i].getWidth() - 108));
            r.removeFromTop (4);
        }

        r.removeFromTop (10);
        showHeader = r.removeFromTop (Ui::Space::sectionHeader);
        r.removeFromTop (6);
        {
            auto row = r.removeFromTop (22);
            const int w = (row.getWidth() - 4) / 2;
            inputToggle.setBounds (row.removeFromLeft (w));
            row.removeFromLeft (4);
            outputToggle.setBounds (row);
        }

        r.removeFromTop (14);
        readoutHeader = r.removeFromTop (Ui::Space::sectionHeader);
        r.removeFromTop (6);
        readoutArea = r.removeFromTop (60);

        r.removeFromTop (14);
        if (r.getHeight() >= Ui::Space::sectionHeader + 6 + 64)
        {
            cursorReadoutArea = r.removeFromBottom (64);
            r.removeFromBottom (6);
            cursorReadoutHeader = r.removeFromBottom (Ui::Space::sectionHeader);
        }
        else
        {
            cursorReadoutHeader = r.removeFromTop (Ui::Space::sectionHeader);
            r.removeFromTop (6);
            cursorReadoutArea = r;
        }

        // The plot in the well, its scale bar at its right and the time bar under it, each
        // bar's dots at the ends of the axis it moves.
        constexpr int barThickness = 18, dotInset = 6;
        auto inner = well.reduced (1);
        plotHeader = inner.removeFromTop (24);
        auto timeRow = inner.removeFromBottom (barThickness);
        auto column = inner.removeFromRight (barThickness);
        plot.setBounds (inner);

        const auto axis = plot.getPlotArea().toNearestInt().translated (inner.getX(), inner.getY());
        scaleBar.setBounds (column.getX(), axis.getY() - dotInset, barThickness, axis.getHeight() + 2 * dotInset);
        timeBar.setBounds (axis.getX() - dotInset, timeRow.getY(), axis.getWidth() + 2 * dotInset, barThickness);
    }

    void WaveformView::paint (juce::Graphics& g)
    {
        g.setColour (Theme::phTile());
        g.fillRect (rail);
        g.setColour (Theme::phRule());
        g.drawRect (rail, 1);

        g.setColour (Theme::phWell());
        g.fillRect (well);
        g.setColour (Theme::phRule());
        g.drawRect (well, 1);

        Ui::Sheet::drawHeading (g, settingsHeader.toFloat(), "SIGNAL");
        const char* labels[] = { "FREQUENCY", "LEVEL", "CYCLES" };
        for (size_t i = 0; i < settingRows.size(); ++i)
            Ui::Sheet::drawLabel (g, settingRows[i].toFloat().withTrimmedRight (114.0f), labels[i]);

        Ui::Sheet::drawHeading (g, showHeader.toFloat(), "SHOW");
        Ui::Sheet::drawHeading (g, readoutHeader.toFloat(), "READOUT");

        auto r = readoutArea.toFloat();
        if (result != nullptr && result->ok())
        {
            const double in = rms (result->input), out = rms (result->output);
            Ui::drawReadout (g, r.removeFromTop (20.0f), "IN P-P", voltsText (peakToPeak (result->input)), Theme::phInk());
            Ui::drawReadout (g, r.removeFromTop (20.0f), "OUT P-P", voltsText (peakToPeak (result->output)), Theme::accent());
            Ui::drawReadout (g, r.removeFromTop (20.0f), "GAIN",
                                    in > 0.0 && out > 0.0 ? juce::String (20.0 * std::log10 (out / in), 1) + " DB" : juce::String ("--"),
                                    Theme::phInk());
        }
        else
        {
            Ui::text (g, "Nothing played yet.", r.removeFromTop (20.0f), Ui::medium (7.6f), Theme::phLabel());
        }

        Ui::Sheet::drawHeading (g, cursorReadoutHeader.toFloat(), "CURSOR READOUT");

        auto cr = cursorReadoutArea.toFloat();
        if (const auto reading = plot.getReading(); reading.has_value() && (plot.isInputShown() || plot.isOutputShown()))
        {
            Ui::drawReadout (g, cr.removeFromTop (20.0f), "TIME", juce::String (reading->seconds * 1000.0, 3) + " MS", Theme::phInk());
            if (plot.isInputShown())
                Ui::drawReadout (g, cr.removeFromTop (20.0f), "INPUT", Bench::formatVolts (reading->input), Theme::phInk());
            if (plot.isOutputShown())
                Ui::drawReadout (g, cr.removeFromTop (20.0f), "OUTPUT", Bench::formatVolts (reading->output), Theme::accent());
        }
        else
        {
            Ui::text (g, "Hover over plot to inspect.", cr.removeFromTop (24.0f), Ui::medium (7.6f), Theme::phLabel());
        }

        // The plot's heading, with the two traces' colours as its key.
        g.setColour (Theme::phTile());
        g.fillRect (plotHeader);
        g.setColour (Theme::phRule());
        g.fillRect (plotHeader.getX(), plotHeader.getBottom() - 1, plotHeader.getWidth(), 1);
        Ui::text (g, "WAVEFORM", plotHeader.toFloat().reduced (10.0f, 0.0f), Ui::spaced (Ui::heavy (7.4f), 1.4f), Theme::phInk());

        // The key: each trace's colour as a short line right before its name, the pairs
        // apart, so which colour is which cannot be misread.
        auto key = plotHeader.toFloat().reduced (10.0f, 0.0f);
        const auto keyFont = Ui::mono (7.0f);
        for (const auto& [name, colour, on] : { std::tuple { juce::String ("OUTPUT"), Theme::accent(), plot.isOutputShown() },
                                               std::tuple { juce::String ("INPUT"), Theme::phInk(), plot.isInputShown() } })
        {
            const float textWidth = juce::GlyphArrangement::getStringWidth (keyFont, name);
            auto cell = key.removeFromRight (textWidth + 20.0f);
            key.removeFromRight (14.0f);
            Ui::text (g, name, cell, keyFont, on ? Theme::phInk() : Theme::phDim(), juce::Justification::centredRight);
            g.setColour (on ? colour : Theme::phDim());
            g.fillRect (juce::Rectangle<float> (12.0f, 2.0f).withCentre ({ cell.getX() + 6.0f, cell.getCentreY() }));
        }

    }
} // namespace Celine
