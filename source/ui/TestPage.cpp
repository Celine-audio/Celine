#include "TestPage.h"

#include "PluginLookAndFeel.h"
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

        juce::String dbText (double db)
        {
            if (! std::isfinite (db))
                return "--";

            const auto tenths = juce::roundToInt (db * 10.0);
            return (tenths > 0 ? "+" : "") + juce::String (tenths / 10.0, 1) + " DB";
        }

        constexpr std::array<double, 10> gridHz { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 };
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

        DeviceColumns computeDeviceColumns (float totalWidth)
        {
            DeviceColumns c;
            c.partW = juce::jlimit (54.0f, 80.0f, totalWidth * 0.10f);
            c.deviceW = juce::jlimit (104.0f, 165.0f, totalWidth * 0.19f);
            c.statusW = juce::jlimit (76.0f, 108.0f, totalWidth * 0.14f);
            const float rem = std::max (120.0f, totalWidth - c.partW - c.deviceW - c.statusW);
            c.termsW = rem * 0.63f;
            c.biasW = rem - c.termsW;
            return c;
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

    float BenchPlot::xFor (double hz) const
    {
        const auto area = plotArea();
        const double from = result != nullptr ? result->settings.fromHz : 20.0;
        const double to = result != nullptr ? result->settings.toHz : 20000.0;
        return area.getX() + area.getWidth() * static_cast<float> (std::log (hz / from) / std::log (to / from));
    }

    double BenchPlot::hzAt (float x) const
    {
        const auto area = plotArea();
        const double from = result != nullptr ? result->settings.fromHz : 20.0;
        const double to = result != nullptr ? result->settings.toHz : 20000.0;
        const double p = juce::jlimit (0.0, 1.0, static_cast<double> ((x - area.getX()) / area.getWidth()));
        return from * std::pow (to / from, p);
    }

    float BenchPlot::yFor (double value) const
    {
        const auto area = plotArea();
        return area.getY() + area.getHeight() * static_cast<float> ((high - value) / (high - low));
    }

    void BenchPlot::fitRange()
    {
        if (kind == Kind::phase)
        {
            low = -180.0;
            high = 180.0;
            step = 90.0;
            return;
        }

        double lowest = std::numeric_limits<double>::max();
        double highest = std::numeric_limits<double>::lowest();

        if (result != nullptr)
            for (size_t n = 0; n < result->levelDb.size(); ++n)
            {
                if (kind == Kind::magnitude && n > 0)
                    break;

                for (const auto v : result->levelDb[n])
                    if (std::isfinite (v))
                    {
                        lowest = std::min (lowest, v);
                        highest = std::max (highest, v);
                    }
            }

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

        const double from = result != nullptr ? result->settings.fromHz : 20.0;
        const double to = result != nullptr ? result->settings.toHz : 20000.0;

        // Grid lines.
        g.setColour (Theme::phRule().withAlpha (0.7f));
        for (double v = low; v <= high + 1.0e-6; v += step)
            g.fillRect (area.getX(), std::round (yFor (v)), area.getWidth(), 1.0f);

        for (const auto hz : gridHz)
            if (hz >= from * 0.999 && hz <= to * 1.001)
                g.fillRect (std::round (xFor (hz)), area.getY(), 1.0f, area.getHeight());

        // Axis labels.
        for (double v = low; v <= high + 1.0e-6; v += step)
        {
            const auto label = kind == Kind::phase
                                   ? juce::String (juce::roundToInt (v)) + juce::String::fromUTF8 ("\xc2\xb0")
                                   : (v > 0 ? "+" : "") + juce::String (juce::roundToInt (v));
            Ui::text (g, label, { 0.0f, yFor (v) - 6.0f, area.getX() - 6.0f, 12.0f }, monoFont(), Theme::phLabel(),
                      juce::Justification::centredRight);
        }

        for (const auto hz : gridHz)
            if (hz >= from * 0.999 && hz <= to * 1.001)
                Ui::text (g, hz >= 1000.0 ? juce::String (juce::roundToInt (hz / 1000.0)) + "K" : juce::String (juce::roundToInt (hz)),
                          { xFor (hz) - 20.0f, area.getBottom() + 4.0f, 40.0f, 14.0f }, monoFont(), Theme::phLabel(),
                          juce::Justification::centred);

        if (result == nullptr || ! result->ok())
        {
            Ui::text (g, result == nullptr ? "Press RUN to measure the current sheet." : result->error, area,
                      Ui::medium (8.2f), result == nullptr ? Theme::phLabel() : Theme::error(),
                      juce::Justification::centred);
            return;
        }

        g.saveState();
        g.reduceClipRegion (area.toNearestInt());

        const auto drawCurve = [&] (const std::vector<double>& values, juce::Colour colour, float thickness, int harmonicOrder)
        {
            juce::Path path;
            bool drawing = false;
            bool hasLast = false;
            size_t lastIdx = 0;
            juce::Point<float> lastPt;

            for (size_t i = 0; i < values.size(); ++i)
            {
                if (! std::isfinite (values[i]))
                {
                    drawing = false;
                    continue;
                }

                const juce::Point<float> p { xFor (result->frequencies[i]), yFor (values[i]) };
                if (drawing)
                {
                    if (kind == Kind::phase && std::abs (values[i] - values[i - 1]) > 180.0)
                        path.startNewSubPath (p);
                    else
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

        if (kind == Kind::phase)
            drawCurve (result->phaseDegrees, Theme::phInk(), 1.5f, 1);
        else if (kind == Kind::magnitude)
            drawCurve (result->levelDb.front(), Theme::accent(), 2.0f, 1);
        else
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
                if (std::isfinite (value))
                {
                    g.setColour (colour);
                    g.fillEllipse (x - 3.5f, yFor (value) - 3.5f, 7.0f, 7.0f);
                }
            };

            if (kind == Kind::magnitude)
                dot (result->levelAt (1, cursorHz), Theme::phInk());
            else if (kind == Kind::phase)
            {
                const auto& f = result->frequencies;
                const auto i = static_cast<size_t> (juce::jlimit (0, static_cast<int> (f.size()) - 1,
                    juce::roundToInt (std::log (cursorHz / f.front()) / std::log (f.back() / f.front())
                                      * static_cast<double> (f.size() - 1))));
                dot (result->phaseDegrees[i], Theme::accent());
            }
            else
                for (int n = 1; n <= static_cast<int> (result->levelDb.size()); ++n)
                    if ((shown >> (n - 1)) & 1u)
                        dot (result->levelAt (n, cursorHz), colourFor (n));
        }

        g.restoreState();
    }

    void BenchPlot::mouseMove (const juce::MouseEvent& e)
    {
        const bool inside = plotArea().contains (e.position) && result != nullptr && result->ok();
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
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setWantsKeyboardFocus (false);
        addAndMakeVisible (viewport);
    }

    void OperatingPointTable::setResult (std::shared_ptr<const Bench::OperatingPointResult> r)
    {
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

        const int rowH = mode == Mode::nodes ? opNodeRowHeight : opDeviceRowHeight;
        const int w = juce::jmax (1, viewport.getMaximumVisibleWidth());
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
        if (viewport.isVerticalScrollBarShown())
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
            Ui::text (g, "TERMINALS", cols.removeFromLeft (c.termsW), font, Theme::phDim());
            Ui::text (g, "BIAS", cols.removeFromLeft (c.biasW), font, Theme::phDim());
            Ui::text (g, "STATUS", cols, font, Theme::phDim(), juce::Justification::centredRight);
        }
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

                g.setColour (Theme::phRule().withAlpha (0.45f));
                g.fillRect (r.getX(), r.getBottom() - 1.0f, r.getWidth(), 1.0f);

                auto cols = r.reduced (12.0f, 0.0f);
                const float roleW = 64.0f;
                const float voltW = 88.0f;
                const float netW = std::max (60.0f, cols.getWidth() - roleW - voltW - 12.0f);

                g.setColour (node.isRail ? Theme::phInk() : Theme::phLabel());
                g.setFont (mono);
                g.drawText (node.name, cols.removeFromLeft (netW).toNearestInt(), juce::Justification::centredLeft, true);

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

            // 3. TERMINALS (aligned stacked key-over-value slots)
            drawStackedReadings (g, cols.removeFromLeft (c.termsW).withTrimmedRight (8.0f),
                                 d.terminals, 3, Theme::phInk());

            // 4. BIAS deltas (aligned stacked key-over-value slots)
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
                                           ? "No bias warnings or reversed electrolytics."
                                           : "No active devices or polarised capacitors on the sheet.";
            Ui::text (g, empty, getLocalBounds().toFloat().withHeight (84.0f),
                      Ui::medium (8.0f), Theme::phDim(), juce::Justification::centred);
        }
    }

    //==========================================================================
    struct TestPage::Runner : juce::Thread
    {
        Runner (TestPage& p, Tab t, std::unique_ptr<SchematicModel::Schematic> s, std::vector<float> pos, double rate,
                Bench::Settings set)
            : juce::Thread ("Celine bench"), page (&p), tab (t), schematic (std::move (s)), positions (std::move (pos)),
              sampleRate (rate), settings (set)
        {
        }

        void run() override
        {
            auto result = std::make_shared<const Bench::Result> (Bench::measure (
                *schematic, positions, sampleRate, settings, &page->progress, [this] { return threadShouldExit(); }));

            if (threadShouldExit())
                return;

            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<TestPage> (page), result, t = tab]
            {
                if (safe != nullptr)
                    safe->finished (result, t);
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
    TestPage::TestPage (PluginProcessor& p) : processorRef (p)
    {
        setWantsKeyboardFocus (false);

        tabBar.setStyle (TabBar::Style::SubNav);
        tabBar.setItems ({
            { "SWEEP",           "Linear magnitude and phase response" },
            { "HAMMERSTEIN",     "Harmonic orders separated by synchronised sweep" },
            { "OPERATING POINT", "DC bias points, node voltages, and polarity checks" }
        });
        tabBar.setSelected (0, juce::dontSendNotification);
        tabBar.onSelect = [this] (int index)
        {
            showTab (static_cast<Tab> (juce::jlimit (0, 2, index)));
        };
        addAndMakeVisible (tabBar);

        // Exact LEAN NumberBox controls: vertical drag, Shift fine, double-click reset, right-click manual entry.
        levelBox.setRange (-40.0f, 10.0f, -10.0f, 1, "DBU");
        levelBox.setValue (static_cast<float> (currentSettings.levelDbu));
        levelBox.onChange = [this] (float v) { currentSettings.levelDbu = static_cast<double> (v); };
        levelBox.setTooltip ("Sweep level at the circuit input (drag, Shift fine, double-click reset, right-click type)");

        fromBox.setRange (10.0f, 200.0f, 20.0f, 0, "HZ");
        fromBox.setValue (static_cast<float> (currentSettings.fromHz));
        fromBox.onChange = [this] (float v) { currentSettings.fromHz = static_cast<double> (v); };
        fromBox.setTooltip ("Start frequency (drag, Shift fine, double-click reset, right-click type)");

        toBox.setRange (2000.0f, 22000.0f, 20000.0f, 0, "HZ");
        toBox.setValue (static_cast<float> (currentSettings.toHz));
        toBox.onChange = [this] (float v) { currentSettings.toHz = static_cast<double> (v); };
        toBox.setTooltip ("End frequency (drag, Shift fine, double-click reset, right-click type)");

        lengthBox.setRange (0.5f, 10.0f, 2.0f, 1, "S");
        lengthBox.setValue (static_cast<float> (currentSettings.seconds));
        lengthBox.onChange = [this] (float v) { currentSettings.seconds = static_cast<double> (v); };
        lengthBox.setTooltip ("Sweep duration in seconds (longer improves harmonic separation)");

        ordersBox.setRange (2.0f, 8.0f, 5.0f, 0, {});
        ordersBox.setValue (static_cast<float> (currentSettings.orders));
        ordersBox.onChange = [this] (float v) { currentSettings.orders = juce::roundToInt (v); };
        ordersBox.setTooltip ("Number of harmonic orders to separate, fundamental included");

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
            { "ALL",      "Show all active devices and polarised capacitors" },
            { "WARNINGS", "Show only devices with bias alerts or reversed polarity" }
        });
        opFilterBar.setSelected (0, juce::dontSendNotification);
        opFilterBar.onSelect = [this] (int index)
        {
            opDevicesTable.setWarningsOnly (index == 1);
        };
        addAndMakeVisible (opFilterBar);

        runButton.getProperties().set (primaryButtonProperty, true);
        runButton.setColour (juce::TextButton::buttonColourId, Theme::accent());
        runButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        runButton.setWantsKeyboardFocus (false);
        runButton.onClick = [this] { run(); };
        addAndMakeVisible (runButton);

        for (auto* plot : { &magnitude, &phase, &harmonics })
        {
            plot->onCursorMoved = [this] (double hz)
            {
                for (auto* other : { &magnitude, &phase, &harmonics })
                    other->setCursor (hz);

                refreshReadouts();
            };
            addAndMakeVisible (*plot);
        }

        addAndMakeVisible (opDevicesTable);
        addAndMakeVisible (opNodesTable);
        showTab (Tab::sweep);
    }

    TestPage::~TestPage()
    {
        stop();
    }

    void TestPage::stop()
    {
        if (runner != nullptr)
        {
            runner->stopThread (10000);
            runner.reset();
        }

        stopTimer();
    }

    void TestPage::sheetChanged()
    {
        stop();
        results = {};
        opResult.reset();
        magnitude.setResult (nullptr);
        phase.setResult (nullptr);
        harmonics.setResult (nullptr);
        opDevicesTable.setResult (nullptr);
        opNodesTable.setResult (nullptr);
        status = {};
        runButton.setEnabled (true);
        repaint();
    }

    void TestPage::runOperatingPoint()
    {
        std::vector<float> positions;
        for (size_t i = 0; i < processorRef.getLiveControls().size(); ++i)
            if (auto* value = processorRef.apvts.getRawParameterValue (PluginProcessor::getControlParameterId (static_cast<int> (i))))
                positions.push_back (value->load());

        const double hostRate = processorRef.getSampleRate() > 0.0 ? processorRef.getSampleRate() : 48000.0;
        const double rate = hostRate * processorRef.oversamplingFactor;

        opResult = std::make_shared<const Bench::OperatingPointResult> (
            Bench::analyseOperatingPoint (processorRef.getSchematic(), positions, rate));
        opDevicesTable.setResult (opResult);
        opNodesTable.setResult (opResult);

        if (! opResult->ok())
        {
            status = opResult->error;
            statusIsError = true;
        }
        else
        {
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
        }

        repaint();
    }

    void TestPage::run()
    {
        if (tab == Tab::operatingPoint)
        {
            runOperatingPoint();
            return;
        }

        stop();

        Bench::Settings settings = currentSettings;
        settings.orders = tab == Tab::sweep ? 1 : juce::jlimit (2, 8, currentSettings.orders);

        auto copy = std::make_unique<SchematicModel::Schematic>();
        copy->restoreFromValueTree (processorRef.getSchematic().toValueTree());

        std::vector<float> positions;
        for (size_t i = 0; i < processorRef.getLiveControls().size(); ++i)
            if (auto* value = processorRef.apvts.getRawParameterValue (PluginProcessor::getControlParameterId (static_cast<int> (i))))
                positions.push_back (value->load());

        const double hostRate = processorRef.getSampleRate() > 0.0 ? processorRef.getSampleRate() : 48000.0;
        const double rate = hostRate * processorRef.oversamplingFactor;

        progress = 0.0f;
        runner = std::make_unique<Runner> (*this, tab, std::move (copy), std::move (positions), rate, settings);
        runner->startThread();

        runButton.setEnabled (false);
        statusIsError = false;
        startTimerHz (10);
        timerCallback();
    }

    void TestPage::timerCallback()
    {
        status = "MEASURING " + juce::String (juce::roundToInt (progress.load() * 100.0f)) + "%";
        repaint (statusArea);
    }

    void TestPage::finished (std::shared_ptr<const Bench::Result> r, Tab measured)
    {
        stopTimer();

        if (runner != nullptr)
        {
            runner->stopThread (1000);
            runner.reset();
        }

        results[static_cast<size_t> (measured)] = r;
        runButton.setEnabled (true);

        if (! r->ok())
        {
            status = r->error;
            statusIsError = true;
        }
        else
        {
            status = "LAST RUN " + juce::String (r->settings.seconds, 1) + " S AT " + juce::String (r->settings.levelDbu, 1)
                   + " DBU  |  " + juce::String (r->sampleRate / 1000.0, 1) + " KHZ";
            statusIsError = r->heldSamples > 0;

            if (r->heldSamples > 0)
                status << "  |  " << r->heldSamples << " SAMPLES HELD";
        }

        showTab (tab);
    }

    void TestPage::showTab (Tab t)
    {
        tab = t;
        tabBar.setSelected (static_cast<int> (t), juce::dontSendNotification);

        const bool isSweep = tab == Tab::sweep;
        const bool isHarm = tab == Tab::hammerstein;
        const bool isOp = tab == Tab::operatingPoint;

        runButton.setButtonText (isOp ? "ANALYSE" : "RUN");

        for (auto* box : { &levelBox, &fromBox, &toBox, &lengthBox })
            box->setVisible (! isOp);

        ordersBox.setVisible (isHarm);
        for (int i = 0; i < 8; ++i)
            orderToggles[static_cast<size_t> (i)]->setVisible (isHarm);

        opFilterBar.setVisible (isOp);
        opDevicesTable.setVisible (isOp);
        opNodesTable.setVisible (isOp);

        magnitude.setVisible (isSweep);
        phase.setVisible (isSweep);
        harmonics.setVisible (isHarm);

        if (! isOp)
        {
            const auto& result = results[static_cast<size_t> (tab)];
            magnitude.setResult (isSweep ? result : nullptr);
            phase.setResult (isSweep ? result : nullptr);
            harmonics.setResult (isHarm ? result : nullptr);
            harmonics.setOrdersShown (ordersShown);
        }
        else if (opResult == nullptr)
        {
            runOperatingPoint();
        }

        resized();
        repaint();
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
        tabBar.setBounds (topBar.getX(), topBar.getY() + 2,
                          juce::jmin (topBar.getWidth() - 104, tabBar.getPreferredWidth()), 34);
        runButton.setBounds (topBar.getRight() - 92, topBar.getY() + 3, 92, 28);
        statusArea = juce::Rectangle<int> (tabBar.getRight() + 12, topBar.getY(),
                                           juce::jmax (0, runButton.getX() - 12 - (tabBar.getRight() + 12)), 34);

        area.removeFromTop (Ui::Space::gutter);

        const bool isOp = tab == Tab::operatingPoint;
        const bool isHarm = tab == Tab::hammerstein;

        if (isOp)
        {
            leftRail = {};
            mainWell = {};

            // 1. Full-width 6-KPI summary strip.
            opKpiBar = area.removeFromTop (52);
            area.removeFromTop (Ui::Space::gutter);

            // 2. Two-pane DC bench: Active Devices (left ~68%) + Rails & Nodes (right ~32%).
            const int nodesW = juce::jlimit (256, 360, area.getWidth() * 32 / 100);
            opNodesPane = area.removeFromRight (nodesW);
            area.removeFromRight (Ui::Space::gutter);
            opDevicesPane = area;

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

        // Sweep & Hammerstein: fixed 228 px LEAN left rail + recessed main plot well.
        opKpiBar = {};
        opDevicesPane = {};
        opNodesPane = {};

        leftRail = area.removeFromLeft (228);
        area.removeFromLeft (Ui::Space::gutter);
        mainWell = area;

        auto rail = leftRail.reduced (Ui::Space::inner);
        settingsHeader = rail.removeFromTop (Ui::Space::sectionHeader);
        rail.removeFromTop (6);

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

        rail.removeFromTop (10);
        readoutHeader = rail.removeFromTop (Ui::Space::sectionHeader);
        rail.removeFromTop (6);
        readoutArea = rail;

        auto well = mainWell.reduced (1);
        if (tab == Tab::sweep)
        {
            const int magH = well.getHeight() * 62 / 100;
            auto topHalf = well.removeFromTop (magH);
            magHeader = topHalf.removeFromTop (24);
            magnitude.setBounds (topHalf);

            well.removeFromTop (1);
            phaseHeader = well.removeFromTop (24);
            phase.setBounds (well);
        }
        else
        {
            harmHeader = well.removeFromTop (24);
            harmonics.setBounds (well);
        }
    }

    void TestPage::paint (juce::Graphics& g)
    {
        g.fillAll (Theme::phPage());

        // Top sub-bar baseline hairline.
        g.setColour (Theme::phRule());
        g.fillRect (topBar.getX(), topBar.getBottom() - 1, topBar.getWidth(), 1);

        // Status text in top bar.
        if (status.isNotEmpty() && statusArea.getWidth() > 40)
            Ui::text (g, status, statusArea.toFloat(), Ui::mono (7.2f),
                      statusIsError ? Theme::warning() : Theme::phDim(), juce::Justification::centredRight);

        const bool isOp = tab == Tab::operatingPoint;
        const bool isHarm = tab == Tab::hammerstein;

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
                                       const juce::String& title, const juce::String& rightNote)
            {
                g.setColour (Theme::phWell());
                g.fillRect (pane);
                g.setColour (Theme::phRule());
                g.drawRect (pane, 1);

                g.setColour (Theme::phTile());
                g.fillRect (hdr);
                g.setColour (Theme::phRule());
                g.fillRect (hdr.getX(), hdr.getBottom(), hdr.getWidth(), 1);

                Ui::text (g, title, hdr.toFloat().reduced (12.0f, 0.0f),
                          Ui::spaced (Ui::heavy (7.6f), 1.6f), Theme::phInk());

                if (rightNote.isNotEmpty())
                    Ui::text (g, rightNote, hdr.toFloat().reduced (12.0f, 0.0f),
                              Ui::mono (7.0f), Theme::phDim(), juce::Justification::centredRight);
            };

            drawPane (opDevicesPane, opDevicesHeader, "ACTIVE DEVICES & ELECTROLYTICS", {});

            juce::String nodesCount;
            if (ok)
                nodesCount = juce::String (opResult->nodes.size())
                           + (opResult->nodes.size() == 1 ? " NET" : " NETS");
            drawPane (opNodesPane, opNodesHeader, "RAILS & NODES", nodesCount);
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

        if (result != nullptr && result->ok() && hz > 0.0)
        {
            Ui::drawReadout (g, r.removeFromTop (20.0f), "FREQ", hzText (hz), Theme::phInk());

            if (! isHarm)
            {
                Ui::drawReadout (g, r.removeFromTop (20.0f), "MAG", dbText (result->levelAt (1, hz)), Theme::accent());
                const auto& f = result->frequencies;
                const auto idx = static_cast<size_t> (juce::jlimit (0, static_cast<int> (f.size()) - 1,
                    juce::roundToInt (std::log (hz / f.front()) / std::log (f.back() / f.front())
                                      * static_cast<double> (f.size() - 1))));
                const double deg = result->phaseDegrees[idx];
                Ui::drawReadout (g, r.removeFromTop (20.0f), "PHASE",
                                 juce::String (juce::roundToInt (deg)) + juce::String::fromUTF8 ("\xc2\xb0"), Theme::phInk());
            }
            else
            {
                const double h1Db = result->levelAt (1, hz);
                double harmPower = 0.0;

                for (int n = 1; n <= static_cast<int> (result->levelDb.size()); ++n)
                {
                    if (! ((ordersShown >> (n - 1)) & 1u))
                        continue;

                    const double v = result->levelAt (n, hz);
                    Ui::drawReadout (g, r.removeFromTop (18.0f), "H" + juce::String (n), dbText (v), BenchPlot::colourFor (n));

                    if (n >= 2 && std::isfinite (v) && std::isfinite (h1Db))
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

        // Plot sub-headers inside mainWell.
        const auto drawSubHeader = [&] (juce::Rectangle<int> h, const juce::String& left, const juce::String& right)
        {
            g.setColour (Theme::phTile());
            g.fillRect (h);
            g.setColour (Theme::phRule());
            g.fillRect (h.getX(), h.getBottom() - 1, h.getWidth(), 1);
            Ui::text (g, left, h.toFloat().reduced (10.0f, 0.0f), Ui::spaced (Ui::heavy (7.4f), 1.4f), Theme::phInk());
            Ui::text (g, right, h.toFloat().reduced (10.0f, 0.0f), Ui::mono (7.0f), Theme::phDim(), juce::Justification::centredRight);
        };

        if (tab == Tab::sweep)
        {
            drawSubHeader (magHeader, "MAGNITUDE", "DB RELATIVE TO INPUT");
            drawSubHeader (phaseHeader, "PHASE", "DEGREES");
        }
        else
        {
            drawSubHeader (harmHeader, "HARMONIC RESPONSES", "H1 FUNDAMENTAL  |  HN ENDS AT TO / N");
        }
    }
} // namespace Celine
