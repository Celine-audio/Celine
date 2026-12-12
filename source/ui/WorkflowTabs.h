#pragma once

#include "Lean.h"
#include <CelineUI/Theme.h>

#include <array>
#include <functional>

namespace Celine
{
    /** What the window is for: drawing the circuit, playing it, or testing it on the bench.
        Each is a page of its own under the same toolbar. */
    enum class Workflow
    {
        design,
        play,
        test
    };

    //==========================================================================
    /** DESIGN | PLAY | TEST, beside the masthead: three tabs in a well, the one in front on
        a tile with an accent rule under it and its word in white, the others in grey. */
    class WorkflowTabs : public juce::Component
    {
       public:
        WorkflowTabs()
        {
            setWantsKeyboardFocus(false);
            setTitle("Workflow");
        }

        /** Width the design gives it: three tabs of the toolbar's button height. */
        static constexpr int preferredWidth = 219;

        Workflow getWorkflow() const noexcept { return current; }

        void setWorkflow(Workflow w, juce::NotificationType notification)
        {
            if (w == current)
                return;

            current = w;
            repaint();

            if (notification != juce::dontSendNotification && onChange)
                onChange(current);
        }

        std::function<void(Workflow)> onChange;

        void paint(juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat();

            // The well: a step darker than the toolbar's tiles, with the rule round it.
            g.setColour(Theme::phWindow().brighter(0.05f));
            g.fillRect(bounds);
            g.setColour(Theme::phRule());
            g.drawRect(bounds, 1.0f);

            for (int i = 0; i < count; ++i)
            {
                const auto tab = tabBounds(i);
                const bool front = static_cast<int>(current) == i;
                const bool hovered = hoveredTab == i && ! front;

                if (front)
                {
                    g.setColour(Theme::phTile());
                    g.fillRect(tab);
                    g.setColour(Theme::accent());
                    g.fillRect(tab.withTop(tab.getBottom() - 2.0f));
                }
                else if (hovered)
                {
                    g.setColour(Theme::phTile().withAlpha(0.5f));
                    g.fillRect(tab);
                }

                Ui::text(g, names[static_cast<size_t>(i)], tab, Ui::spaced(Ui::bold(9.0f), 1.0f),
                         front ? Theme::phInk() : Theme::phDim(), juce::Justification::centred);
            }
        }

        void mouseMove(const juce::MouseEvent& e) override { setHovered(tabAt(e.position)); }
        void mouseExit(const juce::MouseEvent&) override { setHovered(-1); }

        void mouseDown(const juce::MouseEvent& e) override
        {
            if (const int tab = tabAt(e.position); tab >= 0)
                setWorkflow(static_cast<Workflow>(tab), juce::sendNotificationSync);
        }

       private:
        static constexpr int count = 3;
        static constexpr int inset = 3;
        inline static const std::array<juce::String, count> names { "DESIGN", "PLAY", "TEST" };

        juce::Rectangle<float> tabBounds(int i) const
        {
            const auto inner = getLocalBounds().toFloat().reduced((float) inset);
            const float width = (inner.getWidth() - (float) (inset * (count - 1))) / (float) count;
            return { inner.getX() + (float) i * (width + (float) inset), inner.getY(), width, inner.getHeight() };
        }

        int tabAt(juce::Point<float> p) const
        {
            for (int i = 0; i < count; ++i)
                if (tabBounds(i).contains(p))
                    return i;

            return -1;
        }

        void setHovered(int tab)
        {
            if (tab != hoveredTab)
            {
                hoveredTab = tab;
                repaint();
            }
        }

        Workflow current = Workflow::design;
        int hoveredTab = -1;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WorkflowTabs)
    };
} // namespace Celine
