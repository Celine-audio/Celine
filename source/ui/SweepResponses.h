#pragma once

#include "../dsp/Bench.h"
#include "Lean.h"

#include <functional>
#include <memory>
#include <vector>

namespace Celine
{
    //==========================================================================
    /** SWEEP's responses, a section of the rail under SWEEP SETTINGS. Its top row is the
        latest run, in the accent its curves are drawn in; under it, each response saved is a
        row in a hue of its own. Every row is a switch for its curves (its colour: a click
        shows or hides them), a name, how it was measured, its level and phase at the cursor, and a
        cross: on a saved row it removes it, on the latest run it clears it, as CLEAR does.
        SAVE saves the latest run, so a change to the sheet or the knobs can be measured
        against what it was. The saved list is the processor's (`savedResponses`), so it
        outlives the window and a change of sheet, which is how two sheets are compared; it is
        in neither the document nor the session. */
    class ResponsesPanel : public juce::Component
    {
       public:
        /** As many as there are hues to tell them apart by. */
        static constexpr size_t maximum = 8;

        explicit ResponsesPanel (std::vector<Bench::SavedResponse>& responses);
        ~ResponsesPanel() override;

        /** The latest run, which SAVE would save and CLEAR take away, or nothing (none yet,
            one that failed, or one cleared). A new run is shown, whatever the last was. */
        void setLive (std::shared_ptr<const Bench::Result>);
        bool hasLive() const noexcept { return live != nullptr; }

        /** Whether the latest run's curves are drawn, as its row's colour switches them. */
        void setLiveShown (bool);
        bool isLiveShown() const noexcept { return liveShown; }

        /** Saves the latest run. False when there is nothing to save, it is saved already, or
            the list is full. */
        bool save();

        /** Takes a saved response off the list, or off the plots and back, as its row's cross
            and colour do. */
        void remove (size_t index);
        void setShown (size_t index, bool shown);

        /** Takes off the response holding `run`, wherever it is in the list now; nothing if
            none does. What the rows' crosses use, so a click queued twice removes one. */
        void removeRun (const std::shared_ptr<const Bench::Result>& run);

        /** Each row reads its level and phase here, or at 1 kHz when the cursor is off the plots. */
        void setCursor (double hz);

        /** What is drawn changed: a response saved, removed, renamed, hidden or shown, or the
            latest run hidden or shown. */
        std::function<void()> onChanged;

        /** CLEAR, or the latest run's cross: the page takes that run off the plots. */
        std::function<void()> onClear;

        /** The name a saved response starts with (the preset's plus its knob positions), and a
            short line saying how it was measured (its level, in the bench's unit). */
        std::function<juce::String (const Bench::Result&)> suggestName;
        std::function<juce::String (const Bench::Result&)> describe;

        /** The rows, rebuilt from the list. */
        void refresh();

        void paint (juce::Graphics&) override;
        void resized() override;

       private:
        class Row;
        void refreshButtons();
        void clearLive();

        std::vector<Bench::SavedResponse>& responses;
        std::shared_ptr<const Bench::Result> live;
        bool liveShown = true;
        double cursorHz = 0.0;

        juce::TextButton saveButton { "SAVE" }, clearButton { "CLEAR" };
        juce::Viewport viewport;
        juce::Component list;
        std::vector<std::unique_ptr<Row>> rows;
        juce::Rectangle<int> header, emptyArea;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ResponsesPanel)
    };
} // namespace Celine
