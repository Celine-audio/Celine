#include "TestPage.h"

#include "Lean.h"
#include "PluginLookAndFeel.h"
#include <CelineUI/Theme.h>

namespace Celine
{
    namespace
    {
        const juce::Font headingFont() { return Ui::spaced(Ui::heavy(8.0f), 2.0f); }
        const juce::Font captionFont() { return Ui::spaced(Ui::medium(8.0f), 1.2f); }
        const juce::Font monoFont() { return Ui::mono(7.2f); }

        juce::String hzText(double hz)
        {
            if (hz >= 1000.0)
                return juce::String(hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " KHZ";

            return juce::String(juce::roundToInt(hz)) + " HZ";
        }

        juce::String dbText(double db)
        {
            if (std::isnan(db))
                return "--";

            const auto tenths = juce::roundToInt(db * 10.0);
            return (tenths > 0 ? "+" : "") + juce::String(tenths / 10.0, 1) + " DB";
        }

        constexpr std::array<double, 10> gridHz { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 };
    } // namespace

    //==========================================================================
    juce::Colour BenchPlot::colourFor(int order)
    {
        switch (order)
        {
            case 1: return Theme::accent();
            case 2: return Theme::phInk();
            default: return Theme::traceColour(juce::jlimit(1, 8, order + 1));
        }
    }

    void BenchPlot::setResult(std::shared_ptr<const Bench::Result> r)
    {
        result = std::move(r);
        fitRange();
        repaint();
    }

    void BenchPlot::setCursor(double hz)
    {
        if (! juce::exactlyEqual(hz, cursorHz))
        {
            cursorHz = hz;
            repaint();
        }
    }

    juce::Rectangle<float> BenchPlot::plotArea() const
    {
        // Room for the dB labels on the left and the frequencies under it.
        return getLocalBounds().toFloat().withTrimmedLeft(40.0f).withTrimmedRight(12.0f)
                                         .withTrimmedTop(14.0f).withTrimmedBottom(24.0f);
    }

    float BenchPlot::xFor(double hz) const
    {
        const auto area = plotArea();
        const double from = result != nullptr ? result->settings.fromHz : 20.0;
        const double to = result != nullptr ? result->settings.toHz : 20000.0;
        return area.getX() + area.getWidth() * (float) (std::log(hz / from) / std::log(to / from));
    }

    double BenchPlot::hzAt(float x) const
    {
        const auto area = plotArea();
        const double from = result != nullptr ? result->settings.fromHz : 20.0;
        const double to = result != nullptr ? result->settings.toHz : 20000.0;
        const double p = juce::jlimit(0.0, 1.0, (double) ((x - area.getX()) / area.getWidth()));
        return from * std::pow(to / from, p);
    }

    float BenchPlot::yFor(double value) const
    {
        const auto area = plotArea();
        return area.getY() + area.getHeight() * (float) ((high - value) / (high - low));
    }

    void BenchPlot::fitRange()
    {
        if (kind == Kind::phase)
        {
            low = -180.0, high = 180.0, step = 90.0;
            return;
        }

        double lowest = std::numeric_limits<double>::max(), highest = std::numeric_limits<double>::lowest();

        if (result != nullptr)
            for (size_t n = 0; n < result->levelDb.size(); ++n)
            {
                if (kind == Kind::magnitude && n > 0)
                    break;

                for (const auto v : result->levelDb[n])
                    if (std::isfinite(v))
                    {
                        lowest = std::min(lowest, v);
                        highest = std::max(highest, v);
                    }
            }

        if (lowest > highest)
        {
            low = -20.0, high = 40.0, step = 10.0;
            return;
        }

        if (kind == Kind::magnitude)
        {
            step = 10.0;
            high = std::ceil(highest / step) * step;
            low = std::min(high - 30.0, std::floor(lowest / step) * step);

            if (high - low > 80.0)
                step = 20.0;
        }
        else
        {
            // The harmonics run far under the fundamental: 100 dB under the loudest.
            step = 20.0;
            high = std::ceil(highest / step) * step;
            low = high - 100.0;
        }
    }

