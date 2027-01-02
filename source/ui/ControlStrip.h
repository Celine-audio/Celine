#pragma once

#include "../PluginProcessor.h"
#include "LeanControls.h"

#include <functional>
#include <vector>

namespace Celine
{
    //==========================================================================
    /** A control's caption in the band, drawn as LEAN's sheet heading (small spaced
        capitals over a rule, `Ui::Sheet::drawHeading`) in Céline's accents: white words
        over a purple rule. A Label still, so it keeps its text and accessible name, but
        it paints itself. */
    class HeadingLabel : public juce::Label
    {
       public:
        using juce::Label::Label;
        void paint(juce::Graphics&) override;

        /** Where the words sit over the rule: left in the band, centred over the amp head's
            knobs. */
        juce::Justification wordsJustification = juce::Justification::centredLeft;
    };

    //==========================================================================
    /** A knob's name in the bottom band, as the design settled it: centred over the knob in
        white small capitals, with no rule. The value goes under the knob, in the accent. */
    class KnobCaption : public juce::Label
    {
       public:
        using juce::Label::Label;
        void paint(juce::Graphics&) override;
    };

    //==========================================================================
    /** A three-position lever for ON-OFF-ON and ON-ON-ON switches (two-position switches
        use a toggle). Click or drag to a stop. Unlit on the position that connects nothing. */
    class LeverSwitch : public juce::Component,
                        public juce::SettableTooltipClient
    {
       public:
        /** The current stop, 0 to positions - 1; the top is throw A. */
        int getPosition() const noexcept { return position; }
        void setPosition(int newPosition, juce::NotificationType notification);

        /** The stop drawn unlit, or -1. */
        int offPosition = -1;

        std::function<void(int)> onChange;

        void paint(juce::Graphics&) override;
        void mouseDown(const juce::MouseEvent&) override;
        void mouseDrag(const juce::MouseEvent&) override;
        void mouseMove(const juce::MouseEvent&) override;
        void mouseExit(const juce::MouseEvent&) override;
        void mouseDoubleClick(const juce::MouseEvent&) override;

        static constexpr int positions = 3;

       private:
        juce::Rectangle<float> trackBounds() const;
        int stopAt(float x) const;

        int position = positions - 1;
        int hoveredStop = -1;
    };

    //==========================================================================
    /** The row of knobs and switches for the circuit's live controls, mapped onto the fixed
        `knob1..knobN` parameters.

        Positions flow both ways: a knob moved here or by automation is written back to the
        drawn parts (`onControlMoved`); a part edited on the sheet is pushed to its knob
        (`pushPositionFor`). The parameters are the live truth.

        Scrolls horizontally when the controls don't fit. */
    class ControlStrip : public juce::Component
    {
       public:
        /** Where the strip is shown. The band's: the name over the knob, the value under it,
            on the panel's ground. The amp head's (Play): larger knobs under a heading over a
            rule, on no ground of its own, since the head's panel is behind it. */
        enum class Style
        {
            band,
            ampHead
        };

        explicit ControlStrip(PluginProcessor& processor, Style style = Style::band);

        /** Rebuilds from the processor's current live controls. When `forceAdoptFromSchematic`
            is true (for a newly loaded factory preset or blank sheet), every control's parameter
            adopts the newly drawn part's position even if the new sheet happens to reuse the same
            element ids as the previous one. */
        void refresh(bool forceAdoptFromSchematic = false);

        /** Pushes a part's position to the control that works it. */
        void pushPositionFor(int elementId);

        /** Updates the switch widgets from their parameters (they have no attachment). Called
            from the editor's timer. When `notify` is true, host-driven changes also notify
            `onControlMoved` so the drawn switches stay in step. */
        void syncToggles(bool notify = true);

        /** A control moved to `position`; these are the drawn parts it works. */
        std::function<void(const std::vector<int>& elementIds, float position)> onControlMoved;

        /** Height of the band's strip: padding, the name, the knob, its value, padding. */
        static constexpr int preferredHeight = 94;

        /** Space between the bar's edge and its controls (LEAN's Space::inner). */
        static constexpr int padding = 8;

        /** Width needed to show every control without scrolling. */
        int getPreferredWidth() const noexcept
        {
            if (widgets.empty())
                return 0;

            const int count = static_cast<int>(widgets.size());
            return count * metrics().cell + 2 * metrics().padding - metrics().gap;
        }

        /** Extra height reserved underneath the controls when the strip scrolls horizontally,
            so the slim scrollbar sits cleanly below without shrinking or shifting the controls. */
        static constexpr int scrollBarThickness = 7;
        static constexpr int scrollBarAllowance = 10;

