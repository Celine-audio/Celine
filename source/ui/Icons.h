#pragma once

#include <CelineUI/EmbeddedAssets.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <map>

namespace Celine::Icons
{
    /** The icons are files, never paths drawn in code (assets/icons, the toolbar's 24 by 24
        convention): redrawing one is replacing a file, and every place that shows it changes
        together.

        Each is read and tinted once per file and colour, since tinting writes into the
        drawable (see Assets::tint), so each colour is its own copy and a theme's new colour a
        new one. The copies live in a shared resource rather than a static, which would outlive
        JUCE and trip its leak detector; whatever draws icons often keeps a Keeper so they are
        not read again on every paint (the editor holds one for the window). */
    struct Cache
    {
        std::map<std::pair<juce::String, juce::uint32>, std::unique_ptr<juce::Drawable>> tinted;
    };

    using Keeper = juce::SharedResourcePointer<Cache>;

    /** `file`, read and tinted `colour` once, or null if it is missing. Lives as long as
        `cache`: the caller holds it until it has drawn, since with no window open nobody else
        may, and the copy would go with it. */
    inline juce::Drawable* tinted(Keeper& cache, const juce::String& file, juce::Colour colour)
    {
        auto& icon = cache->tinted[{ file, colour.getARGB() }];

        if (icon == nullptr)
        {
            icon = Assets::drawable(file);

            if (icon != nullptr)
                Assets::tint(*icon, colour);
        }

        return icon.get();
    }

    /** `file`'s whole viewBox laid onto `area`, not just what it draws: for drawings whose
        place in their box matters, such as one of two layers in two colours (a mouse in grey,
        the button it is clicked with in the accent), which must share one box to line up. */
    inline void drawBox(juce::Graphics& g, const juce::String& file, juce::Rectangle<float> area, juce::Colour colour,
                        float opacity = 1.0f)
    {
        Keeper cache;

        // Tinted solid and faded as a whole: a translucent tint fades each stroke on its own,
        // and where two cross (an arrow's head and its shaft) the overlap shows twice as dark.
        if (auto* icon = tinted(cache, file, colour.withAlpha(1.0f)))
        {
            opacity *= colour.getFloatAlpha();
            const auto* composite = dynamic_cast<juce::DrawableComposite*>(icon);
            const auto box = composite != nullptr ? composite->getContentArea() : icon->getDrawableBounds();
            icon->draw(g, opacity, juce::RectanglePlacement(juce::RectanglePlacement::stretchToFit).getTransformToFit(box, area));
        }
    }

    /** `file` from assets/icons in `colour`, `size` pixels across in the exact middle of
        `area`, turned clockwise by `quarterTurns` (a chevron is one drawing for four
        directions). Draws nothing if the file is missing. */
    inline void draw(juce::Graphics& g, const juce::String& file, juce::Rectangle<float> area, float size,
                     juce::Colour colour, float opacity = 1.0f, int quarterTurns = 0)
    {
        Keeper cache;
        auto* icon = tinted(cache, file, colour.withAlpha(1.0f)); // faded as a whole, as drawBox's

        if (icon == nullptr)
            return;

        opacity *= colour.getFloatAlpha();

        // Centred exactly: snapping the box to whole pixels moved an odd-sized icon half a
        // pixel off its button's middle, which shows on a cross.
        const auto box = juce::Rectangle<float>(size, size).withCentre(area.getCentre());
        const auto fit = juce::RectanglePlacement(juce::RectanglePlacement::centred)
                             .getTransformToFit(icon->getDrawableBounds(), box);

        icon->draw(g, opacity, fit.followedBy(juce::AffineTransform::rotation(juce::MathConstants<float>::halfPi * static_cast<float>(quarterTurns),
                                                                              box.getCentreX(), box.getCentreY())));
    }
} // namespace Celine::Icons
