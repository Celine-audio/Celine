#pragma once

#include <CelineUI/Theme.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace Celine
{
    /** The edge between two panes, dragged sideways to give one more room and the other
        less: BENCH's sheet and its measurements. A grip down its middle, lit in the accent
        under the pointer and while dragged; a double-click puts it back where it started.
        It reports where the pointer is, in its parent's coordinates, and leaves the limits
        to whoever lays the panes out. */
    class PaneDivider : public juce::Component,
                        public juce::SettableTooltipClient
    {
       public:
        PaneDivider()
        {
            setWantsKeyboardFocus (false);
            setRepaintsOnMouseActivity (true);
            setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
            setTooltip ("Drag to see more or less of the circuit; double-click to reset");
        }

        /** Where the edge should go, as an x in the parent, while it is dragged. */
        std::function<void (int x)> onDrag;
        std::function<void()> onReset;

        bool isDragging() const noexcept { return dragging; }

        void paint (juce::Graphics& g) override
        {
            const bool lit = dragging || isMouseOver();
            const auto line = getLocalBounds().toFloat().withSizeKeepingCentre (lit ? 2.0f : 1.0f, static_cast<float> (getHeight()));
            g.setColour (lit ? Theme::accent() : Theme::phRule());
            g.fillRect (line);

            // A grip in the middle, so it reads as something to take hold of.
            const auto grip = getLocalBounds().toFloat().withSizeKeepingCentre (4.0f, 28.0f);
            g.setColour (lit ? Theme::accent() : Theme::phDim());
            g.fillRoundedRectangle (grip, 2.0f);
        }

        void mouseDown (const juce::MouseEvent&) override
        {
            dragging = true;
            repaint();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (onDrag != nullptr && getParentComponent() != nullptr)
                onDrag (e.getEventRelativeTo (getParentComponent()).getPosition().x);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            dragging = false;
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent&) override
        {
            if (onReset != nullptr)
                onReset();
        }

       private:
        bool dragging = false;
    };
} // namespace Celine
