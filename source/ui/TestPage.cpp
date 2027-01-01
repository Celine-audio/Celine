#include "TestPage.h"
#include "KnobPositions.h"

#include "PluginLookAndFeel.h"
#include <CelineEngine/Components/Finite.h>
#include <CelineUI/Theme.h>

#include <cmath>
#include <limits>

namespace Celine
{
    namespace
    {
        juce::Font monoFont() { return Ui::mono (7.4f); }

        juce::String hzText (double hz)
        {
            if (hz >= 1000.0)
                return juce::String (hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " KHZ";

            return juce::String (juce::roundToInt (hz)) + " HZ";
        }

        constexpr int opDeviceRowHeight = 36;
        constexpr int opNodeRowHeight = 28;
        constexpr int opColHeaderHeight = 24;

        struct DeviceColumns
        {
            float partW = 62.0f;
            float deviceW = 116.0f;
            float termsW = 240.0f;
            float biasW = 128.0f;
            float statusW = 84.0f;
        };

        /** The columns at this width. The terminals' voltages need about 58 px a reading and
            go first when there is not room for them, then the bias: the inspector has both for
            the part picked, so a narrow table keeps what names a row and its state. */
        DeviceColumns computeDeviceColumns (float totalWidth)
        {
            DeviceColumns c;
            c.partW = juce::jlimit (54.0f, 80.0f, totalWidth * 0.10f);
            c.deviceW = juce::jlimit (104.0f, 165.0f, totalWidth * 0.19f);
            c.statusW = juce::jlimit (76.0f, 108.0f, totalWidth * 0.14f);
            const float rem = std::max (0.0f, totalWidth - c.partW - c.deviceW - c.statusW);

            constexpr float perReading = 58.0f;
            if (rem >= 5.0f * perReading)
            {
                c.termsW = rem * 0.63f;
                c.biasW = rem - c.termsW;
            }
            else if (rem >= 2.0f * perReading)
            {
                c.termsW = 0.0f;
                c.biasW = rem;
            }
            else
            {
                c.termsW = c.biasW = 0.0f;
                c.statusW += rem;
            }
            return c;
        }

        /** The first of these that fits the width in the font, else nothing: a heading's
            wording from the fullest to the barest. */
        juce::String fitting (std::initializer_list<juce::String> wordings, const juce::Font& font, float width)
        {
            for (const auto& wording : wordings)
                if (juce::GlyphArrangement::getStringWidth (font, wording) <= width)
                    return wording;
            return {};
        }

        bool isActiveSemiconductorOrTube (const juce::String& kind)
        {
            return kind == "TRIODE" || kind == "PENTODE" || kind == "BJT"
                || kind == "JFET" || kind == "MOSFET" || kind == "OP-AMP";
        }

        juce::String compactStatusNote (const juce::String& note)
        {
            if (note.isEmpty())
                return "OK";
            if (note == "GRID CONDUCTION")
                return "GRID COND.";
            return note;
        }

        void drawStackedReadings (juce::Graphics& g, juce::Rectangle<float> area,
                                  const std::vector<Bench::BiasReading>& readings,
                                  int minSlots, juce::Colour valueColour)
        {
            if (readings.empty() || area.getWidth() < 24.0f)
                return;

            const int slots = std::max (minSlots, static_cast<int> (readings.size()));
            const float slotW = area.getWidth() / static_cast<float> (slots);
            const auto keyFont = Ui::spaced (Ui::medium (6.2f), 0.6f);
            const auto valFont = Ui::mono (7.5f);

            for (size_t i = 0; i < readings.size(); ++i)
            {
                const juce::Rectangle<float> slot (area.getX() + static_cast<float> (i) * slotW,
                                                   area.getY() + 3.0f,
                                                   slotW - 4.0f,
                                                   area.getHeight() - 6.0f);
                const auto topHalf = slot.withHeight (slot.getHeight() * 0.44f);
                const auto botHalf = slot.withTrimmedTop (slot.getHeight() * 0.44f);

                g.setColour (Theme::phDim());
                g.setFont (keyFont);
                g.drawText (readings[i].key.toUpperCase(), topHalf.toNearestInt(), juce::Justification::centredLeft, true);

                g.setColour (valueColour);
                g.setFont (valFont);
                g.drawText (Bench::formatVolts (readings[i].volts), botHalf.toNearestInt(), juce::Justification::centredLeft, true);
            }
        }
    } // namespace

    //==========================================================================
    juce::Colour BenchPlot::colourFor (int order)
    {
        switch (order)
        {
            case 1: return Theme::accent();
            case 2: return Theme::phInk();
            default: return Theme::traceColour (juce::jlimit (1, 8, order + 1));
        }
    }

    void BenchPlot::setResult (std::shared_ptr<const Bench::Result> r)
    {
        result = std::move (r);
        fitRange();
        repaint();
    }

    void BenchPlot::setLiveShown (bool shouldBeShown)
    {
        if (liveShown == shouldBeShown)
            return;

        liveShown = shouldBeShown;
        fitRange();
        repaint();
    }

    void BenchPlot::setOverlays (std::vector<Overlay> o)
    {
        overlays = std::move (o);
        fitRange();
        repaint();
    }

    const Bench::Result* BenchPlot::axisResult() const noexcept
    {
        if (result != nullptr && result->ok())
            return result.get();

        for (const auto& overlay : overlays)
            if (overlay.result != nullptr && overlay.result->ok())
                return overlay.result.get();

        return nullptr;
    }

    void BenchPlot::setCursor (double hz)
    {
        if (! juce::exactlyEqual (hz, cursorHz))
        {
            cursorHz = hz;
            repaint();
        }
    }

    juce::Rectangle<float> BenchPlot::plotArea() const
    {
        return getLocalBounds().toFloat().withTrimmedLeft (42.0f).withTrimmedRight (14.0f)
                                         .withTrimmedTop (10.0f).withTrimmedBottom (22.0f);
    }

    double BenchPlot::getVisibleFromHz() const noexcept
    {
        const auto* r = axisResult();
        const double from = r != nullptr ? r->settings.fromHz : 20.0;
        const double to = r != nullptr ? r->settings.toHz : 20000.0;
        return from * std::pow (to / from, frequencyLo);
    }

    double BenchPlot::getVisibleToHz() const noexcept
    {
        const auto* r = axisResult();
        const double from = r != nullptr ? r->settings.fromHz : 20.0;
        const double to = r != nullptr ? r->settings.toHz : 20000.0;
        return from * std::pow (to / from, frequencyHi);
    }

    void BenchPlot::setFrequencyView (double lo, double hi)
    {
        frequencyLo = juce::jlimit (0.0, 1.0, lo);
        frequencyHi = juce::jlimit (frequencyLo, 1.0, hi);
        repaint();
    }

    void BenchPlot::setValueView (double lo, double hi)
    {
        valueLo = juce::jlimit (0.0, 1.0, lo);
        valueHi = juce::jlimit (valueLo, 1.0, hi);
        applyValueView();
        repaint();
    }

    void BenchPlot::applyValueView()
    {
        low = fullLow + (fullHigh - fullLow) * valueLo;
        high = fullLow + (fullHigh - fullLow) * valueHi;

        // About five lines whatever the zoom, on round numbers: degrees in steps that divide a
        // right angle, decibels in 1-2-5.
        const double span = std::max (1.0e-6, high - low);
        const auto phaseSteps = { 1.0, 5.0, 10.0, 15.0, 30.0, 45.0, 90.0 };
        const auto dbSteps = { 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0 };

        step = kind == Kind::phase ? 90.0 : 50.0;
        for (const auto candidate : kind == Kind::phase ? phaseSteps : dbSteps)
            if (span / candidate <= 6.0)
            {
                step = candidate;
                break;
            }
    }

    std::vector<double> BenchPlot::frequencyTicks() const
    {
        // 1, 2 and 5 in each decade; 1 to 9 when that leaves too few on a narrow view.
        const double from = getVisibleFromHz(), to = getVisibleToHz();
        std::vector<double> ticks;

        for (const auto* mantissas : { "125", "123456789" })
        {
            ticks.clear();

            for (int decade = static_cast<int> (std::floor (std::log10 (from))); decade <= static_cast<int> (std::ceil (std::log10 (to))); ++decade)
                for (const auto* m = mantissas; *m != 0; ++m)
                {
                    const double hz = (*m - '0') * std::pow (10.0, decade);
                    if (hz >= from * 0.999 && hz <= to * 1.001)
                        ticks.push_back (hz);
                }

            if (ticks.size() >= 4)
                break;
        }

        return ticks;
    }

    float BenchPlot::xFor (double hz) const
    {
        const auto area = plotArea();
        const double from = getVisibleFromHz(), to = getVisibleToHz();
        const double logSpan = juce::jmax (1.0e-12, std::log (to / juce::jmax (1.0e-12, from)));
        return area.getX() + area.getWidth() * static_cast<float> (std::log (juce::jmax (1.0e-12, hz) / juce::jmax (1.0e-12, from)) / logSpan);
    }

    double BenchPlot::hzAt (float x) const
    {
        const auto area = plotArea();
        const double from = getVisibleFromHz(), to = getVisibleToHz();
        const double p = juce::jlimit (0.0, 1.0, static_cast<double> ((x - area.getX()) / juce::jmax (1.0f, area.getWidth())));
        return from * std::pow (to / juce::jmax (1.0e-12, from), p);
    }

    float BenchPlot::yFor (double value) const
    {
        const auto area = plotArea();
        return area.getY() + area.getHeight() * static_cast<float> ((high - value) / juce::jmax (1.0e-12, high - low));
    }

    void BenchPlot::fitRange()
    {
        // The whole range, fitted to the result; what is shown is the part of it the scale
        // bar leaves.
        fitFullRange();
        fullLow = low;
        fullHigh = high;
        applyValueView();
    }

