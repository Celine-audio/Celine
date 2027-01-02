#include "RenderPage.h"

#include <CelineEngine/Components/Finite.h>
#include <CelineUI/Theme.h>

#include <array>
#include <cmath>
#include <vector>

namespace Celine
{
    //==========================================================================
    juce::String RenderPage::formatDuration (double seconds)
    {
        if (! CircuitComponents::Finite::isFinite (seconds) || seconds < 0.0)
            return "--";

        const int totalTenths = juce::roundToInt (seconds * 10.0);
        const int mins = totalTenths / 600;
        const double rem = static_cast<double> (totalTenths % 600) / 10.0;

        if (mins > 0)
        {
            const int whole = static_cast<int> (rem);
            const int tenth = juce::roundToInt ((rem - static_cast<double> (whole)) * 10.0);
            return juce::String (mins) + ":" + (whole < 10 ? "0" : "") + juce::String (whole)
                 + "." + juce::String (tenth);
        }

        return juce::String (seconds, 1) + " S";
    }

    juce::String RenderPage::formatRate (double hz)
    {
        if (! CircuitComponents::Finite::isFinite (hz) || hz <= 0.0)
            return "--";

        const double khz = hz / 1000.0;
        const bool wholeKhz = std::abs (khz - std::round (khz)) < 0.01;
        return juce::String (khz, wholeKhz ? 0 : 1) + " KHZ";
    }

    juce::String RenderPage::formatPeakDb (float db)
    {
        if (! CircuitComponents::Finite::isFinite (db) || db <= -120.0f)
            return "-INF";

        return (db > 0.05f ? "+" : "") + juce::String (db, 1);
    }

    juce::String RenderPage::formatLinearPeakDb (float linear)
    {
        if (! CircuitComponents::Finite::isFinite (linear) || linear <= 1.0e-6f)
            return "-INF DBFS";

        const float db = 20.0f * std::log10 (linear);
        return formatPeakDb (db) + " DBFS";
    }

    //==========================================================================
    void RenderPage::paintOverChildren (juce::Graphics& g)
    {
        // Crisp drag-and-drop highlight overlay over the waveform well.
        const float dropAmt = dropHoverTween.get();
        if (dropAmt > 0.01f && ! waveformWell.isEmpty())
        {
            g.setColour (Theme::accent().withAlpha (0.08f * dropAmt));
            g.fillRect (waveformWell);
            g.setColour (Theme::accent().withAlpha (0.85f * dropAmt));
            g.drawRect (waveformWell, 2);
        }
    }