    void BenchPlot::paint(juce::Graphics& g)
    {
        g.setColour(Theme::phWindow());
        g.fillRect(getLocalBounds());

        const auto area = plotArea();
        const double from = result != nullptr ? result->settings.fromHz : 20.0;
        const double to = result != nullptr ? result->settings.toHz : 20000.0;

        // The grid, and its numbers.
        g.setColour(Theme::phRule());
        for (double v = low; v <= high + 1.0e-6; v += step)
            g.fillRect(area.getX(), yFor(v), area.getWidth(), 1.0f);

        for (const auto hz : gridHz)
            if (hz >= from * 0.999 && hz <= to * 1.001)
                g.fillRect(xFor(hz), area.getY(), 1.0f, area.getHeight());

        for (double v = low; v <= high + 1.0e-6; v += step)
        {
            const auto label = kind == Kind::phase ? juce::String(juce::roundToInt(v)) + juce::String::fromUTF8("\xc2\xb0")
                                                   : (v > 0 ? "+" : "") + juce::String(juce::roundToInt(v));
            Ui::text(g, label, { 0.0f, yFor(v) - 6.0f, area.getX() - 6.0f, 12.0f }, monoFont(), Theme::phDim(),
                     juce::Justification::centredRight);
        }

        for (const auto hz : gridHz)
            if (hz >= from * 0.999 && hz <= to * 1.001)
                Ui::text(g, hz >= 1000.0 ? juce::String(juce::roundToInt(hz / 1000.0)) + "K" : juce::String(juce::roundToInt(hz)),
                         { xFor(hz) - 20.0f, area.getBottom() + 4.0f, 40.0f, 14.0f }, monoFont(), Theme::phDim(),
                         juce::Justification::centred);

        if (result == nullptr || ! result->ok())
        {
            Ui::text(g, result == nullptr ? "Press RUN to measure the sheet." : result->error, area, Ui::medium(8.0f),
                     result == nullptr ? Theme::phDim() : Theme::error(), juce::Justification::centred);
            return;
        }

        g.saveState();
        g.reduceClipRegion(area.toNearestInt());

        // The curves: phase alone, or each order shown, the fundamental last so it is on top.
        const auto drawCurve = [&](const std::vector<double>& values, juce::Colour colour, float thickness)
        {
            juce::Path path;
            bool drawing = false;

            for (size_t i = 0; i < values.size(); ++i)
            {
                if (! std::isfinite(values[i]))
                {
                    drawing = false;
                    continue;
                }

                const juce::Point<float> p { xFor(result->frequencies[i]), yFor(values[i]) };

                if (drawing)
                {
                    // Phase jumps from +180 to -180: a wrap, not a cliff.
                    if (kind == Kind::phase && std::abs(values[i] - values[i - 1]) > 180.0)
                        path.startNewSubPath(p);
                    else
                        path.lineTo(p);
                }
                else
                    path.startNewSubPath(p);

                drawing = true;
            }

            g.setColour(colour);
            g.strokePath(path, juce::PathStrokeType(thickness, juce::PathStrokeType::curved));
        };

        if (kind == Kind::phase)
            drawCurve(result->phaseDegrees, Theme::phInk(), 1.5f);
        else if (kind == Kind::magnitude)
            drawCurve(result->levelDb.front(), Theme::accent(), 2.0f);
        else
            for (int n = (int) result->levelDb.size(); n >= 1; --n)
                if ((shown >> (n - 1)) & 1u)
                    drawCurve(result->levelDb[(size_t) n - 1], colourFor(n), n == 1 ? 2.0f : 1.5f);

        // The reading cursor: a dashed line at the frequency, a dot on the curve.
        if (cursorHz > 0.0)
        {
            const float x = xFor(cursorHz);
            juce::Path line;
            line.startNewSubPath(x, area.getY());
            line.lineTo(x, area.getBottom());
            juce::Path dashed;
            const float dashes[] { 2.0f, 3.0f };
            juce::PathStrokeType(1.0f).createDashedStroke(dashed, line, dashes, 2);
            g.setColour(Theme::phInk().withAlpha(0.7f));
            g.fillPath(dashed);

            const auto dot = [&](double value, juce::Colour colour)
            {
                if (std::isfinite(value))
                {
                    g.setColour(colour);
                    g.fillEllipse(x - 3.5f, yFor(value) - 3.5f, 7.0f, 7.0f);
                }
            };

            if (kind == Kind::magnitude)
                dot(result->levelAt(1, cursorHz), Theme::phInk());
            else if (kind == Kind::phase)
            {
                const auto& f = result->frequencies;
                const auto i = (size_t) juce::jlimit(0, (int) f.size() - 1,
                                                      juce::roundToInt(std::log(cursorHz / f.front()) / std::log(f.back() / f.front()) * (double) (f.size() - 1)));
                dot(result->phaseDegrees[i], Theme::accent());
            }
            else
                for (int n = 1; n <= (int) result->levelDb.size(); ++n)
                    if ((shown >> (n - 1)) & 1u)
                        dot(result->levelAt(n, cursorHz), colourFor(n));
        }

        g.restoreState();
    }