    void BenchPlot::fitFullRange()
    {
        if (kind == Kind::phase)
        {
            // A turn either way of zero, where the unwrapped phase sits; further only for a
            // circuit whose phase really runs further, on whole quarter turns.
            low = -360.0;
            high = 360.0;
            step = 90.0;

            const auto widen = [this] (const Bench::Result& r)
            {
                for (const auto degrees : r.phaseDegrees)
                    if (CircuitComponents::Finite::isFinite (degrees))
                    {
                        low = std::min (low, std::floor (degrees / 90.0) * 90.0);
                        high = std::max (high, std::ceil (degrees / 90.0) * 90.0);
                    }
            };

            if (result != nullptr && (liveShown || overlays.empty()))
                widen (*result);
            for (const auto& overlay : overlays)
                if (overlay.result != nullptr)
                    widen (*overlay.result);

            return;
        }

        double lowest = std::numeric_limits<double>::max();
        double highest = std::numeric_limits<double>::lowest();

        const auto take = [&] (const Bench::Result& r, bool linearOnly)
        {
            for (size_t n = 0; n < r.levelDb.size(); ++n)
            {
                if (linearOnly && n > 0)
                    break;

                for (const auto v : r.levelDb[n])
                    if (CircuitComponents::Finite::isFinite (v))
                    {
                        lowest = std::min (lowest, v);
                        highest = std::max (highest, v);
                    }
            }
        };

        if (result != nullptr && (liveShown || overlays.empty()))
            take (*result, kind == Kind::magnitude);
        for (const auto& overlay : overlays)
            if (overlay.result != nullptr)
                take (*overlay.result, true);

        if (lowest > highest)
        {
            low = -20.0;
            high = 40.0;
            step = 10.0;
            return;
        }

        if (kind == Kind::magnitude)
        {
            step = 10.0;
            high = std::ceil (highest / step) * step;
            low = std::min (high - 30.0, std::floor (lowest / step) * step);
            if (high - low > 80.0)
                step = 20.0;
        }
        else
        {
            step = 20.0;
            high = std::ceil (highest / step) * step;
            low = high - 100.0;
        }
    }

    void BenchPlot::paint (juce::Graphics& g)
    {
        g.setColour (Theme::phWell());
        g.fillRect (getLocalBounds());

        const auto area = plotArea();
        if (area.getWidth() < 30.0f || area.getHeight() < 24.0f)
            return;

        // Grid lines, on the round values the shown range holds.
        const auto levels = [this]
        {
            std::vector<double> v;
            for (double at = std::ceil (low / step - 1.0e-6) * step; at <= high + 1.0e-6; at += step)
                v.push_back (std::abs (at) < step * 1.0e-6 ? 0.0 : at);
            return v;
        }();
        const auto ticks = frequencyTicks();

        g.setColour (Theme::phRule().withAlpha (0.7f));
        for (const auto v : levels)
            g.fillRect (area.getX(), std::round (yFor (v)), area.getWidth(), 1.0f);

        for (const auto hz : ticks)
            g.fillRect (std::round (xFor (hz)), area.getY(), 1.0f, area.getHeight());

        // Axis labels, each with its unit, as the frequencies under the plot are read: on the
        // plot, not in its heading. A decimal only when the step needs one.
        const int decimals = step < 1.0 ? 1 : 0;
        for (const auto v : levels)
        {
            const auto number = decimals > 0 ? juce::String (v, decimals) : juce::String (juce::roundToInt (v));
            const auto label = kind == Kind::phase
                                   ? number + juce::String::fromUTF8 ("\xc2\xb0")
                                   : (v > 0 ? "+" : "") + number + " dB";
            Ui::text (g, label, { 0.0f, yFor (v) - 6.0f, area.getX() - 6.0f, 12.0f }, monoFont(), Theme::phLabel(),
                      juce::Justification::centredRight);
        }

        // Each frequency under its line, unless it would run into the one before: a narrow plot
        // labels every other line, or fewer, rather than writing them over one another.
        {
            float lastRight = -1.0e9f;

            for (const auto hz : ticks)
            {
                const auto label = hz >= 1000.0 ? juce::String (hz / 1000.0, std::fmod (hz, 1000.0) > 0.0 ? 1 : 0) + "K"
                                                : juce::String (juce::roundToInt (hz));
                const float width = juce::GlyphArrangement::getStringWidth (monoFont(), label);
                const float left = xFor (hz) - width * 0.5f;

                if (left < lastRight + 6.0f)
                    continue;

                Ui::text (g, label, { xFor (hz) - 20.0f, area.getBottom() + 4.0f, 40.0f, 14.0f }, monoFont(), Theme::phLabel(),
                          juce::Justification::centred);
                lastRight = left + width;
            }
        }

        // The live result, unless its row has it hidden; hidden with nothing saved shown,
        // the grid stands empty rather than asking for a run there is already.
        const bool live = result != nullptr && result->ok() && liveShown;

        if (! live && overlays.empty())
        {
            if (result != nullptr && result->ok())
                return;

            Ui::text (g, result == nullptr ? "Press RUN to measure the current sheet." : result->error, area,
                      Ui::medium (8.2f), result == nullptr ? Theme::phLabel() : Theme::error(),
                      juce::Justification::centred);
            return;
        }

        g.saveState();
        g.reduceClipRegion (area.toNearestInt());

        // The captures first, under the live curve, each against its own frequencies.
        for (const auto& overlay : overlays)
        {
            if (overlay.result == nullptr || ! overlay.result->ok())
                continue;

            const auto& r = *overlay.result;
            const auto& values = kind == Kind::phase ? r.phaseDegrees : r.levelDb.front();
            juce::Path path;
            bool drawing = false;

            for (size_t i = 0; i < values.size() && i < r.frequencies.size(); ++i)
            {
                if (! CircuitComponents::Finite::isFinite (values[i]))
                {
                    drawing = false;
                    continue;
                }

                const juce::Point<float> p { xFor (r.frequencies[i]), yFor (values[i]) };
                if (drawing)
                    path.lineTo (p);
                else
                    path.startNewSubPath (p);
                drawing = true;
            }

            g.setColour (overlay.colour);
            g.strokePath (path, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved));
        }

        const auto drawCurve = [&] (const std::vector<double>& values, juce::Colour colour, float thickness, int harmonicOrder)
        {
            juce::Path path;
            bool drawing = false;
            bool hasLast = false;
            size_t lastIdx = 0;
            juce::Point<float> lastPt;

            for (size_t i = 0; i < values.size() && i < result->frequencies.size(); ++i)
            {
                if (! CircuitComponents::Finite::isFinite (values[i]))
                {
                    drawing = false;
                    continue;
                }

                const juce::Point<float> p { xFor (result->frequencies[i]), yFor (values[i]) };
                if (drawing)
                {
                    path.lineTo (p);
                }
                else
                {
                    path.startNewSubPath (p);
                }

                drawing = true;
                hasLast = true;
                lastIdx = i;
                lastPt = p;
            }

            g.setColour (colour);
            g.strokePath (path, juce::PathStrokeType (thickness, juce::PathStrokeType::curved));

            // Higher harmonics exist only up to toHz / n (beyond that, n * f exceeds the sweep).
            // Mark the mathematical cutoff with a crisp ring and "Hn" tag so it reads as intentional.
            if (kind == Kind::harmonics && harmonicOrder >= 2 && hasLast && lastIdx + 1 < values.size())
            {
                g.setColour (Theme::phWell());
                g.fillEllipse (lastPt.x - 3.0f, lastPt.y - 3.0f, 6.0f, 6.0f);
                g.setColour (colour);
                g.drawEllipse (lastPt.x - 3.0f, lastPt.y - 3.0f, 6.0f, 6.0f, 1.4f);

                const auto tagY = juce::jlimit (area.getY(), area.getBottom() - 12.0f, lastPt.y - 6.0f);
                const auto tagW = 24.0f;
                const auto tagX = juce::jmin (area.getRight() - tagW, lastPt.x + 6.0f);
                Ui::text (g, "H" + juce::String (harmonicOrder),
                          { tagX, tagY, tagW, 12.0f }, Ui::mono (6.8f), colour, juce::Justification::centredLeft);
            }
        };

        // Without a live result, only the saved ones are drawn. The live one is the accent on
        // both plots, as its row in the responses is.
        if (live && kind == Kind::phase)
            drawCurve (result->phaseDegrees, Theme::accent(), 1.5f, 1);
        else if (live && kind == Kind::magnitude)
            drawCurve (result->levelDb.front(), Theme::accent(), 2.0f, 1);
        else if (live)
            for (int n = static_cast<int> (result->levelDb.size()); n >= 1; --n)
                if ((shown >> (n - 1)) & 1u)
                    drawCurve (result->levelDb[static_cast<size_t> (n - 1)], colourFor (n), n == 1 ? 2.0f : 1.5f, n);

        if (cursorHz > 0.0)
        {
            const float x = xFor (cursorHz);
            g.setColour (Theme::phInk().withAlpha (0.45f));
            g.fillRect (x, area.getY(), 1.0f, area.getHeight());

            const auto dot = [&] (double value, juce::Colour colour)
            {
                if (CircuitComponents::Finite::isFinite (value))
                {
                    g.setColour (colour);
                    g.fillEllipse (x - 3.5f, yFor (value) - 3.5f, 7.0f, 7.0f);
                }
            };

            for (const auto& overlay : overlays)
                if (overlay.result != nullptr && overlay.result->ok())
                    dot (kind == Kind::phase ? overlay.result->phaseAt (cursorHz) : overlay.result->levelAt (1, cursorHz), overlay.colour);

            if (live && kind == Kind::magnitude)
                dot (result->levelAt (1, cursorHz), Theme::accent());
            else if (live && kind == Kind::phase)
                dot (result->phaseAt (cursorHz), Theme::accent());
            else if (live)
                for (int n = 1; n <= static_cast<int> (result->levelDb.size()); ++n)
                    if ((shown >> (n - 1)) & 1u)
                        dot (result->levelAt (n, cursorHz), colourFor (n));
        }

        g.restoreState();
    }

    void BenchPlot::mouseMove (const juce::MouseEvent& e)
    {
        const bool inside = plotArea().contains (e.position) && axisResult() != nullptr;
        const double hz = inside ? hzAt (e.position.x) : 0.0;

        if (onCursorMoved)
            onCursorMoved (hz);
        else
            setCursor (hz);
    }

