#pragma once

#include "TabBar.h"

#include <array>
#include <functional>

namespace Celine
{
    /** What the window is for: drawing the circuit, measuring it on the bench, or playing
        it. Each is a page of its own under the same toolbar.

        The values are what the processor keeps (`PluginProcessor::workflow`), and they are
        not the tabs' order: BENCH was TEST, third, before it moved between DESIGN and PLAY,
        and its number stayed 2. The number is never saved, in the state or in a sheet; it
        only outlives the editor, so this is caution rather than a file format. */
    enum class Workflow
    {
        design = 0,
        play = 1,
        bench = 2,
        render = 3
    };

    //==========================================================================
    /** DESIGN | BENCH | RENDER | PLAY switcher built directly on `Celine::TabBar` in Masthead
        style. DESIGN, BENCH and RENDER sit side by side because both BENCH and RENDER work
        beside the drawing in its pane; PLAY is a standalone amp-head page. */
    class WorkflowTabs : public TabBar
    {
       public:
        /** The pages in the order their tabs read. */
        static constexpr std::array<Workflow, 4> order {
            Workflow::design, Workflow::bench, Workflow::render, Workflow::play
        };

        static int indexOf (Workflow w) noexcept
        {
            for (size_t i = 0; i < order.size(); ++i)
                if (order[i] == w)
                    return static_cast<int> (i);

            return 0;
        }

        static Workflow workflowAt (int index) noexcept
        {
            return order[static_cast<size_t> (juce::jlimit (0, static_cast<int> (order.size()) - 1, index))];
        }

        /** The page a processor's stored number names, DESIGN for anything else. */
        static Workflow fromStored (int stored) noexcept
        {
            for (auto w : order)
                if (static_cast<int> (w) == stored)
                    return w;

            return Workflow::design;
        }

        WorkflowTabs()
        {
            setStyle (Style::Masthead);
            setItems ({
                { "DESIGN", "Schematic editor" },
                { "BENCH",  "Schematic analysis" },
                { "RENDER", "Offline audio file renderer" },
                { "PLAY",   "Schematic player" }
            });
            setSelected (0, juce::dontSendNotification);
            setTitle ("Workflow");

            onSelect = [this] (int index)
            {
                if (onChange)
                    onChange (workflowAt (index));
            };
        }

        static constexpr int preferredWidth = 222;

        Workflow getWorkflow() const noexcept
        {
            return workflowAt (getSelected());
        }

        void setWorkflow (Workflow w, juce::NotificationType notification)
        {
            setSelected (indexOf (w), notification);
        }

        std::function<void (Workflow)> onChange;

       private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WorkflowTabs)
    };
} // namespace Celine