    void RenderPage::drawKpiBar (juce::Graphics& g, juce::Rectangle<int> area) const
    {
        g.setColour (Theme::phTile());
        g.fillRect (area);
        g.setColour (Theme::phRule());
        g.drawRect (area, 1);

        struct KpiCell
        {
            juce::String label;
            std::vector<juce::String> values;
            juce::Colour colour;
        };

        const auto& source = processorRef.renderState.source;
        const bool hasSource = source != nullptr && source->ok();
        const auto& s = processorRef.renderState.settings;
        const auto& spec = OfflineRender::formatSpec (s.format);
        const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");

        std::vector<juce::String> sourceVals { "--" };
        if (isLoadingFile())
        {
            sourceVals = { "LOADING..." };
        }
        else if (hasSource)
        {
            const auto chLong = source->numChannels == 1 ? juce::String ("MONO") : juce::String ("STEREO");
            const auto chShort = source->numChannels == 1 ? juce::String ("1CH") : juce::String ("2CH");
            const auto rateShort = juce::String (source->sampleRate / 1000.0,
                                                 std::abs (source->sampleRate / 1000.0 - std::round (source->sampleRate / 1000.0)) < 0.01 ? 0 : 1)
                                 + "K";
            sourceVals = {
                chLong + dot + formatRate (source->sampleRate) + dot + formatDuration (source->durationSeconds),
                rateShort + dot + chShort + dot + formatDuration (source->durationSeconds),
                rateShort + dot + chShort
            };
        }

        const size_t rowCount = processorRef.renderState.tableRows.size();
        std::vector<juce::String> planVals;
        juce::Colour planCol = hasInvalidRows() ? Theme::danger() : Theme::phInk();
        if (hasInvalidRows())
        {
            planVals = { "FIX SYNTAX" };
        }
        else if (rowCount == 1 && totalPlannedRuns == 1)
        {
            planVals = { "1 RUN (SINGLE)", "1 RUN" };
        }
        else
        {
            planVals = {
                juce::String (rowCount) + (rowCount == 1 ? " ROW" : " ROWS") + dot
                    + juce::String (totalPlannedRuns) + (totalPlannedRuns == 1 ? " RUN" : " RUNS"),
                juce::String (totalPlannedRuns) + " RUNS"
            };
            planCol = totalPlannedRuns > 1 ? Theme::accent() : Theme::phInk();
        }

        const bool outStereo = s.channelLayout == OfflineRender::ChannelLayout::stereo;
        const std::vector<juce::String> outVals {
            juce::String (spec.shortLabel) + dot + juce::String (s.oversamplingFactor) + "X" + dot + (outStereo ? "STEREO" : "MONO"),
            juce::String (spec.shortLabel) + dot + juce::String (s.oversamplingFactor) + "X" + dot + (outStereo ? "ST" : "M"),
            juce::String (spec.shortLabel) + dot + juce::String (s.oversamplingFactor) + "X"
        };

        std::vector<juce::String> statusVals { ! hasSource ? "NO FILE" : (hasInvalidRows() ? "INVALID" : "READY") };
        juce::Colour statusCol = hasInvalidRows() ? Theme::danger() : (hasSource ? Theme::accent() : Theme::phDim());

        if (batchWorker != nullptr)
        {
            const auto total = activeRunToRow.size();
            const int active = juce::jlimit (0, juce::jmax (0, static_cast<int> (total) - 1),
                                             batchActiveIndex.load (std::memory_order_relaxed));
            const float p = juce::jlimit (0.0f, 1.0f, displayBatchItemProgress);
            const int pct = total > 0
                                ? juce::roundToInt (((static_cast<float> (active) + p) / static_cast<float> (total)) * 100.0f)
                                : 0;
            statusVals = { juce::String (active + 1) + "/" + juce::String (total) + dot + juce::String (pct) + "%",
                           juce::String (pct) + "%" };
            statusCol = Theme::accent();
        }
        else if (renderWorker != nullptr)
        {
            statusVals = { juce::String (juce::roundToInt (displayProgress * 100.0f)) + "%" };
            statusCol = Theme::accent();
        }
        else if (const auto& lastBatch = processorRef.renderState.lastBatchResult; lastBatch != nullptr)
        {
            if (lastBatch->error.isNotEmpty() || (lastBatch->succeeded == 0 && lastBatch->failed > 0))
            {
                statusVals = { lastBatch->failed > 0 ? (juce::String (lastBatch->failed) + " FAILED") : juce::String ("FAILED") };
                statusCol = Theme::danger();
            }
            else if (lastBatch->cancelled)
            {
                statusVals = { "CANCELLED" };
                statusCol = Theme::phDim();
            }
            else
            {
                statusVals = {
                    juce::String (lastBatch->succeeded) + "/" + juce::String (lastBatch->itemResults.size()) + " DONE"
                        + dot + juce::String (lastBatch->totalElapsedSeconds, 1) + "S",
                    juce::String (lastBatch->succeeded) + " DONE"
                };
                statusCol = (lastBatch->failed > 0 || lastBatch->overZeroCount > 0) ? Theme::danger() : Theme::accent();
            }
        }
        else if (const auto preview = currentPreviewResult(); preview != nullptr && preview->ok())
        {
            statusVals = {
                formatPeakDb (preview->peakDb) + " / " + formatPeakDb (preview->rmsDb) + " DBFS",
                formatPeakDb (preview->peakDb) + " DBFS"
            };
            statusCol = preview->peakOverZero    ? Theme::danger()
                      : preview->heldSamples > 0 ? Theme::warning()
                                                 : Theme::phInk();
        }

        const std::array<KpiCell, 4> kpis {{
            { "SOURCE", std::move (sourceVals), hasSource ? Theme::phInk() : Theme::phDim() },
            { "QUEUE",  std::move (planVals),   planCol },
            { "OUTPUT", outVals,                Theme::phInk() },
            { "STATUS", std::move (statusVals), statusCol }
        }};

        const auto inner = area.reduced (1).toFloat();
        const float cellW = inner.getWidth() / static_cast<float> (kpis.size());
        const auto keyFont = Ui::spaced (Ui::medium (6.6f), 1.1f);
        const auto valFont = Ui::mono (8.2f);

        for (size_t i = 0; i < kpis.size(); ++i)
        {
            const juce::Rectangle<float> cell (inner.getX() + static_cast<float> (i) * cellW,
                                               inner.getY(), cellW, inner.getHeight());
            if (i > 0)
            {
                g.setColour (Theme::phRule());
                g.fillRect (std::round (cell.getX()), cell.getY() + 9.0f, 1.0f, cell.getHeight() - 18.0f);
            }

            const auto padded = cell.reduced (10.0f, 5.0f);
            Ui::text (g, kpis[i].label, padded.withHeight (14.0f), keyFont, Theme::phDim());

            juce::String chosen = kpis[i].values.back();
            for (const auto& candidate : kpis[i].values)
            {
                if (juce::GlyphArrangement::getStringWidth (valFont, candidate) <= padded.getWidth())
                {
                    chosen = candidate;
                    break;
                }
            }

            g.setColour (kpis[i].colour);
            g.setFont (valFont);
            g.drawText (chosen, padded.withTrimmedTop (15.0f).toNearestInt(),
                        juce::Justification::centredLeft, true);
        }
    }