    void BenchPlot::mouseExit (const juce::MouseEvent&)
    {
        if (onCursorMoved)
            onCursorMoved (0.0);
        else
            setCursor (0.0);
    }

    //==========================================================================
    OperatingPointTable::OperatingPointTable (Mode m) : mode (m)
    {
        content.mode = m;
        content.onPoint = [this] (const Bench::OnSheet& on)
        {
            if (onPoint != nullptr)
                onPoint (on);
        };
        content.onChoose = [this] (const Bench::OnSheet& on)
        {
            if (onChoose != nullptr)
                onChoose (on);
        };
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setWantsKeyboardFocus (false);
        addAndMakeVisible (viewport);
    }

    void OperatingPointTable::setResult (std::shared_ptr<const Bench::OperatingPointResult> r)
    {
        content.hovered = content.chosen = -1;
        content.report();
        result = std::move (r);
        content.result = result;
        updateContentSize();
        repaint();
        content.repaint();
    }

    void OperatingPointTable::setWarningsOnly (bool only)
    {
        if (warningsOnly == only)
            return;

        content.hovered = content.chosen = -1;
        content.report();
        warningsOnly = only;
        content.warningsOnly = only;
        updateContentSize();
        repaint();
        content.repaint();
    }

    void OperatingPointTable::updateContentSize()
    {
        int rows = 0;

        if (result != nullptr && result->ok())
        {
            if (mode == Mode::nodes)
                rows = static_cast<int> (result->nodes.size());
            else if (warningsOnly)
            {
                for (const auto& d : result->devices)
                    if (d.warning)
                        ++rows;
            }
            else
                rows = static_cast<int> (result->devices.size());
        }

        // The rows run the whole width, and stop short of a scrollbar only when there is one:
        // getMaximumVisibleWidth() always leaves room for it, which left a chosen row's fill
        // short of the table's edge.
        const int rowH = mode == Mode::nodes ? opNodeRowHeight : opDeviceRowHeight;
        const bool scrolls = rows * rowH > viewport.getHeight();
        const int w = juce::jmax (1, scrolls ? viewport.getMaximumVisibleWidth() : viewport.getWidth());
        const int h = juce::jmax (viewport.getHeight(), rows * rowH);
        content.setSize (w, h);
    }

    void OperatingPointTable::resized()
    {
        viewport.setBounds (getLocalBounds().withTrimmedTop (opColHeaderHeight));
        updateContentSize();
    }

    void OperatingPointTable::paint (juce::Graphics& g)
    {
        g.setColour (Theme::phWell());
        g.fillRect (getLocalBounds());

        const auto hdr = getLocalBounds().removeFromTop (opColHeaderHeight).toFloat();
        g.setColour (Theme::phControl());
        g.fillRect (hdr);
        g.setColour (Theme::phRule());
        g.fillRect (hdr.getX(), hdr.getBottom() - 1.0f, hdr.getWidth(), 1.0f);

        const auto font = Ui::spaced (Ui::medium (6.8f), 1.1f);
        auto cols = hdr.reduced (12.0f, 0.0f);
        if (viewport.getVerticalScrollBar().isVisible())
            cols.removeFromRight (static_cast<float> (viewport.getScrollBarThickness()));

        if (mode == Mode::nodes)
        {
            const float roleW = 64.0f;
            const float voltW = 88.0f;
            const float netW = std::max (60.0f, cols.getWidth() - roleW - voltW - 12.0f);

            Ui::text (g, "NET", cols.removeFromLeft (netW), font, Theme::phDim());
            Ui::text (g, "DC VOLTAGE", cols.removeFromLeft (voltW), font, Theme::phDim(), juce::Justification::centredRight);
            cols.removeFromLeft (12.0f);
            Ui::text (g, "ROLE", cols, font, Theme::phDim(), juce::Justification::centredRight);
        }
        else
        {
            const auto c = computeDeviceColumns (cols.getWidth());
            Ui::text (g, "PART", cols.removeFromLeft (c.partW), font, Theme::phDim());
            Ui::text (g, "DEVICE", cols.removeFromLeft (c.deviceW), font, Theme::phDim());
            if (c.termsW > 0.0f)
                Ui::text (g, "TERMINALS", cols.removeFromLeft (c.termsW), font, Theme::phDim());
            if (c.biasW > 0.0f)
                Ui::text (g, "BIAS", cols.removeFromLeft (c.biasW), font, Theme::phDim());
            Ui::text (g, "STATUS", cols, font, Theme::phDim(), juce::Justification::centredRight);
        }
    }

    void OperatingPointTable::clearChoice()
    {
        if (content.chosen < 0)
            return;

        content.chosen = -1;
        content.repaint();
    }

    void OperatingPointTable::chooseRow (int row)
    {
        content.chosen = row;
        content.repaint();

        if (row < 0)
            return;

        const int rowH = mode == Mode::nodes ? opNodeRowHeight : opDeviceRowHeight;
        const int top = row * rowH;
        const int shownTop = viewport.getViewPositionY();
        const int shownHeight = viewport.getViewHeight();

        if (top < shownTop)
            viewport.setViewPosition (0, top);
        else if (top + rowH > shownTop + shownHeight)
            viewport.setViewPosition (0, top + rowH - shownHeight);
    }

    int OperatingPointTable::rowOfElement (int elementId) const
    {
        if (result == nullptr || ! result->ok() || mode != Mode::devices)
            return -1;

        int shown = 0;
        for (const auto& d : result->devices)
        {
            if (warningsOnly && ! d.warning)
                continue;

            if (d.elementId == elementId)
                return shown;

            ++shown;
        }

        return -1;
    }

    Bench::OnSheet OperatingPointTable::Content::onSheetAt (int row) const
    {
        if (result == nullptr || ! result->ok() || row < 0)
            return {};

        if (mode == Mode::nodes)
        {
            if (! juce::isPositiveAndBelow (row, static_cast<int> (result->nodes.size())))
                return {};

            const auto& node = result->nodes[static_cast<size_t> (row)];
            return { node.elementIds, node.wireIds };
        }

        int shown = 0;
        for (const auto& d : result->devices)
        {
            if (warningsOnly && ! d.warning)
                continue;

            if (shown++ == row)
                return { { d.elementId }, {} };
        }

        return {};
    }

    int OperatingPointTable::Content::rowAt (int y) const
    {
        if (y < 0 || result == nullptr || ! result->ok())
            return -1;

        const int rowH = mode == Mode::nodes ? opNodeRowHeight : opDeviceRowHeight;
        const int row = y / rowH;

        if (mode == Mode::nodes)
            return juce::isPositiveAndBelow (row, static_cast<int> (result->nodes.size())) ? row : -1;

        if (! warningsOnly)
            return juce::isPositiveAndBelow (row, static_cast<int> (result->devices.size())) ? row : -1;

        int shown = 0;
        for (const auto& d : result->devices)
            if (d.warning && shown++ == row)
                return row;

        return -1;
    }

    void OperatingPointTable::Content::report()
    {
        if (onPoint != nullptr)
            onPoint (onSheetAt (hovered >= 0 ? hovered : chosen));
    }

    void OperatingPointTable::Content::setHovered (int row)
    {
        if (row == hovered)
            return;

        hovered = row;
        repaint();
        report();
    }

    void OperatingPointTable::Content::mouseMove (const juce::MouseEvent& e)
    {
        setHovered (rowAt (e.y));
    }

    void OperatingPointTable::Content::mouseExit (const juce::MouseEvent&)
    {
        setHovered (-1);
    }

    void OperatingPointTable::Content::mouseDown (const juce::MouseEvent& e)
    {
        // A click shows the row on the sheet; a click on the row shown puts it away.
        const int row = rowAt (e.y);
        chosen = row == chosen ? -1 : row;

        if (onChoose != nullptr)
            onChoose (onSheetAt (chosen));

        repaint();
        report();
    }

