#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace Celine
{
    //==========================================================================
    /** A bar with two dots, one for each end of what a plot shows: drag a dot to move that
        end, drag between them to slide the pair, double-click for the whole range again.
        Horizontal under the plots for frequency, vertical beside each for its scale (the
        bottom dot the low end). Values are fractions, 0 to 1. */
    class RangeBar : public juce::Component,
                     public juce::SettableTooltipClient
    {
       public:
        explicit RangeBar (bool isVertical);

        void setRange (double lo, double hi, juce::NotificationType = juce::sendNotificationSync);
        double getLow() const noexcept { return low; }
        double getHigh() const noexcept { return high; }

        std::function<void (double lo, double hi)> onChange;

        /** The closest the two ends may come. */
        static constexpr double minimumSpan = 0.02;

        /** Where a dot is drawn along the bar, in pixels from its start (left, or bottom). */
        float positionOf (double value) const noexcept;

        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseDoubleClick (const juce::MouseEvent&) override;

       private:
        double valueAt (juce::Point<float>) const noexcept;
        juce::Point<float> pointFor (double value) const noexcept;

        enum class Grab { none, low, high, both };

        bool vertical;
        double low = 0.0, high = 1.0;
        Grab grab = Grab::none;
        double grabbedAt = 0.0, lowAtGrab = 0.0, highAtGrab = 1.0;
    };

} // namespace Celine