        /** Height needed for `availableWidth`: grows by `scrollBarAllowance` only when
            horizontal scrolling is actually required. */
        int getPreferredHeight(int availableWidth) const noexcept
        {
            const int base = style == Style::band ? preferredHeight : ampHeadHeight;
            return getPreferredWidth() > availableWidth ? base + scrollBarAllowance : base;
        }

        /** Height the amp head's strip needs: heading, the larger knob and its value. */
        static constexpr int ampHeadHeight = 18 + 10 + 56 + 22;

        /** True when the circuit has no controls. */
        bool isEmpty() const noexcept { return widgets.empty(); }

        /** Called after a refresh, so the editor can resize the bar to fit. */
        std::function<void()> onContentChanged;

        /** Fixed cell width; the strip scrolls instead of squeezing. */
        static constexpr int cellWidth = 96;

        /** Height of a value field: a switch, the lever, INPUT and OUTPUT. */
        static constexpr int fieldHeight = 24;

        /** Caption band (LEAN's Space::sectionHeader), the gap under its rule, and the two
            together: what a heading takes off the top of a cell (INPUT, OUTPUT, CHANNELS). */
        static constexpr int labelHeight = 18;
        static constexpr int labelGap = 4;
        static constexpr int labelBand = labelHeight + labelGap;

        /** A knob's name over it in the band, and the gap under the name. */
        static constexpr int captionHeight = 14;
        static constexpr int captionGap = 4;

        /** A pot's knob cap, and the value under it (the gap under the cap included). */
        static constexpr int knobSize = 40;
        static constexpr int valueHeight = 20;

        /** Gap between two cells, so two fields are this far apart. */
        static constexpr int cellGap = 8;

        /** Configures a level field's dB or dBu formatter, parser, and tooltip. Shared
            between the bottom band (DESIGN/BENCH) and the amp-head readouts (PLAY). */
        static void configureLevelReadout(LeanLevelField* field, bool isInput, bool inDbu);

        /** Tooltip string matching the active dB/dBu display mode for input or output controls. */
        static juce::String levelTooltip(bool isInput, bool inDbu);

        /** Populates an oversampling selector combo box with the processor's factors. */
        static void populateOversamplingBox(juce::ComboBox& box);

        /** Maps between `PluginProcessor::oversamplingFactors` values and 1-based combo IDs. */
        static int oversamplingIdForFactor(int factor) noexcept;
        static int oversamplingFactorForId(int itemId) noexcept;

        /** A pot's position as a percentage (the same as the inspector shows). */
        static juce::String formatPosition(double position);

        /** Signed gain in dB. */
        static juce::String formatDecibels(double decibels);

        /** Signed level in dBu, to two decimals. */
        static juce::String formatDbu(double dbu);

        /** Width of the channel picker. */
        static constexpr int comboWidth = 104;
        static constexpr int comboHeight = fieldHeight;

        //======================================================================
        /** Lays out a caption over a control, centred in `cell`, and returns the control's
            area. Shared with the editor so everything in the band shares one baseline. */
        static juce::Rectangle<int> layOutCell(juce::Rectangle<int> cell, juce::Label* label,
                                               int controlHeight);

        void paint(juce::Graphics&) override;
        void resized() override;
        void lookAndFeelChanged() override;

       private:
        /** One control: its widget, the parameter it drives and the parts it works. The ids
            let a refresh tell whether a slot changed hands. */
        /** The sizes of one style's cells. */
        struct Metrics
        {
            int cell, gap, padding, caption, captionGap, knob, value;
        };

        const Metrics& metrics() const noexcept
        {
            static constexpr Metrics band { cellWidth, cellGap, padding, captionHeight, captionGap, knobSize, valueHeight };
            static constexpr Metrics head { 96, 10, 0, labelHeight, 10, 56, 22 };
            return style == Style::band ? band : head;
        }

        Style style;

        struct Widget
        {
            std::unique_ptr<LeanKnob> knob;
            std::unique_ptr<juce::ToggleButton> toggle;
            std::unique_ptr<LeverSwitch> lever;
            std::unique_ptr<juce::Label> label;
            juce::RangedAudioParameter* parameter = nullptr;
            std::vector<int> elementIds;
        };

        bool switchDisagrees(const Widget& widget) const;

        PluginProcessor& processorRef;

        juce::Viewport viewport;
        juce::Component content;
        std::vector<Widget> widgets;


        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ControlStrip)
    };
} // namespace Celine