    void OperatingPointTable::Content::paint (juce::Graphics& g)
    {
        g.setColour (Theme::phWell());
        g.fillRect (getLocalBounds());

        if (result == nullptr)
        {
            Ui::text (g, "Press ANALYSE to compute the DC operating point.", getLocalBounds().toFloat().withHeight (84.0f),
                      Ui::medium (8.0f), Theme::phDim(), juce::Justification::centred);
            return;
        }

        if (! result->ok())
        {
            Ui::text (g, result->error, getLocalBounds().toFloat().withHeight (84.0f),
                      Ui::medium (8.0f), Theme::error(), juce::Justification::centred);
            return;
        }

        int row = 0;

        if (mode == Mode::nodes)
        {
            if (result->nodes.empty())
            {
                Ui::text (g, "No non-ground nodes found.", getLocalBounds().toFloat().withHeight (84.0f),
                          Ui::medium (8.0f), Theme::phDim(), juce::Justification::centred);
                return;
            }

            const auto mono = Ui::mono (7.6f);
            const auto roleFont = Ui::spaced (Ui::medium (6.6f), 0.9f);

            for (const auto& node : result->nodes)
            {
                const auto r = juce::Rectangle<float> (0.0f, static_cast<float> (row * opNodeRowHeight),
                                                       static_cast<float> (getWidth()), static_cast<float> (opNodeRowHeight));
                if (node.isRail)
                {
                    g.setColour (Theme::accent().withAlpha (0.06f));
                    g.fillRect (r);
                    g.setColour (Theme::accent());
                    g.fillRect (r.getX(), r.getY(), 2.0f, r.getHeight() - 1.0f);
                }
                else if (row % 2 == 1)
                {
                    g.setColour (Theme::phTile().withAlpha (0.35f));
                    g.fillRect (r);
                }

                if (row == hovered || row == chosen)
                {
                    g.setColour (Theme::selected().withAlpha (row == chosen ? 0.22f : 0.12f));
                    g.fillRect (r);
                }

                g.setColour (Theme::phRule().withAlpha (0.45f));
                g.fillRect (r.getX(), r.getBottom() - 1.0f, r.getWidth(), 1.0f);

                auto cols = r.reduced (12.0f, 0.0f);
                const float roleW = 64.0f;
                const float voltW = 88.0f;
                const float netW = std::max (60.0f, cols.getWidth() - roleW - voltW - 12.0f);

                // What is on the net, not the engine's "n3".
                g.setColour (node.isRail || row == hovered || row == chosen ? Theme::phInk() : Theme::phLabel());
                g.setFont (Ui::medium (7.8f));
                g.drawText (node.description.isNotEmpty() ? node.description : node.name,
                            cols.removeFromLeft (netW).withTrimmedRight (8.0f).toNearestInt(), juce::Justification::centredLeft, true);

                Ui::text (g, Bench::formatVolts (node.volts), cols.removeFromLeft (voltW), mono,
                          node.isRail ? Theme::accent() : Theme::phInk(), juce::Justification::centredRight);
                cols.removeFromLeft (12.0f);

                const juce::String role = node.isRail ? "RAIL"
                                        : node.name == "out" ? "OUTPUT"
                                        : node.name == "in"  ? "INPUT"
                                                             : "NET";
                Ui::text (g, role, cols, roleFont,
                          node.isRail ? Theme::accent() : (node.name == "out" || node.name == "in" ? Theme::phInk() : Theme::phDim()),
                          juce::Justification::centredRight);
                ++row;
            }
            return;
        }

        // Mode::devices — aligned multi-column Swiss DC bias table.
        const auto partFont = Ui::mono (8.0f);
        const auto modelFont = Ui::medium (7.8f);
        const auto kindFont = Ui::spaced (Ui::medium (6.2f), 0.7f);
        const auto badgeFont = Ui::spaced (Ui::bold (6.4f), 0.7f);

        for (const auto& d : result->devices)
        {
            if (warningsOnly && ! d.warning)
                continue;

            const auto r = juce::Rectangle<float> (0.0f, static_cast<float> (row * opDeviceRowHeight),
                                                   static_cast<float> (getWidth()), static_cast<float> (opDeviceRowHeight));
            if (d.warning)
            {
                g.setColour (Theme::warning().withAlpha (0.10f));
                g.fillRect (r);
            }
            else if (row % 2 == 1)
            {
                g.setColour (Theme::phTile().withAlpha (0.35f));
                g.fillRect (r);
            }

            if (row == hovered || row == chosen)
            {
                g.setColour (Theme::selected().withAlpha (row == chosen ? 0.22f : 0.12f));
                g.fillRect (r);
            }

            // Crisp 2px left category/status indicator stripe.
            g.setColour (d.warning ? Theme::warning()
                                   : isActiveSemiconductorOrTube (d.kind) ? Theme::accent()
                                                                          : Theme::phRule());
            g.fillRect (r.getX(), r.getY(), 2.0f, r.getHeight() - 1.0f);

            g.setColour (Theme::phRule().withAlpha (0.45f));
            g.fillRect (r.getX(), r.getBottom() - 1.0f, r.getWidth(), 1.0f);

            auto cols = r.reduced (12.0f, 0.0f);
            const auto c = computeDeviceColumns (cols.getWidth());

            // 1. PART designator
            g.setColour (Theme::phInk());
            g.setFont (partFont);
            g.drawText (d.designator, cols.removeFromLeft (c.partW).withTrimmedRight (6.0f).toNearestInt(),
                        juce::Justification::centredLeft, true);

            // 2. DEVICE (model on top, kind sub-label beneath)
            auto devArea = cols.removeFromLeft (c.deviceW).withTrimmedRight (8.0f).reduced (0.0f, 3.0f);
            if (d.model.isNotEmpty())
            {
                g.setColour (Theme::phInk());
                g.setFont (modelFont);
                g.drawText (d.model, devArea.withHeight (devArea.getHeight() * 0.54f).toNearestInt(),
                            juce::Justification::centredLeft, true);

                g.setColour (Theme::phDim());
                g.setFont (kindFont);
                g.drawText (d.kind, devArea.withTrimmedTop (devArea.getHeight() * 0.54f).toNearestInt(),
                            juce::Justification::centredLeft, true);
            }
            else
            {
                g.setColour (Theme::phLabel());
                g.setFont (modelFont);
                g.drawText (d.kind, devArea.toNearestInt(), juce::Justification::centredLeft, true);
            }

            // 3. TERMINALS (aligned stacked key-over-value slots), where there is room
            if (c.termsW > 0.0f)
                drawStackedReadings (g, cols.removeFromLeft (c.termsW).withTrimmedRight (8.0f),
                                     d.terminals, 3, Theme::phInk());

            // 4. BIAS deltas (aligned stacked key-over-value slots), where there is room
            if (c.biasW > 0.0f)
                drawStackedReadings (g, cols.removeFromLeft (c.biasW).withTrimmedRight (8.0f),
                                     d.deltas, 2, d.warning ? Theme::warning() : Theme::phLabel());

            // 5. STATUS badge
            const auto badgeText = compactStatusNote (d.note);
            const auto badgeRect = cols.withSizeKeepingCentre (std::min (cols.getWidth(), 80.0f), 19.0f)
                                       .withRightX (cols.getRight());
            if (d.warning)
            {
                g.setColour (Theme::warning().withAlpha (0.16f));
                g.fillRect (badgeRect);
                g.setColour (Theme::warning().withAlpha (0.75f));
                g.drawRect (badgeRect, 1.0f);
                g.setColour (Theme::warning());
                g.setFont (badgeFont);
                g.drawText (badgeText, badgeRect.toNearestInt(), juce::Justification::centred, true);
            }
            else
            {
                g.setColour (badgeText == "OK" ? Theme::phDim() : Theme::phLabel());
                g.setFont (badgeFont);
                g.drawText (badgeText, badgeRect.toNearestInt(), juce::Justification::centredRight, true);
            }

            ++row;
        }

        if (row == 0)
        {
            const juce::String empty = warningsOnly
                                           ? "No warnings."
                                           : "No active devices or polarised capacitors on the sheet.";
            Ui::text (g, empty, getLocalBounds().toFloat().withHeight (84.0f),
                      Ui::medium (8.0f), Theme::phDim(), juce::Justification::centred);
        }
    }

    //==========================================================================
    struct TestPage::Runner : juce::Thread
    {
        /** The page is held by a SafePointer made here, on the message thread: a SafePointer
            registers with the component, which is not safe to do from the worker. The progress
            it writes is the page's, which outlives the thread (the page stops it on the way out).
            `s` carries the knobs on its parts (`KnobPositions::stampInto`). */
        Runner (TestPage& p, Tab t, uint64_t gen, std::unique_ptr<SchematicModel::Schematic> s, double rate,
                Bench::Settings set)
            : juce::Thread ("Celine bench"), page (&p), progress (&p.progress), tab (t), generation (gen), schematic (std::move (s)),
              sampleRate (rate), settings (set)
        {
        }

        void run() override
        {
            auto result = std::make_shared<const Bench::Result> (Bench::measure (
                *schematic, {}, sampleRate, settings, progress, [this] { return threadShouldExit(); }));

            if (threadShouldExit())
                return;

            juce::MessageManager::callAsync ([safe = page, result, t = tab, gen = generation]
            {
                if (safe != nullptr)
                    safe->finished (result, t, gen);
            });
        }

        juce::Component::SafePointer<TestPage> page;
        std::atomic<float>* progress;
        Tab tab;
        uint64_t generation;
        std::unique_ptr<SchematicModel::Schematic> schematic;
        double sampleRate;
        Bench::Settings settings;
    };

