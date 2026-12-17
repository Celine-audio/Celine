#include "OperatingPointInspector.h"

#include "PluginLookAndFeel.h"
#include "SchematicSymbols.h"
#include <CelineUI/Fonts.h>
#include <CelineUI/Theme.h>

namespace Celine
{
    using namespace SchematicModel;

    OperatingPointInspector::OperatingPointInspector()
    {
        // Takes its clicks, so one on the card does not pick what is under it.
        setOpaque (false);
    }

    void OperatingPointInspector::show (std::shared_ptr<const Bench::OperatingPointResult> result,
                                        const Schematic* schematic, int elementId, int node)
    {
        rows.clear();
        title = subtitle = {};
        hasSymbol = false;

        const auto caption = [this] (const juce::String& text) { rows.push_back ({ text, {}, {}, true, false }); };
        const auto row = [this] (const juce::String& name, const juce::String& text, const juce::String& value, bool warning = false)
        { rows.push_back ({ name, text, value, false, warning }); };

        if (result == nullptr || ! result->ok())
        {
            title = "Nothing picked";
            subtitle = "The operating point, part by part";
            repaint();
            return;
        }

        if (const auto* part = elementId > 0 ? result->findPart (elementId) : nullptr)
        {
            const auto* element = schematic != nullptr ? schematic->findElement (elementId) : nullptr;
            const juce::String typeName = element != nullptr ? juce::String (getElementInfo (element->type).name) : juce::String();

            title = part->title;
            subtitle = typeName.isNotEmpty() && part->title != typeName
                           ? typeName + (part->detail.isNotEmpty() ? ", " + part->detail : juce::String())
                           : part->detail;

            if (element != nullptr)
            {
                hasSymbol = true;
                symbol = element->type;
            }

            if (const auto* device = result->findDevice (elementId))
            {
                if (device->note.isNotEmpty())
                {
                    caption ("STATE");
                    row (device->note, {}, {}, device->warning);
                }

                if (! device->deltas.empty())
                {
                    caption ("BIAS");
                    for (const auto& d : device->deltas)
                        row (d.key, {}, Bench::formatVolts (d.volts));
                }
            }

            if (! part->readings.empty())
            {
                caption (result->findDevice (elementId) != nullptr ? "CURRENT AND POWER" : "READINGS");
                for (const auto& q : part->readings)
                    row (q.key, {}, q.unit == "V" ? Bench::formatVolts (q.value) : Bench::formatQuantity (q.value, q.unit));
            }

            caption ("PINS");
            for (const auto& pin : part->pins)
                row (pin.pin, pin.net, Bench::formatVolts (pin.volts));
        }
        else if (juce::isPositiveAndBelow (node, static_cast<int> (result->nodes.size())))
        {
            const auto& net = result->nodes[static_cast<size_t> (node)];
            title = net.description;
            // Not the engine's "n2": it says nothing to someone looking at the drawing.
            subtitle = net.isRail ? juce::String ("Supply rail") : juce::String ("Net");

            caption ("DC VOLTAGE");
            row ("To ground", {}, Bench::formatVolts (net.volts));

            caption ("ON THIS NET");
            int listed = 0;
            for (const int id : net.elementIds)
            {
                const auto* onNet = result->findPart (id);
                if (onNet == nullptr)
                    continue;

                if (listed++ == maximumPartsListed)
                {
                    row ({}, "+" + juce::String (static_cast<int> (net.elementIds.size()) - maximumPartsListed) + " more", {});
                    break;
                }

                juce::StringArray pins;
                for (const auto& pin : onNet->pins)
                    if (pin.netName == net.name && ! pin.pin.containsOnly ("0123456789"))
                        pins.add (pin.pin); // a resistor's "2" says nothing

                row (onNet->title, onNet->detail, pins.joinIntoString (", "));
            }
        }

        if (rows.empty())
        {
            title = "Nothing picked";
            subtitle = "The operating point, part by part";
        }

        repaint();
    }

    int OperatingPointInspector::getPreferredHeight() const noexcept
    {
        int height = headerHeight + pad / 2;
        for (const auto& r : rows)
            height += r.caption ? captionHeight : rowHeight;
        return height + pad;
    }

