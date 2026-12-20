#pragma once

#include <CelineUI/EmbeddedAssets.h>
#include <CelineUI/Fonts.h>
#include "IconButton.h"
#include <CelineUI/Lean/Controls.h>
#include <CelineUI/Theme.h>

#include <juce_gui_basics/juce_gui_basics.h>

namespace Celine
{
    //==========================================================================
    /** The toolbar's preset field, a LEAN field on one line: PRESET or FACTORY in the accent,
        in the mono a LEAN prefix is set in, then the loaded preset's name. A dot shows when the
        sheet differs from the loaded file. */
    class PresetButton : public juce::Button
    {
       public:
        PresetButton() : juce::Button ("Presets")
        {
            // Never take focus, or the canvas loses its keyboard shortcuts.
            setWantsKeyboardFocus (false);
        }

        /** The loaded preset, or {} for none. `factory` picks the caption. */
        void setPresetName (const juce::String& name, bool factory = false)
        {
            if (presetName == name && isFactory == factory)
                return;

            presetName = name;
            isFactory = factory;
            repaint();
        }

        bool isFactoryPreset() const noexcept { return isFactory; }

        /** Space kept free at the right end for the folder icon drawn over the field. */
        void setTrailingSpace (int pixels)
        {
            if (trailingSpace == pixels)
                return;

            trailingSpace = pixels;
            repaint();
        }

        /** Whether the sheet has been edited since the preset was loaded. */
        void setModified (bool nowModified)
        {
            if (modified == nowModified)
                return;

            modified = nowModified;
            repaint();
        }

        const juce::String& getPresetName() const noexcept { return presetName; }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto bounds = getLocalBounds().toFloat();
            const bool loaded = presetName.isNotEmpty();

            Lean::drawField (g, bounds, highlighted || down, false);

            auto content = bounds.reduced (10.0f, 0.0f);
            content.removeFromRight ((float) trailingSpace);

            if (loaded && modified)
            {
                auto dot = content.removeFromRight (12.0f);
                g.setColour (Theme::pending());
                g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (dot.getCentre()));
            }

            const juce::String prefix = isFactory && loaded ? "FACTORY" : "PRESET";
            const auto prefixFont = Lean::mono (8.0f);
            const auto prefixWidth = juce::GlyphArrangement::getStringWidth (prefixFont, prefix) + 10.0f;

            Lean::text (g, prefix, content.removeFromLeft (prefixWidth), prefixFont,
                        Theme::accent());

            // Cut with an ellipsis rather than squeezed.
            g.setFont (Lean::medium (10.0f));
            g.setColour (loaded ? Theme::phInk() : Theme::phLabel());
            g.drawText (loaded ? Lean::upper (presetName) : juce::String ("NONE"), content,
                        juce::Justification::centredLeft, true);
        }

       private:
        juce::String presetName;
        bool isFactory = false;
        bool modified = false;
        int trailingSpace = 0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PresetButton)
    };

    //==========================================================================

    //==========================================================================
    /** The bypass button: drawn like the other buttons while running, red when bypassed.
        getToggleState() is true when bypassed. */
    class PowerButton : public Celine::IconButton
    {
       public:
        PowerButton (const juce::String& name, std::unique_ptr<juce::Drawable> drawable)
            : Celine::IconButton (name, std::move (drawable))
        {
            // Lets the parameter attachment see clicks.
            setClickingTogglesState (true);
        }

        /** Bypassed is drawn by the base class as an active button in another colour. */
        void buttonStateChanged() override
        {
            setActive (getToggleState());
            Celine::IconButton::buttonStateChanged();
        }

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PowerButton)
    };

    //==========================================================================
    /** The toolbar's REBUILD button: stays monochrome (`phControl` + `phRule`) while the
        circuit is in sync, switches to amber `pending` whenever the schematic needs
        rebuilding, and to the danger red (bypass's) while the last build failed, which says
        more than pending: what is heard is not the drawing, and Rebuild alone will not make
        it so. Inherits `TextButton` with text `"Rebuild"`. */
    class RebuildButton : public juce::TextButton
    {
       public:
        RebuildButton() : juce::TextButton ("Rebuild")
        {
            setWantsKeyboardFocus (false);
            setMouseClickGrabsKeyboardFocus (false);
        }

        void setPending (bool shouldBePending)
        {
            if (pending == shouldBePending)
                return;

            pending = shouldBePending;
            repaint();
        }

        bool isPending() const noexcept { return pending; }

        void setFailed (bool lastBuildFailed)
        {
            if (failed == lastBuildFailed)
                return;

            failed = lastBuildFailed;
            repaint();
        }

        bool isFailed() const noexcept { return failed; }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto bounds = getLocalBounds().toFloat();
            const bool lit = failed || pending;
            const auto fill = failed ? Theme::danger() : Theme::pending();
            const auto base = lit ? fill : Theme::phTile();
            g.setColour (Theme::underPointer (base, highlighted, down));
            g.fillRect (bounds);

            if (lit)
            {
                g.setColour (fill.brighter (0.2f));
                g.drawRect (bounds, 1.0f);
            }
            else if (highlighted || down)
            {
                g.setColour (Theme::phRule());
                g.drawRect (bounds, 1.0f);
            }

            const auto ink = lit ? juce::Colours::white : Theme::phInk();
            const auto font = Lean::spaced (Lean::bold (8.2f), 1.4f);
            Lean::text (g, "REBUILD", bounds, font, ink, juce::Justification::centred);
        }

       private:
        bool pending = false;
        bool failed = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RebuildButton)
    };

    //==========================================================================
    /** Toolbar toggle beside REBUILD to disable the real-time audio engine entirely
        (design-only mode: zero audio CPU, silent output, zero latency).
        getToggleState() is true when the audio engine is enabled. */
    class AudioEngineButton : public juce::Button
    {
       public:
        AudioEngineButton() : juce::Button ("Audio Engine")
        {
            setClickingTogglesState (true);
            setWantsKeyboardFocus (false);
            setMouseClickGrabsKeyboardFocus (false);
        }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto bounds = getLocalBounds().toFloat();
            const bool enabled = getToggleState();
            const auto base = enabled ? Theme::phTile() : Theme::danger().withAlpha (0.14f);

            g.setColour (Theme::underPointer (base, highlighted, down));
            g.fillRect (bounds);

            if (! enabled)
            {
                g.setColour (Theme::danger().withAlpha (0.75f));
                g.drawRect (bounds, 1.0f);
            }
            else if (highlighted || down)
            {
                g.setColour (Theme::phRule());
                g.drawRect (bounds, 1.0f);
            }

            constexpr float dotSize = 5.0f;
            constexpr float gap = 6.0f;
            const auto font = Lean::spaced (Lean::bold (8.0f), 1.2f);
            const auto label = juce::String ("AUDIO");
            const float labelW = juce::GlyphArrangement::getStringWidth (font, label);
            const float totalW = dotSize + gap + labelW;
            const float startX = bounds.getCentreX() - totalW * 0.5f;
            const float midY = bounds.getCentreY();

            const juce::Rectangle<float> dot { startX, midY - dotSize * 0.5f, dotSize, dotSize };
            g.setColour (enabled ? Theme::accent() : Theme::danger());
            g.fillEllipse (dot);

            juce::GlyphArrangement glyphs;
            glyphs.addLineOfText (font, label, startX + dotSize + gap, midY + Lean::capHeight (font) * 0.5f);
            g.setColour (enabled ? Theme::phInk() : Theme::danger());
            glyphs.draw (g);
        }

       private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngineButton)
    };
} // namespace Celine