    //==========================================================================
    TestPage::TestPage (PluginProcessor& p) : processorRef (p)
    {
        setWantsKeyboardFocus (false);

        tabBar.setStyle (TabBar::Style::SubNav);
        tabBar.setItems ({
            { "SWEEP",           "Linear magnitude and phase response" },
            { "HAMMERSTEIN",     "Harmonic orders separated by synchronised sweep" },
            { "WAVEFORM",        "Run a simple signal through the circuit and visualise the output" },
            { "OPERATING POINT", "DC bias points, node voltages, and polarity checks", "OP POINT" }
        });
        tabBar.setSelected (0, juce::dontSendNotification);
        tabBar.onSelect = [this] (int index)
        {
            showTab (static_cast<Tab> (juce::jlimit (0, 3, index)));
        };
        addAndMakeVisible (tabBar);

        // Exact LEAN NumberBox controls: vertical drag, Shift fine, double-click reset, right-click manual entry.
        levelBox.onChange = [this] (float v) { currentSettings.levelDbu = LevelUnit::fromShown (static_cast<double> (v), getLevelUnit()); };

        // What the levels read in, beside SWEEP SETTINGS and WAVEFORM's SIGNAL: dBu, the
        // studio's; dB of full scale, the plugin's own; or a sine's peak volts, what the
        // circuit sees. Each names the same level at the circuit's input.
        unitChooser.setWantsKeyboardFocus (false);
        unitChooser.onClick = [this]
        {
            LevelUnit::showMenu (unitChooser, getLevelUnit(), [safe = juce::Component::SafePointer<TestPage> (this)] (LevelUnit::Unit unit)
            {
                if (safe != nullptr)
                    safe->setLevelUnit (unit);
            });
        };
        addAndMakeVisible (unitChooser);
        refreshLevelUnit();

        fromBox.setRange (10.0f, 200.0f, 20.0f, 0, "HZ");
        fromBox.setValue (static_cast<float> (currentSettings.fromHz));
        fromBox.onChange = [this] (float v) { currentSettings.fromHz = static_cast<double> (v); };
        fromBox.setTooltip ("Sweep start frequency");

        toBox.setRange (2000.0f, 22000.0f, 20000.0f, 0, "HZ");
        toBox.setValue (static_cast<float> (currentSettings.toHz));
        toBox.onChange = [this] (float v) { currentSettings.toHz = static_cast<double> (v); };
        toBox.setTooltip ("Sweep end frequency");

        lengthBox.setRange (0.5f, 10.0f, 2.0f, 1, "S");
        lengthBox.setValue (static_cast<float> (currentSettings.seconds));
        lengthBox.onChange = [this] (float v) { currentSettings.seconds = static_cast<double> (v); };
        lengthBox.setTooltip ("Sweep duration in seconds. Longer sweeps improve harmonic separation");

        ordersBox.setRange (2.0f, 8.0f, 5.0f, 0, {});
        ordersBox.setValue (static_cast<float> (currentSettings.orders));
        ordersBox.onChange = [this] (float v) { currentSettings.orders = juce::roundToInt (v); };
        ordersBox.setTooltip ("Number of harmonic orders to separate, including the fundamental");

        for (auto* box : { &levelBox, &fromBox, &toBox, &lengthBox, &ordersBox })
            addAndMakeVisible (*box);

        for (int i = 0; i < 8; ++i)
        {
            auto toggle = std::make_unique<Ui::Toggle> ("H" + juce::String (i + 1));
            toggle->setGlyph ("H" + juce::String (i + 1));
            toggle->setClickingTogglesState (true);
            toggle->setToggleState (true, juce::dontSendNotification);
            toggle->onClick = [this, i]
            {
                const unsigned bit = 1u << static_cast<unsigned> (i);
                if (orderToggles[static_cast<size_t> (i)]->getToggleState())
                    ordersShown |= bit;
                else
                    ordersShown &= ~bit;

                harmonics.setOrdersShown (ordersShown);
                refreshReadouts();
            };
            addAndMakeVisible (*toggle);
            orderToggles[static_cast<size_t> (i)] = std::move (toggle);
        }

        opFilterBar.setStyle (TabBar::Style::SubNav);
        opFilterBar.setItems ({
            { "ALL",      "Show all active parts and polarised capacitors" },
            { "WARNINGS", "Show only parts with warnings" }
        });
        opFilterBar.setSelected (0, juce::dontSendNotification);
        opFilterBar.onSelect = [this] (int index)
        {
            opDevicesTable.setWarningsOnly (index == 1);
            opDevicesTable.chooseRow (inspectedElement > 0 ? opDevicesTable.rowOfElement (inspectedElement) : -1);
        };
        addAndMakeVisible (opFilterBar);

        runButton.getProperties().set (primaryButtonProperty, true);
        runButton.setColour (juce::TextButton::buttonColourId, Theme::accent());
        runButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        runButton.setWantsKeyboardFocus (false);
        runButton.onClick = [this] { run(); };
        addAndMakeVisible (runButton);

        // LIVE, on WAVEFORM and OPERATING POINT: whether they follow the sheet and the knobs.
        liveToggle.setGlyph ("LIVE");
        liveToggle.setClickingTogglesState (false);
        liveToggle.setWantsKeyboardFocus (false);
        liveToggle.setToggleState (isLive(), juce::dontSendNotification);
        liveToggle.setTooltip ("Automatically update this tab when knobs, settings, or the schematic change");
        liveToggle.onClick = [this] { setLive (! isLive()); };
        addChildComponent (liveToggle);
        syncOperatingPointWatch();

        for (auto* plot : { &magnitude, &phase, &harmonics })
        {
            plot->onCursorMoved = [this] (double hz)
            {
                for (auto* other : { &magnitude, &phase, &harmonics })
                    other->setCursor (hz);
                responsesPanel.setCursor (hz);

                refreshReadouts();
            };
            addAndMakeVisible (*plot);
        }

        // The zoom. The frequency bar moves every plot's frequency axis together, so a
        // magnitude and its phase always line up; each scale bar its own plot's scale.
        frequencyBar.setTooltip ("Frequency range shown");
        frequencyBar.onChange = [this] (double lo, double hi)
        {
            for (auto* plot : { &magnitude, &phase, &harmonics })
                plot->setFrequencyView (lo, hi);
        };
        addAndMakeVisible (frequencyBar);

        addChildComponent (responsesPanel);
        responsesPanel.onChanged = [this]
        {
            refreshResponses();
            refreshReadouts();
        };
        responsesPanel.onClear = [this] { clearSweep(); };
        responsesPanel.suggestName = [this] (const Bench::Result& r)
        {
            const auto name = processorRef.presetName.trim();
            auto base = name.isNotEmpty() ? name : juce::String ("Untitled sheet");
            if (r.controlSummary.isNotEmpty())
                base << " " << r.controlSummary;
            return base;
        };
        responsesPanel.describe = [this] (const Bench::Result& r)
        {
            juce::String text = LevelUnit::format (r.settings.levelDbu, getLevelUnit());
            if (r.heldSamples > 0)
                text << "  |  " << r.heldSamples << " HELD";
            return text;
        };
        refreshResponses();

        addChildComponent (waveformView);
        waveformView.onStatusChanged = [this]
        {
            refreshStatus();
            repaint();
        };

        for (auto [bar, plot, what] : { std::tuple { &magnitudeBar, &magnitude, "Magnitude range shown" },
                                        std::tuple { &phaseBar, &phase, "Phase range shown" },
                                        std::tuple { &harmonicsBar, &harmonics, "Harmonic level range shown" } })
        {
            bar->setTooltip (what);
            bar->onChange = [target = plot] (double lo, double hi) { target->setValueView (lo, hi); };
            addAndMakeVisible (*bar);
        }

        addAndMakeVisible (opDevicesTable);
        addAndMakeVisible (opNodesTable);
        addChildComponent (opInspector);

        for (auto* table : { &opDevicesTable, &opNodesTable })
        {
            // The row under the pointer, else the one clicked, in either table.
            table->onPoint = [this] (const Bench::OnSheet& on)
            {
                if (onHighlight != nullptr)
                    onHighlight (on.empty() ? chosenOnSheet : on);
            };

            // One row shown at a time, across both tables, and inspected.
            table->onChoose = [this, table] (const Bench::OnSheet& on)
            {
                (table == &opDevicesTable ? opNodesTable : opDevicesTable).clearChoice();
                chosenOnSheet = on;

                inspectedElement = -1;
                inspectedNet = {};

                if (const int row = table->getChosenRow(); row >= 0 && opResult != nullptr)
                {
                    if (table == &opNodesTable && juce::isPositiveAndBelow (row, static_cast<int> (opResult->nodes.size())))
                        inspectedNet = opResult->nodes[static_cast<size_t> (row)].name;
                    else if (table == &opDevicesTable && ! on.elementIds.empty())
                        inspectedElement = on.elementIds.front();
                }

                inspectedChanged();

                if (! on.empty() && onShow != nullptr)
                    onShow (on);
            };
        }
        showTab (Tab::sweep);
    }

    TestPage::~TestPage()
    {
        operatingPointWatch.stopTimer();
        stop();
    }

    void TestPage::stop()
    {
        operatingPointWatch.stopTimer();
        ++runGeneration;
        if (runner != nullptr)
        {
            runner->stopThread (10000);
            runner.reset();
        }

        waveformView.stop();
        stopTimer();
    }

    void TestPage::syncOperatingPointWatch()
    {
        const bool shouldRun = isVisible() && isLive() && tab == Tab::operatingPoint;
        if (shouldRun)
        {
            if (! operatingPointWatch.isTimerRunning())
                operatingPointWatch.startTimerHz (15);
        }
        else
        {
            operatingPointWatch.stopTimer();
        }
    }

    void TestPage::clearSweep()
    {
        // Only the sweep's own run: a measurement under way goes on, and HAMMERSTEIN keeps its.
        results[static_cast<size_t> (Tab::sweep)] = nullptr;
        responsesPanel.setLive (nullptr);
        magnitude.setResult (nullptr);
        phase.setResult (nullptr);
        refreshResponses();

        if (runner == nullptr)
            refreshStatus();

        refreshReadouts();
        repaint();
    }

    void TestPage::refreshResponses()
    {
        std::vector<BenchPlot::Overlay> overlays;
        for (const auto& c : processorRef.savedResponses)
            if (c.shown && c.result != nullptr)
                overlays.push_back ({ c.result, Theme::traceColour (c.colour) });

        magnitude.setOverlays (overlays);
        phase.setOverlays (std::move (overlays));
        magnitude.setLiveShown (responsesPanel.isLiveShown());
        phase.setLiveShown (responsesPanel.isLiveShown());
    }

    void TestPage::pickOnSheet (int elementId, int wireId)
    {
        if (tab != Tab::operatingPoint || opResult == nullptr || ! opResult->ok())
            return;

        inspectedElement = -1;
        inspectedNet = {};

        if (elementId > 0)
        {
            // A drawn Node is a name for its net: picked, it is the net. Read from the analysis,
            // not the drawing, which a host may be rewriting on another thread.
            const auto* part = opResult->findPart (elementId);

            if (part != nullptr && part->type == SchematicModel::ElementType::Node
                && ! part->pins.empty() && opResult->nodeNamed (part->pins.front().netName) >= 0)
                inspectedNet = part->pins.front().netName;
            else if (part != nullptr)
                inspectedElement = elementId;
        }
        else if (const int node = wireId > 0 ? opResult->nodeWithWire (wireId) : -1; node >= 0)
        {
            inspectedNet = opResult->nodes[static_cast<size_t> (node)].name;
        }

        applyInspected();
    }

    void TestPage::applyInspected()
    {
        const int node = opResult != nullptr && inspectedNet.isNotEmpty() ? opResult->nodeNamed (inspectedNet) : -1;

        if (node < 0)
            inspectedNet = {};

        if (opResult == nullptr || opResult->findPart (inspectedElement) == nullptr)
            inspectedElement = -1;

        opDevicesTable.chooseRow (inspectedElement > 0 ? opDevicesTable.rowOfElement (inspectedElement) : -1);
        opNodesTable.chooseRow (node);

        if (inspectedElement > 0)
            chosenOnSheet = { { inspectedElement }, {} };
        else if (node >= 0)
            chosenOnSheet = { opResult->nodes[static_cast<size_t> (node)].elementIds, opResult->nodes[static_cast<size_t> (node)].wireIds };
        else
            chosenOnSheet = {};

        if (tab == Tab::operatingPoint && onHighlight != nullptr)
            onHighlight (chosenOnSheet);

        inspectedChanged();
    }

    void TestPage::inspectedChanged()
    {
        const auto inspected = getInspected();
        opInspector.show (inspected.result, inspected.elementId, inspected.node);

        if (onInspectedChanged != nullptr)
            onInspectedChanged();
    }

    TestPage::Inspected TestPage::getInspected() const
    {
        if (tab != Tab::operatingPoint || opResult == nullptr || ! opResult->ok())
            return {};

        return { opResult, inspectedElement, inspectedNet.isNotEmpty() ? opResult->nodeNamed (inspectedNet) : -1 };
    }

