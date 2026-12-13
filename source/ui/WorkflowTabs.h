#pragma once

#include "TabBar.h"

#include <functional>

namespace Celine
{
    /** What the window is for: drawing the circuit, playing it, or testing it on the bench.
        Each is a page of its own under the same toolbar. */
    enum class Workflow
    {
        design = 0,
        play = 1,
        test = 2
    };

    //==========================================================================
    /** DESIGN | PLAY | TEST switcher built directly on `Celine::TabBar` in Masthead style. */
    class WorkflowTabs : public TabBar
    {
       public:
        WorkflowTabs()
        {
            setStyle (Style::Masthead);
            setItems ({
                { "DESIGN", "Schematic editor" },
                { "PLAY",   "Amp head & cabinet player" },
                { "TEST",   "Sweep, Hammerstein & DC operating point bench" }
            });
            setSelected (0, juce::dontSendNotification);
            setTitle ("Workflow");

            onSelect = [this] (int index)
            {
                if (onChange)
                    onChange (static_cast<Workflow> (juce::jlimit (0, 2, index)));
            };
        }

        static constexpr int preferredWidth = 222;

        Workflow getWorkflow() const noexcept
        {
            return static_cast<Workflow> (juce::jlimit (0, 2, getSelected()));
        }

        void setWorkflow (Workflow w, juce::NotificationType notification)
        {
            setSelected (static_cast<int> (w), notification);
        }

        std::function<void (Workflow)> onChange;

       private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WorkflowTabs)
    };
} // namespace Celine
