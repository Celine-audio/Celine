#pragma once

#include "Icons.h"
#include <CelineUI/Theme.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace Celine
{
    /** A bare minus or plus on the light panels, for stepping something down or up: the
        zoom card's two ends, the trace window's time span. Nothing behind it until the
        pointer is on it, then a square of the control grey, so a row of them stays quiet. One class,
        so every stepper in the window looks and answers the same. */
    class GlyphButton : public juce::Button
    {
    public:
        GlyphButton (const juce::String& name, bool isPlus, float glyphSize = 11.0f)
            : juce::Button (name), plus (isPlus), size (glyphSize)
        {
            setTooltip (name);
            setWantsKeyboardFocus (false);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto bounds = getLocalBounds().toFloat();
            const bool live = isEnabled();

            if (live && (highlighted || down))
            {
                g.setColour (Theme::underPointer (Theme::pill(), highlighted, down));
                g.fillRect (bounds);
            }

            // At the end of its range a stepper's glyph fades: there is nowhere to go.
            Icons::draw (g, plus ? "plus-solid-full.svg" : "minus-solid-full.svg", bounds, size,
                         Theme::textOnPanel(), ! live ? 0.25f : highlighted || down ? 0.95f : 0.7f);
        }

    private:
        const bool plus;
        const float size;
    };
} // namespace Celine