    void RenderPage::drawBuildNoticeCard (juce::Graphics& g, juce::Rectangle<int> area) const
    {
        if ((! buildFailed && ! buildPending) || area.getHeight() < 46 || area.getWidth() < 120)
            return;

        const auto statusCol = buildFailed ? Theme::error() : Theme::warning();
        const juce::String headline = buildFailed ? "Circuit last failed to build"
                                                  : "Circuit modified since build";
        const juce::String detail = buildNoticeDetail.isNotEmpty()
                                        ? buildNoticeDetail
                                        : (buildFailed ? "Still using the previous build. Click Rebuild."
                                                       : "Click Rebuild to apply edits before rendering.");

        const float textW = static_cast<float> (juce::jmax (60, area.getWidth() - 38));
        juce::AttributedString wrapped;
        wrapped.append (detail, Ui::medium (7.2f), Theme::phInk().withAlpha (0.76f));
        juce::TextLayout layout;
        layout.createLayout (wrapped, textW);

        const int prefH = juce::jlimit (48, area.getHeight(),
                                        8 + 16 + 2 + juce::roundToInt (std::ceil (layout.getHeight())) + 8);
        const auto card = area.removeFromBottom (prefH).toFloat();
        const float radius = Theme::consoleCornerRadius;

        g.setColour (Theme::phPage().withMultipliedAlpha (0.90f));
        g.fillRoundedRectangle (card, radius);
        g.setColour (statusCol.withAlpha (0.55f));
        g.drawRoundedRectangle (card.reduced (0.5f), radius, 1.0f);
        g.setColour (statusCol);
        g.fillRect (card.getX() + 1.0f, card.getY() + 1.0f, 2.0f, card.getHeight() - 2.0f);

        if (noticeIcon != nullptr)
        {
            noticeIcon->drawWithin (g, juce::Rectangle<float> (card.getX() + 10.0f, card.getY() + 11.0f, 12.0f, 12.0f),
                                    juce::RectanglePlacement::centred, 1.0f);
        }

        auto textBox = card.toNearestInt().withTrimmedLeft (28).withTrimmedRight (8).reduced (0, 7);
        g.setFont (Ui::bold (7.8f));
        g.setColour (statusCol);
        g.drawText (headline, textBox.removeFromTop (16), juce::Justification::centredLeft, true);

        textBox.removeFromTop (2);
        layout.draw (g, textBox.toFloat());
    }

    void RenderPage::drawEmptyDropZone (juce::Graphics& g, juce::Rectangle<int> area) const
    {
        const auto frame = area.reduced (22).toFloat();
        const float hover = dropHoverTween.get();

        juce::Path border;
        border.addRectangle (frame);
        const float dashes[] = { 5.0f, 5.0f };
        juce::PathStrokeType (1.0f).createDashedStroke (border, border, dashes, 2);
        g.setColour (Theme::phRule().interpolatedWith (Theme::accent(), hover));
        g.strokePath (border, juce::PathStrokeType (1.0f));

        const float cy = area.toFloat().getCentreY();
        const auto heading = juce::Rectangle<float> (frame.getX() + 16.0f, cy - 26.0f, frame.getWidth() - 32.0f, 22.0f);

        if (isLoadingFile())
        {
            Ui::text (g, "ANALYSING AUDIO FILE...", heading,
                      Ui::spaced (Ui::heavy (8.2f), 1.6f), Theme::accent(), juce::Justification::centred);
            return;
        }

        Ui::text (g, draggingFiles ? "DROP AUDIO FILE TO LOAD" : "LOAD OR DROP AN AUDIO FILE",
                  heading, Ui::spaced (Ui::heavy (8.2f), 1.6f),
                  draggingFiles ? Theme::accent() : Theme::phInk(), juce::Justification::centred);
    }

    RenderPage::WaveformAlignment RenderPage::computeWaveformAlignment (bool inputStereo,
                                                                        bool outputStereo,
                                                                        double inputDurationSeconds,
                                                                        double outputDurationSeconds) noexcept
    {
        WaveformAlignment align;
        align.labelWidth = (inputStereo || outputStereo) ? 18.0f : 0.0f;

        const double inDur = CircuitComponents::Finite::isFinite (inputDurationSeconds) && inputDurationSeconds > 0.0
                                 ? inputDurationSeconds : 0.0;
        const double outDur = CircuitComponents::Finite::isFinite (outputDurationSeconds) && outputDurationSeconds > 0.0
                                  ? outputDurationSeconds : inDur;
        const double total = juce::jmax (inDur, outDur);

        if (total > 1.0e-9)
        {
            align.inputWidthFraction = static_cast<float> (juce::jlimit (0.0, 1.0, inDur / total));
            align.outputWidthFraction = static_cast<float> (juce::jlimit (0.0, 1.0, outDur / total));
        }

        return align;
    }