    void TestPage::sheetChanged()
    {
        stop();
        waveformView.clear();
        results = {};
        responsesPanel.setLive (nullptr);
        opResult.reset();
        magnitude.setResult (nullptr);
        phase.setResult (nullptr);
        harmonics.setResult (nullptr);
        chosenOnSheet = {};
        inspectedElement = -1;
        inspectedNet = {};
        opDevicesTable.setResult (nullptr);
        opNodesTable.setResult (nullptr);
        status = {};
        runButton.setEnabled (true);
        repaint();

        inspectedChanged();

        // In Live mode, the operating point or the waveform on screen follows the new sheet
        // rather than standing blank.
        if (isVisible() && isLive())
        {
            if (tab == Tab::operatingPoint)
                runOperatingPoint (Analysis::replace);
            else if (tab == Tab::waveform)
                waveformView.run();
        }
    }

    void TestPage::runOperatingPoint (Analysis analysis)
    {
        const auto built = processorRef.copyBuiltSchematic();
        SchematicModel::Schematic copy;
        copy.restoreFromValueTree (built.drawing);
        analysedPositions = KnobPositions::stampInto (processorRef, copy);

        const double hostRate = processorRef.getSampleRate() > 0.0 ? processorRef.getSampleRate() : 48000.0;
        const double rate = hostRate * processorRef.oversamplingFactor;

        auto analysed = std::make_shared<const Bench::OperatingPointResult> (Bench::analyseOperatingPoint (copy, {}, rate));

        // A knob that moved no DC level, on the build already shown: nothing to show again.
        // Only then: the bias is all sameBiasAs compares, so a rebuilt drawing (a part renamed,
        // a wire added) with the same bias would keep its old names and wires.
        const bool sameBuild = opResult != nullptr && analysedBuild == built.build;
        analysedBuild = built.build;

        if (analysis == Analysis::keepIfSameBias && sameBuild && analysed->sameBiasAs (*opResult))
            return;

        opResult = std::move (analysed);
        chosenOnSheet = {};
        opDevicesTable.setResult (opResult);
        opNodesTable.setResult (opResult);

        // What was inspected stays, where the new analysis still has it.
        applyInspected();

        refreshStatus();
        repaint();
    }

    void TestPage::OperatingPointWatch::timerCallback()
    {
        if (! isShownOnPage (page) || page.tab != Tab::operatingPoint || ! page.isLive() || page.opResult == nullptr)
            return;

        // Rebuilt while shown (the host restoring a sheet, the oversampling changed): another
        // circuit, so it replaces what is shown.
        if (page.analysedOnEarlierBuild())
            page.runOperatingPoint (Analysis::replace);
        else if (KnobPositions::movedFrom (page.processorRef, page.analysedPositions))
            page.runOperatingPoint (Analysis::keepIfSameBias);
    }

    bool TestPage::analysedOnEarlierBuild() const noexcept
    {
        return opResult != nullptr && analysedBuild != processorRef.getBuildCount();
    }

    void TestPage::refreshLiveTab()
    {
        if (! isLive())
            return;

        if (tab == Tab::operatingPoint
            && (opResult == nullptr || analysedOnEarlierBuild() || KnobPositions::movedFrom (processorRef, analysedPositions)))
            runOperatingPoint (Analysis::keepIfSameBias);
        else if (tab == Tab::waveform
                 && ((! waveformView.hasResult() && ! waveformView.isRunning()) || waveformView.isStale()))
            waveformView.run();
    }

    void TestPage::visibilityChanged()
    {
        syncOperatingPointWatch();
        // Coming into view from DESIGN, where the circuit may have been rebuilt.
        if (isVisible())
            refreshLiveTab();
    }

    void TestPage::lookAndFeelChanged()
    {
        runButton.setColour (juce::TextButton::buttonColourId, Theme::accent());
        runButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        refreshResponses();
        repaint();
    }

    bool TestPage::isLive() const noexcept
    {
        return processorRef.benchLive;
    }

    void TestPage::setLive (bool shouldBeLive)
    {
        processorRef.benchLive = shouldBeLive;
        liveToggle.setToggleState (shouldBeLive, juce::dontSendNotification);
        syncOperatingPointWatch();
        waveformView.syncKnobWatch();

        // Switched on, the tab shown catches up with the sheet and the knobs at once.
        if (shouldBeLive && tab == Tab::operatingPoint)
            runOperatingPoint (Analysis::replace);
        else if (shouldBeLive && tab == Tab::waveform && ! waveformView.isRunning())
            waveformView.run();
    }

    void TestPage::run()
    {
        if (tab == Tab::operatingPoint)
        {
            runOperatingPoint (Analysis::replace);
            return;
        }

        if (tab == Tab::waveform)
        {
            waveformView.run();
            return;
        }

        stop();

        Bench::Settings settings = currentSettings;
        settings.orders = tab == Tab::sweep ? 1 : juce::jlimit (2, 8, currentSettings.orders);

        auto copy = std::make_unique<SchematicModel::Schematic>();
        copy->restoreFromValueTree (processorRef.copyBuiltSchematic().drawing);
        KnobPositions::stampInto (processorRef, *copy);

        const double hostRate = processorRef.getSampleRate() > 0.0 ? processorRef.getSampleRate() : 48000.0;
        const double rate = hostRate * processorRef.oversamplingFactor;

        progress = 0.0f;
        const uint64_t gen = ++runGeneration;
        runner = std::make_unique<Runner> (*this, tab, gen, std::move (copy), rate, settings);
        runner->startThread();

        runButton.setEnabled (false);
        statusIsError = false;
        startTimerHz (10);
        timerCallback();
    }

    void TestPage::timerCallback()
    {
        if (tab == Tab::sweep || tab == Tab::hammerstein)
        {
            status = "MEASURING " + juce::String (juce::roundToInt (progress.load() * 100.0f)) + "%";
            repaint (statusArea);
        }
    }

    void TestPage::finished (std::shared_ptr<const Bench::Result> r, Tab measured, uint64_t generation)
    {
        if (generation != runGeneration)
            return;

        stopTimer();

        if (runner != nullptr)
        {
            runner->stopThread (1000);
            runner.reset();
        }

        results[static_cast<size_t> (measured)] = r;
        runButton.setEnabled (true);

        if (measured == Tab::sweep)
        {
            responsesPanel.setLive (r);
            refreshResponses();
        }

        showTab (tab);
    }

    void TestPage::refreshStatus()
    {
        // The status line is the shown tab's: its last run, or nothing yet.
        status = {};
        statusIsError = false;

        if (tab == Tab::operatingPoint)
        {
            if (opResult == nullptr)
                return;

            if (! opResult->ok())
            {
                status = opResult->error;
                statusIsError = true;
                return;
            }

            int warnings = 0;
            for (const auto& d : opResult->devices)
                if (d.warning)
                    ++warnings;

            const auto devCount = opResult->devices.size();
            const auto nodeCount = opResult->nodes.size();
            status = (opResult->converged ? juce::String ("DC CONVERGED") : juce::String ("DC DID NOT CONVERGE"))
                   + "  |  " + juce::String (devCount) + (devCount == 1 ? " DEVICE" : " DEVICES")
                   + "  |  " + juce::String (nodeCount) + (nodeCount == 1 ? " NODE" : " NODES");
            if (warnings > 0)
                status << "  |  " << warnings << (warnings == 1 ? " ALERT" : " ALERTS");
            statusIsError = ! opResult->converged || warnings > 0;
            return;
        }

        if (tab == Tab::waveform)
        {
            status = waveformView.getStatus();
            statusIsError = waveformView.isStatusError();
            return;
        }

        if (const auto& r = results[static_cast<size_t> (tab)]; r != nullptr)
        {
            status = r->ok() ? describeRun (*r) : r->error;
            statusIsError = ! r->ok() || r->heldSamples > 0;
        }
    }

    juce::String TestPage::describeRun (const Bench::Result& r) const
    {
        juce::String text = juce::String (r.settings.seconds, 1) + " S AT " + LevelUnit::format (r.settings.levelDbu, getLevelUnit())
                          + "  |  " + juce::String (r.sampleRate / 1000.0, 0) + " KHZ";

        if (r.heldSamples > 0)
            text << "  |  " << r.heldSamples << " HELD";

        return text;
    }

    void TestPage::showTab (Tab t)
    {
        tab = t;
        tabBar.setSelected (static_cast<int> (t), juce::dontSendNotification);

        const bool isSweep = tab == Tab::sweep;
        const bool isHarm = tab == Tab::hammerstein;
        const bool isWave = tab == Tab::waveform;
        const bool isOp = tab == Tab::operatingPoint;

        runButton.setButtonText (isOp ? "ANALYSE" : "RUN");
        runButton.setEnabled (isOp || isWave || runner == nullptr);

        for (auto* box : { &levelBox, &fromBox, &toBox, &lengthBox })
            box->setVisible (isSweep || isHarm);

        // WAVEFORM is a page of its own; the level's unit switch sits on its heading too.
        waveformView.setVisible (isWave);
        responsesPanel.setVisible (isSweep);

        unitChooser.setVisible (! isOp);

        // Unless a sweep measurement is under way on a sweep tab, show this tab's status.
        if (runner == nullptr || isOp || isWave)
            refreshStatus();
        else
            timerCallback();

        // Nothing is pointed out on the sheet but from the operating point's tables.
        if (! isOp && onHighlight != nullptr)
            onHighlight ({});
        else if (isOp && onHighlight != nullptr)
            onHighlight (chosenOnSheet);

        ordersBox.setVisible (isHarm);
        for (int i = 0; i < 8; ++i)
            orderToggles[static_cast<size_t> (i)]->setVisible (isHarm);

        opFilterBar.setVisible (isOp);
        opDevicesTable.setVisible (isOp);
        opNodesTable.setVisible (isOp);
        opInspector.setVisible (isOp);

        magnitude.setVisible (isSweep);
        phase.setVisible (isSweep);
        harmonics.setVisible (isHarm);
        magnitudeBar.setVisible (isSweep);
        phaseBar.setVisible (isSweep);
        harmonicsBar.setVisible (isHarm);
        frequencyBar.setVisible (isSweep || isHarm);

        liveToggle.setVisible (isWave || isOp);

        if (! isWave && ! isOp)
        {
            const auto& result = results[static_cast<size_t> (tab)];
            magnitude.setResult (isSweep ? result : nullptr);
            phase.setResult (isSweep ? result : nullptr);
            harmonics.setResult (isHarm ? result : nullptr);
            harmonics.setOrdersShown (ordersShown);
        }

        // In Live mode, worked out on first sight, and again for a rebuild or knobs turned
        // since.
        syncOperatingPointWatch();
        refreshLiveTab();

        // The inspector shows only on the operating point's tab.
        inspectedChanged();

        resized();
        repaint();
    }

