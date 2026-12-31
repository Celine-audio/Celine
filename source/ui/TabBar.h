#pragma once

#include "Lean.h"
#include <CelineUI/Theme.h>

#include <functional>
#include <vector>

namespace Celine
{
    //==========================================================================
    /** Minimal, purely typographic LEAN tab navigator matching the Swiss-instrument
        aesthetic of PHONICS (`ROOM | CABINET`) and GALLERY (`SPECTRUM | WAVEFORM`).
        No decorative icons: spaced uppercase Inter, crisp hairline rules, and a single
        2px accent bar under the active tab. */
    class TabBar : public juce::Component,
                   public juce::SettableTooltipClient
    {
    public:
        enum class Style
        {
            /** Compact masthead switcher: equal clean typographic tabs separated by subtle
                vertical hairlines, active tab highlighted with a crisp 2px bottom accent bar. */
            Masthead,

            /** Full-width sub-navigation strip: auto-sized per label with generous breathing room,
                flush on a 1px bottom hairline rule. */
            SubNav
        };

        struct Item
        {
            juce::String label;
            juce::String tooltip;

            /** Shown instead of the label when the bar is too narrow for every label at full
                size ("OP. POINT" for "OPERATING POINT"). Empty: the label is kept. */
            juce::String shortLabel = {};
        };

        TabBar()
        {
            setWantsKeyboardFocus (false);
            setMouseClickGrabsKeyboardFocus (false);
        }

        void setStyle (Style newStyle)
        {
            if (style != newStyle)
            {
                style = newStyle;
                fitToWidth();
                repaint();
            }
        }

        void setItems (std::vector<Item> newItems)
        {
            items = std::move (newItems);
            if (items.empty())
                selected = -1;
            else
                selected = juce::jlimit (0, static_cast<int> (items.size()) - 1, selected < 0 ? 0 : selected);
            hovered = -1;
            fitToWidth();
            repaint();
        }

        void resized() override { fitToWidth(); }

        void setSelected (int index, juce::NotificationType notification = juce::dontSendNotification)
        {
            if (items.empty())
                return;

            const int clamped = juce::jlimit (0, static_cast<int> (items.size()) - 1, index);
            if (clamped == selected)
                return;

            selected = clamped;
            repaint();

            if (notification != juce::dontSendNotification && onSelect)
                onSelect (selected);
        }

        int getSelected() const noexcept { return selected; }
        const std::vector<Item>& getItems() const noexcept { return items; }

        int getPreferredWidth() const
        {
            if (items.empty())
                return 0;

            float total = 0.0f;
            for (size_t i = 0; i < items.size(); ++i)
                total += naturalWidth (i);

            return juce::roundToInt (std::ceil (total));
        }

        std::function<void (int)> onSelect;

        /** The width the tabs take as fitted to the bar (see fitToWidth). */
        float getFittedWidth() const
        {
            float total = 0.0f;
            for (size_t i = 0; i < items.size(); ++i)
                total += tabWidth (i);
            return total;
        }

        bool isUsingShortLabels() const noexcept { return useShortLabels; }

        void paint (juce::Graphics& g) override
        {
            for (size_t i = 0; i < items.size(); ++i)
            {
                const int idx = static_cast<int> (i);
                const auto tab = tabBounds (i);
                const bool active = idx == selected;
                const bool isHovered = idx == hovered && ! active;
                const auto& item = items[i];

                if (active)
                {
                    if (style == Style::SubNav)
                    {
                        g.setColour (Theme::phTile().withAlpha (0.55f));
                        g.fillRect (tab.withTrimmedBottom (2.0f));
                    }
                    g.setColour (Theme::accent());
                    const float barInset = style == Style::Masthead ? 8.0f : 0.0f;
                    g.fillRect (tab.getX() + barInset, tab.getBottom() - 2.0f,
                                std::max (12.0f, tab.getWidth() - 2.0f * barInset), 2.0f);
                }
                else if (isHovered)
                {
                    g.setColour (Theme::phTile().withAlpha (0.45f));
                    g.fillRect (tab.withTrimmedBottom (1.0f));
                }

                const auto ink = active ? Theme::phInk()
                                        : (isHovered ? Theme::phInk().withAlpha (0.88f) : Theme::phDim());
                const auto font = Ui::spaced (active ? Ui::bold (8.4f * fontScale) : Ui::medium (8.4f * fontScale), 1.4f * fontScale);

                Ui::text (g, labelOf (item), tab.withTrimmedBottom (1.0f), font, ink,
                          juce::Justification::centred);
            }
        }

        void mouseMove (const juce::MouseEvent& e) override { setHovered (indexAt (e.position)); }
        void mouseExit (const juce::MouseEvent&) override { setHovered (-1); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
                return;

            if (const int idx = indexAt (e.position); idx >= 0)
                setSelected (idx, juce::sendNotificationSync);
        }

        void visibilityChanged() override
        {
            if (! isVisible())
                setHovered (-1);
        }

        juce::String getTooltip() override
        {
            if (hovered >= 0 && hovered < static_cast<int> (items.size()))
            {
                const auto& tip = items[static_cast<size_t> (hovered)].tooltip;
                if (tip.isNotEmpty())
                    return tip;
            }

            return SettableTooltipClient::getTooltip();
        }

    private:
        /** The room around a label, either side together. */
        float padding() const noexcept { return style == Style::Masthead ? 26.0f : 30.0f; }

        const juce::String& labelOf (const Item& item) const noexcept
        {
            return useShortLabels && item.shortLabel.isNotEmpty() ? item.shortLabel : item.label;
        }

        float textWidth (size_t i, bool shortened, float scale) const
        {
            const auto& item = items[i];
            const auto& text = shortened && item.shortLabel.isNotEmpty() ? item.shortLabel : item.label;
            return juce::GlyphArrangement::getStringWidth (Ui::spaced (Ui::bold (8.4f * scale), 1.4f * scale), text);
        }

        float naturalWidth (size_t i) const { return std::ceil (textWidth (i, false, 1.0f) + padding()); }

        /** What the width gives every tab, with nothing cut: the padding shrinks first, to
            a minimum, then the short labels stand in, then the type gets smaller, to three
            quarters of its size at least. */
        void fitToWidth()
        {
            useShortLabels = false;
            fontScale = 1.0f;
            padScale = 1.0f;

            const float width = static_cast<float> (getWidth());
            const float count = static_cast<float> (items.size());
            if (items.empty() || width <= 0.0f)
                return;

            constexpr float tightest = 12.0f;

            const auto textTotal = [this] (bool shortened, float scale)
            {
                float total = 0.0f;
                for (size_t i = 0; i < items.size(); ++i)
                    total += std::ceil (textWidth (i, shortened, scale));
                return total;
            };

            const auto fits = [&] (bool shortened, float scale)
            {
                const float text = textTotal (shortened, scale);
                if (text + count * padding() <= width)
                {
                    padScale = 1.0f;
                    return true;
                }
                if (text + count * tightest > width)
                    return false;
                padScale = (width - text) / (count * padding());
                return true;
            };

            if (fits (false, 1.0f))
                return;

            useShortLabels = true;
            if (fits (true, 1.0f))
                return;

            padScale = tightest / padding();
            for (fontScale = 0.97f; fontScale > 0.75f; fontScale -= 0.03f)
                if (fits (true, fontScale))
                    return;

            fontScale = 0.75f;
        }

        float tabWidth (size_t i) const
        {
            return std::ceil (textWidth (i, useShortLabels, fontScale) + padding() * padScale);
        }

        juce::Rectangle<float> tabBounds (size_t i) const
        {
            const auto b = getLocalBounds().toFloat();
            if (items.empty())
                return {};

            float x = b.getX();
            for (size_t k = 0; k < i; ++k)
                x += tabWidth (k);

            return { x, b.getY(), tabWidth (i), b.getHeight() };
        }

        int indexAt (juce::Point<float> p) const
        {
            for (size_t i = 0; i < items.size(); ++i)
                if (tabBounds (i).contains (p))
                    return static_cast<int> (i);

            return -1;
        }

        void setHovered (int idx)
        {
            if (idx != hovered)
            {
                hovered = idx;
                repaint();
            }
        }

        Style style = Style::Masthead;
        std::vector<Item> items;
        int selected = -1;
        int hovered = -1;

        /** How fitToWidth() made the labels fit. */
        bool useShortLabels = false;
        float fontScale = 1.0f, padScale = 1.0f;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TabBar)
    };
} // namespace Celine