    void OperatingPointInspector::paint (juce::Graphics& g)
    {
        // The light card, as DESIGN's inspector.
        const auto card = getLocalBounds().toFloat();
        g.setColour (Theme::panel());
        g.fillRoundedRectangle (card, Theme::inspectorCornerRadius);

        const auto ink = Theme::textOnPanel();
        auto header = getLocalBounds().removeFromTop (headerHeight).reduced (pad, 0).toFloat();

        if (hasSymbol)
        {
            constexpr float tileSize = 36.0f;
            const auto tile = header.removeFromLeft (tileSize).withSizeKeepingCentre (tileSize, tileSize);
            g.setColour (Theme::pill());
            g.fillRoundedRectangle (tile, 8.0f);
            SymbolPainter::drawPreview (g, symbol, tile, ink);
            header.removeFromLeft (12.0f);
        }

        const bool twoLines = subtitle.isNotEmpty();
        auto titleArea = header.withSizeKeepingCentre (header.getWidth(), twoLines ? 38.0f : 22.0f);

        g.setColour (ink);
        g.setFont (Fonts::bold (16.5f));
        g.drawText (title, titleArea.removeFromTop (21.0f), juce::Justification::centredLeft, true);

        if (twoLines)
        {
            g.setColour (Theme::accent());
            g.setFont (Fonts::light (12.5f));
            g.drawText (subtitle, titleArea, juce::Justification::centredLeft, true);
        }

        g.setColour (Theme::accent());
        g.fillRect (card.getX(), static_cast<float> (headerHeight) - 1.0f, card.getWidth(), 1.0f);

        // Framed as the bench's panes are.
        g.setColour (Theme::phRule());
        g.drawRect (getLocalBounds(), 1);

        if (rows.empty())
        {
            g.setColour (ink.withAlpha (0.55f));
            g.setFont (Fonts::light (12.5f));
            g.drawFittedText (nothingPicked, getLocalBounds().withTrimmedTop (headerHeight + pad).reduced (pad, 0).withHeight (60),
                              juce::Justification::topLeft, 4, 1.0f);
            return;
        }

        // The rows: a caption in spaced capitals over its rule, then name, words and value.
        auto area = getLocalBounds().withTrimmedTop (headerHeight + pad / 2).reduced (pad, 0).toFloat();
        const auto captionFont = Ui::spaced (Ui::medium (6.8f), 1.1f);
        const auto nameFont = Fonts::light (12.5f);
        const auto valueFont = Ui::mono (8.4f);

        for (const auto& r : rows)
        {
            if (r.caption)
            {
                auto band = area.removeFromTop (static_cast<float> (captionHeight));
                Ui::text (g, r.name, band.withTrimmedTop (6.0f), captionFont, Theme::phDim());
                g.setColour (Theme::phRule());
                g.fillRect (band.getX(), band.getBottom() - 1.0f, band.getWidth(), 1.0f);
                continue;
            }

            auto line = area.removeFromTop (static_cast<float> (rowHeight));
            const auto colour = r.warning ? Theme::danger() : ink;

            // The value keeps its width; the name and the words share what is left, the words
            // cut short first.
            const float valueWidth = r.value.isEmpty() ? 0.0f
                                                       : juce::jmin (line.getWidth() * 0.5f,
                                                                     juce::GlyphArrangement::getStringWidth (valueFont, r.value) + 2.0f);
            const auto valueArea = line.removeFromRight (valueWidth);
            line.removeFromRight (r.value.isEmpty() ? 0.0f : 8.0f);

            const float nameWidth = r.text.isEmpty() ? line.getWidth()
                                                     : juce::jmin (line.getWidth() * 0.5f,
                                                                   juce::GlyphArrangement::getStringWidth (nameFont, r.name) + 2.0f);
            const auto nameArea = line.removeFromLeft (nameWidth);
            line.removeFromLeft (r.text.isEmpty() ? 0.0f : 8.0f);

            g.setColour (colour);
            g.setFont (nameFont);
            g.drawText (r.name, nameArea, juce::Justification::centredLeft, true);

            if (r.text.isNotEmpty())
            {
                g.setColour (ink.withAlpha (0.55f));
                g.drawText (r.text, line, juce::Justification::centredLeft, true);
            }

            if (r.value.isNotEmpty())
            {
                g.setColour (colour);
                g.setFont (valueFont);
                g.drawText (r.value, valueArea, juce::Justification::centredRight, true);
            }
        }
    }
} // namespace Celine