    void RenderPage::drawWaveformPane (juce::Graphics& g,
                                       juce::Rectangle<int> area,
                                       const OfflineRender::WaveformOverview& overview,
                                       juce::Colour colour,
                                       bool isInput,
                                       bool floatingPointFormat,
                                       float sharedLabelWidth,
                                       float widthFraction,
                                       float revealProgress,
                                       float sweepProgress) const
    {
        const auto bounds = area.toFloat().reduced (12.0f, 8.0f);
        if (bounds.getWidth() < 20.0f || bounds.getHeight() < 18.0f)
            return;

        const bool stereo = overview.channels >= 2 && ! overview.ch1.empty();
        const int laneCount = stereo ? 2 : 1;
        const float laneGap = stereo ? 6.0f : 0.0f;
        const float laneH = (bounds.getHeight() - laneGap) / static_cast<float> (laneCount);
        const float labelW = juce::jmax (sharedLabelWidth, stereo ? 18.0f : 0.0f);
        const float waveX = bounds.getX() + labelW;
        const float waveW = juce::jmax (1.0f, bounds.getWidth() - labelW);
        const float clampedFrac = juce::jlimit (0.0f, 1.0f, widthFraction);
        const float activeW = juce::jmax (1.0f, waveW * clampedFrac);

        const auto layout = processorRef.renderState.settings.channelLayout;
        const auto laneAlpha = [&] (int lane) -> float
        {
            if (! isInput || ! stereo)
                return 1.0f;
            if (layout == OfflineRender::ChannelLayout::left)
                return lane == 0 ? 1.0f : 0.22f;
            if (layout == OfflineRender::ChannelLayout::right)
                return lane == 1 ? 1.0f : 0.22f;
            return 1.0f;
        };

        const float scalePeak = juce::jmax (1.0f, overview.peakLinear);
        const bool checkOverZero = ! isInput;

        for (int lane = 0; lane < laneCount; ++lane)
        {
            const juce::Rectangle<float> laneRect (waveX, bounds.getY() + static_cast<float> (lane) * (laneH + laneGap),
                                                   waveW, laneH);
            const float midY = laneRect.getCentreY();
            const float halfH = (laneRect.getHeight() * 0.45f) * juce::jlimit (0.0f, 1.0f, revealProgress);
            const float alpha = laneAlpha (lane);

            if (labelW > 0.0f)
            {
                const juce::Rectangle<float> tagRect (bounds.getX(), laneRect.getY(), labelW - 4.0f, laneRect.getHeight());
                const juce::String tag = stereo ? (lane == 0 ? "L" : "R") : "M";
                Ui::text (g, tag, tagRect, Ui::mono (7.2f),
                          Theme::phDim().withMultipliedAlpha (alpha), juce::Justification::centredLeft);
            }

            g.setColour (Theme::phRule().withAlpha (0.35f * alpha));
            g.fillRect (laneRect.getX(), laneRect.getY(), laneRect.getWidth(), 1.0f);
            g.fillRect (laneRect.getX(), laneRect.getBottom() - 1.0f, laneRect.getWidth(), 1.0f);
            g.setColour (Theme::phRule().withAlpha (0.65f * alpha));
            g.fillRect (laneRect.getX(), std::round (midY), laneRect.getWidth(), 1.0f);

            const auto& cols = lane == 0 ? overview.ch0 : overview.ch1;
            const int totalCols = overview.columns;
            const int drawnCols = juce::jmin (overview.filledColumns, static_cast<int> (cols.size()));
            if (totalCols <= 0 || drawnCols <= 0)
                continue;

            const float colW = activeW / static_cast<float> (totalCols);
            const float barW = juce::jmax (1.0f, std::ceil (colW));
            const auto normalCol = colour.withAlpha ((isInput ? 0.78f : 0.88f) * alpha);
            const auto hotCol = Theme::danger().withAlpha (0.95f * alpha);

            for (int c = 0; c < drawnCols; ++c)
            {
                const float rawLo = cols[static_cast<size_t> (c)][0];
                const float rawHi = cols[static_cast<size_t> (c)][1];
                const float colPeak = juce::jmax (std::abs (rawLo), std::abs (rawHi));
                const bool over = checkOverZero && (colPeak > 1.0f || (! floatingPointFormat && colPeak >= 1.0f));

                const float lo = juce::jlimit (-1.0f, 1.0f, rawLo / scalePeak);
                const float hi = juce::jlimit (-1.0f, 1.0f, rawHi / scalePeak);
                const float yTop = midY - hi * halfH;
                const float yBot = midY - lo * halfH;
                const float h = juce::jmax (1.2f, yBot - yTop);
                const float x = waveX + static_cast<float> (c) * colW;
                g.setColour (over ? hotCol : normalCol);
                g.fillRect (x, yTop, barW, h);
            }
        }

        // When the output includes a ring-out tail longer than the source, mark where the source
        // ends so the aligned time axis stays immediately clear.
        if (isInput && clampedFrac < 0.999f)
        {
            const float endX = std::round (waveX + activeW);
            const float tailW = juce::jmax (0.0f, waveX + waveW - endX);
            g.setColour (Theme::phRule().withAlpha (0.75f));
            g.fillRect (endX, bounds.getY(), 1.0f, bounds.getHeight());
            if (tailW >= 34.0f)
            {
                Ui::text (g, "TAIL", juce::Rectangle<float> (endX + 4.0f, bounds.getY(), tailW - 6.0f, bounds.getHeight()),
                          Ui::spaced (Ui::medium (6.4f), 1.2f), Theme::phDim().withAlpha (0.55f),
                          juce::Justification::centred);
            }
        }

        if (sweepProgress >= 0.0f && sweepProgress <= 1.0f)
        {
            const float cursorX = waveX + activeW * sweepProgress;
            const float trailW = juce::jmin (48.0f, cursorX - waveX);
            if (trailW > 1.0f)
            {
                juce::ColourGradient grad (Theme::accent().withAlpha (0.0f), cursorX - trailW, bounds.getY(),
                                           Theme::accent().withAlpha (0.20f), cursorX, bounds.getY(), false);
                g.setGradientFill (grad);
                g.fillRect (cursorX - trailW, bounds.getY(), trailW, bounds.getHeight());
            }

            g.setColour (Theme::accent());
            g.fillRect (std::round (cursorX), bounds.getY(), 1.5f, bounds.getHeight());
        }
    }