    void BenchPlot::mouseMove(const juce::MouseEvent& e)
    {
        const bool inside = plotArea().contains(e.position) && result != nullptr && result->ok();
        const double hz = inside ? hzAt(e.position.x) : 0.0;

        if (onCursorMoved)
            onCursorMoved(hz);
        else
            setCursor(hz);
    }

    void BenchPlot::mouseExit(const juce::MouseEvent&)
    {
        if (onCursorMoved)
            onCursorMoved(0.0);
        else
            setCursor(0.0);
    }

    //==========================================================================
    struct TestPage::Runner : juce::Thread
    {
        Runner(TestPage& p, Tab t, std::unique_ptr<SchematicModel::Schematic> s, std::vector<float> pos, double rate,
               Bench::Settings set)
            : juce::Thread("Celine bench"), page(&p), tab(t), schematic(std::move(s)), positions(std::move(pos)),
              sampleRate(rate), settings(set)
        {
        }

        void run() override
        {
            auto result = std::make_shared<const Bench::Result>(Bench::measure(
                *schematic, positions, sampleRate, settings, &page->progress, [this] { return threadShouldExit(); }));

            if (threadShouldExit())
                return;

            juce::MessageManager::callAsync([safe = juce::Component::SafePointer<TestPage>(page), result, t = tab]
            {
                if (safe != nullptr)
                    safe->finished(result, t);
            });
        }

        TestPage* page;
        Tab tab;
        std::unique_ptr<SchematicModel::Schematic> schematic;
        std::vector<float> positions;
        double sampleRate;
        Bench::Settings settings;
    };

