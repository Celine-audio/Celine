#include "RenderPage.h"

#include "Icons.h"
#include "KnobPositions.h"
#include "PluginLookAndFeel.h"

#include <CelineUI/EmbeddedAssets.h>
#include <CelineUI/Theme.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace Celine
{
    namespace
    {
        constexpr int leftRailWidth = 248;
        constexpr int matrixRowHeight = 34;
        constexpr int matrixHeaderHeight = 26;
        constexpr int matrixFooterHeight = 24;
        constexpr int outputItemHeight = 42;

        juce::String formatDuration (double seconds)
        {
            if (! std::isfinite (seconds) || seconds < 0.0)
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

        juce::String formatRate (double hz)
        {
            if (! std::isfinite (hz) || hz <= 0.0)
                return "--";

            const double khz = hz / 1000.0;
            const bool wholeKhz = std::abs (khz - std::round (khz)) < 0.01;
            return juce::String (khz, wholeKhz ? 0 : 1) + " KHZ";
        }

        juce::String formatPeakDb (float db)
        {
            if (! std::isfinite (db) || db <= -120.0f)
                return "-INF";

            return (db > 0.05f ? "+" : "") + juce::String (db, 1);
        }

        juce::String formatLinearPeakDb (float linear)
        {
            if (! std::isfinite (linear) || linear <= 1.0e-6f)
                return "-INF DBFS";

            const float db = 20.0f * std::log10 (linear);
            return formatPeakDb (db) + " DBFS";
        }

        int oversamplingIndexOf (int factor) noexcept
        {
            const auto& factors = OfflineRender::oversamplingFactors;
            for (size_t i = 0; i < factors.size(); ++i)
                if (factors[i] == factor)
                    return static_cast<int> (i);
            return 2; // 4x default
        }

        int sampleRateIndexOf (double rate) noexcept
        {
            const auto& rates = OfflineRender::sampleRateChoices;
            for (size_t i = 0; i < rates.size(); ++i)
                if (std::abs (rates[i] - rate) < 1.0)
                    return static_cast<int> (i);
            return 0;
        }

        juce::String supportedAudioWildcards()
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            return formats.getWildcardForAllFormats();
        }

        bool isSupportedAudioExtension (const juce::File& file)
        {
            const auto ext = file.getFileExtension().toLowerCase();
            return ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac"
                || ext == ".ogg" || ext == ".mp3" || ext == ".m4a" || ext == ".caf";
        }

        juce::String formatStepPreviewList (const std::vector<double>& values,
                                            const SchematicModel::LiveControl* ctrl)
        {
            const auto fmt = [ctrl] (double v) -> juce::String
            {
                if (ctrl != nullptr && ctrl->kind == SchematicModel::LiveControl::Kind::Switch)
                {
                    if (ctrl->positions <= 2)
                        return v >= 0.5 ? "ON" : "OFF";
                    return juce::String (juce::roundToInt (v) + 1);
                }

                const double rounded = std::round (v * 100.0) / 100.0;
                if (std::abs (rounded - std::round (rounded)) < 1.0e-5)
                    return juce::String (static_cast<int> (std::llround (rounded)));
                juce::String s (rounded, 2);
                while (s.containsChar ('.') && (s.endsWithChar ('0') || s.endsWithChar ('.')))
                    s = s.dropLastCharacters (1);
                return s;
            };

            juce::StringArray items;
            if (values.size() <= 7)
            {
                for (const double v : values)
                    items.add (fmt (v));
            }
            else
            {
                for (size_t i = 0; i < 4; ++i)
                    items.add (fmt (values[i]));
                items.add ("...");
                items.add (fmt (values[values.size() - 2]));
                items.add (fmt (values.back()));
            }

            return items.joinIntoString (", ") + " (" + juce::String (values.size()) + " steps)";
        }

        juce::String formatRowFilePreview (const OfflineRender::TableRow& row,
                                           const OfflineRender::RowExpansion* exp,
                                           OfflineRender::OutputFormat fmt,
                                           bool multiline = false)
        {
            if (exp == nullptr)
                return {};

            if (! exp->ok())
                return exp->error;

            const auto& entries = exp->entries;
            std::set<juce::String> scratch;
            const auto firstName = OfflineRender::uniqueOutputFileFromStem (
                {}, entries.front().fileStem, fmt, scratch).getFileName();

            if (entries.size() == 1)
            {
                if (! row.runResults.empty() && row.runResults.front() != nullptr && row.runResults.front()->ok())
                    return row.runResults.front()->outputFile.getFileName();
                return firstName;
            }

            const auto lastName = OfflineRender::uniqueOutputFileFromStem (
                {}, entries.back().fileStem, fmt, scratch).getFileName();
            return multiline
                       ? (firstName + juce::String::fromUTF8 ("\n\xe2\x86\x92 ") + lastName)
                       : (firstName + juce::String::fromUTF8 ("  \xe2\x86\x92  ") + lastName);
        }

        juce::String formatStaticRowResultText (const OfflineRender::TableRow& row,
                                                const OfflineRender::RowExpansion* exp)
        {
            const bool invalid = exp != nullptr && ! exp->ok();
            if (invalid)
                return "INVALID";

            const int plannedCount = (exp != nullptr && exp->ok())
                                         ? static_cast<int> (exp->entries.size())
                                         : 0;

            bool anyDone = false, anyFailed = false;
            float highestPeak = -144.0f;
            int succeededCount = 0;

            for (const auto& res : row.runResults)
            {
                if (res == nullptr)
                    continue;
                if (res->ok())
                {
                    anyDone = true;
                    ++succeededCount;
                    if (res->peakDb > highestPeak)
                        highestPeak = res->peakDb;
                }
                else if (! res->cancelled)
                {
                    anyFailed = true;
                }
            }

            if (anyFailed && ! anyDone)
                return "FAILED";

            if (anyDone)
            {
                if (succeededCount == 1 && plannedCount <= 1)
                    return formatPeakDb (highestPeak) + " DB";

                return juce::String (succeededCount) + "/" + juce::String (juce::jmax (plannedCount, succeededCount))
                     + juce::String::fromUTF8 (" \xc2\xb7 ") + formatPeakDb (highestPeak) + " DB";
            }

            return juce::String (plannedCount) + (plannedCount == 1 ? " RUN" : " RUNS");
        }
    } // namespace

    //==========================================================================
    struct RenderPage::InspectWorker : juce::Thread
    {
        InspectWorker (RenderPage& p, uint64_t gen, juce::File f)
            : juce::Thread ("Celine render inspect"), page (&p), generation (gen), file (std::move (f))
        {
        }

        void run() override
        {
            auto info = std::make_shared<const OfflineRender::SourceInfo> (
                OfflineRender::inspectAudioFile (file, [this] { return threadShouldExit(); }));

            if (threadShouldExit())
                return;

            juce::MessageManager::callAsync ([safe = page, parsed = std::move (info), gen = generation]
            {
                if (safe != nullptr)
                    safe->inspectFinished (parsed, gen);
            });
        }

        juce::Component::SafePointer<RenderPage> page;
        uint64_t generation;
        juce::File file;
    };

    //==========================================================================
    struct RenderPage::RenderWorker : juce::Thread
    {
        RenderWorker (RenderPage& p,
                      uint64_t gen,
                      uint32_t buildCount,
                      size_t srcRowIndex,
                      std::unique_ptr<SchematicModel::Schematic> sheet,
                      juce::File inFile,
                      juce::File outFile,
                      OfflineRender::Settings set)
            : juce::Thread ("Celine offline render"),
              page (&p),
              progress (&p.renderProgress),
              live (&p.liveOverview),
              generation (gen),
              builtCount (buildCount),
              rowIndex (srcRowIndex),
              schematic (std::move (sheet)),
              inputFile (std::move (inFile)),
              outputFile (std::move (outFile)),
              settings (set)
        {
        }

        void run() override
        {
            auto raw = OfflineRender::render (*schematic, {}, inputFile, outputFile, settings,
                                              progress, [this] { return threadShouldExit(); }, live);
            raw.builtCount = builtCount;

            auto result = std::make_shared<const OfflineRender::Result> (std::move (raw));

            juce::MessageManager::callAsync ([safe = page, rIdx = rowIndex, rendered = std::move (result), gen = generation]
            {
                if (safe != nullptr)
                    safe->singleRenderFinished (rIdx, rendered, gen);
            });
        }

        juce::Component::SafePointer<RenderPage> page;
        std::atomic<float>* progress;
        OfflineRender::LiveOverview* live;
        uint64_t generation;
        uint32_t builtCount;
        size_t rowIndex;
        std::unique_ptr<SchematicModel::Schematic> schematic;
        juce::File inputFile, outputFile;
        OfflineRender::Settings settings;
    };

    //==========================================================================
    struct RenderPage::BatchWorker : juce::Thread
    {
        BatchWorker (RenderPage& p,
                     uint64_t gen,
                     uint32_t buildCount,
                     std::unique_ptr<SchematicModel::Schematic> baseSheet,
                     juce::File inFile,
                     juce::File outDir,
                     OfflineRender::Settings baseSet,
                     std::vector<OfflineRender::BatchEntry> batchEntries)
            : juce::Thread ("Celine batch render"),
              page (&p),
              activeIndex (&p.batchActiveIndex),
              itemProgress (&p.batchItemProgress),
              live (&p.liveOverview),
              generation (gen),
              builtCount (buildCount),
              schematic (std::move (baseSheet)),
              inputFile (std::move (inFile)),
              outputDirectory (std::move (outDir)),
              settings (baseSet),
              entries (std::move (batchEntries))
        {
        }

        void run() override
        {
            auto onDone = [safe = page, gen = generation, bc = builtCount] (size_t idx, const OfflineRender::Result& r)
            {
                auto copy = std::make_shared<OfflineRender::Result> (r);
                copy->builtCount = bc;
                juce::MessageManager::callAsync ([safe, idx, item = std::move (copy), gen]
                {
                    if (safe != nullptr)
                        safe->batchItemFinished (idx, item, gen);
                });
            };

            auto batch = std::make_shared<const OfflineRender::BatchResult> (
                OfflineRender::renderBatch (*schematic, inputFile, outputDirectory, settings, entries,
                                            activeIndex, itemProgress, onDone,
                                            [this] { return threadShouldExit(); }, live));

            juce::MessageManager::callAsync ([safe = page, summary = std::move (batch), gen = generation]
            {
                if (safe != nullptr)
                    safe->batchFinished (summary, gen);
            });
        }

        juce::Component::SafePointer<RenderPage> page;
        std::atomic<int>* activeIndex;
        std::atomic<float>* itemProgress;
        OfflineRender::LiveOverview* live;
        uint64_t generation;
        uint32_t builtCount;
        std::unique_ptr<SchematicModel::Schematic> schematic;
        juce::File inputFile, outputDirectory;
        OfflineRender::Settings settings;
        std::vector<OfflineRender::BatchEntry> entries;
    };

    //==========================================================================
    /** Shared horizontal column geometry for MatrixHeader and MatrixRow. */
    struct RenderPage::MatrixLayout
    {
        struct Span { int x = 0; int w = 0; };

        Span ordinal;
        Span label;
        std::vector<Span> controls;
        Span inGain;
        Span outGain;
        Span previewFile;
        Span result;
        Span actions;
        int totalWidth = 0;

        static MatrixLayout compute (int viewportWidth,
                                     const std::vector<SchematicModel::LiveControl>& controls,
                                     const std::vector<OfflineRender::TableRow>& rows,
                                     const std::vector<OfflineRender::RowExpansion>& expansions,
                                     OfflineRender::OutputFormat format,
                                     OfflineRender::LevelUnit levelUnit)
        {
            MatrixLayout m;
            constexpr int ordW = 34;
            constexpr int actionsW = 52;
            constexpr int maxColW = 260;
            constexpr int minPreviewColW = 200;
            constexpr int maxPreviewColW = 360;
            constexpr int minResultColW = 70;
            constexpr int maxResultColW = 108;

            const auto hdrFont = Ui::spaced (Ui::medium (6.6f), 1.1f);
            const auto hintFont = Ui::mono (6.0f);
            const auto labelFont = Ui::medium (7.6f);
            const auto valFont = Ui::mono (7.4f);
            const auto fileFont = Ui::mono (6.6f);
            const auto resFont = Ui::mono (7.0f);

            const auto strW = [] (const juce::Font& f, const juce::String& s)
            {
                return juce::roundToInt (std::ceil (juce::GlyphArrangement::getStringWidth (f, s)));
            };

            const size_t numControls = controls.size();

            // 1. Content-aware minimum width for LABEL so typed labels never cut off.
            int minLabelW = 108;
            for (const auto& row : rows)
                if (row.label.isNotEmpty())
                    minLabelW = juce::jmax (minLabelW, strW (labelFont, row.label) + 24);
            minLabelW = juce::jmin (maxColW, minLabelW);

            // 2. Content-aware minimum width for each control column (fits BOTH full header + hint
            //    AND the widest expression typed in that column across all rows).
            std::vector<int> ctrlMinW (numControls, 92);
            for (size_t c = 0; c < numControls; ++c)
            {
                const auto& ctrl = controls[c];
                const juce::String hint = ctrl.kind == SchematicModel::LiveControl::Kind::Pot
                                              ? juce::String ("0-10")
                                        : ctrl.positions <= 2
                                              ? juce::String ("SW")
                                              : ("1-" + juce::String (ctrl.positions));
                const int headerNeeded = strW (hdrFont, ctrl.name.toUpperCase())
                                       + strW (hintFont, hint) + 24;
                int w = juce::jmax (92, headerNeeded);

                const int key = ctrl.primaryElementId();
                for (const auto& row : rows)
                {
                    if (const auto it = row.controlSpecs.find (key); it != row.controlSpecs.end() && it->second.isNotEmpty())
                        w = juce::jmax (w, strW (valFont, it->second) + 24);
                }
                ctrlMinW[c] = juce::jmin (maxColW, w);
            }

            // 3. Content-aware minimum width for IN and OUT columns (fits header + unit + widest spec).
            const juce::String unitTag = OfflineRender::levelUnitLabel (levelUnit).toUpperCase();
            int inW = juce::jmax (82, strW (hdrFont, "IN") + strW (hintFont, unitTag) + 24);
            int outW = juce::jmax (82, strW (hdrFont, "OUT") + strW (hintFont, unitTag) + 24);
            for (const auto& row : rows)
            {
                if (row.inputGainSpec.isNotEmpty())
                    inW = juce::jmax (inW, strW (valFont, row.inputGainSpec) + 24);
                if (row.outputGainSpec.isNotEmpty())
                    outW = juce::jmax (outW, strW (valFont, row.outputGainSpec) + 24);
            }
            inW = juce::jmin (200, inW);
            outW = juce::jmin (200, outW);

            // 4. Content-aware width for OUTPUT FILE (always shown, never omitted on wider circuits).
            int minPreviewW = juce::jmax (minPreviewColW, strW (hdrFont, "OUTPUT FILE") + 24);
            for (size_t i = 0; i < rows.size(); ++i)
            {
                const auto* exp = i < expansions.size() ? &expansions[i] : nullptr;
                const auto preview = formatRowFilePreview (rows[i], exp, format);
                if (preview.isNotEmpty())
                    minPreviewW = juce::jmax (minPreviewW, strW (fileFont, preview) + 22);
            }
            minPreviewW = juce::jmin (maxPreviewColW, minPreviewW);

            // 5. Compact, content-aware width for RESULT (fits header and widest row status/peak).
            int resultW = juce::jmax (minResultColW, strW (hdrFont, "RESULT") + 16);
            for (size_t i = 0; i < rows.size(); ++i)
            {
                const auto* exp = i < expansions.size() ? &expansions[i] : nullptr;
                const auto txt = formatStaticRowResultText (rows[i], exp);
                if (txt.isNotEmpty())
                    resultW = juce::jmax (resultW, strW (resFont, txt) + 16);
            }
            resultW = juce::jmin (maxResultColW, resultW);

            int minTotal = ordW + minLabelW + inW + outW + minPreviewW + resultW + actionsW;
            for (const int cw : ctrlMinW)
                minTotal += cw;

            const int targetW = juce::jmax (viewportWidth, minTotal);
            int extra = juce::jmax (0, targetW - minTotal);

            // Distribute moderate breathing room to flex columns, then give any leftover width to OUTPUT FILE.
            const int flexCols = 1 + static_cast<int> (numControls);
            const int bonusPerCol = juce::jmin (24, extra / juce::jmax (1, flexCols));
            const int labelW = minLabelW + bonusPerCol;
            extra -= bonusPerCol * flexCols;

            const int previewW = minPreviewW + extra;

            int x = 0;
            m.ordinal = { x, ordW };
            x += ordW;
            m.label = { x, labelW };
            x += m.label.w;

            m.controls.resize (numControls);
            for (size_t i = 0; i < numControls; ++i)
            {
                m.controls[i] = { x, ctrlMinW[i] + bonusPerCol };
                x += m.controls[i].w;
            }

            m.inGain = { x, inW };
            x += inW;
            m.outGain = { x, outW };
            x += outW;

            m.previewFile = { x, previewW };
            x += previewW;

            m.result = { x, resultW };
            x += m.result.w;
            m.actions = { x, actionsW };
            x += actionsW;
            m.totalWidth = x;
            return m;
        }
    };

    //==========================================================================
    class RenderPage::SyncViewport : public juce::Viewport
    {
       public:
        std::function<void (int scrollX)> onScrollX;

        SyncViewport() { recreateScrollbars(); }

        /** Lets a plain vertical mouse wheel move the horizontal scrollbar too. */
        struct WheelScrollBar : public juce::ScrollBar
        {
            using juce::ScrollBar::ScrollBar;

            void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
            {
                auto turned = wheel;
                if (! isVertical() && juce::approximatelyEqual (turned.deltaX, 0.0f))
                    turned.deltaX = turned.deltaY;
                juce::ScrollBar::mouseWheelMove (e, turned);
            }
        };

        juce::ScrollBar* createScrollBarComponent (bool isVertical) override
        {
            return new WheelScrollBar (isVertical);
        }

        void visibleAreaChanged (const juce::Rectangle<int>& newVisibleArea) override
        {
            if (onScrollX)
                onScrollX (newVisibleArea.getX());
        }
    };

    //==========================================================================
    /** Sticky column header bar aligned pixel-for-pixel with MatrixContent's columns. */
    class RenderPage::MatrixHeader : public juce::Component
    {
       public:
        explicit MatrixHeader (RenderPage& owner) : page (owner)
        {
            setWantsKeyboardFocus (false);
        }

        void setLayout (const MatrixLayout& l)
        {
            layout = l;
            repaint();
        }

        void setScrollX (int x)
        {
            if (scrollX != x)
            {
                scrollX = x;
                repaint();
            }
        }

        void mouseDown (const juce::MouseEvent&) override
        {
            juce::Component::unfocusAllComponents();
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (Theme::phTile());
            g.setColour (Theme::phRule());
            g.fillRect (0, getHeight() - 1, getWidth(), 1);

            g.saveState();
            g.addTransform (juce::AffineTransform::translation (static_cast<float> (-scrollX), 0.0f));

            const float h = static_cast<float> (getHeight());
            const auto keyFont = Ui::spaced (Ui::medium (6.6f), 1.1f);
            const auto unitFont = Ui::mono (6.0f);

            const auto drawCol = [&] (MatrixLayout::Span s, const juce::String& title,
                                      const juce::String& hint,
                                      juce::Justification just = juce::Justification::centredLeft)
            {
                if (s.x > 0)
                {
                    g.setColour (Theme::phRule().withAlpha (0.55f));
                    g.fillRect (static_cast<float> (s.x), 5.0f, 1.0f, h - 10.0f);
                }

                auto box = juce::Rectangle<float> (static_cast<float> (s.x) + 6.0f, 0.0f,
                                                   static_cast<float> (juce::jmax (1, s.w - 12)), h);
                const auto col = Theme::phDim();

                if (hint.isNotEmpty() && box.getWidth() > 48.0f)
                {
                    const float hintW = juce::GlyphArrangement::getStringWidth (unitFont, hint) + 4.0f;
                    Ui::text (g, hint, box.removeFromRight (hintW), unitFont,
                              col.withAlpha (0.85f), juce::Justification::centredRight);
                }

                g.setFont (keyFont);
                g.setColour (col);
                g.drawText (title, box.toNearestInt(), just, true);
            };

            drawCol (layout.ordinal, "#", {}, juce::Justification::centred);
            drawCol (layout.label, "LABEL", {});

            for (size_t i = 0; i < page.cachedControls.size() && i < layout.controls.size(); ++i)
            {
                const auto& ctrl = page.cachedControls[i];
                const juce::String hint = ctrl.kind == SchematicModel::LiveControl::Kind::Pot
                                              ? juce::String ("0-10")
                                        : ctrl.positions <= 2
                                              ? juce::String ("SW")
                                              : ("1-" + juce::String (ctrl.positions));
                drawCol (layout.controls[i], ctrl.name.toUpperCase(), hint);
            }

            const auto unitHint = OfflineRender::levelUnitLabel (page.processorRef.renderState.settings.levelUnit).toUpperCase();
            drawCol (layout.inGain, "IN", unitHint);
            drawCol (layout.outGain, "OUT", unitHint);
            drawCol (layout.previewFile, "OUTPUT FILE", {});
            drawCol (layout.result, "RESULT", {}, juce::Justification::centredRight);
            drawCol (layout.actions, {}, {});

            g.restoreState();
        }

       private:
        RenderPage& page;
        MatrixLayout layout;
        int scrollX = 0;
    };

    //==========================================================================
    /** One editable row in the Render Matrix: ordinal, Label cell, one cell per LiveControl,
        IN/OUT dB cells, live RUNS/PEAK result readout, and duplicate/delete icons. */
    class RenderPage::MatrixRow : public juce::Component,
                                  public juce::SettableTooltipClient
    {
       public:
        class CellEditor : public juce::TextEditor
        {
           public:
            ~CellEditor() override
            {
                clearCallbacks();
            }

            void clearCallbacks()
            {
                clickAway.reset();
                onTab = nullptr;
                onFocused = nullptr;
                onUnfocused = nullptr;
                onTextChange = nullptr;
                onReturnKey = nullptr;
                onEscapeKey = nullptr;
            }

            std::function<void (bool backwards)> onTab;
            std::function<void()> onFocused;
            std::function<void()> onUnfocused;

            bool keyPressed (const juce::KeyPress& key) override
            {
                if (key == juce::KeyPress::tabKey)
                {
                    if (onTab)
                        onTab (key.getModifiers().isShiftDown());
                    return true;
                }
                return juce::TextEditor::keyPressed (key);
            }

            void focusGained (FocusChangeType cause) override
            {
                juce::TextEditor::focusGained (cause);
                selectAll();
                clickAway = std::make_unique<Ui::ClickAway> (*this, [this]
                {
                    if (hasKeyboardFocus (true))
                        giveAwayKeyboardFocus();
                });
                if (onFocused)
                    onFocused();
            }

            void focusLost (FocusChangeType cause) override
            {
                clickAway.reset();
                juce::TextEditor::focusLost (cause);
                setHighlightedRegion ({ 0, 0 });
                if (onUnfocused)
                    onUnfocused();
            }

            void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
            {
                if (auto* vp = findParentComponentOfClass<juce::Viewport>())
                {
                    if (vp->useMouseWheelMoveIfNeeded (e.getEventRelativeTo (vp), wheel))
                        return;
                }
                juce::Component::mouseWheelMove (e, wheel);
            }

           private:
            std::unique_ptr<Ui::ClickAway> clickAway;
        };

        /** Transparent child hit-target over non-editable columns (OUTPUT FILE, RESULT, Duplicate,
            Delete) so Celine's TooltipWindow positions each tooltip right against that cell
            instead of against the full-width MatrixRow. */
        class HoverCell : public juce::Component,
                          public juce::TooltipClient
        {
           public:
            std::function<juce::String()> tooltipProvider;
            std::function<void()> onClickDown;
            std::function<void()> onClickUp;
            std::function<void()> onHoverChanged;

            HoverCell()
            {
                setWantsKeyboardFocus (false);
                setOpaque (false);
            }

            ~HoverCell() override { clearCallbacks(); }

            void clearCallbacks()
            {
                tooltipProvider = nullptr;
                onClickDown = nullptr;
                onClickUp = nullptr;
                onHoverChanged = nullptr;
            }

            juce::String getTooltip() override
            {
                return tooltipProvider ? tooltipProvider() : juce::String();
            }

            void mouseEnter (const juce::MouseEvent&) override
            {
                if (onHoverChanged)
                    onHoverChanged();
            }

            void mouseExit (const juce::MouseEvent&) override
            {
                if (onHoverChanged)
                    onHoverChanged();
            }

            void mouseDown (const juce::MouseEvent& e) override
            {
                if (e.mods.isPopupMenu())
                    return;
                if (onClickDown)
                    onClickDown();
            }

            void mouseUp (const juce::MouseEvent& e) override
            {
                if (e.mods.isPopupMenu())
                    return;
                if (onClickUp && getLocalBounds().contains (e.getPosition()))
                    onClickUp();
            }

            void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
            {
                if (auto* vp = findParentComponentOfClass<juce::Viewport>())
                {
                    if (vp->useMouseWheelMoveIfNeeded (e.getEventRelativeTo (vp), wheel))
                        return;
                }
                juce::Component::mouseWheelMove (e, wheel);
            }
        };

        ~MatrixRow() override
        {
            previewCell.clearCallbacks();
            resultCell.clearCallbacks();
            dupCell.clearCallbacks();
            delCell.clearCallbacks();
            for (auto& ed : editors)
                if (ed != nullptr)
                    ed->clearCallbacks();
            removeAllChildren();
        }

        MatrixRow (RenderPage& owner, size_t rIdx, const MatrixLayout& l)
            : page (owner), rowIndex (rIdx), layout (l)
        {
            setWantsKeyboardFocus (false);
            setRepaintsOnMouseActivity (true);

            const auto& rows = page.processorRef.renderState.tableRows;
            if (rowIndex >= rows.size())
                return;

            const auto& row = rows[rowIndex];
            const size_t numControls = page.cachedControls.size();
            const int totalEditors = 1 + static_cast<int> (numControls) + 2; // label + controls + in + out
            editors.reserve (static_cast<size_t> (totalEditors));

            const auto setupEditor = [&] (int colIndex, const juce::String& initialText,
                                          const juce::String& placeholder, bool isLabel)
            {
                auto ed = std::make_unique<CellEditor>();
                ed->setMultiLine (false);
                ed->setReturnKeyStartsNewLine (false);
                ed->setScrollbarsShown (false);
                ed->setPopupMenuEnabled (false);
                ed->setFont (isLabel ? Ui::medium (7.6f) : Ui::mono (7.4f));
                ed->setTextToShowWhenEmpty (placeholder, Theme::phDim().withAlpha (0.42f));
                ed->setText (initialText, juce::dontSendNotification);
                ed->setBorder ({ 0, 4, 0, 4 });
                ed->setIndents (2, 0);
                ed->setJustification (juce::Justification::centredLeft);

                ed->onReturnKey = [raw = ed.get()] { raw->giveAwayKeyboardFocus(); };
                ed->onEscapeKey = [raw = ed.get()] { raw->giveAwayKeyboardFocus(); };
                ed->onTab = [this, colIndex] (bool backwards)
                {
                    page.moveFocusFromCell (rowIndex, colIndex, backwards);
                };
                ed->onFocused = [this, colIndex]
                {
                    page.selectPreview (static_cast<int> (rowIndex), 0);
                    updateCellHint (colIndex);
                    repaint();
                };
                ed->onUnfocused = [this]
                {
                    page.setActiveCellPreview ({});
                    repaint();
                };
                ed->onTextChange = [this, colIndex, raw = ed.get()]
                {
                    applyCellEdit (colIndex, raw->getText());
                    updateCellHint (colIndex);
                };

                addAndMakeVisible (*ed);
                editors.push_back (std::move (ed));
            };

            const juce::String defaultLabel = page.processorRef.presetName.isNotEmpty()
                                                  ? page.processorRef.presetName
                                                  : juce::String ("Celine");
            setupEditor (-1, row.label, defaultLabel, true);

            const auto livePos = KnobPositions::read (page.processorRef);
            for (size_t c = 0; c < numControls; ++c)
            {
                const auto& ctrl = page.cachedControls[c];
                const float lp = c < livePos.size() ? livePos[c] : 0.5f;
                const auto it = row.controlSpecs.find (ctrl.primaryElementId());
                const juce::String val = it != row.controlSpecs.end() ? it->second : juce::String();
                const juce::String def = OfflineRender::formatControlValueForCell (ctrl, lp);
                setupEditor (static_cast<int> (c), val, def, false);
            }

            const double liveInDb = page.processorRef.apvts.getRawParameterValue ("input") != nullptr
                                        ? static_cast<double> (page.processorRef.apvts.getRawParameterValue ("input")->load())
                                        : 0.0;
            const double liveOutDb = page.processorRef.apvts.getRawParameterValue ("output") != nullptr
                                         ? static_cast<double> (page.processorRef.apvts.getRawParameterValue ("output")->load())
                                         : 0.0;
            const auto unit = page.processorRef.renderState.settings.levelUnit;

            setupEditor (static_cast<int> (numControls), row.inputGainSpec,
                         OfflineRender::formatGainInUnit (liveInDb, true, unit, false), false);
            setupEditor (static_cast<int> (numControls) + 1, row.outputGainSpec,
                         OfflineRender::formatGainInUnit (liveOutDb, false, unit, false), false);

            // Dedicated per-cell hover/tooltip targets so tooltips appear right beside each cell.
            const auto selectThisRow = [this]
            {
                juce::Component::unfocusAllComponents();
                page.selectPreview (static_cast<int> (rowIndex), 0);
            };
            const auto repaintThisRow = [this] { repaint(); };

            previewCell.tooltipProvider = [this] () -> juce::String
            {
                const auto& r = page.processorRef.renderState.tableRows;
                if (rowIndex >= r.size() || rowIndex >= page.rowExpansions.size())
                    return {};
                return formatRowFilePreview (r[rowIndex], &page.rowExpansions[rowIndex],
                                             page.processorRef.renderState.settings.format, true);
            };
            previewCell.onClickDown = selectThisRow;
            previewCell.onHoverChanged = repaintThisRow;
            addAndMakeVisible (previewCell);

            resultCell.tooltipProvider = [this] () -> juce::String
            {
                const auto& r = page.processorRef.renderState.tableRows;
                if (rowIndex >= r.size() || rowIndex >= page.rowExpansions.size())
                    return {};
                const auto& exp = page.rowExpansions[rowIndex];
                if (! exp.ok())
                    return exp.error;
                if (! r[rowIndex].runResults.empty() && r[rowIndex].runResults.front() != nullptr
                    && r[rowIndex].runResults.front()->ok() && exp.entries.size() == 1)
                {
                    const auto& res = *r[rowIndex].runResults.front();
                    return "Peak " + formatPeakDb (res.peakDb) + " dBFS, RMS " + formatPeakDb (res.rmsDb) + " dBFS";
                }
                return "Click to inspect this row's rendered output";
            };
            resultCell.onClickDown = selectThisRow;
            resultCell.onHoverChanged = repaintThisRow;
            addAndMakeVisible (resultCell);

            dupCell.setMouseCursor (juce::MouseCursor::PointingHandCursor);
            dupCell.tooltipProvider = [this] () -> juce::String
            {
                return page.isRendering() ? juce::String() : juce::String ("Duplicate this row");
            };
            dupCell.onHoverChanged = repaintThisRow;
            dupCell.onClickUp = [this]
            {
                if (page.isRendering())
                    return;
                const size_t idx = rowIndex;
                juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<RenderPage> (&page), idx]
                {
                    if (safe != nullptr)
                        safe->duplicateRow (idx);
                });
            };
            addAndMakeVisible (dupCell);

            delCell.tooltipProvider = [this] () -> juce::String
            {
                if (page.isRendering())
                    return {};
                return page.processorRef.renderState.tableRows.size() > 1
                           ? juce::String ("Remove this row")
                           : juce::String ("At least one row is required (use RESET to restore live values)");
            };
            delCell.onHoverChanged = repaintThisRow;
            delCell.onClickUp = [this]
            {
                if (page.isRendering() || page.processorRef.renderState.tableRows.size() <= 1)
                    return;
                const size_t idx = rowIndex;
                juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<RenderPage> (&page), idx]
                {
                    if (safe != nullptr)
                        safe->removeRow (idx);
                });
            };
            addAndMakeVisible (delCell);

            refreshCellStyles();
        }

        void setLayout (const MatrixLayout& l)
        {
            layout = l;
            resized();
        }

        void focusColumn (int colIndex)
        {
            const int edIdx = colIndex + 1;
            if (edIdx >= 0 && edIdx < static_cast<int> (editors.size()))
            {
                if (editors[static_cast<size_t> (edIdx)]->isEnabled())
                    editors[static_cast<size_t> (edIdx)]->grabKeyboardFocus();
            }
        }

        void refreshCellStyles()
        {
            const bool locked = page.isRendering();
            const size_t numControls = page.cachedControls.size();
            const auto& rows = page.processorRef.renderState.tableRows;
            if (rowIndex >= rows.size())
                return;

            const auto& row = rows[rowIndex];
            const auto livePos = KnobPositions::read (page.processorRef);
            const double liveIn = page.processorRef.apvts.getRawParameterValue ("input") != nullptr
                                      ? static_cast<double> (page.processorRef.apvts.getRawParameterValue ("input")->load())
                                      : 0.0;
            const double liveOut = page.processorRef.apvts.getRawParameterValue ("output") != nullptr
                                       ? static_cast<double> (page.processorRef.apvts.getRawParameterValue ("output")->load())
                                       : 0.0;

            cellInvalid.assign (editors.size(), false);
            cellIsRange.assign (editors.size(), false);

            for (size_t e = 0; e < editors.size(); ++e)
            {
                auto& ed = *editors[e];
                const int col = static_cast<int> (e) - 1;
                const bool enabled = ! locked;

                ed.setReadOnly (! enabled);
                ed.setInterceptsMouseClicks (enabled, enabled);

                juce::Colour textCol = Theme::phInk();
                juce::String tip;

                if (col == -1)
                {
                    tip = "Custom filename prefix (leave blank to use the schematic name)";
                }
                else if (col < static_cast<int> (numControls))
                {
                    const auto& ctrl = page.cachedControls[static_cast<size_t> (col)];
                    const float lp = static_cast<size_t> (col) < livePos.size() ? livePos[static_cast<size_t> (col)] : 0.5f;
                    const auto it = row.controlSpecs.find (ctrl.primaryElementId());
                    const juce::String txt = it != row.controlSpecs.end() ? it->second : juce::String();

                    const auto parsed = ctrl.kind == SchematicModel::LiveControl::Kind::Pot
                                            ? OfflineRender::parseNumericRangeSpec (txt, 0.0, 10.0, static_cast<double> (lp) * 10.0, 1.0, true)
                                            : OfflineRender::parseSwitchSpec (txt, ctrl.positions,
                                                                              SchematicModel::Element::positionForValue (lp, ctrl.positions),
                                                                              ctrl.offPosition);
                    if (! parsed.ok())
                    {
                        cellInvalid[e] = true;
                        textCol = Theme::danger();
                        tip = ctrl.name + ": " + parsed.error;
                    }
                    else if (parsed.values.size() > 1)
                    {
                        cellIsRange[e] = true;
                        textCol = Theme::accent();
                        tip = ctrl.name + ": " + formatStepPreviewList (parsed.values, &ctrl);
                    }
                    else
                    {
                        tip = ctrl.kind == SchematicModel::LiveControl::Kind::Pot
                                  ? (ctrl.name + " (0-10): enter a value, comma list (2, 5, 8), or range (5-9-.5)")
                                  : (ctrl.name + ": enter " + (ctrl.positions <= 2 ? "OFF, ON, or ALL" : ("1-" + juce::String (ctrl.positions) + " or ALL")));
                    }
                }
                else
                {
                    const bool isIn = col == static_cast<int> (numControls);
                    const auto unit = page.processorRef.renderState.settings.levelUnit;
                    const auto [lo, hi] = OfflineRender::gainUnitBounds (unit);
                    const double defVal = OfflineRender::gainDbToUnit (isIn ? liveIn : liveOut, isIn, unit);
                    const auto unitLbl = OfflineRender::levelUnitLabel (unit);
                    const juce::String txt = isIn ? row.inputGainSpec : row.outputGainSpec;
                    const auto parsed = OfflineRender::parseNumericRangeSpec (txt, lo, hi, defVal, 3.0, false);
                    if (! parsed.ok())
                    {
                        cellInvalid[e] = true;
                        textCol = Theme::danger();
                        tip = (isIn ? "IN " : "OUT ") + unitLbl + ": " + parsed.error;
                    }
                    else if (parsed.values.size() > 1)
                    {
                        cellIsRange[e] = true;
                        textCol = Theme::accent();
                        tip = (isIn ? "IN " : "OUT ") + unitLbl + ": " + formatStepPreviewList (parsed.values, nullptr);
                    }
                    else
                    {
                        tip = (isIn ? "Input level (" : "Output level (") + unitLbl
                            + "): defaults to sheet value; supports lists and stepped ranges";
                    }
                }

                ed.setTooltip (tip);
                ed.setColour (juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
                ed.setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
                ed.setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
                ed.setColour (juce::TextEditor::textColourId, textCol);
                ed.setColour (juce::TextEditor::highlightColourId, Theme::accent().withAlpha (0.28f));
                ed.setColour (juce::TextEditor::highlightedTextColourId, Theme::phInk());
                ed.setColour (juce::CaretComponent::caretColourId, Theme::accent());
                ed.applyColourToAllText (textCol, true);
            }

            const bool canDelete = ! locked && rows.size() > 1;
            dupCell.setMouseCursor (! locked ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            delCell.setMouseCursor (canDelete ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);

            repaint();
        }

        void resized() override
        {
            const int h = getHeight();
            const auto place = [h] (CellEditor& ed, MatrixLayout::Span s)
            {
                ed.setBounds (s.x + 2, 4, juce::jmax (1, s.w - 4), juce::jmax (1, h - 8));
            };

            if (! editors.empty())
            {
                place (*editors[0], layout.label);
                const size_t numControls = layout.controls.size();
                for (size_t c = 0; c < numControls && (1 + c) < editors.size(); ++c)
                    place (*editors[1 + c], layout.controls[c]);

                if (1 + numControls < editors.size())
                    place (*editors[1 + numControls], layout.inGain);
                if (2 + numControls < editors.size())
                    place (*editors[2 + numControls], layout.outGain);
            }

            previewCell.setBounds (layout.previewFile.x, 0, layout.previewFile.w, h);
            resultCell.setBounds (layout.result.x, 0, layout.result.w, h);
            dupCell.setBounds (duplicateArea());
            delCell.setBounds (deleteArea());
        }

        void paint (juce::Graphics& g) override
        {
            const auto& rows = page.processorRef.renderState.tableRows;
            if (rowIndex >= rows.size())
                return;

            const auto& row = rows[rowIndex];
            const auto r = getLocalBounds().toFloat();
            const bool selected = page.processorRef.renderState.selectedRowIndex == static_cast<int> (rowIndex);
            const bool hover = isMouseOverOrDragging (true);

            // Determine if this row is actively rendering right now.
            bool runningThis = false;
            float rowProgress = 0.0f;
            int activeRunInRow = 0;
            int totalRunsInRow = 0;

            if (page.renderWorker != nullptr && page.activeRunToRow.size() == 1 && page.activeRunToRow[0] == rowIndex)
            {
                runningThis = true;
                rowProgress = page.displayProgress;
                activeRunInRow = 1;
                totalRunsInRow = 1;
            }
            else if (page.batchWorker != nullptr)
            {
                const int active = page.batchActiveIndex.load (std::memory_order_relaxed);
                int doneInRow = 0;
                for (size_t i = 0; i < page.activeRunToRow.size(); ++i)
                {
                    if (page.activeRunToRow[i] == rowIndex)
                    {
                        ++totalRunsInRow;
                        if (static_cast<int> (i) < active)
                            ++doneInRow;
                        else if (static_cast<int> (i) == active)
                        {
                            runningThis = true;
                            activeRunInRow = totalRunsInRow;
                        }
                    }
                }
                if (runningThis && totalRunsInRow > 0)
                {
                    rowProgress = (static_cast<float> (doneInRow) + juce::jlimit (0.0f, 1.0f, page.displayBatchItemProgress))
                                / static_cast<float> (totalRunsInRow);
                }
            }

            // Row background tint: selected / hover / zebra.
            if (selected)
            {
                g.setColour (Theme::accent().withAlpha (0.07f));
                g.fillRect (r);
            }
            else if (hover && ! page.isRendering())
            {
                g.setColour (Theme::phTile().withAlpha (0.55f));
                g.fillRect (r);
            }
            else if (rowIndex % 2 == 1)
            {
                g.setColour (Theme::phTile().withAlpha (0.28f));
                g.fillRect (r);
            }

            // Live sweeping progress wash during active render.
            if (runningThis)
            {
                const float p = juce::jlimit (0.0f, 1.0f, rowProgress);
                g.setColour (Theme::accent().withAlpha (0.14f));
                g.fillRect (r.withWidth (r.getWidth() * p));
                g.setColour (Theme::accent());
                g.fillRect (r.getX(), r.getBottom() - 2.0f, r.getWidth() * p, 1.5f);
            }

            // Row status evaluation for left indicator stripe and result readout.
            const bool hasExp = rowIndex < page.rowExpansions.size();
            const bool invalid = hasExp && ! page.rowExpansions[rowIndex].ok();
            const int plannedCount = hasExp && page.rowExpansions[rowIndex].ok()
                                         ? static_cast<int> (page.rowExpansions[rowIndex].entries.size())
                                         : 0;

            bool anyDone = false, anyFailed = false, anyOverZero = false, anyHeld = false;
            float highestPeak = -144.0f;
            int succeededCount = 0;

            for (const auto& res : row.runResults)
            {
                if (res == nullptr)
                    continue;
                if (res->ok())
                {
                    anyDone = true;
                    ++succeededCount;
                    if (res->peakDb > highestPeak)
                        highestPeak = res->peakDb;
                    if (res->peakOverZero)
                        anyOverZero = true;
                    if (res->heldSamples > 0)
                        anyHeld = true;
                }
                else if (! res->cancelled)
                {
                    anyFailed = true;
                }
            }

            juce::Colour stripe = selected ? Theme::accent().withAlpha (0.65f) : Theme::phRule();
            if (runningThis)
                stripe = Theme::accent();
            else if (invalid || anyFailed || anyOverZero)
                stripe = Theme::danger();
            else if (anyHeld)
                stripe = Theme::warning();
            else if (anyDone)
                stripe = Theme::accent();

            g.setColour (stripe);
            g.fillRect (r.getX(), r.getY(), 2.0f, r.getHeight() - 1.0f);

            // Vertical cell hairlines.
            g.setColour (Theme::phRule().withAlpha (0.30f));
            const auto drawRule = [&] (int x)
            {
                if (x > 0)
                    g.fillRect (static_cast<float> (x), 0.0f, 1.0f, r.getHeight() - 1.0f);
            };
            drawRule (layout.label.x);
            for (const auto& c : layout.controls)
                drawRule (c.x);
            drawRule (layout.inGain.x);
            drawRule (layout.outGain.x);
            drawRule (layout.previewFile.x);
            drawRule (layout.result.x);
            drawRule (layout.actions.x);

            // Draw focused / invalid / range cell frames cleanly behind/around editors.
            for (size_t e = 0; e < editors.size(); ++e)
            {
                const auto b = editors[e]->getBounds().toFloat().expanded (0.0f, 1.0f);
                const bool focused = editors[e]->hasKeyboardFocus (true);
                const bool err = e < cellInvalid.size() && cellInvalid[e];
                const bool range = e < cellIsRange.size() && cellIsRange[e];

                if (focused)
                {
                    g.setColour (Theme::phWindow());
                    g.fillRect (b);
                    g.setColour (err ? Theme::danger() : Theme::accent());
                    g.drawRect (b, 1.0f);
                }
                else if (err)
                {
                    g.setColour (Theme::danger().withAlpha (0.10f));
                    g.fillRect (b);
                    g.setColour (Theme::danger().withAlpha (0.85f));
                    g.drawRect (b, 1.0f);
                }
                else if (range)
                {
                    g.setColour (Theme::accent().withAlpha (0.07f));
                    g.fillRect (b);
                    g.setColour (Theme::accent().withAlpha (0.45f));
                    g.fillRect (b.getX(), b.getBottom() - 1.5f, b.getWidth(), 1.5f);
                }
            }

            // Bottom hairline divider.
            g.setColour (Theme::phRule().withAlpha (0.45f));
            g.fillRect (r.getX(), r.getBottom() - 1.0f, r.getWidth(), 1.0f);

            // 1. Ordinal ("01", "02", ...)
            const juce::String ord = (rowIndex + 1 < 10 ? "0" : "") + juce::String (rowIndex + 1);
            Ui::text (g, ord, { static_cast<float> (layout.ordinal.x) + 2.0f, 0.0f,
                                static_cast<float> (layout.ordinal.w - 4), r.getHeight() },
                      Ui::mono (7.0f),
                      (runningThis || selected) ? Theme::accent() : Theme::phDim(),
                      juce::Justification::centred);

            // 1.5 OUTPUT FILE preview column (always shown).
            {
                const auto* exp = hasExp ? &page.rowExpansions[rowIndex] : nullptr;
                const auto filePreview = formatRowFilePreview (
                    row, exp, page.processorRef.renderState.settings.format);

                g.setFont (Ui::mono (6.6f));
                g.setColour (invalid ? Theme::danger().withAlpha (0.85f) : Theme::phDim());
                g.drawText (filePreview, layout.previewFile.x + 8, 0,
                            juce::jmax (1, layout.previewFile.w - 16), getHeight(),
                            juce::Justification::centredLeft, true);
            }

            // 2. Result column (runs count / live progress / peak dBFS).
            juce::String resText;
            juce::Colour resCol = Theme::phDim();

            if (runningThis)
            {
                const int pct = juce::roundToInt (rowProgress * 100.0f);
                resText = totalRunsInRow > 1
                              ? (juce::String (activeRunInRow) + "/" + juce::String (totalRunsInRow)
                                 + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (pct) + "%")
                              : (juce::String (pct) + "%");
                resCol = Theme::accent();
            }
            else if (invalid)
            {
                resText = "INVALID";
                resCol = Theme::danger();
            }
            else if (anyFailed && ! anyDone)
            {
                resText = "FAILED";
                resCol = Theme::danger();
            }
            else if (anyDone)
            {
                if (succeededCount == 1 && plannedCount <= 1)
                {
                    resText = formatPeakDb (highestPeak) + " DB";
                }
                else
                {
                    resText = juce::String (succeededCount) + "/" + juce::String (juce::jmax (plannedCount, succeededCount))
                            + juce::String::fromUTF8 (" \xc2\xb7 ") + formatPeakDb (highestPeak) + " DB";
                }
                resCol = (anyOverZero || anyFailed) ? Theme::danger()
                       : anyHeld                    ? Theme::warning()
                                                    : Theme::phInk();
            }
            else
            {
                resText = juce::String (plannedCount) + (plannedCount == 1 ? " RUN" : " RUNS");
                resCol = plannedCount > 1 ? Theme::accent() : Theme::phDim();
            }

            g.setFont (Ui::mono (7.0f));
            g.setColour (resCol);
            g.drawText (resText, layout.result.x + 6, 0, juce::jmax (1, layout.result.w - 12), getHeight(),
                        juce::Justification::centredRight, true);

            // 3. Action icons: Duplicate (copy.svg) & Delete (xmark-solid-full.svg).
            if (! page.isRendering())
            {
                const auto pos = getMouseXYRelative();
                const bool canDelete = rows.size() > 1;

                const auto drawIcon = [&] (juce::Rectangle<int> box, const char* svg, float size,
                                           juce::Colour hoverCol, bool enabled)
                {
                    const bool over = enabled && hover && box.contains (pos);
                    if (over)
                    {
                        g.setColour (Theme::phWell().withAlpha (0.85f));
                        g.fillRect (box.reduced (1));
                    }
                    const auto base = enabled ? Theme::phDim() : Theme::phDim().withAlpha (0.25f);
                    Icons::draw (g, svg, box.toFloat(), size, over ? hoverCol : base);
                };

                drawIcon (duplicateArea(), "copy.svg", 10.5f, Theme::phInk(), true);
                drawIcon (deleteArea(), "xmark-solid-full.svg", 9.5f, Theme::danger(), canDelete);
            }
        }

        void mouseMove (const juce::MouseEvent&) override
        {
            if (rowIndex < page.rowExpansions.size() && ! page.rowExpansions[rowIndex].ok())
                setTooltip (page.rowExpansions[rowIndex].error);
            else
                setTooltip ("Click a cell to edit values or ranges (e.g. 5-9-.5); click the row to inspect its rendered output");
            repaint();
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
                return;

            juce::Component::unfocusAllComponents();
            page.selectPreview (static_cast<int> (rowIndex), 0);
        }

       private:
        void applyCellEdit (int colIndex, const juce::String& text)
        {
            auto& rows = page.processorRef.renderState.tableRows;
            if (rowIndex >= rows.size())
                return;

            auto& row = rows[rowIndex];
            const size_t numControls = page.cachedControls.size();

            if (colIndex == -1)
                row.label = text;
            else if (colIndex >= 0 && colIndex < static_cast<int> (numControls))
                row.controlSpecs[page.cachedControls[static_cast<size_t> (colIndex)].primaryElementId()] = text;
            else if (colIndex == static_cast<int> (numControls))
                row.inputGainSpec = text;
            else if (colIndex == static_cast<int> (numControls) + 1)
                row.outputGainSpec = text;

            row.runResults.clear();
            page.processorRef.renderState.matrixEditedByUser = true;
            page.recomputeExpansions();
            page.refreshMatrixColumnWidths();
            refreshCellStyles();
            page.refreshActionStates();
            page.refreshStatus();
            page.repaint();
        }

        void updateCellHint (int colIndex)
        {
            const auto& rows = page.processorRef.renderState.tableRows;
            if (rowIndex >= rows.size() || colIndex < 0)
            {
                page.setActiveCellPreview ({});
                return;
            }

            const auto& row = rows[rowIndex];
            const size_t numControls = page.cachedControls.size();
            const auto livePos = KnobPositions::read (page.processorRef);

            if (colIndex < static_cast<int> (numControls))
            {
                const auto& ctrl = page.cachedControls[static_cast<size_t> (colIndex)];
                const float lp = static_cast<size_t> (colIndex) < livePos.size() ? livePos[static_cast<size_t> (colIndex)] : 0.5f;
                const auto it = row.controlSpecs.find (ctrl.primaryElementId());
                const juce::String txt = it != row.controlSpecs.end() ? it->second : juce::String();
                const auto parsed = ctrl.kind == SchematicModel::LiveControl::Kind::Pot
                                        ? OfflineRender::parseNumericRangeSpec (txt, 0.0, 10.0, static_cast<double> (lp) * 10.0, 1.0, true)
                                        : OfflineRender::parseSwitchSpec (txt, ctrl.positions,
                                                                          SchematicModel::Element::positionForValue (lp, ctrl.positions),
                                                                          ctrl.offPosition);
                if (! parsed.ok())
                    page.setActiveCellPreview (ctrl.name + ": " + parsed.error);
                else if (parsed.values.size() > 1)
                    page.setActiveCellPreview (ctrl.name + juce::String::fromUTF8 (" \xe2\x86\x92 ") + formatStepPreviewList (parsed.values, &ctrl));
                else
                    page.setActiveCellPreview ({});
                return;
            }

            {
                const bool isIn = colIndex == static_cast<int> (numControls);
                const auto unit = page.processorRef.renderState.settings.levelUnit;
                const auto [lo, hi] = OfflineRender::gainUnitBounds (unit);
                const double liveDb = page.processorRef.apvts.getRawParameterValue (isIn ? "input" : "output") != nullptr
                                          ? static_cast<double> (page.processorRef.apvts.getRawParameterValue (isIn ? "input" : "output")->load())
                                          : 0.0;
                const double defVal = OfflineRender::gainDbToUnit (liveDb, isIn, unit);
                const juce::String txt = isIn ? row.inputGainSpec : row.outputGainSpec;
                const auto parsed = OfflineRender::parseNumericRangeSpec (txt, lo, hi, defVal, 3.0, false);
                const juce::String name = (isIn ? "IN " : "OUT ") + OfflineRender::levelUnitLabel (unit);
                if (! parsed.ok())
                    page.setActiveCellPreview (name + ": " + parsed.error);
                else if (parsed.values.size() > 1)
                    page.setActiveCellPreview (name + juce::String::fromUTF8 (" \xe2\x86\x92 ") + formatStepPreviewList (parsed.values, nullptr));
                else
                    page.setActiveCellPreview ({});
            }
        }

        static constexpr int btnSize = 22;

        juce::Rectangle<int> duplicateArea() const
        {
            return { layout.actions.x + 3, (getHeight() - btnSize) / 2, btnSize, btnSize };
        }

        juce::Rectangle<int> deleteArea() const
        {
            return { layout.actions.x + btnSize + 5, (getHeight() - btnSize) / 2, btnSize, btnSize };
        }

        RenderPage& page;
        size_t rowIndex = 0;
        MatrixLayout layout;
        std::vector<std::unique_ptr<CellEditor>> editors;
        std::vector<bool> cellInvalid;
        std::vector<bool> cellIsRange;
        HoverCell previewCell;
        HoverCell resultCell;
        HoverCell dupCell;
        HoverCell delCell;
    };

    //==========================================================================
    class RenderPage::MatrixContent : public juce::Component
    {
       public:
        explicit MatrixContent (RenderPage& owner) : page (owner)
        {
            setWantsKeyboardFocus (false);
        }

        ~MatrixContent() override
        {
            rebuilding = true;
            auto doomed = std::move (rows);
            rows.clear();
        }

        bool isRebuilding() const noexcept { return rebuilding; }

        void mouseDown (const juce::MouseEvent&) override
        {
            juce::Component::unfocusAllComponents();
        }

        void rebuild (int viewportWidth, int viewportHeight)
        {
            const juce::ScopedValueSetter<bool> guard (rebuilding, true);

            if (auto* focused = juce::Component::getCurrentlyFocusedComponent();
                focused != nullptr && (focused == this || isParentOf (focused)))
                juce::Component::unfocusAllComponents();

            // Move old rows out before destruction so `rows` never exposes a half-destroyed
            // null unique_ptr if any focus or layout callback re-enters during teardown.
            auto doomed = std::move (rows);
            rows.clear();
            doomed.clear();

            layout = MatrixLayout::compute (viewportWidth, page.cachedControls,
                                            page.processorRef.renderState.tableRows,
                                            page.rowExpansions,
                                            page.processorRef.renderState.settings.format,
                                            page.processorRef.renderState.settings.levelUnit);

            const auto& tableRows = page.processorRef.renderState.tableRows;
            rows.reserve (tableRows.size());
            for (size_t i = 0; i < tableRows.size(); ++i)
            {
                auto r = std::make_unique<MatrixRow> (page, i, layout);
                addAndMakeVisible (*r);
                rows.push_back (std::move (r));
            }

            applyGeometry (viewportWidth, viewportHeight);
        }

        void updateGeometry (int viewportWidth, int viewportHeight)
        {
            if (rebuilding)
                return;

            applyGeometry (viewportWidth, viewportHeight);
        }

        void refreshStyles()
        {
            if (rebuilding)
                return;

            for (auto& row : rows)
                if (row != nullptr)
                    row->refreshCellStyles();
        }

        void repaintRows()
        {
            if (rebuilding)
                return;

            for (auto& row : rows)
                if (row != nullptr)
                    row->repaint();
        }

        void focusCell (size_t rowIndex, int colIndex)
        {
            if (rebuilding)
                return;

            if (rowIndex < rows.size() && rows[rowIndex] != nullptr)
                rows[rowIndex]->focusColumn (colIndex);
        }

        const MatrixLayout& getLayout() const noexcept { return layout; }

       private:
        void applyGeometry (int viewportWidth, int viewportHeight)
        {
            layout = MatrixLayout::compute (viewportWidth, page.cachedControls,
                                            page.processorRef.renderState.tableRows,
                                            page.rowExpansions,
                                            page.processorRef.renderState.settings.format,
                                            page.processorRef.renderState.settings.levelUnit);
            const int rowsH = static_cast<int> (rows.size()) * matrixRowHeight;
            const int totalH = juce::jmax (juce::jmax (1, viewportHeight), rowsH);
            setSize (layout.totalWidth, totalH);

            for (size_t i = 0; i < rows.size(); ++i)
            {
                if (rows[i] == nullptr)
                    continue;
                rows[i]->setLayout (layout);
                rows[i]->setBounds (0, static_cast<int> (i) * matrixRowHeight, layout.totalWidth, matrixRowHeight);
            }
        }

        RenderPage& page;
        MatrixLayout layout;
        std::vector<std::unique_ptr<MatrixRow>> rows;
        bool rebuilding = false;
    };

    //==========================================================================
    /** Scrollable right-hand list of every expanded render capture: shows exact settings,
        live progress, Peak dBFS, and red CLIP badge whenever a capture exceeds 0 dBFS.
        Clicking any capture immediately displays its rendered waveform beside it. */
    class RenderPage::OutputsListContent : public juce::Component,
                                           public juce::SettableTooltipClient
    {
       public:
        explicit OutputsListContent (RenderPage& owner) : page (owner)
        {
            setWantsKeyboardFocus (false);
            setRepaintsOnMouseActivity (true);
        }

        void syncSize (int viewportWidth, int viewportHeight)
        {
            const int w = juce::jmax (120, viewportWidth);
            const int rowsH = static_cast<int> (page.plannedEntries.size()) * outputItemHeight;
            const int h = juce::jmax (juce::jmax (1, viewportHeight), rowsH);
            setSize (w, h);
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            const auto& items = page.plannedEntries;
            if (items.empty())
                return;

            const int selectedIdx = page.processorRef.renderState.selectedOutputIndex;
            const int activeBatchIdx = page.batchWorker != nullptr
                                           ? page.batchActiveIndex.load (std::memory_order_relaxed)
                                           : (page.renderWorker != nullptr ? 0 : -1);

            const auto clip = g.getClipBounds();
            const int firstVis = juce::jmax (0, clip.getY() / outputItemHeight);
            const int lastVis = juce::jmin (static_cast<int> (items.size()) - 1,
                                            clip.getBottom() / outputItemHeight);

            for (int i = firstVis; i <= lastVis; ++i)
            {
                const auto& entry = items[static_cast<size_t> (i)];
                const auto row = juce::Rectangle<int> (0, i * outputItemHeight, getWidth(), outputItemHeight);
                const auto rf = row.toFloat();

                const bool selected = (i == selectedIdx);
                const bool hovered = (i == hoverIndex);
                const bool running = (i == activeBatchIdx);
                const bool done = entry.result != nullptr && entry.result->ok();
                const bool failed = entry.result != nullptr && ! entry.result->ok() && ! entry.result->cancelled;
                const bool overZero = done && entry.result->peakOverZero;
                const bool held = done && ! overZero && entry.result->heldSamples > 0;

                // Row fill: selected / hover / subtle zebra.
                if (selected)
                {
                    g.setColour ((overZero ? Theme::danger() : Theme::accent()).withAlpha (0.12f));
                    g.fillRect (rf);
                }
                else if (hovered)
                {
                    g.setColour (Theme::phTile().withAlpha (0.60f));
                    g.fillRect (rf);
                }
                else if (i % 2 == 1)
                {
                    g.setColour (Theme::phTile().withAlpha (0.26f));
                    g.fillRect (rf);
                }

                // Live progress sweep on the actively rendering capture.
                if (running)
                {
                    const float prog = juce::jlimit (0.0f, 1.0f,
                                                     page.batchWorker != nullptr ? page.displayBatchItemProgress
                                                                                 : page.displayProgress);
                    g.setColour (Theme::accent().withAlpha (0.15f));
                    g.fillRect (rf.withWidth (rf.getWidth() * prog));
                    g.setColour (Theme::accent());
                    g.fillRect (rf.getX(), rf.getBottom() - 2.0f, rf.getWidth() * prog, 1.5f);
                }

                // Left 2 px status stripe.
                juce::Colour stripe = selected ? Theme::accent() : Theme::phRule();
                if (running)
                    stripe = Theme::accent();
                else if (overZero || failed)
                    stripe = Theme::danger();
                else if (held)
                    stripe = Theme::warning();
                else if (done)
                    stripe = selected ? Theme::accent() : Theme::accent().withAlpha (0.50f);

                g.setColour (stripe);
                g.fillRect (rf.getX(), rf.getY(), selected ? 3.0f : 2.0f, rf.getHeight() - 1.0f);

                // Bottom hairline divider.
                g.setColour (Theme::phRule().withAlpha (0.45f));
                g.fillRect (rf.getX(), rf.getBottom() - 1.0f, rf.getWidth(), 1.0f);

                // Top row: Entry name on left, peak / CLIP badge / status on right.
                auto topLine = row.withTrimmedLeft (10).withTrimmedRight (8).withTrimmedTop (5).withHeight (16);
                auto botLine = row.withTrimmedLeft (10).withTrimmedRight (8).withTrimmedTop (22).withHeight (15);

                juce::String rightText = "QUEUED";
                juce::Colour rightCol = Theme::phDim();

                if (running)
                {
                    const float prog = page.batchWorker != nullptr ? page.displayBatchItemProgress : page.displayProgress;
                    rightText = juce::String (juce::roundToInt (juce::jlimit (0.0f, 1.0f, prog) * 100.0f)) + "%";
                    rightCol = Theme::accent();
                }
                else if (done)
                {
                    rightText = formatPeakDb (entry.result->peakDb) + " DB";
                    rightCol = overZero ? Theme::danger()
                             : held     ? Theme::warning()
                                        : Theme::phInk();
                }
                else if (failed)
                {
                    rightText = "FAILED";
                    rightCol = Theme::danger();
                }
                else if (entry.result != nullptr && entry.result->cancelled)
                {
                    rightText = "CANCELLED";
                    rightCol = Theme::phDim();
                }

                const auto rightFont = Ui::mono (6.8f);
                const int rightW = juce::jmax (44, juce::roundToInt (juce::GlyphArrangement::getStringWidth (rightFont, rightText)) + 4);
                const auto peakRect = topLine.removeFromRight (rightW);

                g.setFont (rightFont);
                g.setColour (rightCol);
                g.drawText (rightText, peakRect, juce::Justification::centredRight, false);

                // Crisp red CLIP / >0 badge beside the peak when over 0 dBFS so clipping jumps out instantly.
                if (overZero)
                {
                    topLine.removeFromRight (4);
                    const juce::String tag = entry.result->clipped ? "CLIP" : ">0";
                    const int tagW = entry.result->clipped ? 30 : 20;
                    const auto pill = topLine.removeFromRight (tagW).reduced (0, 1);
                    g.setColour (Theme::danger().withAlpha (0.18f));
                    g.fillRoundedRectangle (pill.toFloat(), 2.0f);
                    g.setColour (Theme::danger().withAlpha (0.75f));
                    g.drawRoundedRectangle (pill.toFloat(), 2.0f, 0.8f);
                    Ui::text (g, tag, pill.toFloat(), Ui::bold (6.2f), Theme::danger(), juce::Justification::centred);
                }

                topLine.removeFromRight (6);
                g.setFont (Ui::medium (7.6f));
                g.setColour (failed ? Theme::danger() : (selected ? Theme::phInk() : Theme::phInk().withAlpha (0.90f)));
                g.drawText (entry.name, topLine, juce::Justification::centredLeft, true);

                // Bottom row: exact settings summary for this specific capture.
                g.setFont (Ui::mono (6.4f));
                g.setColour (selected ? Theme::phLabel() : Theme::phDim());
                g.drawText (entry.summary, botLine, juce::Justification::centredLeft, true);
            }
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            const int idx = indexAt (e.y);
            if (idx != hoverIndex)
            {
                hoverIndex = idx;
                repaint();
            }

            setMouseCursor (idx >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);

            if (idx >= 0 && idx < static_cast<int> (page.plannedEntries.size()))
            {
                const auto& entry = page.plannedEntries[static_cast<size_t> (idx)];
                if (entry.result != nullptr && entry.result->ok())
                {
                    juce::String tip = entry.result->outputFile.getFileName() + "\n" + entry.summary
                                     + "\nPeak: " + formatPeakDb (entry.result->peakDb) + " dBFS  |  RMS: "
                                     + formatPeakDb (entry.result->rmsDb) + " dBFS";
                    if (entry.result->peakOverZero)
                        tip += entry.result->clipped ? "\nCLIPPED (> 0 dBFS)" : "\nPEAK OVER 0 dBFS";
                    setTooltip (tip);
                }
                else if (entry.result != nullptr && entry.result->error.isNotEmpty())
                {
                    setTooltip (entry.name + "\n" + entry.result->error);
                }
                else
                {
                    setTooltip (entry.name + "\n" + entry.summary + "\nClick to select (queued for render)");
                }
            }
            else
            {
                setTooltip ({});
            }
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            if (hoverIndex != -1)
            {
                hoverIndex = -1;
                repaint();
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
                return;

            juce::Component::unfocusAllComponents();

            const int idx = indexAt (e.y);
            if (idx >= 0)
            {
                page.selectOutput (idx, false);
            }
        }

       private:
        int indexAt (int y) const noexcept
        {
            if (y < 0)
                return -1;
            const int idx = y / outputItemHeight;
            return idx < static_cast<int> (page.plannedEntries.size()) ? idx : -1;
        }

        RenderPage& page;
        int hoverIndex = -1;
    };

    //==========================================================================
    /** Clean LEAN syntax cheat-sheet popover launched from the '?' button. */
    class RenderPage::SyntaxHelpContent : public juce::Component
    {
       public:
        SyntaxHelpContent()
        {
            setSize (420, 248);
        }

        void paint (juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour (Theme::phTile());
            g.fillRect (b);
            g.setColour (Theme::phRule());
            g.drawRect (b, 1.0f);

            auto area = getLocalBounds().reduced (14, 12);
            Ui::text (g, "PARAMETER MATRIX SYNTAX", area.removeFromTop (18).toFloat(),
                      Ui::spaced (Ui::heavy (8.0f), 1.5f), Theme::phInk());
            area.removeFromTop (4);
            g.setColour (Theme::phRule());
            g.fillRect (area.removeFromTop (1));
            area.removeFromTop (8);

            struct Row { const char* expr; const char* desc; };
            static constexpr Row rows[] = {
                { "5  or  7.5",       "Single value (knobs 0-10; IN/OUT use selected unit)" },
                { "2, 5, 8",          "Comma-separated list of specific values" },
                { "5-9-.5",           "Range from 5 to 9 in steps of 0.5 (start-end-step)" },
                { "5-9",              "Range from 5 to 9 in steps of 1 (5, 6, 7, 8, 9)" },
                { "-12..12:6",        "Negative gain range (-12, -6, 0, 6, 12 dB)" },
                { "0, 5-9-.5, 10",    "Mix single values and ranges in the same cell" },
                { "ON, OFF  /  ALL",  "Sweep switch positions (1-3 or ALL for 3-way)" },
                { "Multiple columns", "Ranges in 2+ columns render every combination" }
            };

            const auto exprFont = Ui::mono (7.2f);
            const auto descFont = Ui::medium (7.3f);

            for (const auto& item : rows)
            {
                auto line = area.removeFromTop (22);
                auto left = line.removeFromLeft (124);
                g.setFont (exprFont);
                g.setColour (Theme::accent());
                g.drawText (item.expr, left, juce::Justification::centredLeft, true);

                g.setFont (descFont);
                g.setColour (Theme::phInk().withAlpha (0.85f));
                g.drawText (item.desc, line, juce::Justification::centredLeft, true);
            }

            area.removeFromTop (4);
            Ui::text (g, "Expanded captures update live in the OUTPUTS list as you type.",
                      area.removeFromTop (16).toFloat(), Ui::medium (7.0f), Theme::phDim());
        }
    };

    //==========================================================================
    RenderPage::RenderPage (PluginProcessor& p) : processorRef (p)
    {
        setWantsKeyboardFocus (false);
        setOpaque (true);

        // Top-bar primary RENDER / CANCEL button.
        renderButton.getProperties().set (primaryButtonProperty, true);
        renderButton.setColour (juce::TextButton::buttonColourId, Theme::accent());
        renderButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        renderButton.setWantsKeyboardFocus (false);
        renderButton.onClick = [this]
        {
            if (isRendering())
                cancelRender();
            else
                triggerPrimaryRender();
        };
        addAndMakeVisible (renderButton);

        // Source load button + centered drop-zone CTA button.
        loadButton.setWantsKeyboardFocus (false);
        loadButton.setTooltip ("Choose an audio file to render through the current circuit");
        loadButton.onClick = [this] { browseForInputFile(); };
        addAndMakeVisible (loadButton);

        dropChooseButton.setWantsKeyboardFocus (false);
        dropChooseButton.setTooltip ("Choose an audio file (WAV, AIFF, FLAC, OGG, MP3)");
        dropChooseButton.onClick = [this] { browseForInputFile(); };
        addChildComponent (dropChooseButton);

        // Matrix toolbar controls.
        addRowButton.setWantsKeyboardFocus (false);
        addRowButton.setTooltip ("Add a new row pre-filled with the circuit's current knob and gain settings");
        addRowButton.onClick = [this] { addLiveRow(); };
        addAndMakeVisible (addRowButton);

        resetRowsButton.setWantsKeyboardFocus (false);
        resetRowsButton.setTooltip ("Reset the table to a single row matching the circuit's current live settings");
        resetRowsButton.onClick = [this] { resetTableToLive(); };
        addAndMakeVisible (resetRowsButton);

        batchRevealButton.setWantsKeyboardFocus (false);
        batchRevealButton.setTooltip ("Open the output folder containing rendered files in Finder / Explorer");
        batchRevealButton.onClick = [this]
        {
            const auto& dir = processorRef.renderState.batchOutputDirectory;
            if (dir.isDirectory())
                dir.revealToUser();
        };
        addChildComponent (batchRevealButton);

        syntaxHelpButton.setWantsKeyboardFocus (false);
        syntaxHelpButton.setTooltip ("Show examples of list and range syntax (e.g. 5-9-.5)");
        syntaxHelpButton.onClick = [this] { showSyntaxHelp(); };
        addAndMakeVisible (syntaxHelpButton);

        // Waveform output reveal + right-side outputs list panel.
        revealButton.setWantsKeyboardFocus (false);
        revealButton.setTooltip ("Show this rendered audio file in Finder / Explorer");
        revealButton.onClick = [this]
        {
            if (const auto res = currentPreviewResult(); res != nullptr && res->ok() && res->outputFile.existsAsFile())
                res->outputFile.revealToUser();
        };
        addChildComponent (revealButton);

        jumpClippedButton.setWantsKeyboardFocus (false);
        jumpClippedButton.setTooltip ("Jump to the next rendered capture that exceeded 0 dBFS");
        jumpClippedButton.setColour (juce::TextButton::textColourOffId, Theme::danger());
        jumpClippedButton.onClick = [this] { selectNextClippedOutput(); };
        addChildComponent (jumpClippedButton);

        outputsList = std::make_unique<OutputsListContent> (*this);
        outputsViewport.setViewedComponent (outputsList.get(), false);
        outputsViewport.setScrollBarsShown (true, false);
        outputsViewport.setScrollBarThickness (8);
        outputsViewport.setWantsKeyboardFocus (false);
        addAndMakeVisible (outputsViewport);

        // Matrix sticky header + horizontally & vertically scrollable viewport.
        matrixHeader = std::make_unique<MatrixHeader> (*this);
        matrixContent = std::make_unique<MatrixContent> (*this);
        matrixViewport = std::make_unique<SyncViewport>();
        matrixViewport->setViewedComponent (matrixContent.get(), false);
        matrixViewport->setScrollBarsShown (true, true);
        matrixViewport->setScrollBarThickness (8);
        matrixViewport->setWantsKeyboardFocus (false);
        matrixViewport->onScrollX = [this] (int x)
        {
            if (matrixHeader != nullptr)
                matrixHeader->setScrollX (x);
        };
        addAndMakeVisible (*matrixHeader);
        addAndMakeVisible (*matrixViewport);

        // Format selector (sorted alphabetically; item ids stay enum index + 1).
        formatBox.setWantsKeyboardFocus (false);
        formatBox.getProperties().set (inspectorFieldProperty, true);
        formatBox.setTooltip ("Output audio file format and bit depth");
        {
            const auto& formats = OfflineRender::allFormats();
            std::vector<size_t> order (formats.size());
            for (size_t i = 0; i < order.size(); ++i)
                order[i] = i;

            std::sort (order.begin(), order.end(), [&formats] (size_t a, size_t b)
            {
                return juce::String (formats[a].label).compareNatural (formats[b].label) < 0;
            });

            for (const size_t i : order)
                formatBox.addItem (formats[i].label, static_cast<int> (i) + 1);
        }
        formatBox.onChange = [this]
        {
            const int id = formatBox.getSelectedId();
            if (id >= 1 && id <= OfflineRender::numOutputFormats)
            {
                processorRef.renderState.settings.format = static_cast<OfflineRender::OutputFormat> (id - 1);
                refreshMatrixColumnWidths();
                if (matrixContent != nullptr)
                    matrixContent->repaintRows();
                refreshStatus();
                repaint();
            }
        };
        addAndMakeVisible (formatBox);

        // Sample rate selector.
        sampleRateBox.setWantsKeyboardFocus (false);
        sampleRateBox.getProperties().set (inspectorFieldProperty, true);
        sampleRateBox.setTooltip ("Output sample rate (Match input avoids resampling)");
        sampleRateBox.addItem ("Match input", 1);
        sampleRateBox.addItem ("44.1 kHz", 2);
        sampleRateBox.addItem ("48 kHz", 3);
        sampleRateBox.addItem ("88.2 kHz", 4);
        sampleRateBox.addItem ("96 kHz", 5);
        sampleRateBox.addItem ("192 kHz", 6);
        sampleRateBox.onChange = [this]
        {
            const int idx = sampleRateBox.getSelectedId() - 1;
            if (idx >= 0 && idx < static_cast<int> (OfflineRender::sampleRateChoices.size()))
            {
                processorRef.renderState.settings.targetSampleRate = OfflineRender::sampleRateChoices[static_cast<size_t> (idx)];
                refreshStatus();
                repaint();
            }
        };
        addAndMakeVisible (sampleRateBox);

        // Oversampling segments: 1X | 2X | 4X | 8X | 16X
        oversamplingSegments.setOptions ({ "1X", "2X", "4X", "8X", "16X" });
        oversamplingSegments.setOptionTooltips ({
            "1x (no oversampling, fastest)",
            "2x oversampling",
            "4x oversampling (balanced quality and speed)",
            "8x oversampling (high accuracy)",
            "16x oversampling (maximum antialiasing)"
        });
        oversamplingSegments.setStyle (true, 7.6f);
        oversamplingSegments.onSelect = [this] (int index)
        {
            if (index >= 0 && index < static_cast<int> (OfflineRender::oversamplingFactors.size()))
            {
                processorRef.renderState.settings.oversamplingFactor = OfflineRender::oversamplingFactors[static_cast<size_t> (index)];
                oversamplingSegments.setSelected (index);
                refreshStatus();
                repaint();
            }
        };
        addAndMakeVisible (oversamplingSegments);

        // Channel layout segments: L | R | L+R | STEREO
        channelSegments.setOptions ({ "L", "R", "L+R", "STEREO" });
        channelSegments.setOptionTooltips ({
            "Process the left input channel and render a mono file",
            "Process the right input channel and render a mono file",
            "Sum left and right to mono, process, and render a mono file",
            "Process left and right independently and render a stereo file"
        });
        channelSegments.setStyle (true, 7.4f);
        channelSegments.onSelect = [this] (int index)
        {
            if (index >= 0 && index < OfflineRender::numChannelLayouts)
            {
                processorRef.renderState.settings.channelLayout = static_cast<OfflineRender::ChannelLayout> (index);
                channelSegments.setSelected (index);
                refreshStatus();
                repaint();
            }
        };
        addAndMakeVisible (channelSegments);

        // Tail duration box (defaults to 0.0 s / off).
        tailBox.setRange (0.0f, 5.0f, 0.0f, 1, "S");
        tailBox.setTooltip ("Extra silence rendered after the input ends; defaults to 0.0 s for no tail");
        tailBox.onChange = [this] (float v)
        {
            processorRef.renderState.settings.tailSeconds = static_cast<double> (v);
            repaint();
        };
        addAndMakeVisible (tailBox);

        // Level unit segments: DBFS | DBU (controls IN/OUT column unit & filename stamp).
        levelUnitSegments.setOptions ({ "DBFS", "DBU" });
        levelUnitSegments.setOptionTooltips ({
            "Show and enter IN / OUT levels in dBFS and include them in rendered filenames",
            "Show and enter IN / OUT calibration levels in dBu and include them in rendered filenames"
        });
        levelUnitSegments.setStyle (true, 7.4f);
        levelUnitSegments.onSelect = [this] (int index)
        {
            if (index >= 0 && index < OfflineRender::numLevelUnits)
                setLevelUnit (static_cast<OfflineRender::LevelUnit> (index));
        };
        addAndMakeVisible (levelUnitSegments);

        // Cabinet IR toggle.
        cabinetToggle.setGlyph ("ON");
        cabinetToggle.setClickingTogglesState (true);
        cabinetToggle.setWantsKeyboardFocus (false);
        cabinetToggle.onClick = [this]
        {
            const bool on = cabinetToggle.getToggleState();
            processorRef.renderState.settings.includeCabinet = on;
            cabinetToggle.setGlyph (on ? "ON" : "OFF");
            repaint();
        };
        addAndMakeVisible (cabinetToggle);

        syncControlsFromState();
        refreshFromCircuit();
    }

    RenderPage::~RenderPage()
    {
        clearMatrixFocus();
        stop();
    }

    void RenderPage::lookAndFeelChanged()
    {
        noticeIcon = Assets::drawable ("terminal-solid-full.svg");
        if (noticeIcon != nullptr)
            Assets::tint (*noticeIcon, buildFailed ? Theme::error() : Theme::warning());

        if (matrixContent != nullptr)
            matrixContent->refreshStyles();
        jumpClippedButton.setColour (juce::TextButton::textColourOffId, Theme::danger());
        refreshActionStates();
        repaint();
    }

    void RenderPage::mouseDown (const juce::MouseEvent&)
    {
        juce::Component::unfocusAllComponents();
    }

    void RenderPage::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
    {
        const auto pos = e.getEventRelativeTo (this).getPosition();

        if (matrixCard.contains (pos) && matrixViewport != nullptr
            && matrixViewport->useMouseWheelMoveIfNeeded (e.getEventRelativeTo (matrixViewport.get()), wheel))
            return;

        if (outputsPanel.contains (pos)
            && outputsViewport.useMouseWheelMoveIfNeeded (e.getEventRelativeTo (&outputsViewport), wheel))
            return;

        juce::Component::mouseWheelMove (e, wheel);
    }

    //==========================================================================
    void RenderPage::stop()
    {
        stopTimer();
        fileChooser.reset();

        if (inspectWorker != nullptr)
        {
            inspectWorker->stopThread (4000);
            inspectWorker.reset();
        }

        if (renderWorker != nullptr)
        {
            renderWorker->stopThread (4000);
            renderWorker.reset();
        }

        if (batchWorker != nullptr)
        {
            batchWorker->stopThread (4000);
            batchWorker.reset();
        }
    }

    void RenderPage::setBuildNotice (bool failed, bool pending, const juce::String& detail)
    {
        if (buildFailed == failed && buildPending == pending && buildNoticeDetail == detail)
            return;

        buildFailed = failed;
        buildPending = pending;
        buildNoticeDetail = detail;

        noticeIcon = Assets::drawable ("terminal-solid-full.svg");
        if (noticeIcon != nullptr)
            Assets::tint (*noticeIcon, buildFailed ? Theme::error() : Theme::warning());

        repaint();
    }

    void RenderPage::sheetChanged (bool newSheet)
    {
        if (newSheet && ! isRendering())
        {
            processorRef.renderState.tableRows.clear();
            processorRef.renderState.matrixEditedByUser = false;
            processorRef.renderState.lastResult.reset();
            processorRef.renderState.lastBatchResult.reset();
            processorRef.renderState.selectedRowIndex = 0;
            processorRef.renderState.selectedRunIndex = 0;
            processorRef.renderState.selectedOutputIndex = 0;
        }

        refreshFromCircuit();
    }

    void RenderPage::refreshFromCircuit()
    {
        cachedControls = processorRef.getLiveControls();

        // Until the user edits the matrix, keep Row 01 synced with the sheet's live knobs,
        // switches, and INPUT / OUTPUT levels so opening RENDER always reflects the sheet.
        if (! processorRef.renderState.matrixEditedByUser && ! isRendering())
        {
            auto fresh = makeLiveRow();
            if (processorRef.renderState.tableRows.size() == 1)
            {
                const auto& cur = processorRef.renderState.tableRows[0];
                const bool unchanged = cur.label == fresh.label
                                    && cur.controlSpecs == fresh.controlSpecs
                                    && cur.inputGainSpec == fresh.inputGainSpec
                                    && cur.outputGainSpec == fresh.outputGainSpec;
                if (unchanged)
                    fresh.runResults = cur.runResults;
            }
            processorRef.renderState.tableRows = { std::move (fresh) };
        }
        else
        {
            ensureAtLeastOneRow();
        }

        // Populate missing control keys on existing rows with current live values (e.g. after
        // adding a new knob and rebuilding the circuit).
        const auto livePos = KnobPositions::read (processorRef);
        for (auto& row : processorRef.renderState.tableRows)
        {
            for (size_t c = 0; c < cachedControls.size(); ++c)
            {
                const int key = cachedControls[c].primaryElementId();
                if (row.controlSpecs.find (key) == row.controlSpecs.end())
                {
                    const float lp = c < livePos.size() ? livePos[c] : 0.5f;
                    row.controlSpecs[key] = OfflineRender::formatControlValueForCell (cachedControls[c], lp);
                }
            }
        }

        syncControlsFromState();
        recomputeExpansions();
        rebuildMatrix();
        refreshCabinetToggle();
        refreshPreviewButtons();
        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    void RenderPage::triggerLaunchAnimation()
    {
        launchTween.setTarget (0.0f, false);
        launchTween.setTarget (1.0f, isShowing());
        if (launchTween.isMoving() && ! isTimerRunning())
            startTimerHz (60);
        repaint();
    }

    void RenderPage::visibilityChanged()
    {
        if (! isVisible())
        {
            clearMatrixFocus();
            if (! isRendering() && ! isLoadingFile())
                stopTimer();
        }
        else
        {
            refreshCabinetToggle();
            refreshPreviewButtons();
            refreshActionStates();
            refreshStatus();

            if (isRendering() || isLoadingFile() || launchTween.isMoving()
                || inputRevealTween.isMoving() || outputRevealTween.isMoving() || dropHoverTween.isMoving())
                startTimerHz (60);
        }
    }

    //==========================================================================
    OfflineRender::TableRow RenderPage::makeLiveRow (const juce::String& customLabel) const
    {
        OfflineRender::TableRow row;
        row.label = customLabel.trim();

        const auto livePos = KnobPositions::read (processorRef);
        for (size_t c = 0; c < cachedControls.size(); ++c)
        {
            const float lp = c < livePos.size() ? livePos[c] : 0.5f;
            row.controlSpecs[cachedControls[c].primaryElementId()] =
                OfflineRender::formatControlValueForCell (cachedControls[c], lp);
        }

        const double inDb = processorRef.apvts.getRawParameterValue ("input") != nullptr
                                ? static_cast<double> (processorRef.apvts.getRawParameterValue ("input")->load())
                                : 0.0;
        const double outDb = processorRef.apvts.getRawParameterValue ("output") != nullptr
                                 ? static_cast<double> (processorRef.apvts.getRawParameterValue ("output")->load())
                                 : 0.0;
        const auto unit = processorRef.renderState.settings.levelUnit;
        row.inputGainSpec = OfflineRender::formatGainInUnit (inDb, true, unit, false);
        row.outputGainSpec = OfflineRender::formatGainInUnit (outDb, false, unit, false);
        return row;
    }

    void RenderPage::ensureAtLeastOneRow()
    {
        if (processorRef.renderState.tableRows.empty())
            processorRef.renderState.tableRows.push_back (makeLiveRow());
    }

    void RenderPage::recomputeExpansions()
    {
        rowExpansions.clear();
        plannedEntries.clear();
        totalPlannedRuns = 0;
        firstValidationError.clear();

        const auto livePos = KnobPositions::read (processorRef);
        const double liveIn = processorRef.apvts.getRawParameterValue ("input") != nullptr
                                  ? static_cast<double> (processorRef.apvts.getRawParameterValue ("input")->load())
                                  : 0.0;
        const double liveOut = processorRef.apvts.getRawParameterValue ("output") != nullptr
                                   ? static_cast<double> (processorRef.apvts.getRawParameterValue ("output")->load())
                                   : 0.0;

        const auto& rows = processorRef.renderState.tableRows;
        rowExpansions.reserve (rows.size());

        constexpr int totalRunsCap = 512;

        const auto& src = processorRef.renderState.source;
        const juce::String defaultSheetName = processorRef.presetName.trim().isNotEmpty()
                                                  ? processorRef.presetName.trim()
                                            : (src != nullptr && src->ok())
                                                  ? src->file.getFileNameWithoutExtension()
                                                  : juce::String ("Celine");

        for (size_t i = 0; i < rows.size(); ++i)
        {
            auto exp = OfflineRender::expandTableRow (
                rows[i], i, cachedControls, livePos, liveIn, liveOut, true, 256,
                processorRef.renderState.settings.levelUnit, defaultSheetName);

            if (! exp.ok())
            {
                if (firstValidationError.isEmpty())
                    firstValidationError = "Row " + juce::String (i + 1) + " — " + exp.error;
            }
            else
            {
                totalPlannedRuns += static_cast<int> (exp.entries.size());
                for (size_t k = 0; k < exp.entries.size(); ++k)
                {
                    auto entry = exp.entries[k];
                    if (k < rows[i].runResults.size() && rows[i].runResults[k] != nullptr)
                    {
                        entry.result = rows[i].runResults[k];
                        entry.state = entry.result->cancelled ? OfflineRender::BatchEntry::State::cancelled
                                    : entry.result->ok()      ? OfflineRender::BatchEntry::State::done
                                                              : OfflineRender::BatchEntry::State::failed;
                    }
                    plannedEntries.push_back (std::move (entry));
                }
            }

            rowExpansions.push_back (std::move (exp));
        }

        if (firstValidationError.isEmpty() && totalPlannedRuns > totalRunsCap)
            firstValidationError = "Total planned renders (" + juce::String (totalPlannedRuns)
                                 + ") exceeds limit of " + juce::String (totalRunsCap) + " files.";

        if (plannedEntries.empty())
            processorRef.renderState.selectedOutputIndex = 0;
        else
            processorRef.renderState.selectedOutputIndex =
                juce::jlimit (0, static_cast<int> (plannedEntries.size()) - 1,
                              processorRef.renderState.selectedOutputIndex);

        syncOutputsList();
    }

    void RenderPage::syncOutputsList()
    {
        if (outputsList == nullptr)
            return;

        const int rowsH = static_cast<int> (plannedEntries.size()) * outputItemHeight;
        const bool scrollsV = rowsH > outputsViewport.getHeight();
        const int w = juce::jmax (120, scrollsV ? outputsViewport.getMaximumVisibleWidth() : outputsViewport.getWidth());
        outputsList->syncSize (w, outputsViewport.getHeight());
    }

    void RenderPage::showSyntaxHelp()
    {
        if (! isShowing())
            return;

        auto content = std::make_unique<SyntaxHelpContent>();
        const auto target = syntaxHelpButton.getScreenBounds();
        juce::CallOutBox::launchAsynchronously (std::move (content), target, nullptr);
    }

    int RenderPage::getClippedOutputsCount() const noexcept
    {
        int count = 0;
        for (const auto& entry : plannedEntries)
            if (entry.result != nullptr && entry.result->ok() && entry.result->peakOverZero)
                ++count;
        return count;
    }

    int RenderPage::getOutputFileColumnWidth() const noexcept
    {
        return matrixContent != nullptr ? matrixContent->getLayout().previewFile.w : 0;
    }

    int RenderPage::getResultColumnWidth() const noexcept
    {
        return matrixContent != nullptr ? matrixContent->getLayout().result.w : 0;
    }

    void RenderPage::clearMatrixFocus()
    {
        if (matrixContent != nullptr)
        {
            if (auto* focused = juce::Component::getCurrentlyFocusedComponent();
                focused != nullptr && (focused == matrixContent.get() || matrixContent->isParentOf (focused)))
                juce::Component::unfocusAllComponents();
        }
        setActiveCellPreview ({});
    }

    void RenderPage::rebuildMatrix()
    {
        if (matrixContent == nullptr || matrixViewport == nullptr || matrixHeader == nullptr)
            return;

        clearMatrixFocus();

        const int rowsH = static_cast<int> (processorRef.renderState.tableRows.size()) * matrixRowHeight;
        const auto probeLayout = MatrixLayout::compute (matrixViewport->getWidth(), cachedControls,
                                                        processorRef.renderState.tableRows,
                                                        rowExpansions,
                                                        processorRef.renderState.settings.format,
                                                        processorRef.renderState.settings.levelUnit);
        const bool scrollsH = probeLayout.totalWidth > matrixViewport->getWidth();
        const int availH = juce::jmax (1, matrixViewport->getHeight() - (scrollsH ? matrixViewport->getScrollBarThickness() : 0));
        const bool scrollsV = rowsH > availH;
        const int vpW = juce::jmax (200, scrollsV ? matrixViewport->getMaximumVisibleWidth() : matrixViewport->getWidth());
        matrixContent->rebuild (vpW, availH);
        matrixHeader->setLayout (matrixContent->getLayout());
        matrixHeader->setScrollX (matrixViewport->getViewPositionX());
    }

    void RenderPage::refreshMatrixColumnWidths()
    {
        if (matrixContent == nullptr || matrixViewport == nullptr || matrixHeader == nullptr)
            return;

        const int rowsH = static_cast<int> (processorRef.renderState.tableRows.size()) * matrixRowHeight;
        const auto probeLayout = MatrixLayout::compute (matrixViewport->getWidth(), cachedControls,
                                                        processorRef.renderState.tableRows,
                                                        rowExpansions,
                                                        processorRef.renderState.settings.format,
                                                        processorRef.renderState.settings.levelUnit);
        const bool scrollsH = probeLayout.totalWidth > matrixViewport->getWidth();
        const int availH = juce::jmax (1, matrixViewport->getHeight() - (scrollsH ? matrixViewport->getScrollBarThickness() : 0));
        const bool scrollsV = rowsH > availH;
        const int vpW = juce::jmax (200, scrollsV ? matrixViewport->getMaximumVisibleWidth() : matrixViewport->getWidth());
        matrixContent->updateGeometry (vpW, availH);
        matrixHeader->setLayout (matrixContent->getLayout());
        matrixHeader->setScrollX (matrixViewport->getViewPositionX());
    }

    void RenderPage::setLevelUnit (OfflineRender::LevelUnit nextUnit)
    {
        if (isRendering())
            return;

        const auto prevUnit = processorRef.renderState.settings.levelUnit;
        if (prevUnit == nextUnit)
            return;

        const double liveIn = processorRef.apvts.getRawParameterValue ("input") != nullptr
                                  ? static_cast<double> (processorRef.apvts.getRawParameterValue ("input")->load())
                                  : 0.0;
        const double liveOut = processorRef.apvts.getRawParameterValue ("output") != nullptr
                                   ? static_cast<double> (processorRef.apvts.getRawParameterValue ("output")->load())
                                   : 0.0;

        for (auto& row : processorRef.renderState.tableRows)
        {
            row.inputGainSpec = OfflineRender::convertGainSpecBetweenUnits (
                row.inputGainSpec, true, prevUnit, nextUnit, liveIn);
            row.outputGainSpec = OfflineRender::convertGainSpecBetweenUnits (
                row.outputGainSpec, false, prevUnit, nextUnit, liveOut);
        }

        processorRef.renderState.settings.levelUnit = nextUnit;
        levelUnitSegments.setSelected (static_cast<int> (nextUnit));
        recomputeExpansions();
        rebuildMatrix();
        refreshActionStates();
        refreshStatus();
        repaint();
    }

    void RenderPage::addLiveRow (const juce::String& customLabel)
    {
        if (isRendering())
            return;

        cachedControls = processorRef.getLiveControls();
        processorRef.renderState.tableRows.push_back (makeLiveRow (customLabel));
        processorRef.renderState.matrixEditedByUser = true;
        processorRef.renderState.selectedRowIndex =
            static_cast<int> (processorRef.renderState.tableRows.size()) - 1;
        processorRef.renderState.selectedRunIndex = 0;

        syncControlsFromState();
        recomputeExpansions();
        rebuildMatrix();
        refreshPreviewButtons();
        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    void RenderPage::duplicateRow (size_t rowIndex)
    {
        auto& rows = processorRef.renderState.tableRows;
        if (isRendering() || rowIndex >= rows.size())
            return;

        OfflineRender::TableRow copy = rows[rowIndex];
        copy.runResults.clear();
        rows.insert (rows.begin() + static_cast<std::ptrdiff_t> (rowIndex + 1), std::move (copy));
        processorRef.renderState.matrixEditedByUser = true;
        processorRef.renderState.selectedRowIndex = static_cast<int> (rowIndex + 1);
        processorRef.renderState.selectedRunIndex = 0;

        syncControlsFromState();
        recomputeExpansions();
        rebuildMatrix();
        refreshPreviewButtons();
        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    void RenderPage::removeRow (size_t rowIndex)
    {
        auto& rows = processorRef.renderState.tableRows;
        if (isRendering() || rowIndex >= rows.size() || rows.size() <= 1)
            return;

        rows.erase (rows.begin() + static_cast<std::ptrdiff_t> (rowIndex));
        processorRef.renderState.matrixEditedByUser = true;
        processorRef.renderState.selectedRowIndex =
            juce::jlimit (0, static_cast<int> (rows.size()) - 1, processorRef.renderState.selectedRowIndex);
        processorRef.renderState.selectedRunIndex = 0;

        syncControlsFromState();
        recomputeExpansions();
        rebuildMatrix();
        refreshPreviewButtons();
        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    void RenderPage::resetTableToLive()
    {
        if (isRendering())
            return;

        cachedControls = processorRef.getLiveControls();
        processorRef.renderState.tableRows.clear();
        processorRef.renderState.matrixEditedByUser = false;
        processorRef.renderState.tableRows.push_back (makeLiveRow());
        processorRef.renderState.lastResult.reset();
        processorRef.renderState.lastBatchResult.reset();
        processorRef.renderState.selectedRowIndex = 0;
        processorRef.renderState.selectedRunIndex = 0;

        syncControlsFromState();
        recomputeExpansions();
        rebuildMatrix();
        refreshPreviewButtons();
        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    void RenderPage::setCellText (size_t rowIndex, int columnIndex, const juce::String& text)
    {
        auto& rows = processorRef.renderState.tableRows;
        if (isRendering() || rowIndex >= rows.size())
            return;

        auto& row = rows[rowIndex];
        const size_t numControls = cachedControls.size();
        if (columnIndex == -1)
            row.label = text;
        else if (columnIndex >= 0 && columnIndex < static_cast<int> (numControls))
            row.controlSpecs[cachedControls[static_cast<size_t> (columnIndex)].primaryElementId()] = text;
        else if (columnIndex == static_cast<int> (numControls))
            row.inputGainSpec = text;
        else if (columnIndex == static_cast<int> (numControls) + 1)
            row.outputGainSpec = text;

        row.runResults.clear();
        processorRef.renderState.matrixEditedByUser = true;
        syncControlsFromState();
        recomputeExpansions();
        rebuildMatrix();
        refreshPreviewButtons();
        refreshActionStates();
        refreshStatus();
        repaint();
    }

    void RenderPage::selectOutput (int outputIndex, bool scrollIntoView)
    {
        if (plannedEntries.empty())
            return;

        const int clamped = juce::jlimit (0, static_cast<int> (plannedEntries.size()) - 1, outputIndex);
        processorRef.renderState.selectedOutputIndex = clamped;

        const size_t parentRow = plannedEntries[static_cast<size_t> (clamped)].sourceRowIndex;
        processorRef.renderState.selectedRowIndex = static_cast<int> (parentRow);

        int localRun = 0;
        for (int i = 0; i < clamped; ++i)
            if (plannedEntries[static_cast<size_t> (i)].sourceRowIndex == parentRow)
                ++localRun;
        processorRef.renderState.selectedRunIndex = localRun;

        if (scrollIntoView)
        {
            const int itemTop = clamped * outputItemHeight;
            const int itemBot = itemTop + outputItemHeight;
            const int viewTop = outputsViewport.getViewPositionY();
            const int viewH = outputsViewport.getMaximumVisibleHeight();
            if (itemTop < viewTop)
                outputsViewport.setViewPosition (0, itemTop);
            else if (itemBot > viewTop + viewH && viewH > 0)
                outputsViewport.setViewPosition (0, juce::jmax (0, itemBot - viewH));
        }

        refreshPreviewButtons();
        if (matrixContent != nullptr)
            matrixContent->repaintRows();
        if (outputsList != nullptr)
            outputsList->repaint();
        resized();
        repaint();
    }

    void RenderPage::selectNextClippedOutput()
    {
        if (plannedEntries.empty())
            return;

        const int n = static_cast<int> (plannedEntries.size());
        const int start = juce::jlimit (0, n - 1, processorRef.renderState.selectedOutputIndex);
        for (int offset = 1; offset <= n; ++offset)
        {
            const int idx = (start + offset) % n;
            const auto& r = plannedEntries[static_cast<size_t> (idx)].result;
            if (r != nullptr && r->ok() && r->peakOverZero)
            {
                selectOutput (idx, true);
                return;
            }
        }
    }

    void RenderPage::selectPreview (int rowIndex, int runIndex)
    {
        const auto& rows = processorRef.renderState.tableRows;
        if (rows.empty())
            return;

        const int clampedRow = juce::jlimit (0, static_cast<int> (rows.size()) - 1, rowIndex);
        processorRef.renderState.selectedRowIndex = clampedRow;

        // Locate the matching flat index in plannedEntries for (clampedRow, runIndex).
        int matched = -1;
        int seenInRow = 0;
        for (size_t i = 0; i < plannedEntries.size(); ++i)
        {
            if (plannedEntries[i].sourceRowIndex == static_cast<size_t> (clampedRow))
            {
                if (matched < 0 || seenInRow == runIndex)
                    matched = static_cast<int> (i);
                if (seenInRow == runIndex)
                    break;
                ++seenInRow;
            }
        }

        if (matched >= 0)
        {
            selectOutput (matched, true);
            return;
        }

        refreshPreviewButtons();
        if (matrixContent != nullptr)
            matrixContent->repaintRows();
        resized();
        repaint();
    }

    void RenderPage::moveFocusFromCell (size_t rowIndex, int colIndex, bool backwards)
    {
        const auto& rows = processorRef.renderState.tableRows;
        if (rows.empty() || matrixContent == nullptr)
            return;

        const int maxCol = static_cast<int> (cachedControls.size()) + 1;
        constexpr int minCol = -1;

        int nextRow = static_cast<int> (rowIndex);
        int nextCol = colIndex + (backwards ? -1 : 1);

        if (nextCol > maxCol)
        {
            nextCol = minCol;
            nextRow = (nextRow + 1) % static_cast<int> (rows.size());
        }
        else if (nextCol < minCol)
        {
            nextCol = maxCol;
            nextRow = (nextRow - 1 + static_cast<int> (rows.size())) % static_cast<int> (rows.size());
        }

        matrixContent->focusCell (static_cast<size_t> (nextRow), nextCol);
    }

    void RenderPage::setActiveCellPreview (const juce::String& text)
    {
        if (activeCellHint != text)
        {
            activeCellHint = text;
            repaint (matrixFooter);
        }
    }

    //==========================================================================
    void RenderPage::syncControlsFromState()
    {
        const auto& s = processorRef.renderState.settings;
        formatBox.setSelectedId (static_cast<int> (s.format) + 1, juce::dontSendNotification);
        sampleRateBox.setSelectedId (sampleRateIndexOf (s.targetSampleRate) + 1, juce::dontSendNotification);
        oversamplingSegments.setSelected (oversamplingIndexOf (s.oversamplingFactor));
        channelSegments.setSelected (static_cast<int> (s.channelLayout));
        tailBox.setValue (static_cast<float> (s.tailSeconds));

        levelUnitSegments.setSelected (static_cast<int> (s.levelUnit));

        cabinetToggle.setToggleState (s.includeCabinet, juce::dontSendNotification);
        cabinetToggle.setGlyph (s.includeCabinet ? "ON" : "OFF");
    }

    bool RenderPage::hasActiveCabinet (juce::String* filenameOut) const
    {
        for (const auto& element : processorRef.getSchematic().getElements())
        {
            if (element.type == SchematicModel::ElementType::Output)
            {
                if (element.cabEnabled && element.cabFile.isNotEmpty())
                {
                    if (filenameOut != nullptr)
                        *filenameOut = juce::File (element.cabFile).getFileName();
                    return true;
                }
                break;
            }
        }
        return false;
    }

    void RenderPage::refreshCabinetToggle()
    {
        cabinetFileName.clear();
        cabinetAvailable = hasActiveCabinet (&cabinetFileName);
        cabinetToggle.setDimmed (! cabinetAvailable);
        cabinetToggle.setEnabled (! isRendering() && cabinetAvailable);
        if (! cabinetAvailable)
        {
            cabinetToggle.setToggleState (false, juce::dontSendNotification);
            cabinetToggle.setGlyph ("NONE");
        }
        else
        {
            const bool on = processorRef.renderState.settings.includeCabinet;
            cabinetToggle.setToggleState (on, juce::dontSendNotification);
            cabinetToggle.setGlyph (on ? "ON" : "OFF");
        }
        cabinetToggle.setTooltip (cabinetAvailable
                                      ? ("Convolve the rendered output with cabinet IR: " + cabinetFileName)
                                      : "No cabinet IR is currently enabled on the Output terminal");
    }

    std::shared_ptr<const OfflineRender::Result> RenderPage::currentPreviewResult() const
    {
        const int idx = processorRef.renderState.selectedOutputIndex;
        if (idx >= 0 && idx < static_cast<int> (plannedEntries.size()))
            if (const auto& r = plannedEntries[static_cast<size_t> (idx)].result; r != nullptr)
                return r;

        for (const auto& entry : plannedEntries)
            if (entry.result != nullptr && entry.result->ok())
                return entry.result;

        return processorRef.renderState.lastResult;
    }

    juce::String RenderPage::currentPreviewLabel() const
    {
        const int idx = processorRef.renderState.selectedOutputIndex;
        if (idx >= 0 && idx < static_cast<int> (plannedEntries.size()))
        {
            const auto& entry = plannedEntries[static_cast<size_t> (idx)];
            if (entry.result != nullptr && entry.result->ok())
                return entry.result->outputFile.getFileName().toUpperCase();
        }

        if (const auto res = currentPreviewResult(); res != nullptr && res->ok())
            return res->outputFile.getFileName().toUpperCase();
        return {};
    }

    void RenderPage::refreshPreviewButtons()
    {
        const bool rendering = isRendering();
        const auto preview = currentPreviewResult();
        const bool hasFile = ! rendering && preview != nullptr && preview->ok() && preview->outputFile.existsAsFile();
        revealButton.setVisible (hasFile);

        const int clipped = getClippedOutputsCount();
        jumpClippedButton.setVisible (clipped > 0);
        if (clipped > 0)
        {
            jumpClippedButton.setButtonText (juce::String (clipped) + " OVER 0 DB");
            jumpClippedButton.setColour (juce::TextButton::textColourOffId, Theme::danger());
        }
    }

    void RenderPage::refreshActionStates()
    {
        const bool rendering = isRendering();
        const bool loading = isLoadingFile();
        const auto& source = processorRef.renderState.source;
        const bool hasSource = source != nullptr && source->ok();
        const bool valid = ! hasInvalidRows() && totalPlannedRuns > 0;

        if (rendering)
            renderButton.setButtonText ("CANCEL");
        else if (totalPlannedRuns > 1)
            renderButton.setButtonText ("RENDER " + juce::String (totalPlannedRuns));
        else
            renderButton.setButtonText ("RENDER");

        renderButton.setColour (juce::TextButton::buttonColourId,
                                rendering ? Theme::danger() : Theme::accent());
        renderButton.setEnabled (rendering || (hasSource && ! loading && valid));
        renderButton.setTooltip (rendering            ? "Cancel the active offline render"
                                 : ! hasSource        ? "Load an audio file first to enable rendering"
                                 : hasInvalidRows()   ? firstValidationError
                                 : totalPlannedRuns > 1
                                     ? ("Choose an output folder and render all " + juce::String (totalPlannedRuns) + " expanded settings")
                                     : "Choose destination and render audio through the circuit");

        loadButton.setButtonText (hasSource ? "CHANGE FILE" : "LOAD AUDIO FILE");
        loadButton.setEnabled (! rendering);
        dropChooseButton.setVisible (! hasSource && ! loading);

        const auto& lastBatch = processorRef.renderState.lastBatchResult;
        const bool hasFolder = ! rendering && lastBatch != nullptr && lastBatch->succeeded > 0
                            && processorRef.renderState.batchOutputDirectory.isDirectory();
        batchRevealButton.setVisible (hasFolder);

        const bool editable = ! rendering;
        addRowButton.setEnabled (editable);
        resetRowsButton.setEnabled (editable);
        formatBox.setEnabled (editable);
        sampleRateBox.setEnabled (editable);
        oversamplingSegments.setLocked (! editable);
        channelSegments.setLocked (! editable);
        tailBox.setEnabled (editable);
        levelUnitSegments.setLocked (! editable);
        cabinetToggle.setEnabled (editable && cabinetAvailable);

        refreshPreviewButtons();
    }

    void RenderPage::refreshStatus()
    {
        statusTone = StatusTone::normal;

        if (batchWorker != nullptr)
        {
            const auto total = activeRunToRow.size();
            const int active = juce::jlimit (0, juce::jmax (0, static_cast<int> (total) - 1),
                                             batchActiveIndex.load (std::memory_order_relaxed));
            const float itemP = juce::jlimit (0.0f, 1.0f, batchItemProgress.load (std::memory_order_relaxed));
            const int overallPct = total > 0
                                       ? juce::roundToInt (((static_cast<float> (active) + itemP)
                                                            / static_cast<float> (total)) * 100.0f)
                                       : 0;
            const double elapsed = (juce::Time::getMillisecondCounterHiRes() - renderStartMs) / 1000.0;
            status = "RENDERING " + juce::String (active + 1) + "/" + juce::String (total)
                   + " (" + juce::String (overallPct) + "%)  |  " + juce::String (elapsed, 1) + " S";
            return;
        }

        if (renderWorker != nullptr)
        {
            const int pct = juce::roundToInt (renderProgress.load (std::memory_order_relaxed) * 100.0f);
            const double elapsed = (juce::Time::getMillisecondCounterHiRes() - renderStartMs) / 1000.0;
            status = "RENDERING " + juce::String (pct) + "%  |  " + juce::String (elapsed, 1) + " S";
            return;
        }

        if (isLoadingFile())
        {
            status = "LOADING AUDIO FILE...";
            return;
        }

        const auto& source = processorRef.renderState.source;
        if (source != nullptr && ! source->ok() && source->error.isNotEmpty())
        {
            status = source->error.toUpperCase();
            statusTone = StatusTone::danger;
            return;
        }

        if (hasInvalidRows())
        {
            status = firstValidationError.toUpperCase();
            statusTone = StatusTone::danger;
            return;
        }

        if (const auto& lastBatch = processorRef.renderState.lastBatchResult; lastBatch != nullptr)
        {
            if (lastBatch->error.isNotEmpty())
            {
                status = lastBatch->error.toUpperCase();
                statusTone = StatusTone::danger;
                return;
            }
            if (lastBatch->cancelled)
            {
                status = "RENDER CANCELLED (" + juce::String (lastBatch->succeeded) + " SAVED)";
                return;
            }

            juce::StringArray parts;
            parts.add ("RENDERED " + juce::String (lastBatch->succeeded) + "/"
                       + juce::String (lastBatch->itemResults.size()) + " FILES");
            parts.add (juce::String (lastBatch->totalElapsedSeconds, 1) + " S");
            if (lastBatch->failed > 0)
            {
                parts.add (juce::String (lastBatch->failed) + " FAILED");
                statusTone = StatusTone::danger;
            }
            else if (lastBatch->overZeroCount > 0)
            {
                parts.add (juce::String (lastBatch->overZeroCount) + " OVER 0 DBFS");
                statusTone = StatusTone::danger;
            }
            status = parts.joinIntoString ("  |  ");
            return;
        }

        if (const auto& last = processorRef.renderState.lastResult; last != nullptr)
        {
            if (last->error.isNotEmpty())
            {
                status = last->error.toUpperCase();
                statusTone = StatusTone::danger;
                return;
            }
            if (last->cancelled)
            {
                status = "RENDER CANCELLED";
                return;
            }
            if (last->ok())
            {
                juce::StringArray parts;
                parts.add ("SAVED " + last->outputFile.getFileName().toUpperCase());
                if (last->elapsedSeconds > 0.001)
                {
                    const double rt = last->durationSeconds / last->elapsedSeconds;
                    parts.add (juce::String (rt, 1) + "X RT");
                }
                parts.add ("PEAK " + formatPeakDb (last->peakDb) + " DBFS");
                if (last->peakOverZero)
                {
                    parts.add (last->clipped ? "CLIPPED" : "OVER 0 DBFS");
                    statusTone = StatusTone::danger;
                }
                else if (last->heldSamples > 0)
                {
                    parts.add (juce::String (last->heldSamples) + " HELD");
                    statusTone = StatusTone::warning;
                }
                status = parts.joinIntoString ("  |  ");
                return;
            }
        }

        if (source != nullptr && source->ok())
        {
            status = source->file.getFileName().toUpperCase() + "  |  "
                   + juce::String (totalPlannedRuns) + (totalPlannedRuns == 1 ? " RUN" : " RUNS")
                   + "  |  " + outputSpecSummary();
            return;
        }

        status.clear();
    }

    juce::String RenderPage::channelRoutingSummary() const
    {
        const auto& source = processorRef.renderState.source;
        const bool monoIn = source != nullptr && source->ok() && source->numChannels == 1;

        switch (processorRef.renderState.settings.channelLayout)
        {
            case OfflineRender::ChannelLayout::left:
                return "1 CH MONO  <-  INPUT L";

            case OfflineRender::ChannelLayout::right:
                return monoIn ? "1 CH MONO  <-  INPUT CH 1 (MONO)" : "1 CH MONO  <-  INPUT R";

            case OfflineRender::ChannelLayout::monoSum:
                return monoIn ? "1 CH MONO  <-  INPUT CH 1" : "1 CH MONO  <-  (L + R) / 2";

            case OfflineRender::ChannelLayout::stereo:
                return monoIn ? "2 CH STEREO  <-  DUPLICATED MONO" : "2 CH STEREO  <-  INPUT L & R";
        }
        return {};
    }

    juce::String RenderPage::outputSpecSummary() const
    {
        const auto& s = processorRef.renderState.settings;
        const auto& spec = OfflineRender::formatSpec (s.format);
        const auto& source = processorRef.renderState.source;
        const double rate = s.targetSampleRate > 0.0
                                ? s.targetSampleRate
                                : (source != nullptr && source->ok() ? source->sampleRate : 0.0);

        juce::StringArray parts;
        parts.add (spec.shortLabel);
        if (rate > 0.0)
            parts.add (formatRate (rate));
        parts.add (juce::String (s.oversamplingFactor) + "X OS");
        parts.add (s.channelLayout == OfflineRender::ChannelLayout::stereo ? "STEREO" : "MONO");
        return parts.joinIntoString ("  |  ");
    }

    //==========================================================================
    void RenderPage::browseForInputFile()
    {
        if (isRendering())
            return;

        const auto startDir = processorRef.renderState.source != nullptr
                                  && processorRef.renderState.source->file.existsAsFile()
                                  ? processorRef.renderState.source->file.getParentDirectory()
                                  : juce::File::getSpecialLocation (juce::File::userMusicDirectory);

        fileChooser = std::make_unique<juce::FileChooser> (
            "Choose an audio file to render", startDir, supportedAudioWildcards());

        const juce::Component::SafePointer<RenderPage> safe (this);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe] (const juce::FileChooser& chooser)
                                  {
                                      if (safe == nullptr)
                                          return;

                                      const auto chosen = chooser.getResult();
                                      safe->fileChooser.reset();

                                      if (chosen.existsAsFile())
                                          safe->loadAudioFile (chosen);
                                  });
    }

    void RenderPage::loadAudioFile (const juce::File& file)
    {
        if (isRendering())
            return;

        if (inspectWorker != nullptr)
        {
            inspectWorker->stopThread (2000);
            inspectWorker.reset();
        }

        const uint64_t gen = ++inspectGeneration;
        inspectWorker = std::make_unique<InspectWorker> (*this, gen, file);
        inspectWorker->startThread();

        refreshActionStates();
        refreshStatus();
        startTimerHz (60);
        repaint();
    }

    void RenderPage::inspectFinished (std::shared_ptr<const OfflineRender::SourceInfo> info, uint64_t generation)
    {
        if (generation != inspectGeneration)
            return;

        if (inspectWorker != nullptr)
        {
            inspectWorker->stopThread (1000);
            inspectWorker.reset();
        }

        processorRef.renderState.source = std::move (info);
        processorRef.renderState.lastResult.reset();
        processorRef.renderState.lastBatchResult.reset();
        cachedLiveOverview = {};

        for (auto& row : processorRef.renderState.tableRows)
            row.runResults.clear();
        recomputeExpansions();

        if (processorRef.renderState.source != nullptr && processorRef.renderState.source->ok())
        {
            inputRevealTween.setTarget (0.0f, false);
            inputRevealTween.setTarget (1.0f, isShowing());
            if (inputRevealTween.isMoving())
                startTimerHz (60);
        }

        if (matrixContent != nullptr)
            matrixContent->repaintRows();
        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    //==========================================================================
    void RenderPage::triggerPrimaryRender()
    {
        const auto& source = processorRef.renderState.source;
        if (isRendering() || isLoadingFile() || source == nullptr || ! source->ok())
            return;

        recomputeExpansions();
        if (hasInvalidRows() || plannedEntries.empty())
        {
            refreshActionStates();
            refreshStatus();
            repaint();
            return;
        }

        if (plannedEntries.size() == 1)
            browseAndRenderSingle (plannedEntries.front());
        else
            browseAndRenderBatch();
    }

    void RenderPage::browseAndRenderSingle (const OfflineRender::BatchEntry& entry)
    {
        const auto& source = processorRef.renderState.source;
        if (source == nullptr || ! source->ok())
            return;

        const auto& s = processorRef.renderState.settings;
        const auto& spec = OfflineRender::formatSpec (s.format);
        const auto dir = processorRef.renderState.outputDirectory.isDirectory()
                             ? processorRef.renderState.outputDirectory
                             : source->file.getParentDirectory();
        std::set<juce::String> scratch;
        const auto suggested = OfflineRender::uniqueOutputFileFromStem (dir, entry.fileStem, s.format, scratch);

        fileChooser = std::make_unique<juce::FileChooser> (
            "Save rendered audio", suggested, "*" + juce::String (spec.extension));

        const juce::Component::SafePointer<RenderPage> safe (this);
        const auto settingsTag = entry.settingsTag;
        const auto fmt = s.format;
        fileChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                      | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [safe, settingsTag, fmt] (const juce::FileChooser& chooser)
                                  {
                                      if (safe == nullptr)
                                          return;

                                      auto chosen = chooser.getResult();
                                      safe->fileChooser.reset();

                                      if (chosen == juce::File{})
                                          return;

                                      chosen = OfflineRender::appendSettingsToFile (chosen, settingsTag, fmt);
                                      safe->processorRef.renderState.outputDirectory = chosen.getParentDirectory();
                                      safe->startSingleRenderToFile (chosen);
                                  });
    }

    void RenderPage::startSingleRenderToFile (const juce::File& outputFile)
    {
        const auto& source = processorRef.renderState.source;
        if (source == nullptr || ! source->ok() || outputFile == juce::File{} || isRendering())
            return;

        recomputeExpansions();
        if (hasInvalidRows() || plannedEntries.empty())
            return;

        const auto& entry = plannedEntries.front();

        // Snapshot circuit as last built, then stamp the row's exact parameter values.
        auto built = processorRef.copyBuiltSchematic();
        auto copy = std::make_unique<SchematicModel::Schematic>();
        if (built.drawing.isValid())
            copy->restoreFromValueTree (built.drawing);
        else
            copy->restoreFromValueTree (processorRef.getSchematic().toValueTree());

        KnobPositions::stampInto (processorRef, *copy);
        for (const auto& [elId, pos] : entry.controlValues)
            if (auto* el = copy->findElement (elId))
                el->setControlPosition (pos);

        auto settings = processorRef.renderState.settings;
        settings.applyGains = true;
        settings.inputGainDb = entry.inputGainDb;
        settings.outputGainDb = entry.outputGainDb;

        processorRef.renderState.lastBatchResult.reset();
        for (auto& row : processorRef.renderState.tableRows)
            row.runResults.clear();

        activeRunToRow = { entry.sourceRowIndex };
        activeRunNames = { outputFile.getFileName() };

        renderProgress.store (0.0f, std::memory_order_relaxed);
        displayProgress = 0.0f;
        renderStartMs = juce::Time::getMillisecondCounterHiRes();
        cachedLiveOverview = {};
        liveOverview.reset (OfflineRender::outputChannelsFor (settings.channelLayout),
                            OfflineRender::WaveformOverview::maxColumns);

        const uint64_t gen = ++renderGeneration;
        renderWorker = std::make_unique<RenderWorker> (
            *this, gen, built.build, entry.sourceRowIndex, std::move (copy), source->file, outputFile, settings);
        renderWorker->startThread();

        if (matrixContent != nullptr)
            matrixContent->refreshStyles();
        refreshMatrixColumnWidths();
        refreshActionStates();
        refreshStatus();
        startTimerHz (60);
        repaint();
    }

    void RenderPage::browseAndRenderBatch()
    {
        const auto& source = processorRef.renderState.source;
        if (isRendering() || isLoadingFile() || source == nullptr || ! source->ok())
            return;

        const auto startDir = processorRef.renderState.batchOutputDirectory.isDirectory()
                                  ? processorRef.renderState.batchOutputDirectory
                            : processorRef.renderState.outputDirectory.isDirectory()
                                  ? processorRef.renderState.outputDirectory
                                  : source->file.getParentDirectory();

        fileChooser = std::make_unique<juce::FileChooser> (
            "Choose output folder for " + juce::String (plannedEntries.size()) + " rendered files", startDir);

        const juce::Component::SafePointer<RenderPage> safe (this);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [safe] (const juce::FileChooser& chooser)
                                  {
                                      if (safe == nullptr)
                                          return;

                                      const auto chosen = chooser.getResult();
                                      safe->fileChooser.reset();

                                      if (chosen != juce::File{})
                                          safe->startBatchRenderToDirectory (chosen);
                                  });
    }

    void RenderPage::startBatchRenderToDirectory (const juce::File& directory)
    {
        const auto& source = processorRef.renderState.source;
        if (source == nullptr || ! source->ok() || directory == juce::File{} || isRendering())
            return;

        recomputeExpansions();
        if (hasInvalidRows() || plannedEntries.empty())
            return;

        processorRef.renderState.batchOutputDirectory = directory;
        processorRef.renderState.lastResult.reset();
        processorRef.renderState.lastBatchResult.reset();

        for (auto& row : processorRef.renderState.tableRows)
            row.runResults.clear();

        activeRunToRow.clear();
        activeRunNames.clear();
        activeRunToRow.reserve (plannedEntries.size());
        activeRunNames.reserve (plannedEntries.size());
        std::set<juce::String> usedNames;
        for (const auto& entry : plannedEntries)
        {
            activeRunToRow.push_back (entry.sourceRowIndex);
            activeRunNames.push_back (
                OfflineRender::uniqueOutputFileFromStem (
                    directory, entry.fileStem, processorRef.renderState.settings.format, usedNames)
                    .getFileName());
        }

        auto built = processorRef.copyBuiltSchematic();
        auto baseSheet = std::make_unique<SchematicModel::Schematic>();
        if (built.drawing.isValid())
            baseSheet->restoreFromValueTree (built.drawing);
        else
            baseSheet->restoreFromValueTree (processorRef.getSchematic().toValueTree());

        KnobPositions::stampInto (processorRef, *baseSheet);

        batchActiveIndex.store (0, std::memory_order_relaxed);
        batchItemProgress.store (0.0f, std::memory_order_relaxed);
        displayBatchItemProgress = 0.0f;
        renderStartMs = juce::Time::getMillisecondCounterHiRes();
        cachedLiveOverview = {};
        liveOverview.reset (OfflineRender::outputChannelsFor (processorRef.renderState.settings.channelLayout),
                            OfflineRender::WaveformOverview::maxColumns);

        auto batchSettings = processorRef.renderState.settings;
        batchSettings.applyGains = true;

        const uint64_t gen = ++batchGeneration;
        batchWorker = std::make_unique<BatchWorker> (
            *this, gen, built.build, std::move (baseSheet), source->file, directory,
            batchSettings, plannedEntries);
        batchWorker->startThread();

        if (matrixContent != nullptr)
            matrixContent->refreshStyles();
        refreshMatrixColumnWidths();
        refreshActionStates();
        refreshStatus();
        startTimerHz (60);
        repaint();
    }

    void RenderPage::cancelRender()
    {
        if (renderWorker != nullptr)
            renderWorker->signalThreadShouldExit();
        if (batchWorker != nullptr)
            batchWorker->signalThreadShouldExit();
    }

    void RenderPage::singleRenderFinished (size_t rowIndex,
                                           std::shared_ptr<const OfflineRender::Result> result,
                                           uint64_t generation)
    {
        if (generation != renderGeneration)
            return;

        if (renderWorker != nullptr)
        {
            renderWorker->stopThread (2000);
            renderWorker.reset();
        }

        processorRef.renderState.lastResult = result;
        if (rowIndex < processorRef.renderState.tableRows.size() && result != nullptr)
        {
            processorRef.renderState.tableRows[rowIndex].runResults = { result };
            processorRef.renderState.selectedRowIndex = static_cast<int> (rowIndex);
            processorRef.renderState.selectedRunIndex = 0;
            processorRef.renderState.selectedOutputIndex = 0;
        }

        displayProgress = 1.0f;
        activeRunToRow.clear();
        activeRunNames.clear();
        recomputeExpansions();
        refreshMatrixColumnWidths();

        if (result != nullptr && result->ok())
        {
            outputRevealTween.setTarget (0.0f, false);
            outputRevealTween.setTarget (1.0f, isShowing());
            if (outputRevealTween.isMoving())
                startTimerHz (60);
        }

        if (matrixContent != nullptr)
            matrixContent->refreshStyles();
        refreshMatrixColumnWidths();
        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    void RenderPage::batchItemFinished (size_t runIndex,
                                        std::shared_ptr<const OfflineRender::Result> itemResult,
                                        uint64_t generation)
    {
        if (generation != batchGeneration)
            return;

        if (runIndex < activeRunToRow.size())
        {
            const size_t rIdx = activeRunToRow[runIndex];
            auto& rows = processorRef.renderState.tableRows;
            if (rIdx < rows.size() && itemResult != nullptr)
            {
                rows[rIdx].runResults.push_back (itemResult);
                if (runIndex < plannedEntries.size())
                {
                    plannedEntries[runIndex].result = itemResult;
                    plannedEntries[runIndex].state = itemResult->cancelled ? OfflineRender::BatchEntry::State::cancelled
                                                   : itemResult->ok()      ? OfflineRender::BatchEntry::State::done
                                                                           : OfflineRender::BatchEntry::State::failed;
                }
                if (itemResult->ok())
                {
                    processorRef.renderState.lastResult = itemResult;
                    processorRef.renderState.selectedRowIndex = static_cast<int> (rIdx);
                    processorRef.renderState.selectedRunIndex = static_cast<int> (rows[rIdx].runResults.size()) - 1;
                    processorRef.renderState.selectedOutputIndex = static_cast<int> (runIndex);
                }
            }
        }

        displayBatchItemProgress = 0.0f;
        if (matrixContent != nullptr)
            matrixContent->repaintRows();
        if (outputsList != nullptr)
            outputsList->repaint();
        refreshPreviewButtons();
        refreshStatus();
        resized();
        repaint();
    }

    void RenderPage::batchFinished (std::shared_ptr<const OfflineRender::BatchResult> summary,
                                    uint64_t generation)
    {
        if (generation != batchGeneration)
            return;

        if (batchWorker != nullptr)
        {
            batchWorker->stopThread (2000);
            batchWorker.reset();
        }

        batchActiveIndex.store (-1, std::memory_order_relaxed);
        processorRef.renderState.lastBatchResult = std::move (summary);
        activeRunToRow.clear();
        activeRunNames.clear();

        if (currentPreviewResult() != nullptr)
        {
            outputRevealTween.setTarget (0.0f, false);
            outputRevealTween.setTarget (1.0f, isShowing());
            if (outputRevealTween.isMoving())
                startTimerHz (60);
        }

        if (matrixContent != nullptr)
            matrixContent->refreshStyles();
        refreshMatrixColumnWidths();
        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    //==========================================================================
    void RenderPage::timerCallback()
    {
        bool keepTicking = false;

        if (launchTween.tick())
            keepTicking = true;
        if (inputRevealTween.tick())
            keepTicking = true;
        if (outputRevealTween.tick())
            keepTicking = true;
        if (dropHoverTween.tick())
            keepTicking = true;

        if (batchWorker != nullptr)
        {
            const float target = batchItemProgress.load (std::memory_order_relaxed);
            displayBatchItemProgress += (target - displayBatchItemProgress) * 0.25f;
            if (std::abs (target - displayBatchItemProgress) < 0.002f)
                displayBatchItemProgress = target;

            cachedLiveOverview = liveOverview.copy();
            if (matrixContent != nullptr)
                matrixContent->repaintRows();
            if (outputsList != nullptr)
                outputsList->repaint();
            refreshStatus();
            keepTicking = true;
        }
        else if (renderWorker != nullptr)
        {
            const float target = renderProgress.load (std::memory_order_relaxed);
            displayProgress += (target - displayProgress) * 0.25f;
            if (std::abs (target - displayProgress) < 0.002f)
                displayProgress = target;

            cachedLiveOverview = liveOverview.copy();
            if (matrixContent != nullptr)
                matrixContent->repaintRows();
            if (outputsList != nullptr)
                outputsList->repaint();
            refreshStatus();
            keepTicking = true;
        }
        else if (isLoadingFile())
        {
            keepTicking = true;
        }

        repaint();

        if (! keepTicking)
            stopTimer();
    }

    //==========================================================================
    bool RenderPage::isInterestedInFileDrag (const juce::StringArray& files)
    {
        if (isRendering() || files.isEmpty())
            return false;

        for (const auto& path : files)
            if (isSupportedAudioExtension (juce::File (path)))
                return true;

        return false;
    }

    void RenderPage::fileDragEnter (const juce::StringArray&, int, int)
    {
        draggingFiles = true;
        dropHoverTween.setTarget (1.0f, isShowing());
        if (dropHoverTween.isMoving())
            startTimerHz (60);
        repaint();
    }

    void RenderPage::fileDragExit (const juce::StringArray&)
    {
        draggingFiles = false;
        dropHoverTween.setTarget (0.0f, isShowing());
        if (dropHoverTween.isMoving())
            startTimerHz (60);
        repaint();
    }

    void RenderPage::filesDropped (const juce::StringArray& files, int, int)
    {
        draggingFiles = false;
        dropHoverTween.setTarget (0.0f, isShowing());

        for (const auto& path : files)
        {
            const juce::File f (path);
            if (f.existsAsFile() && isSupportedAudioExtension (f))
            {
                loadAudioFile (f);
                return;
            }
        }
        repaint();
    }

    //==========================================================================
    void RenderPage::resized()
    {
        auto area = getLocalBounds().reduced (Ui::Space::outer);
        if (area.getWidth() < 240 || area.getHeight() < 240)
            return;

        // 1. Top bar: title left, status right, primary RENDER button far right.
        topBar = area.removeFromTop (36);
        const int btnW = totalPlannedRuns > 1 ? 108 : 96;
        renderButton.setBounds (topBar.getRight() - btnW, topBar.getY() + 3, btnW, 28);
        titleArea = topBar.withRight (renderButton.getX() - 12).withHeight (34);
        statusArea = titleArea;

        area.removeFromTop (Ui::Space::gutter);

        // 2. Left settings rail (full page height).
        leftRail = area.removeFromLeft (leftRailWidth);
        area.removeFromLeft (Ui::Space::gutter);

        auto rail = leftRail.reduced (Ui::Space::inner);
        sourceHeader = rail.removeFromTop (Ui::Space::sectionHeader);
        rail.removeFromTop (6);
        loadButton.setBounds (rail.removeFromTop (26));
        rail.removeFromTop (6);
        fileMetaArea = rail.removeFromTop (32);
        rail.removeFromTop (10);

        outputHeader = rail.removeFromTop (Ui::Space::sectionHeader);
        rail.removeFromTop (6);

        formatRow = rail.removeFromTop (Ui::Space::row);
        formatBox.setBounds (formatRow.withTrimmedLeft (66));
        rail.removeFromTop (4);

        rateRow = rail.removeFromTop (Ui::Space::row);
        sampleRateBox.setBounds (rateRow.withTrimmedLeft (66));
        rail.removeFromTop (8);

        osLabelRow = rail.removeFromTop (14);
        rail.removeFromTop (3);
        osRow = rail.removeFromTop (24);
        oversamplingSegments.setBounds (osRow);
        rail.removeFromTop (8);

        channelLabelRow = rail.removeFromTop (14);
        rail.removeFromTop (3);
        channelRow = rail.removeFromTop (24);
        channelSegments.setBounds (channelRow);
        rail.removeFromTop (4);
        channelNoteRow = rail.removeFromTop (14);
        rail.removeFromTop (10);

        signalHeader = rail.removeFromTop (Ui::Space::sectionHeader);
        rail.removeFromTop (6);

        tailRow = rail.removeFromTop (Ui::Space::row);
        tailBox.setBounds (tailRow.withTrimmedLeft (rail.getWidth() - 96));
        rail.removeFromTop (8);

        levelUnitLabelRow = rail.removeFromTop (14);
        rail.removeFromTop (3);
        levelUnitRow = rail.removeFromTop (24);
        levelUnitSegments.setBounds (levelUnitRow);
        rail.removeFromTop (8);

        cabinetRow = rail.removeFromTop (Ui::Space::row);
        cabinetToggle.setBounds (cabinetRow.withTrimmedLeft (rail.getWidth() - 56));
        rail.removeFromTop (18);

        buildNoticeArea = rail;

        // 3. Right column: KPI bar -> Parameter Matrix Table -> Waveform Visualiser.
        kpiBar = area.removeFromTop (50);
        area.removeFromTop (Ui::Space::gutter);

        const int availH = area.getHeight();
        const int matrixH = juce::jlimit (190, juce::jmax (190, juce::jmin (305, availH * 43 / 100)),
                                          availH * 42 / 100);
        matrixCard = area.removeFromTop (matrixH);
        area.removeFromTop (Ui::Space::gutter);

        // Lower right split: Waveform Visualiser on left, Rendered Outputs list on right.
        const int outputsW = juce::jlimit (244, 290, area.getWidth() * 29 / 100);
        outputsPanel = area.removeFromRight (outputsW);
        area.removeFromRight (Ui::Space::gutter);
        waveformWell = area;

        // Matrix card interior: toolbar + sticky header + viewport + footer syntax bar.
        auto mInner = matrixCard.reduced (1);
        matrixToolbar = mInner.removeFromTop (30);
        mInner.removeFromTop (1);
        matrixHeaderArea = mInner.removeFromTop (matrixHeaderHeight);
        matrixFooter = mInner.removeFromBottom (matrixFooterHeight);
        matrixBodyArea = mInner;

        auto mBtns = matrixToolbar.reduced (6, 4);
        syntaxHelpButton.setBounds (mBtns.removeFromRight (24));
        mBtns.removeFromRight (4);
        if (batchRevealButton.isVisible())
        {
            batchRevealButton.setBounds (mBtns.removeFromRight (92));
            mBtns.removeFromRight (4);
        }
        resetRowsButton.setBounds (mBtns.removeFromRight (58));
        mBtns.removeFromRight (4);
        addRowButton.setBounds (mBtns.removeFromRight (66));

        if (matrixHeader != nullptr)
            matrixHeader->setBounds (matrixHeaderArea);
        if (matrixViewport != nullptr)
            matrixViewport->setBounds (matrixBodyArea);
        if (matrixContent != nullptr && matrixViewport != nullptr)
        {
            const int rowsH = static_cast<int> (processorRef.renderState.tableRows.size()) * matrixRowHeight;
            const auto probeLayout = MatrixLayout::compute (matrixViewport->getWidth(), cachedControls,
                                                            processorRef.renderState.tableRows,
                                                            rowExpansions,
                                                            processorRef.renderState.settings.format,
                                                            processorRef.renderState.settings.levelUnit);
            const bool scrollsH = probeLayout.totalWidth > matrixViewport->getWidth();
            const int vpAvailH = juce::jmax (1, matrixViewport->getHeight() - (scrollsH ? matrixViewport->getScrollBarThickness() : 0));
            const bool scrollsV = rowsH > vpAvailH;
            const int vpW = juce::jmax (200, scrollsV ? matrixViewport->getMaximumVisibleWidth() : matrixViewport->getWidth());
            matrixContent->updateGeometry (vpW, vpAvailH);
            if (matrixHeader != nullptr)
            {
                matrixHeader->setLayout (matrixContent->getLayout());
                matrixHeader->setScrollX (matrixViewport->getViewPositionX());
            }
        }

        // Outputs list panel interior.
        auto oInner = outputsPanel.reduced (1);
        outputsHeader = oInner.removeFromTop (26);
        oInner.removeFromTop (1);
        outputsBodyArea = oInner;

        if (jumpClippedButton.isVisible())
        {
            auto oBtns = outputsHeader.reduced (6, 3);
            jumpClippedButton.setBounds (oBtns.removeFromRight (82));
        }

        outputsViewport.setBounds (outputsBodyArea);
        syncOutputsList();

        // Waveform visualiser interior.
        auto wInner = waveformWell.reduced (1);
        const int halfH = wInner.getHeight() / 2;

        auto topHalf = wInner.removeFromTop (halfH);
        inputHeader = topHalf.removeFromTop (24);
        inputPlotArea = topHalf;

        wInner.removeFromTop (1);
        outputHeaderBar = wInner.removeFromTop (24);
        outputPlotArea = wInner;

        auto outBtns = outputHeaderBar.reduced (6, 2);
        if (revealButton.isVisible())
            revealButton.setBounds (outBtns.removeFromRight (60));

        const int ctaW = juce::jmin (168, juce::jmax (120, waveformWell.getWidth() - 64));
        dropChooseButton.setBounds (waveformWell.getCentreX() - ctaW / 2, waveformWell.getCentreY() + 8, ctaW, 28);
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
            statusCol = preview->peakOverZero   ? Theme::danger()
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
        wrapped.append (detail, Ui::medium (7.2f), Theme::text().withAlpha (0.76f));
        juce::TextLayout layout;
        layout.createLayout (wrapped, textW);

        const int prefH = juce::jlimit (48, area.getHeight(),
                                        8 + 16 + 2 + juce::roundToInt (std::ceil (layout.getHeight())) + 8);
        const auto card = area.removeFromBottom (prefH).toFloat();
        const float radius = Theme::consoleCornerRadius;

        g.setColour (Theme::consoleBackground().withMultipliedAlpha (0.90f));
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

    void RenderPage::drawWaveformPane (juce::Graphics& g,
                                       juce::Rectangle<int> area,
                                       const OfflineRender::WaveformOverview& overview,
                                       juce::Colour colour,
                                       bool isInput,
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
        const float labelW = stereo ? 18.0f : 0.0f;
        const float waveX = bounds.getX() + labelW;
        const float waveW = juce::jmax (1.0f, bounds.getWidth() - labelW);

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
        const auto& outSpec = OfflineRender::formatSpec (processorRef.renderState.settings.format);

        for (int lane = 0; lane < laneCount; ++lane)
        {
            const juce::Rectangle<float> laneRect (waveX, bounds.getY() + static_cast<float> (lane) * (laneH + laneGap),
                                                   waveW, laneH);
            const float midY = laneRect.getCentreY();
            const float halfH = (laneRect.getHeight() * 0.45f) * juce::jlimit (0.0f, 1.0f, revealProgress);
            const float alpha = laneAlpha (lane);

            if (stereo)
            {
                const juce::Rectangle<float> tagRect (bounds.getX(), laneRect.getY(), labelW - 4.0f, laneRect.getHeight());
                Ui::text (g, lane == 0 ? "L" : "R", tagRect, Ui::mono (7.2f),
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

            const float colW = waveW / static_cast<float> (totalCols);
            const float barW = juce::jmax (1.0f, std::ceil (colW));
            const auto normalCol = colour.withAlpha ((isInput ? 0.78f : 0.88f) * alpha);
            const auto hotCol = Theme::danger().withAlpha (0.95f * alpha);

            for (int c = 0; c < drawnCols; ++c)
            {
                const float rawLo = cols[static_cast<size_t> (c)][0];
                const float rawHi = cols[static_cast<size_t> (c)][1];
                const float colPeak = juce::jmax (std::abs (rawLo), std::abs (rawHi));
                const bool over = checkOverZero && (colPeak > 1.0f || (! outSpec.floatingPoint && colPeak >= 1.0f));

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

        if (sweepProgress >= 0.0f && sweepProgress <= 1.0f)
        {
            const float cursorX = waveX + waveW * sweepProgress;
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

        const float launch = launchTween.get();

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
        if (launch < 1.0f)
        {
            g.setColour (Theme::accent().withAlpha (0.75f * (1.0f - launch)));
            g.fillRect (static_cast<float> (kpiBar.getX()), static_cast<float> (kpiBar.getY()),
                        static_cast<float> (kpiBar.getWidth()) * launch, 2.0f);
        }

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
            const bool hintIsError = showingError
                                  || (activeCellHint.isNotEmpty() && ! activeCellHint.contains (juce::String::fromUTF8 ("\xe2\x86\x92")));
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

        const juce::String inRight = source->file.getFileName().toUpperCase()
                                   + juce::String::fromUTF8 ("  \xc2\xb7  ")
                                   + formatLinearPeakDb (source->overview.peakLinear);
        drawSubHeader (inputHeader, "INPUT WAVEFORM", inRight, 0, Theme::phDim());
        drawWaveformPane (g, inputPlotArea, source->overview,
                          Theme::phInk(), true, inputRevealTween.get() * (0.85f + 0.15f * launch), -1.0f);

        g.setColour (Theme::phRule());
        g.fillRect (waveformWell.getX() + 1, outputHeaderBar.getY() - 1, waveformWell.getWidth() - 2, 1);

        const auto preview = currentPreviewResult();
        const auto previewFileName = currentPreviewLabel();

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
        if (isRendering())
        {
            const float prog = juce::jlimit (0.0f, 1.0f, batchWorker != nullptr ? displayBatchItemProgress : displayProgress);
            g.setColour (Theme::phTrack());
            g.fillRect (outPlot.getX(), outPlot.getY(), outPlot.getWidth(), 2);
            g.setColour (Theme::accent());
            g.fillRect (static_cast<float> (outPlot.getX()), static_cast<float> (outPlot.getY()),
                        static_cast<float> (outPlot.getWidth()) * prog, 2.0f);

            drawWaveformPane (g, outPlot.withTrimmedTop (2), cachedLiveOverview,
                              Theme::accent(), false, 1.0f, prog);
        }
        else if (preview != nullptr && preview->ok())
        {
            drawWaveformPane (g, outPlot, preview->outputOverview,
                              Theme::accent(), false, outputRevealTween.get(), -1.0f);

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
