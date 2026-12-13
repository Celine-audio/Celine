#pragma once

#include <CelineUI/EmbeddedAssets.h>
#include <CelineUI/Theme.h>

#include <juce_gui_basics/juce_gui_basics.h>

#include <optional>

namespace Celine
{
    //==========================================================================
    /**
        A button that is an icon rather than a word, drawn as LEAN draws AURA's and PHONICS's
        toolbar icons: a square of `phTile` that lifts under the pointer, with the glyph in
        `phInk`. LEAN itself has no such class (its plugins paint each icon with a
        `PaintedButton`); Céline has nine of them, so they share this.

        The glyph is recoloured rather than drawn in whatever the artwork carries, and the
        colour is read at paint time, so a theme change reaches it. Tinting writes into the
        drawable, so it is redone only when the colour it wants has changed.
    */
    class IconButton : public juce::Button
    {
    public:
        /** `name` is what the tooltip and the accessibility layer say. */
        IconButton (const juce::String& name, std::unique_ptr<juce::Drawable> drawable)
            : juce::Button (name), icon (std::move (drawable))
        {
            setTooltip (name);
            setWantsKeyboardFocus (false);
            setMouseClickGrabsKeyboardFocus (false);
        }

        /** Loads the artwork by filename (see EmbeddedAssets for why never the identifier). */
        IconButton (const juce::String& name, const juce::String& assetFilename)
            : IconButton (name, Assets::drawable (assetFilename))
        {
        }

        /** Whether this button's mode is the one in force: filled in the accent (or the
            active role) rather than the tile grey. */
        void setActive (bool nowActive)
        {
            if (active == nowActive)
                return;

            active = nowActive;
            repaint();
        }

        bool isActive() const noexcept { return active; }

        /** What an active button is filled with. The accent unless told otherwise: bypass
            fills in `danger`, as AURA's does. */
        void setActiveRole (Theme::Role role)
        {
            activeRole = role;
            repaint();
        }

        /** What an idle, framed button is filled with. */
        void setFillRole (Theme::Role role)
        {
            fillRole = role;
            repaint();
        }

        /** Off for a button that sits inside something already drawn as its frame (the
            preset field's folder, undo and redo in their housing): only its hover is
            drawn. */
        void setDrawsFrame (bool shouldDraw)
        {
            drawsFrame = shouldDraw;
            repaint();
        }

        /** The glyph's ink, where `phInk` is wrong for what it stands on. */
        void setIconRole (Theme::Role role)
        {
            iconRole = role;
            repaint();
        }

        /** How much air to leave round the glyph, as a fraction of the button's width. */
        void setIconInset (float fractionOfWidth)
        {
            iconInset = fractionOfWidth;
            repaint();
        }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto bounds = getLocalBounds().toFloat();

            if (active || drawsFrame)
            {
                const auto base = active ? (activeRole ? Theme::colour (*activeRole) : Theme::accent())
                                         : Theme::colour (fillRole);

                g.setColour (Theme::underPointer (base, highlighted, down));
                g.fillRect (bounds);
            }
            else if (down || highlighted)
            {
                g.setColour (Theme::phInk().withAlpha (down ? 0.14f : 0.07f));
                g.fillRect (bounds);
            }

            if (icon == nullptr)
                return;

            const auto ink = ! isEnabled() ? Theme::phFaint()
                           : iconRole      ? Theme::colour (*iconRole)
                                           : Theme::phInk();

            if (! lastTint.has_value() || *lastTint != ink)
            {
                Assets::tint (*icon, ink);
                lastTint = ink;
            }

            const float inset = juce::jmin (bounds.getWidth(), bounds.getHeight()) * iconInset;
            icon->drawWithin (g, bounds.reduced (inset),
                              juce::RectanglePlacement::centred, 1.0f);
        }

    protected:
        /** AURA's 17 px glyph in a 33 px button. */
        float iconInset = 0.24f;

    private:
        std::unique_ptr<juce::Drawable> icon;
        std::optional<juce::Colour> lastTint;
        std::optional<Theme::Role> activeRole, iconRole;
        Theme::Role fillRole = Theme::Role::phTile;
        bool active = false;
        bool drawsFrame = true;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (IconButton)
    };
} // namespace Celine