    //==========================================================================
    TestPage::TestPage(PluginProcessor& p) : processorRef(p)
    {
        setWantsKeyboardFocus(false);

        const auto setUp = [this](Field& field, const juce::String& name, juce::Range<double> range, double interval,
                                  double value, std::function<juce::String(double)> format, double skewCentre = 0.0)
        {
            field.heading.setText(name, juce::dontSendNotification);
            addAndMakeVisible(field.heading);

            field.value.setSliderStyle(juce::Slider::LinearBar);
            field.value.setRange(range, interval);
            if (skewCentre > 0.0)
                field.value.setSkewFactorFromMidPoint(skewCentre);
            field.value.setValue(value, juce::dontSendNotification);
            field.value.setScrollWheelEnabled(false);
            field.value.setWantsKeyboardFocus(false);
            field.value.setTitle(name);
            ControlStrip::showValueBelow(field.value, std::move(format),
                                         [](const juce::String& text) { return text.getDoubleValue(); });
            addAndMakeVisible(field.value);
        };

        setUp(level, "LEVEL", { -40.0, 10.0 }, 0.5, -10.0,
              [](double v) { return (v > 0 ? "+" : "") + juce::String(v, 1) + " DBU"; });
        setUp(from, "FROM", { 10.0, 200.0 }, 1.0, 20.0, [](double v) { return hzText(v); }, 40.0);
        setUp(to, "TO", { 2000.0, 22000.0 }, 100.0, 20000.0, [](double v) { return hzText(v); });
        setUp(length, "LENGTH", { 0.5, 10.0 }, 0.5, 2.0, [](double v) { return juce::String(v, 1) + " S"; });
        setUp(orders, "ORDERS", { 2.0, 8.0 }, 1.0, 5.0, [](double v) { return juce::String(juce::roundToInt(v)); });

        level.value.setTooltip("The sweep's level at the circuit's input. A full-scale sine is -0.79 dBu. A circuit "
                               "that distorts answers differently at every level.");
        length.value.setTooltip("Longer sweeps put more energy into each frequency, and separate the harmonics further.");
        orders.value.setTooltip("How many harmonic orders to separate, the fundamental included.");

        runButton.getProperties().set(primaryButtonProperty, true);
        runButton.setColour(juce::TextButton::buttonColourId, Theme::accent());
        runButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
        runButton.setWantsKeyboardFocus(false);
        runButton.setTooltip("Measures the sheet as drawn, with the knobs where they are, on a build of its own.");
        runButton.onClick = [this] { run(); };
        addAndMakeVisible(runButton);

        for (auto* plot : { &magnitude, &phase, &harmonics })
        {
            plot->onCursorMoved = [this](double hz)
            {
                for (auto* other : { &magnitude, &phase, &harmonics })
                    other->setCursor(hz);

                refreshReadouts();
            };
            addAndMakeVisible(*plot);
        }

        showTab(Tab::sweep);
    }

    TestPage::~TestPage()
    {
        stop();
    }

    void TestPage::stop()
    {
        if (runner != nullptr)
        {
            runner->stopThread(10000);
            runner.reset();
        }

        stopTimer();
    }

    void TestPage::sheetChanged()
    {
        stop();
        results = {};
        magnitude.setResult(nullptr);
        phase.setResult(nullptr);
        harmonics.setResult(nullptr);
        status = {};
        runButton.setEnabled(true);
        repaint();
    }

    void TestPage::run()
    {
        stop();

        Bench::Settings settings;
        settings.levelDbu = level.value.getValue();
        settings.fromHz = from.value.getValue();
        settings.toHz = to.value.getValue();
        settings.seconds = length.value.getValue();
        settings.orders = tab == Tab::sweep ? 1 : juce::roundToInt(orders.value.getValue());

        // A copy of the sheet, so the drawing can change while this runs.
        auto copy = std::make_unique<SchematicModel::Schematic>();
        copy->restoreFromValueTree(processorRef.getSchematic().toValueTree());

        std::vector<float> positions;
        for (size_t i = 0; i < processorRef.getLiveControls().size(); ++i)
            if (auto* value = processorRef.apvts.getRawParameterValue(PluginProcessor::getControlParameterId((int) i)))
                positions.push_back(value->load());

        // The rate the circuit runs at live, oversampling included.
        const double hostRate = processorRef.getSampleRate() > 0.0 ? processorRef.getSampleRate() : 48000.0;
        const double rate = hostRate * processorRef.oversamplingFactor;

        progress = 0.0f;
        runner = std::make_unique<Runner>(*this, tab, std::move(copy), std::move(positions), rate, settings);
        runner->startThread();

        runButton.setEnabled(false);
        statusIsError = false;
        startTimerHz(10);
        timerCallback();
    }

    void TestPage::timerCallback()
    {
        status = "MEASURING " + juce::String(juce::roundToInt(progress.load() * 100.0f)) + "%";
        repaint(statusArea);
    }

