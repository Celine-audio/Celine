#include "RangeBar.h"

#include "Lean.h"
#include <CelineUI/Theme.h>

namespace Celine
{
    //==========================================================================
    RangeBar::RangeBar (bool isVertical) : vertical (isVertical)
    {
        setWantsKeyboardFocus (false);
        setRepaintsOnMouseActivity (true);
    }

    void RangeBar::setRange (double lo, double hi, juce::NotificationType notification)
    {
        lo = juce::jlimit (0.0, 1.0 - minimumSpan, lo);
        hi = juce::jlimit (lo + minimumSpan, 1.0, hi);

        if (juce::exactlyEqual (lo, low) && juce::exactlyEqual (hi, high))
            return;

        low = lo;
        high = hi;
        repaint();

        if (notification != juce::dontSendNotification && onChange != nullptr)
            onChange (low, high);
    }

    float RangeBar::positionOf (double value) const noexcept
    {
        // The dots stay inside the bar: their centres run a radius in from either end.
        constexpr float inset = 6.0f;
        const float length = juce::jmax (0.0f, static_cast<float> (vertical ? getHeight() : getWidth()) - 2.0f * inset);
        return inset + length * static_cast<float> (value);
    }

    juce::Point<float> RangeBar::pointFor (double value) const noexcept
    {
        const float along = positionOf (value);
        return vertical ? juce::Point<float> (static_cast<float> (getWidth()) * 0.5f, static_cast<float> (getHeight()) - along)
                        : juce::Point<float> (along, static_cast<float> (getHeight()) * 0.5f);
    }

    double RangeBar::valueAt (juce::Point<float> p) const noexcept
    {
        constexpr float inset = 6.0f;
        const float length = juce::jmax (1.0f, static_cast<float> (vertical ? getHeight() : getWidth()) - 2.0f * inset);
        const float along = vertical ? static_cast<float> (getHeight()) - p.y : p.x;
        return juce::jlimit (0.0, 1.0, static_cast<double> ((along - inset) / length));
    }

    void RangeBar::paint (juce::Graphics& g)
    {
        const auto a = pointFor (0.0), b = pointFor (1.0);
        const auto lo = pointFor (low), hi = pointFor (high);

        // The track, the part shown along it in the accent, and a dot at each end of that.
        g.setColour (Theme::phRule());
        g.drawLine ({ a, b }, 2.0f);

        g.setColour (Theme::accent().withAlpha (isMouseOverOrDragging() ? 0.75f : 0.5f));
        g.drawLine ({ lo, hi }, 3.0f);

        for (const auto& [at, which] : { std::pair { lo, Grab::low }, std::pair { hi, Grab::high } })
        {
            const float radius = grab == which || grab == Grab::both ? 5.5f : 4.5f;
            const auto dot = juce::Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (at);
            g.setColour (Theme::accent());
            g.fillEllipse (dot);
            g.setColour (Theme::phInk());
            g.drawEllipse (dot, 1.0f);
        }
    }

    void RangeBar::mouseDown (const juce::MouseEvent& e)
    {
        // The nearer dot, if near enough; else between them, the pair.
        const auto p = e.position;
        const float toLow = p.getDistanceFrom (pointFor (low)), toHigh = p.getDistanceFrom (pointFor (high));
        const double at = valueAt (p);

        if (juce::jmin (toLow, toHigh) <= 9.0f)
            grab = toLow < toHigh || (juce::exactlyEqual (toLow, toHigh) && at < low) ? Grab::low : Grab::high;
        else if (at > low && at < high)
            grab = Grab::both;
        else
            grab = at <= low ? Grab::low : Grab::high;

        grabbedAt = at;
        lowAtGrab = low;
        highAtGrab = high;

        if (grab == Grab::low || grab == Grab::high)
            mouseDrag (e);

        repaint();
    }

    void RangeBar::mouseDrag (const juce::MouseEvent& e)
    {
        const double at = valueAt (e.position);

        if (grab == Grab::low)
            setRange (juce::jmin (at, high - minimumSpan), high);
        else if (grab == Grab::high)
            setRange (low, juce::jmax (at, low + minimumSpan));
        else if (grab == Grab::both)
        {
            const double span = highAtGrab - lowAtGrab;
            const double lo = juce::jlimit (0.0, 1.0 - span, lowAtGrab + (at - grabbedAt));
            setRange (lo, lo + span);
        }
    }

    void RangeBar::mouseUp (const juce::MouseEvent&)
    {
        grab = Grab::none;
        repaint();
    }

    void RangeBar::mouseDoubleClick (const juce::MouseEvent&)
    {
        setRange (0.0, 1.0);
    }

} // namespace Celine