    LevelUnit::Unit TestPage::getLevelUnit() const noexcept
    {
        return LevelUnit::fromStored (processorRef.benchLevelUnit);
    }

    void TestPage::setLevelUnit (LevelUnit::Unit unit)
    {
        processorRef.benchLevelUnit = static_cast<int> (unit);
        refreshLevelUnit();
        waveformView.refreshLevelUnit();
        responsesPanel.refresh();

        // The status line names the unit too.
        refreshStatus();
        repaint();
    }

    void TestPage::refreshLevelUnit()
    {
        // The same span of level in every unit: -40 to +10 dBu.
        const auto unit = getLevelUnit();
        LevelUnit::setRangeOf (levelBox, unit);
        levelBox.setValue (static_cast<float> (LevelUnit::shown (currentSettings.levelDbu, unit)));
        levelBox.setTooltip ("Sweep input level, in " + LevelUnit::spoken (unit));

        unitChooser.setText (LevelUnit::name (unit));
        unitChooser.setTooltip ("Level display unit: dBu, dBFS, or V peak");
    }

    void TestPage::refreshReadouts()
    {
        repaint (readoutArea);
    }

    void TestPage::resized()
    {
        auto area = getLocalBounds().reduced (Ui::Space::outer);
        if (area.getWidth() < 160 || area.getHeight() < 160)
            return;

        // Top sub-bar: clean flush typographic SubNav tabs, status, and RUN/ANALYSE button.
        topBar = area.removeFromTop (36);
        // The tabs take what RUN and LIVE leave, LIVE's room kept on every tab so the
        // tabs do not move as it comes and goes.
        constexpr int liveWidth = 52;
        tabBar.setBounds (topBar.getX(), topBar.getY() + 2,
                          juce::jmin (topBar.getWidth() - 104 - liveWidth - 8, tabBar.getPreferredWidth()), 34);
        runButton.setBounds (topBar.getRight() - 92, topBar.getY() + 3, 92, 28);
        liveToggle.setBounds (runButton.getX() - 8 - liveWidth, topBar.getY() + 7, liveWidth, 20);
        const int statusRight = liveToggle.isVisible() ? liveToggle.getX() : runButton.getX();
        statusArea = juce::Rectangle<int> (tabBar.getRight() + 12, topBar.getY(),
                                           juce::jmax (0, statusRight - 12 - (tabBar.getRight() + 12)), 34);

        area.removeFromTop (Ui::Space::gutter);

        const bool isOp = tab == Tab::operatingPoint;
        const bool isHarm = tab == Tab::hammerstein;

        if (tab == Tab::waveform)
        {
            leftRail = {};
            mainWell = {};
            opKpiBar = {};
            opDevicesPane = {};
            opNodesPane = {};

            waveformView.setBounds (area);

            unitChooser.setBounds (waveformView.getUnitArea().translated (area.getX(), area.getY()));
            unitChooser.toFront (false);
            return;
        }

        if (isOp)
        {
            leftRail = {};
            mainWell = {};

            // 1. Full-width 6-KPI summary strip.
            opKpiBar = area.removeFromTop (52);
            area.removeFromTop (Ui::Space::gutter);

            // 2. The inspector down the right, then the two tables: side by side where there
            // is room for both, else the devices over the nets.
            opInspectorArea = area.removeFromRight (juce::jlimit (220, Theme::inspectorWidth + 20, area.getWidth() * 32 / 100));
            area.removeFromRight (Ui::Space::gutter);
            opInspector.setBounds (opInspectorArea);

            if (area.getWidth() >= 600)
            {
                const int nodesW = juce::jlimit (256, 360, area.getWidth() * 40 / 100);
                opNodesPane = area.removeFromRight (nodesW);
                area.removeFromRight (Ui::Space::gutter);
                opDevicesPane = area;
            }
            else
            {
                opDevicesPane = area.removeFromTop ((area.getHeight() - Ui::Space::gutter) / 2);
                area.removeFromTop (Ui::Space::gutter);
                opNodesPane = area;
            }

            auto devInner = opDevicesPane.reduced (1);
            opDevicesHeader = devInner.removeFromTop (32);
            const int filterW = juce::jmin (opDevicesHeader.getWidth() / 2, opFilterBar.getPreferredWidth());
            opFilterBar.setBounds (opDevicesHeader.getRight() - filterW - 6, opDevicesHeader.getY() + 1,
                                   filterW, opDevicesHeader.getHeight() - 1);
            devInner.removeFromTop (1);
            opDevicesTable.setBounds (devInner);

            auto nodeInner = opNodesPane.reduced (1);
            opNodesHeader = nodeInner.removeFromTop (32);
            nodeInner.removeFromTop (1);
            opNodesTable.setBounds (nodeInner);
            return;
        }

        // Sweep & Hammerstein: the settings rail, Theme::benchRailWidth wide, then the
        // recessed plot well.
        opKpiBar = {};
        opDevicesPane = {};
        opNodesPane = {};

        leftRail = area.removeFromLeft (Theme::benchRailWidth);
        area.removeFromLeft (Ui::Space::gutter);
        mainWell = area;

        auto rail = leftRail.reduced (Ui::Space::inner);
        settingsHeader = rail.removeFromTop (Ui::Space::sectionHeader);
        rail.removeFromTop (6);

        // The level's unit at the heading's right.
        unitChooser.setBounds (settingsHeader.withTrimmedBottom (4).removeFromRight (100)
                                   .withSizeKeepingCentre (100, juce::jmin (20, settingsHeader.getHeight() - 4)));

        const int numRows = isHarm ? 5 : 4;
        Ui::NumberBox* boxes[] = { &levelBox, &fromBox, &toBox, &lengthBox, &ordersBox };

        for (int i = 0; i < 5; ++i)
        {
            if (i < numRows)
            {
                settingRows[static_cast<size_t> (i)] = rail.removeFromTop (Ui::Space::row);
                auto r = settingRows[static_cast<size_t> (i)];
                boxes[i]->setBounds (r.removeFromRight (108));
                rail.removeFromTop (4);
            }
            else
            {
                settingRows[static_cast<size_t> (i)] = {};
            }
        }

        if (isHarm)
        {
            rail.removeFromTop (8);
            harmonicsHeader = rail.removeFromTop (Ui::Space::sectionHeader);
            rail.removeFromTop (6);
            harmonicsGrid = rail.removeFromTop (52);

            const int cols = 4;
            const int cellW = (harmonicsGrid.getWidth() - (cols - 1) * 4) / cols;
            const int cellH = 22;

            for (int i = 0; i < 8; ++i)
            {
                const int col = i % cols;
                const int row = i / cols;
                orderToggles[static_cast<size_t> (i)]->setBounds (
                    harmonicsGrid.getX() + col * (cellW + 4),
                    harmonicsGrid.getY() + row * (cellH + 6),
                    cellW, cellH);
            }
        }

        if (tab == Tab::sweep)
        {
            // The kept responses under the settings, taking what the readout at the foot of the
            // rail leaves; the list scrolls past it.
            readoutArea = rail.removeFromBottom (64);
            rail.removeFromBottom (6);
            readoutHeader = rail.removeFromBottom (Ui::Space::sectionHeader);
            rail.removeFromBottom (12);
            rail.removeFromTop (12);
            responsesPanel.setBounds (rail);
        }
        else
        {
            rail.removeFromTop (10);
            readoutHeader = rail.removeFromTop (Ui::Space::sectionHeader);
            rail.removeFromTop (6);
            readoutArea = rail;
        }

        auto well = mainWell.reduced (1);

        // The frequency bar along the bottom, under every plot; each plot's scale bar at its
        // right. Each bar's dots sit exactly at the ends of the axis it moves.
        constexpr int barThickness = 18, dotInset = 6;
        auto frequencyRow = well.removeFromBottom (barThickness);
        BenchPlot* lowest = nullptr;

        const auto place = [&] (BenchPlot& plot, RangeBar& scale, juce::Rectangle<int> r)
        {
            auto column = r.removeFromRight (barThickness);
            plot.setBounds (r);

            const auto axis = plot.getPlotArea().toNearestInt().translated (r.getX(), r.getY());
            scale.setBounds (column.getX(), axis.getY() - dotInset, barThickness, axis.getHeight() + 2 * dotInset);
            lowest = &plot;
        };

        if (tab == Tab::sweep)
        {
            const int magH = well.getHeight() * 62 / 100;
            auto topHalf = well.removeFromTop (magH);
            magHeader = topHalf.removeFromTop (24);
            place (magnitude, magnitudeBar, topHalf);

            well.removeFromTop (1);
            phaseHeader = well.removeFromTop (24);
            place (phase, phaseBar, well);
        }
        else
        {
            harmHeader = well.removeFromTop (24);
            place (harmonics, harmonicsBar, well);
        }

        if (lowest != nullptr)
        {
            const auto axis = lowest->getPlotArea().toNearestInt().translated (lowest->getX(), lowest->getY());
            frequencyBar.setBounds (axis.getX() - dotInset, frequencyRow.getY(), axis.getWidth() + 2 * dotInset, barThickness);
        }
    }

    void TestPage::paintOverChildren (juce::Graphics& g)
    {
        // Its edges: a rule along the top, the bottom and the side the sheet is on. The right
        // is the window's own edge, and needs none.
        g.setColour (Theme::phRule());
        g.fillRect (0, 0, getWidth(), 1);
        g.fillRect (0, getHeight() - 1, getWidth(), 1);
        g.fillRect (0, 0, 1, getHeight());
    }