    void TestPage::finished(std::shared_ptr<const Bench::Result> r, Tab measured)
    {
        stopTimer();

        if (runner != nullptr)
        {
            runner->stopThread(1000);
            runner.reset();
        }

        results[(size_t) measured] = r;
        runButton.setEnabled(true);

        if (! r->ok())
        {
            status = r->error;
            statusIsError = true;
        }
        else
        {
            status = "LAST RUN " + juce::String(r->settings.seconds, 1) + " S AT " + juce::String(r->settings.levelDbu, 1)
                   + juce::String::fromUTF8(" DBU \xc2\xb7 ") + juce::String(r->sampleRate / 1000.0, 1) + " KHZ";
            statusIsError = r->heldSamples > 0;

            if (r->heldSamples > 0)
                status << juce::String::fromUTF8(" \xc2\xb7 ") << r->heldSamples << " SAMPLES HELD, READ WITH CARE";
        }

        showTab(tab);
    }

    void TestPage::showTab(Tab t)
    {
        tab = t;
        const bool sweep = tab == Tab::sweep;

        magnitude.setVisible(sweep);
        phase.setVisible(sweep);
        harmonics.setVisible(! sweep);
        orders.heading.setVisible(! sweep);
        orders.value.setVisible(! sweep);

        const auto& result = results[(size_t) tab];
        magnitude.setResult(sweep ? result : nullptr);
        phase.setResult(sweep ? result : nullptr);
        harmonics.setResult(sweep ? nullptr : result);
        harmonics.setOrdersShown(ordersShown);

        resized();
        repaint();
    }

    void TestPage::refreshReadouts()
    {
        repaint(readoutRow);
        repaint(tableArea);
    }

    juce::Rectangle<float> TestPage::tabBounds(int i) const
    {
        return tabsRow.toFloat().withWidth(132.0f).translated((float) i * 134.0f, 0.0f);
    }

    juce::Rectangle<int> TestPage::chipsArea() const
    {
        return harmonics.getBounds().withTrimmedLeft(50).withTrimmedTop(20).withHeight(22);
    }

    juce::Rectangle<float> TestPage::chipBounds(int order) const
    {
        return chipsArea().toFloat().withWidth(46.0f).translated((float) (order - 1) * 50.0f, 0.0f);
    }

    void TestPage::mouseDown(const juce::MouseEvent& e)
    {
        for (int i = 0; i < 2; ++i)
            if (tabBounds(i).contains(e.position))
            {
                showTab(static_cast<Tab>(i));
                return;
            }

        // The order chips switch their curves off and on.
        if (tab == Tab::hammerstein)
            for (int n = 1; n <= 8; ++n)
                if (chipBounds(n).contains(e.position))
                {
                    ordersShown ^= 1u << (n - 1);
                    harmonics.setOrdersShown(ordersShown);
                    repaint();
                    return;
                }
    }