    void RenderPage::paint (juce::Graphics& g)
    {
        g.fillAll (Theme::phPage());

        // 1. Top bar: page title + preset badge + status line.
        g.setColour (Theme::phRule());
        g.fillRect (topBar.getX(), topBar.getBottom() - 1, topBar.getWidth(), 1);

        {
            const auto barSpan = topBar.withRight (renderButton.getX() - 12).withHeight (34);
            const auto headingFont = Ui::spaced (Ui::heavy (9.2f), 2.0f);
            const auto subFont = Ui::mono (7.4f);
            const auto statusFont = Ui::mono (7.2f);

            const float headingW = juce::GlyphArrangement::getStringWidth (headingFont, "OFFLINE RENDER");
            const juce::String sub = processorRef.presetName.isNotEmpty()
                                         ? (juce::String::fromUTF8 ("  \xc2\xb7  ") + processorRef.presetName.toUpperCase())
                                         : juce::String();
            const int desiredTitleW = juce::roundToInt (std::ceil (
                headingW + (sub.isNotEmpty() ? juce::GlyphArrangement::getStringWidth (subFont, sub) + 4.0f : 0.0f)));

            int statusW = 0;
            juce::String shownStatus = status;
            if (shownStatus.isNotEmpty())
            {
                const int maxStatusW = juce::jmax (120, barSpan.getWidth() - juce::jmin (desiredTitleW, barSpan.getWidth() * 62 / 100) - 18);
                while (juce::GlyphArrangement::getStringWidth (statusFont, shownStatus) > static_cast<float> (maxStatusW)
                       && shownStatus.contains ("  |  "))
                    shownStatus = shownStatus.upToLastOccurrenceOf ("  |  ", false, false);

                statusW = juce::jmin (maxStatusW,
                                      juce::roundToInt (std::ceil (juce::GlyphArrangement::getStringWidth (statusFont, shownStatus))) + 4);
            }

            const int titleW = juce::jmax (0, barSpan.getWidth() - (statusW > 0 ? statusW + 16 : 0));
            const auto dynTitle = barSpan.withWidth (titleW);

            Ui::text (g, "OFFLINE RENDER", dynTitle.toFloat(), headingFont, Theme::phInk());
            if (sub.isNotEmpty() && static_cast<float> (dynTitle.getWidth()) > headingW + 24.0f)
            {
                g.setFont (subFont);
                g.setColour (Theme::phDim());
                g.drawText (sub, dynTitle.withTrimmedLeft (juce::roundToInt (headingW) + 2),
                            juce::Justification::centredLeft, true);
            }

            if (shownStatus.isNotEmpty() && statusW > 40)
            {
                const auto dynStatus = barSpan.withTrimmedLeft (barSpan.getWidth() - statusW);
                g.setFont (statusFont);
                g.setColour (statusTone == StatusTone::danger  ? Theme::danger()
                           : statusTone == StatusTone::warning ? Theme::warning()
                                                               : Theme::phDim());
                g.drawText (shownStatus, dynStatus, juce::Justification::centredRight, true);
            }
        }

        // 2. Left settings rail card.
        g.setColour (Theme::phTile());
        g.fillRect (leftRail);
        g.setColour (Theme::phRule());
        g.drawRect (leftRail, 1);

        Ui::Sheet::drawHeading (g, sourceHeader.toFloat(), "SOURCE");

        const auto& source = processorRef.renderState.source;
        if (source != nullptr && source->ok())
        {
            auto meta = fileMetaArea.toFloat();
            g.setColour (Theme::phInk());
            g.setFont (Ui::medium (7.8f));
            g.drawText (source->file.getFileName(), meta.removeFromTop (16.0f).toNearestInt(),
                        juce::Justification::centredLeft, true);

            const juce::String specLine = formatRate (source->sampleRate)
                                        + juce::String::fromUTF8 (" \xc2\xb7 ")
                                        + (source->bitsPerSample > 0 ? juce::String (source->bitsPerSample) + "B" : source->formatName.toUpperCase())
                                        + juce::String::fromUTF8 (" \xc2\xb7 ")
                                        + (source->numChannels == 1 ? "MONO" : "STEREO")
                                        + juce::String::fromUTF8 (" \xc2\xb7 ")
                                        + formatDuration (source->durationSeconds);
            Ui::text (g, specLine, meta, Ui::mono (6.8f), Theme::phDim(), juce::Justification::centredLeft);
        }
        else if (source != nullptr && source->error.isNotEmpty())
        {
            Ui::text (g, source->error, fileMetaArea.toFloat(), Ui::medium (7.2f), Theme::warning(),
                      juce::Justification::centredLeft);
        }
        else
        {
            Ui::text (g, "No file loaded. Drop or choose audio.", fileMetaArea.toFloat(),
                      Ui::medium (7.2f), Theme::phDim(), juce::Justification::centredLeft);
        }

        Ui::Sheet::drawHeading (g, outputHeader.toFloat(), "OUTPUT");
        Ui::Sheet::drawLabel (g, formatRow.toFloat().withWidth (62.0f), "FORMAT");
        Ui::Sheet::drawLabel (g, rateRow.toFloat().withWidth (62.0f), "RATE");
        Ui::Sheet::drawLabel (g, osLabelRow.toFloat(), "OVERSAMPLING");
        Ui::Sheet::drawLabel (g, channelLabelRow.toFloat(), "CHANNELS");
        Ui::text (g, channelRoutingSummary(), channelNoteRow.toFloat(), Ui::mono (6.5f),
                  Theme::phDim(), juce::Justification::centredLeft);

        Ui::Sheet::drawHeading (g, signalHeader.toFloat(), "SIGNAL");
        Ui::Sheet::drawLabel (g, tailRow.toFloat().withTrimmedRight (100.0f), "TAIL");
        Ui::Sheet::drawLabel (g, levelUnitLabelRow.toFloat(), "IN / OUT UNIT");
        Ui::Sheet::drawLabel (g, cabinetRow.toFloat().withTrimmedRight (60.0f), "CABINET IR");
        if (cabinetAvailable && cabinetFileName.isNotEmpty())
        {
            const auto cabNote = juce::Rectangle<float> (static_cast<float> (cabinetRow.getX()),
                                                         static_cast<float> (cabinetRow.getBottom() + 2),
                                                         static_cast<float> (cabinetRow.getWidth()), 13.0f);
            Ui::text (g, cabinetFileName.toUpperCase(), cabNote, Ui::mono (6.4f),
                      Theme::phDim(), juce::Justification::centredLeft);
        }

        drawBuildNoticeCard (g, buildNoticeArea);

        // 3. KPI strip.
        drawKpiBar (g, kpiBar);

        // 4. Parameter Matrix Card.
        g.setColour (Theme::phWell());
        g.fillRect (matrixCard);
        g.setColour (Theme::phRule());
        g.drawRect (matrixCard, 1);

        g.setColour (Theme::phTile());
        g.fillRect (matrixToolbar);
        g.setColour (Theme::phRule());
        g.fillRect (matrixToolbar.getX(), matrixToolbar.getBottom(), matrixToolbar.getWidth(), 1);

        const juce::String mTitle = "PARAMETER MATRIX";
        const auto mTitleFont = Ui::spaced (Ui::heavy (7.5f), 1.4f);
        Ui::text (g, mTitle, matrixToolbar.toFloat().reduced (10.0f, 0.0f), mTitleFont, Theme::phInk());

        const float mTitleW = juce::GlyphArrangement::getStringWidth (mTitleFont, mTitle);
        const juce::String countBadge = hasInvalidRows()
                                            ? juce::String ("FIX ERRORS")
                                            : (juce::String (totalPlannedRuns) + (totalPlannedRuns == 1 ? " RUN" : " RUNS"));
        Ui::text (g, juce::String::fromUTF8 ("  \xc2\xb7  ") + countBadge,
                  matrixToolbar.toFloat().withTrimmedLeft (12.0f + mTitleW).withRight (static_cast<float> (addRowButton.getX() - 8)),
                  Ui::mono (7.0f),
                  hasInvalidRows() ? Theme::danger() : (totalPlannedRuns > 1 ? Theme::accent() : Theme::phDim()));

        // Overall batch progress rail along bottom of matrix toolbar while rendering multiple files.
        if (batchWorker != nullptr && ! activeRunToRow.empty())
        {
            const int active = juce::jlimit (0, static_cast<int> (activeRunToRow.size()) - 1,
                                             batchActiveIndex.load (std::memory_order_relaxed));
            const float overall = (static_cast<float> (active) + juce::jlimit (0.0f, 1.0f, displayBatchItemProgress))
                                / static_cast<float> (activeRunToRow.size());
            g.setColour (Theme::accent());
            g.fillRect (static_cast<float> (matrixToolbar.getX()),
                        static_cast<float> (matrixToolbar.getBottom() - 1),
                        static_cast<float> (matrixToolbar.getWidth()) * overall, 2.0f);
        }

        // Matrix footer: live cell expansion preview, validation error, or plain-English guide.
        g.setColour (Theme::phTile());
        g.fillRect (matrixFooter);
        g.setColour (Theme::phRule());
        g.fillRect (matrixFooter.getX(), matrixFooter.getY(), matrixFooter.getWidth(), 1);

        const auto footerBox = matrixFooter.reduced (10, 0);
        const bool showingError = hasInvalidRows() && activeCellHint.isEmpty();

        if (activeCellHint.isNotEmpty() || showingError)
        {
            const juce::String footerText = activeCellHint.isNotEmpty() ? activeCellHint : firstValidationError;
            const bool hintIsError = showingError || activeCellHintIsError;
            g.setFont (Ui::mono (6.8f));
            g.setColour (hintIsError ? Theme::danger() : Theme::accent());
            g.drawText (footerText, footerBox, juce::Justification::centredLeft, true);
        }
        else
        {
            // Styled plain-English quick reference with distinct code-expression highlights.
            struct Chunk { const char* text; bool isExpr; };
            static constexpr Chunk chunks[] = {
                { "Single: ",   false }, { "5",          true  },
                { "   |   List: ", false }, { "2, 5, 8", true  },
                { "   |   Range: ", false }, { "5-9-.5", true  },
                { " (5 to 9, step 0.5)   |   Switch: ", false }, { "ON, OFF, ALL", true }
            };

            const auto labelFont = Ui::medium (7.0f);
            const auto exprFont = Ui::mono (7.0f);
            float cx = static_cast<float> (footerBox.getX());
            const float maxX = static_cast<float> (footerBox.getRight());
            const float fy = static_cast<float> (footerBox.getY());
            const float fh = static_cast<float> (footerBox.getHeight());

            for (const auto& chunk : chunks)
            {
                const auto& f = chunk.isExpr ? exprFont : labelFont;
                const juce::String s (chunk.text);
                const float w = juce::GlyphArrangement::getStringWidth (f, s);
                if (cx + w > maxX)
                    break;
                g.setFont (f);
                g.setColour (chunk.isExpr ? Theme::accent() : Theme::phDim());
                g.drawText (s, juce::Rectangle<float> (cx, fy, w + 2.0f, fh).toNearestInt(),
                            juce::Justification::centredLeft, false);
                cx += w;
            }
        }

        // 5. Right-side Rendered Outputs List Panel (always visible: shows planned & rendered captures).
        g.setColour (Theme::phWell());
        g.fillRect (outputsPanel);
        g.setColour (Theme::phRule());
        g.drawRect (outputsPanel, 1);

        g.setColour (Theme::phTile());
        g.fillRect (outputsHeader);
        g.setColour (Theme::phRule());
        g.fillRect (outputsHeader.getX(), outputsHeader.getBottom(), outputsHeader.getWidth(), 1);

        {
            const juce::String title = "OUTPUTS  (" + juce::String (plannedEntries.size()) + ")";
            const int rightPad = jumpClippedButton.isVisible() ? 92 : 10;
            Ui::text (g, title, outputsHeader.toFloat().withTrimmedLeft (10.0f).withTrimmedRight (static_cast<float> (rightPad)),
                      Ui::spaced (Ui::heavy (7.4f), 1.4f), Theme::phInk());

            if (plannedEntries.empty())
            {
                Ui::text (g, hasInvalidRows() ? "Fix matrix syntax to preview outputs."
                                              : "Add rows above to queue renders.",
                          outputsBodyArea.reduced (14).toFloat(), Ui::medium (7.4f),
                          hasInvalidRows() ? Theme::danger() : Theme::phDim(), juce::Justification::centred);
            }
        }

        // 6. Waveform Visualiser Well.
        g.setColour (Theme::phWell());
        g.fillRect (waveformWell);
        g.setColour (Theme::phRule());
        g.drawRect (waveformWell, 1);

        const bool hasSource = source != nullptr && source->ok();
        if (! hasSource)
        {
            drawEmptyDropZone (g, waveformWell.reduced (1));
            return;
        }

        const auto drawSubHeader = [&] (juce::Rectangle<int> h, const juce::String& left,
                                        const juce::String& right, int rightPad, juce::Colour rightCol)
        {
            g.setColour (Theme::phTile());
            g.fillRect (h);
            g.setColour (Theme::phRule());
            g.fillRect (h.getX(), h.getBottom() - 1, h.getWidth(), 1);

            const auto line = h.toFloat().reduced (10.0f, 0.0f);
            Ui::text (g, left, line, Ui::spaced (Ui::heavy (7.4f), 1.4f), Theme::phInk());

            if (right.isNotEmpty())
                Ui::text (g, right, line.withTrimmedRight (static_cast<float> (rightPad)),
                          Ui::mono (7.0f), rightCol, juce::Justification::centredRight);
        };

        const auto preview = currentPreviewResult();
        const auto previewFileName = currentPreviewLabel();

        const bool renderingNow = isRendering();
        const bool inputStereo = source->overview.channels >= 2 && ! source->overview.ch1.empty();
        const bool outputStereo = renderingNow
                                      ? (cachedLiveOverview.channels >= 2 && ! cachedLiveOverview.ch1.empty())
                                  : (preview != nullptr && preview->ok())
                                      ? (preview->outputOverview.channels >= 2 && ! preview->outputOverview.ch1.empty())
                                      : (OfflineRender::outputChannelsFor (processorRef.renderState.settings.channelLayout) >= 2);

        const double clampedTail = CircuitComponents::Finite::isFinite (processorRef.renderState.settings.tailSeconds)
                                       ? juce::jlimit (0.0, 10.0, processorRef.renderState.settings.tailSeconds)
                                       : 0.0;
        const double outputDur = renderingNow
                                     ? (source->durationSeconds + clampedTail)
                                 : (preview != nullptr && preview->ok() && preview->durationSeconds > 0.0)
                                     ? preview->durationSeconds
                                     : source->durationSeconds;

        const auto align = computeWaveformAlignment (inputStereo, outputStereo,
                                                     source->durationSeconds, outputDur);

        const juce::String inRight = source->file.getFileName().toUpperCase()
                                   + juce::String::fromUTF8 ("  \xc2\xb7  ")
                                   + formatLinearPeakDb (source->overview.peakLinear);
        drawSubHeader (inputHeader, "INPUT WAVEFORM", inRight, 0, Theme::phDim());
        drawWaveformPane (g, inputPlotArea, source->overview,
                          Theme::phInk(), true, true, align.labelWidth, align.inputWidthFraction,
                          inputRevealTween.get(), -1.0f);

        g.setColour (Theme::phRule());
        g.fillRect (waveformWell.getX() + 1, outputHeaderBar.getY() - 1, waveformWell.getWidth() - 2, 1);

        juce::String outRight;
        juce::Colour outRightCol = Theme::phDim();

        if (batchWorker != nullptr)
        {
            const int active = juce::jlimit (0, juce::jmax (0, static_cast<int> (activeRunNames.size()) - 1),
                                             batchActiveIndex.load (std::memory_order_relaxed));
            const juce::String curName = active < static_cast<int> (activeRunNames.size())
                                             ? activeRunNames[static_cast<size_t> (active)].toUpperCase()
                                             : juce::String();
            outRight = "RENDERING " + juce::String (active + 1) + "/" + juce::String (activeRunNames.size())
                     + (curName.isNotEmpty() ? (juce::String::fromUTF8 ("  \xc2\xb7  ") + curName) : juce::String())
                     + juce::String::fromUTF8 ("  \xc2\xb7  ")
                     + juce::String (juce::roundToInt (displayBatchItemProgress * 100.0f)) + "%";
            outRightCol = Theme::accent();
        }
        else if (renderWorker != nullptr)
        {
            outRight = "RENDERING " + juce::String (juce::roundToInt (displayProgress * 100.0f)) + "%";
            outRightCol = Theme::accent();
        }
        else if (preview != nullptr && preview->ok())
        {
            const bool stale = preview->builtCount != 0 && preview->builtCount != processorRef.getBuildCount();
            juce::StringArray parts;
            parts.add (previewFileName);
            parts.add (formatPeakDb (preview->peakDb) + " / " + formatPeakDb (preview->rmsDb) + " DBFS");
            if (stale)
                parts.add ("PREVIOUS BUILD");
            outRight = parts.joinIntoString (juce::String::fromUTF8 ("  \xc2\xb7  "));
            outRightCol = preview->peakOverZero ? Theme::danger()
                        : stale                 ? Theme::warning()
                                                : Theme::phDim();
        }
        else if (preview != nullptr && preview->error.isNotEmpty())
        {
            outRight = "FAILED";
            outRightCol = Theme::error();
        }

        const int rightPad = revealButton.isVisible() ? 68 : 0;
        drawSubHeader (outputHeaderBar, "RENDERED OUTPUT", outRight, rightPad, outRightCol);

        const auto outPlot = outputPlotArea;
        if (renderingNow)
        {
            const float prog = juce::jlimit (0.0f, 1.0f, batchWorker != nullptr ? displayBatchItemProgress : displayProgress);
            const float sweep = cachedLiveOverview.columns > 0
                                    ? juce::jlimit (0.0f, 1.0f, static_cast<float> (cachedLiveOverview.filledColumns)
                                                                    / static_cast<float> (cachedLiveOverview.columns))
                                    : prog;
            g.setColour (Theme::phTrack());
            g.fillRect (outPlot.getX(), outPlot.getY(), outPlot.getWidth(), 2);
            g.setColour (Theme::accent());
            g.fillRect (static_cast<float> (outPlot.getX()), static_cast<float> (outPlot.getY()),
                        static_cast<float> (outPlot.getWidth()) * prog, 2.0f);

            const bool liveFloat = OfflineRender::formatSpec (processorRef.renderState.settings.format).floatingPoint;
            drawWaveformPane (g, outPlot.withTrimmedTop (2), cachedLiveOverview,
                              Theme::accent(), false, liveFloat, align.labelWidth, align.outputWidthFraction,
                              1.0f, sweep);
        }
        else if (preview != nullptr && preview->ok())
        {
            const bool previewFloat = OfflineRender::formatSpec (preview->format).floatingPoint;
            drawWaveformPane (g, outPlot, preview->outputOverview,
                              Theme::accent(), false, previewFloat, align.labelWidth, align.outputWidthFraction,
                              outputRevealTween.get(), -1.0f);

            const float rev = outputRevealTween.get();
            if (rev < 1.0f)
            {
                g.setColour (Theme::accent().withAlpha (0.85f * (1.0f - rev)));
                g.fillRect (outPlot.getX(), outPlot.getY(), outPlot.getWidth(), 2);
            }

            juce::StringArray notes;
            bool dangerNote = false;
            if (preview->peakOverZero)
            {
                notes.add (preview->clipped ? "CLIPPED (> 0 DBFS)" : "PEAK OVER 0 DBFS");
                dangerNote = true;
            }
            if (preview->heldSamples > 0)
                notes.add (juce::String (preview->heldSamples) + " HELD SAMPLES");
            if (preview->cabinetWarning.isNotEmpty())
                notes.add (preview->cabinetWarning.toUpperCase());

            if (! notes.isEmpty())
            {
                const auto badgeArea = outPlot.reduced (12, 6).removeFromBottom (16);
                Ui::text (g, notes.joinIntoString ("  |  "), badgeArea.toFloat(),
                          Ui::mono (6.8f), dangerNote ? Theme::danger() : Theme::warning(),
                          juce::Justification::centredRight);
            }
        }
        else if (preview != nullptr && preview->error.isNotEmpty())
        {
            Ui::text (g, preview->error, outPlot.reduced (20).toFloat(),
                      Ui::medium (8.0f), Theme::error(), juce::Justification::centred);
        }
        else
        {
            const juce::String prompt = totalPlannedRuns > 1
                                            ? ("Click RENDER " + juce::String (totalPlannedRuns) + " to process all matrix settings.")
                                            : "Click RENDER to process through the current circuit.";
            Ui::text (g, prompt, outPlot.reduced (20).toFloat(), Ui::medium (7.8f), Theme::phDim(),
                      juce::Justification::centred);
        }
    }
} // namespace Celine