    void TestPage::paint (juce::Graphics& g)
    {
        g.fillAll (Theme::phPage());

        // Top sub-bar baseline hairline.
        g.setColour (Theme::phRule());
        g.fillRect (topBar.getX(), topBar.getBottom() - 1, topBar.getWidth(), 1);

        // Status text in top bar: drop trailing "  |  " segments rather than chopping a unit in half.
        if (status.isNotEmpty() && statusArea.getWidth() > 40)
        {
            const auto font = Ui::mono (7.2f);
            auto shown = status;
            while (juce::GlyphArrangement::getStringWidth (font, shown) > static_cast<float> (statusArea.getWidth())
                   && shown.contains ("  |  "))
                shown = shown.upToLastOccurrenceOf ("  |  ", false, false);

            g.setFont (font);
            g.setColour (statusIsError ? Theme::warning() : Theme::phDim());
            g.drawText (shown, statusArea, juce::Justification::centredRight, true);
        }

        const bool isOp = tab == Tab::operatingPoint;
        const bool isHarm = tab == Tab::hammerstein;

        // WAVEFORM draws itself.
        if (tab == Tab::waveform)
            return;

        if (isOp)
        {
            // 1. 6-KPI summary bar.
            g.setColour (Theme::phTile());
            g.fillRect (opKpiBar);
            g.setColour (Theme::phRule());
            g.drawRect (opKpiBar, 1);

            struct KpiCell
            {
                juce::String label;
                juce::String value;
                juce::Colour valueColour;
            };

            const bool ok = opResult != nullptr && opResult->ok();
            int warnings = 0;
            if (ok)
                for (const auto& d : opResult->devices)
                    if (d.warning)
                        ++warnings;

            const std::array<KpiCell, 6> kpis {{
                { "DC SOLVE",  ok ? (opResult->converged ? "CONVERGED" : "FAILED") : "--",
                               ok ? (opResult->converged ? Theme::accent() : Theme::error()) : Theme::phDim() },
                { "SOLVER",    ok ? opResult->solverStrategy : "--", Theme::phInk() },
                { "DEVICES",   ok ? juce::String (opResult->devices.size()) : "--", Theme::phInk() },
                { "NODES",     ok ? juce::String (opResult->nodes.size()) : "--", Theme::phInk() },
                { "OUTPUT DC", ok ? Bench::formatVolts (opResult->outputDcVolts) : "--", Theme::phInk() },
                { "ALERTS",    ok ? juce::String (warnings) : "--",
                               warnings > 0 ? Theme::warning() : Theme::phDim() }
            }};

            const auto kpiInner = opKpiBar.reduced (1).toFloat();
            const float cellW = kpiInner.getWidth() / static_cast<float> (kpis.size());
            const auto keyFont = Ui::spaced (Ui::medium (6.6f), 1.1f);
            const auto valFont = Ui::mono (9.0f);

            for (size_t i = 0; i < kpis.size(); ++i)
            {
                const juce::Rectangle<float> cell (kpiInner.getX() + static_cast<float> (i) * cellW,
                                                   kpiInner.getY(), cellW, kpiInner.getHeight());
                if (i > 0)
                {
                    g.setColour (Theme::phRule());
                    g.fillRect (std::round (cell.getX()), cell.getY() + 9.0f, 1.0f, cell.getHeight() - 18.0f);
                }

                const auto padded = cell.reduced (12.0f, 6.0f);
                Ui::text (g, kpis[i].label, padded.withHeight (14.0f), keyFont, Theme::phDim());
                g.setColour (kpis[i].valueColour);
                g.setFont (valFont);
                g.drawText (kpis[i].value, padded.withTrimmedTop (16.0f).toNearestInt(),
                            juce::Justification::centredLeft, true);
            }

            // 2. Left & right pane frames and headers.
            const auto drawPane = [&] (juce::Rectangle<int> pane, juce::Rectangle<int> hdr,
                                       std::initializer_list<juce::String> titles, const juce::String& rightNote, int rightTaken)
            {
                g.setColour (Theme::phWell());
                g.fillRect (pane);
                g.setColour (Theme::phRule());
                g.drawRect (pane, 1);

                g.setColour (Theme::phTile());
                g.fillRect (hdr);
                g.setColour (Theme::phRule());
                g.fillRect (hdr.getX(), hdr.getBottom(), hdr.getWidth(), 1);

                // The title in what the note (or the filter) leaves, as fully as it fits.
                const auto titleFont = Ui::spaced (Ui::heavy (7.6f), 1.6f);
                const auto noteFont = Ui::mono (7.0f);
                auto line = hdr.toFloat().reduced (12.0f, 0.0f);
                line.removeFromRight (static_cast<float> (rightTaken));

                const float noteWidth = rightNote.isEmpty() ? 0.0f : juce::GlyphArrangement::getStringWidth (noteFont, rightNote) + 16.0f;
                auto title = fitting (titles, titleFont, line.getWidth() - noteWidth);
                const bool noteShown = rightNote.isNotEmpty() && title.isNotEmpty();
                if (! noteShown)
                    title = fitting (titles, titleFont, line.getWidth());

                Ui::text (g, title, line, titleFont, Theme::phInk());

                if (noteShown)
                    Ui::text (g, rightNote, line, noteFont, Theme::phDim(), juce::Justification::centredRight);
            };

            drawPane (opDevicesPane, opDevicesHeader, { "ACTIVE PARTS", "PARTS" }, {},
                      opDevicesHeader.getRight() - opFilterBar.getX());

            juce::String nodesCount;
            if (ok)
                nodesCount = juce::String (opResult->nodes.size())
                           + (opResult->nodes.size() == 1 ? " NET" : " NETS");
            drawPane (opNodesPane, opNodesHeader, { "RAILS & NODES", "NODES" }, nodesCount, 0);
            return;
        }

        // Sweep & Hammerstein: left rail card + main well frame.
        g.setColour (Theme::phTile());
        g.fillRect (leftRail);
        g.setColour (Theme::phRule());
        g.drawRect (leftRail, 1);

        g.setColour (Theme::phWell());
        g.fillRect (mainWell);
        g.setColour (Theme::phRule());
        g.drawRect (mainWell, 1);

        Ui::Sheet::drawHeading (g, settingsHeader.toFloat(), "SWEEP SETTINGS");
        const char* labels[] = { "LEVEL", "FROM", "TO", "LENGTH", "ORDERS" };
        const int numRows = isHarm ? 5 : 4;

        for (int i = 0; i < numRows; ++i)
            Ui::Sheet::drawLabel (g, settingRows[static_cast<size_t> (i)].toFloat().withTrimmedRight (114.0f), labels[i]);

        if (isHarm)
            Ui::Sheet::drawHeading (g, harmonicsHeader.toFloat(), "HARMONICS");

        Ui::Sheet::drawHeading (g, readoutHeader.toFloat(), "CURSOR READOUT");

        const auto& result = results[static_cast<size_t> (tab)];
        const double hz = isHarm ? harmonics.getCursor() : magnitude.getCursor();
        auto r = readoutArea.toFloat();

        // SWEEP reads the latest run while it is shown; the saved ones read in their rows.
        const bool liveRead = isHarm || responsesPanel.isLiveShown();
        const bool hasSweepAxis = ! isHarm && ((result != nullptr && result->ok()) || magnitude.getOverlayCount() > 0);
        const bool hasHarmResult = isHarm && result != nullptr && result->ok();

        if ((hasSweepAxis || hasHarmResult) && hz > 0.0)
        {
            Ui::drawReadout (g, r.removeFromTop (20.0f), "FREQ", hzText (hz), Theme::phInk());

            if (! isHarm && liveRead && result != nullptr && result->ok())
            {
                Ui::drawReadout (g, r.removeFromTop (20.0f), "MAG", Bench::formatDb (result->levelAt (1, hz)), Theme::accent());
                Ui::drawReadout (g, r.removeFromTop (20.0f), "PHASE", Bench::formatDegrees (result->phaseAt (hz)), Theme::accent());
            }
            else if (hasHarmResult)
            {
                const double h1Db = result->levelAt (1, hz);
                double harmPower = 0.0;

                for (int n = 1; n <= static_cast<int> (result->levelDb.size()); ++n)
                {
                    if (! ((ordersShown >> (n - 1)) & 1u))
                        continue;

                    const double v = result->levelAt (n, hz);
                    Ui::drawReadout (g, r.removeFromTop (18.0f), "H" + juce::String (n), Bench::formatDb (v), BenchPlot::colourFor (n));

                    if (n >= 2 && CircuitComponents::Finite::isFinite (v) && CircuitComponents::Finite::isFinite (h1Db))
                        harmPower += std::pow (10.0, (v - h1Db) / 10.0);
                }

                if (harmPower > 0.0)
                {
                    r.removeFromTop (4.0f);
                    const double thdPct = std::sqrt (harmPower) * 100.0;
                    Ui::drawReadout (g, r.removeFromTop (20.0f), "THD", juce::String (thdPct, 2) + " %", Theme::phInk());
                }
            }
        }
        else
        {
            Ui::text (g, "Hover over plot to inspect.", r.removeFromTop (24.0f), Ui::medium (7.6f), Theme::phLabel());
        }

        // Plot sub-headers inside mainWell: the plot's name alone, its units being on its axis.
        const auto drawSubHeader = [&] (juce::Rectangle<int> h, const juce::String& left)
        {
            g.setColour (Theme::phTile());
            g.fillRect (h);
            g.setColour (Theme::phRule());
            g.fillRect (h.getX(), h.getBottom() - 1, h.getWidth(), 1);

            const auto titleFont = Ui::spaced (Ui::heavy (7.4f), 1.4f);
            const auto line = h.toFloat().reduced (10.0f, 0.0f);
            Ui::text (g, left, line, titleFont, Theme::phInk());
        };

        if (tab == Tab::sweep)
        {
            drawSubHeader (magHeader, "MAGNITUDE");
            drawSubHeader (phaseHeader, "PHASE");
        }
        else
        {
            drawSubHeader (harmHeader, "HARMONIC RESPONSES");
        }
    }
} // namespace Celine
