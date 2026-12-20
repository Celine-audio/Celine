#pragma once

#include <juce_data_structures/juce_data_structures.h>

#include <deque>

namespace SchematicModel
{
    //==========================================================================
    /** Undo and redo for the drawing, as whole-sheet snapshots (toValueTree()).

        Snapshots include knob and switch positions, but undo does not restore them: the
        editor takes those back from the parameters. */
    class SchematicHistory
    {
       public:
        /** Forgets the history and starts from `state`. For a preset load or session restore. */
        void reset(juce::ValueTree state)
        {
            undoStack.clear();
            redoStack.clear();
            current = std::move(state);
        }

        /** Records `now`, the state after an edit. The state before it is the one last
            recorded. */
        void record(juce::ValueTree now)
        {
            if (! now.isValid())
                return;

            if (current.isValid())
            {
                if (current.isEquivalentTo(now))
                    return;

                undoStack.push_back(current);
            }

            current = std::move(now);

            // A new edit drops anything that was undone.
            redoStack.clear();

            while (undoStack.size() > maxDepth)
                undoStack.pop_front();
        }

        /** Replaces the newest state without adding a step, so a drag is one undo step.
            If the amended state returns to the previous step (e.g. a drag that ended where
            it started), collapses the no-op undo step. */
        void amend(juce::ValueTree now)
        {
            if (! now.isValid())
                return;

            redoStack.clear();

            if (! undoStack.empty() && undoStack.back().isEquivalentTo(now))
            {
                current = std::move(now);
                undoStack.pop_back();
                return;
            }

            current = std::move(now);
        }

        bool canUndo() const noexcept { return ! undoStack.empty(); }
        bool canRedo() const noexcept { return ! redoStack.empty(); }

        /** The state to restore, or an invalid tree when there is nothing to undo. */
        juce::ValueTree undo()
        {
            if (! canUndo())
                return {};

            redoStack.push_back(current);
            current = undoStack.back();
            undoStack.pop_back();

            return current;
        }

        juce::ValueTree redo()
        {
            if (! canRedo())
                return {};

            undoStack.push_back(current);
            current = redoStack.back();
            redoStack.pop_back();

            return current;
        }

        static constexpr size_t maxDepth = 64;

       private:
        std::deque<juce::ValueTree> undoStack, redoStack;
        juce::ValueTree current;
    };
} // namespace SchematicModel