    void TestPage::mouseMove(const juce::MouseEvent& e)
    {
        bool overSomething = false;
        for (int i = 0; i < 2; ++i)
            overSomething = overSomething || tabBounds(i).contains(e.position);

        setMouseCursor(overSomething ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

    void TestPage::resized()
    {
        auto area = getLocalBounds().reduced(12);

        // The tabs, RUN and what the last run was.
        tabsRow = area.removeFromTop(30);
        runButton.setBounds(tabsRow.getRight() - 104, tabsRow.getY() + 1, 104, 27);
        statusArea = tabsRow.withLeft(tabsRow.getX() + 2 * 134 + 16).withRight(runButton.getX() - 16);
        area.removeFromTop(14);

        // The settings, a heading over a field each.
        {
            auto row = area.removeFromTop(ControlStrip::labelBand + ControlStrip::fieldHeight);
            for (auto* field : { &level, &from, &to, &length, &orders })
            {
                if (! field->value.isVisible())
                    continue;

                auto cell = row.removeFromLeft(120);
                row.removeFromLeft(12);
                field->heading.setBounds(cell.removeFromTop(ControlStrip::labelHeight));
                cell.removeFromTop(ControlStrip::labelGap);
                field->value.setBounds(cell);
            }
        }

        area.removeFromTop(14);

        if (tab == Tab::sweep)
        {
            readoutRow = area.removeFromBottom(18);
            area.removeFromBottom(6);

            const int plots = area.getHeight() - 2 * 22 - 12;
            magnitudeHeading = area.removeFromTop(18);
            area.removeFromTop(4);
            magnitude.setBounds(area.removeFromTop(plots * 3 / 5));
            area.removeFromTop(12);
            phaseHeading = area.removeFromTop(18);
            area.removeFromTop(4);
            phase.setBounds(area);
        }
        else
        {
            noteRow = area.removeFromBottom(18);
            area.removeFromBottom(6);
            tableArea = area.removeFromRight(308);
            area.removeFromRight(20);
            plotHeading = area.removeFromTop(18);
            tableArea.removeFromTop(0);
            area.removeFromTop(4);
            harmonics.setBounds(area);
        }
    }

    void TestPage::paint(juce::Graphics& g)
    {
        g.fillAll(Theme::phPage());

        // The tabs: the one in front on a tile with the accent under it.
        for (int i = 0; i < 2; ++i)
        {
            const auto bounds = tabBounds(i);
            const bool front = static_cast<int>(tab) == i;

            if (front)
            {
                g.setColour(Theme::phControl());
                g.fillRect(bounds);
                g.setColour(Theme::accent());
                g.fillRect(bounds.withTop(bounds.getBottom() - 2.0f));
            }

            Ui::text(g, i == 0 ? "SWEEP" : "HAMMERSTEIN", bounds, Ui::spaced(Ui::bold(9.0f), 1.0f),
                     front ? Theme::phInk() : Theme::phDim(), juce::Justification::centred);
        }

        g.setColour(Theme::phRule());
        g.fillRect(tabsRow.getX(), tabsRow.getBottom(), tabsRow.getWidth(), 1);

        Ui::text(g, status.isNotEmpty() ? status : juce::String("NOT MEASURED YET"), statusArea.toFloat(), monoFont(),
                 statusIsError ? Theme::error() : Theme::phDim(), juce::Justification::centredRight);

        const auto section = [&](juce::Rectangle<int> row, const juce::String& title, const juce::String& right)
        {
            Ui::text(g, title, row.toFloat(), headingFont(), Theme::phInk());
            Ui::text(g, right, row.toFloat(), captionFont(), Theme::phDim(), juce::Justification::centredRight);
        };

        const auto& result = results[(size_t) tab];

        if (tab == Tab::sweep)
        {
            section(magnitudeHeading, "MAGNITUDE", juce::String::fromUTF8("INPUT TO OUTPUT \xc2\xb7 KNOBS AS SET"));
            section(phaseHeading, "PHASE", {});

            // The reading under the pointer, or at 1 kHz.
            const double hz = magnitude.getCursor() > 0.0 ? magnitude.getCursor() : 1000.0;
            auto row = readoutRow.toFloat();
            Ui::text(g, magnitude.getCursor() > 0.0 ? "CURSOR" : "AT", row.removeFromLeft(70.0f), captionFont(), Theme::phDim());

            if (result != nullptr && result->ok())
            {
                const auto& f = result->frequencies;
                const auto i = (size_t) juce::jlimit(0, (int) f.size() - 1,
                                                      juce::roundToInt(std::log(hz / f.front()) / std::log(f.back() / f.front()) * (double) (f.size() - 1)));

                Ui::text(g, hzText(hz), row.removeFromLeft(110.0f), monoFont(), Theme::phInk());
                Ui::text(g, dbText(result->levelAt(1, hz)), row.removeFromLeft(110.0f), monoFont(), Theme::accent());
                Ui::text(g, juce::String(juce::roundToInt(result->phaseDegrees[i])) + juce::String::fromUTF8("\xc2\xb0"),
                         row.removeFromLeft(80.0f), monoFont(), Theme::phInk());
            }
        }
        else
        {
            section(plotHeading, "HARMONIC RESPONSES", "EACH ORDER AGAINST THE FUNDAMENTAL");

            const int count = result != nullptr && result->ok() ? (int) result->levelDb.size()
                                                                 : juce::roundToInt(orders.value.getValue());

            // The order chips, over the plot's top left.
            for (int n = 1; n <= count; ++n)
            {
                const auto chip = chipBounds(n);
                const bool on = (ordersShown >> (n - 1)) & 1u;
                g.setColour(Theme::phTile());
                g.fillRect(chip);

                g.setColour(BenchPlot::colourFor(n).withMultipliedAlpha(on ? 1.0f : 0.3f));
                g.fillRect(chip.getX() + 7.0f, chip.getCentreY() - 1.0f, 12.0f, 2.0f);
                Ui::text(g, "H" + juce::String(n), chip.withTrimmedLeft(22.0f), captionFont(),
                         on ? Theme::phInk() : Theme::phFaint());
            }

            Ui::text(g, "Hn is drawn up to the sweep's top over n, where its harmonic is still in the sweep. "
                        "A Hammerstein model holds at the level it was measured at.",
                     noteRow.toFloat(), Ui::medium(7.4f), Theme::phDim());

            // The table at one frequency: the cursor's, or 1 kHz.
            auto table = tableArea.toFloat();
            const double hz = harmonics.getCursor() > 0.0 ? harmonics.getCursor() : 1000.0;
            Ui::text(g, "AT " + hzText(hz), table.removeFromTop(18.0f), headingFont(), Theme::phInk());
            table.removeFromTop(4.0f);

            auto header = table.removeFromTop(18.0f);
            Ui::text(g, "ORDER", header, captionFont(), Theme::phInk());
            Ui::text(g, "LEVEL", header.withTrimmedRight(90.0f), captionFont(), Theme::phInk(), juce::Justification::centredRight);
            Ui::text(g, "OF H1", header, captionFont(), Theme::phInk(), juce::Justification::centredRight);
            g.setColour(Theme::accent().withAlpha(0.55f));
            g.fillRect(header.getX(), header.getBottom() - 1.0f, header.getWidth(), 1.0f);

            if (result != nullptr && result->ok())
            {
                const double fundamental = result->levelAt(1, hz);
                double power = 0.0;

                for (int n = 1; n <= count; ++n)
                {
                    auto row = table.removeFromTop(26.0f);
                    const double levelDb = result->levelAt(n, hz);

                    g.setColour(BenchPlot::colourFor(n));
                    g.fillRect(row.getX(), row.getCentreY() - 1.0f, 12.0f, 2.0f);
                    Ui::text(g, "H" + juce::String(n), row.withTrimmedLeft(20.0f), Ui::bold(8.0f), Theme::phInk());
                    Ui::text(g, dbText(levelDb), row.withTrimmedRight(90.0f), monoFont(), Theme::phInk(),
                             juce::Justification::centredRight);
                    Ui::text(g, n == 1 ? juce::String("--") : dbText(levelDb - fundamental), row, monoFont(), Theme::phDim(),
                             juce::Justification::centredRight);

                    g.setColour(Theme::phControl());
                    g.fillRect(row.getX(), row.getBottom() - 1.0f, row.getWidth(), 1.0f);

                    if (n > 1 && std::isfinite(levelDb))
                        power += std::pow(10.0, (levelDb - fundamental) / 10.0);
                }

                auto thd = table.removeFromTop(32.0f);
                Ui::text(g, "THD, H2 TO H" + juce::String(count), thd, captionFont(), Theme::phInk());
                Ui::text(g, std::isfinite(fundamental) ? juce::String(std::sqrt(power) * 100.0, 2) + " %" : juce::String("--"),
                         thd, Ui::mono(8.5f), Theme::accent(), juce::Justification::centredRight);
            }
        }
    }
} // namespace Celine
