#pragma once

#include "../dsp/OperatingPoint.h"
#include "Lean.h"

#include <memory>
#include <vector>

namespace Celine
{
    //==========================================================================
    /** BENCH's inspector for the operating point: what was picked, on the sheet or in a
        table, read at DC. A card as DESIGN's inspector is (its heading, the part's symbol in a
        tile, its name and model, the accent rule), the column at the right of the operating
        point's tables, so it never covers the drawing. With nothing picked it says how to pick
        something. A part shows its state where it has one (a valve's grid conduction), its bias,
        its currents and what it dissipates, and the net each pin is on with that net's
        voltage; a net shows its voltage and every part with a pin on it. Read only: nothing
        here changes the sheet. */
    class OperatingPointInspector : public juce::Component
    {
       public:
        OperatingPointInspector();

        /** Shows a part (elementId), a net (an index into the result's nodes), or, with
            neither, nothing. All of it is read from the result, the part's symbol included
            (`PartOperatingPoint::type`): the drawing itself may be rewritten by a host
            restoring its state on another thread. */
        void show (std::shared_ptr<const Bench::OperatingPointResult> result,
                   int elementId, int node);

        bool isShowingSomething() const noexcept { return ! rows.empty(); }

        /** What it says with nothing picked, under its heading. */
        static constexpr const char* nothingPicked = "Click on a part, wire or row to show more information.";

        /** As tall as its rows: the heading, then each row. */
        int getPreferredHeight() const noexcept;

        /** One line of the card: a section's caption, or a name, the words beside it and a
            value. */
        struct Row
        {
            juce::String name, text, value;
            bool caption = false;
            bool warning = false;
        };

        const std::vector<Row>& getRows() const noexcept { return rows; }
        const juce::String& getTitle() const noexcept { return title; }
        const juce::String& getSubtitle() const noexcept { return subtitle; }

        void paint (juce::Graphics&) override;

        static constexpr int headerHeight = 60, pad = 14, rowHeight = 20, captionHeight = 24;

        /** Past this many, a net's parts end in "+N more". */
        static constexpr int maximumPartsListed = 12;

       private:
        std::vector<Row> rows;
        juce::String title, subtitle;
        bool hasSymbol = false;
        SchematicModel::ElementType symbol {};
    };
} // namespace Celine
