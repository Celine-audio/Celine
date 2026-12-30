#include "EditorPanels.h"
#include "Icons.h"

#include <numeric>

#include "PluginLookAndFeel.h"
#include "Schematic/ModelLibrary.h"
#include "Lean.h"
#include <CelineUI/EmbeddedAssets.h>
#include <CelineUI/Fonts.h>
#include <CelineUI/Theme.h>

namespace Celine
{
    using namespace SchematicModel;

    namespace
    {

        /** Every type, in palette order after the wire. Each line here is one row of two. */
        constexpr ElementType paletteOrder[] = {
            /* Wire */                  ElementType::Ground,
            ElementType::Input,         ElementType::Output,
            ElementType::Node,          ElementType::VoltageSource,
            ElementType::Resistor,      ElementType::Potentiometer,
            ElementType::Capacitor,     ElementType::Inductor,
            ElementType::Diode,         ElementType::VacuumDiode,
            ElementType::Switch,        ElementType::Transistor,
            ElementType::Jfet,          ElementType::Mosfet,
            ElementType::OpAmp,         ElementType::PowerAmp,
            ElementType::Triode,        ElementType::Pentode,
            ElementType::Transformer,   ElementType::Probe,
            ElementType::Rectangle,     ElementType::Text,
        };

        /** Types with no entry of their own, reached from another's in the inspector: the
            changeover is the Switch with a changeover action, the centre-tapped transformer
            the Transformer with its centre tap on, the Scope is the Probe switched to Scope,
            and the LFO and the current source are the Voltage source switched to either. */
        constexpr ElementType reachedThroughAnother[] = {
            ElementType::Spdt,
            ElementType::CenterTapTransformer,
            ElementType::Scope,
            ElementType::LfoSource,
            ElementType::CurrentSource,
        };

        constexpr int paletteCount = static_cast<int>(std::size(paletteOrder));
        static_assert(paletteCount + static_cast<int>(std::size(reachedThroughAnother)) == numElementTypes,
                      "every element type should be reachable from the palette");

        /** The panel's padding on all four sides, and the gap between its two columns. The
            row gap is Theme::paletteRowHeight. */
        constexpr int palettePad = 10;
        constexpr int paletteColumnGap = 4;
        constexpr int paletteEntryHeight = Theme::paletteRowHeight - 4;

        /** The fold tab on the panel's right edge: width, height and corner radius. */
        constexpr int paletteTabWidth = 14;
        constexpr int paletteTabHeight = 44;
        constexpr float paletteTabCornerRadius = 6.0f;

        /** Space after the lettering, so the longest name doesn't touch the pill's end. */
        constexpr int paletteTextTrailing = 10;

        /** Item id of the missing-model entry in the model dropdown; real ids are
            `modelIndex + 1`. */
        constexpr int missingModelItemId = 10000;

        /** The largest size for the inspector's shortcut list; it shrinks until the longest
            line fits. */
        constexpr float hintFontHeight = 13.0f;

        /** Draws a reading at the largest size, up to `largest`, at which it fits the box. */
        void drawReading(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> box,
                         float largest)
        {
            float height = largest;

            while (height > 8.0f
                   && juce::GlyphArrangement::getStringWidth(Fonts::light(height), text) > box.getWidth() - 4.0f)
                height -= 0.5f;

            g.setFont(Fonts::light(height));
            g.drawText(text, box, juce::Justification::centred, false);
        }
    } // namespace

    juce::String ElementInspector::formatReading(double value, const juce::String& unit)
    {
        struct Prefix
        {
            double scale;
            const char* suffix;
        };

        static const Prefix prefixes[] = {
            {1.0e12, "T"}, {1.0e9, "G"}, {1.0e6, "M"}, {1.0e3, "k"}, {1.0, ""},
            {1.0e-3, "m"}, {1.0e-6, "u"}, {1.0e-9, "n"}, {1.0e-12, "p"},
        };

        if (! std::isfinite(value))
            return "--" + unit;

        // The largest prefix the value reaches once rounded to two decimals (0.999 V reads
        // "1.00V"), and pico for anything smaller.
        const auto* prefix = &prefixes[std::size(prefixes) - 1];

        for (const auto& candidate : prefixes)
        {
            if (std::abs(value) >= candidate.scale * 0.995)
            {
                prefix = &candidate;
                break;
            }
        }

        const double scaled = value / prefix->scale;

        // Rounds to nothing: plain zero, with no prefix or sign.
        if (std::abs(scaled) < 0.005)
            return "0.00" + unit;

        return juce::String(scaled, 2) + prefix->suffix + unit;
    }

    //==========================================================================
    // Palette
    //==========================================================================

    class ElementPalette::Entry : public juce::Button
    {
       public:
        /** The wire row: no element type, draws its own symbol. */
        Entry() : juce::Button("Wire"), isWire(true)
        {
            setTooltip("Draw wires (W)");
            setWantsKeyboardFocus(false);
        }

        static juce::String paletteNameFor(ElementType t)
        {
            return t == ElementType::VoltageSource ? "Source" : getElementInfo(t).name;
        }

        explicit Entry(ElementType t) : juce::Button(paletteNameFor(t)), type(t)
        {
            setTooltip(paletteNameFor(t));

            // The canvas keeps keyboard focus, so R and F still reach it.
            setWantsKeyboardFocus(false);
        }

        /** The Library entry: no element type, draws a book; opens the model library. */
        struct LibraryTag {};

        explicit Entry(LibraryTag) : juce::Button("Library"), isLibrary(true)
        {
            setTooltip("Model library");
            setWantsKeyboardFocus(false);
        }

        juce::String getLabel() const { return isWire ? "Wire" : isLibrary ? "Library" : paletteNameFor(type); }

        /** The name's width at a given size. */
        float getNameWidth(float size) const
        {
            return juce::GlyphArrangement::getStringWidth(Fonts::light(size), getLabel());
        }

        /** The size every name is drawn at; see ElementPalette::getNameFontHeight. */
        float fontHeight = Theme::paletteFontHeight;

        void paintButton(juce::Graphics& g, bool highlighted, bool down) override
        {
            if (isLibrary)
            {
                paintLibrary(g, highlighted, down);
                return;
            }

            auto bounds = getLocalBounds().toFloat();

            // A filled pill per entry; greyed, and taking no clicks, when the sheet has no room
            // for another of it (setTracePartsAvailable).
            const bool live = isEnabled();
            g.setColour(active            ? Theme::accent()
                        : ! live          ? Theme::pill().withMultipliedAlpha(0.45f)
                        : down            ? Theme::pill().darker(0.12f)
                        : highlighted     ? Theme::pill().darker(0.05f)
                                          : Theme::pill());
            g.fillRoundedRectangle(bounds, Theme::paletteEntryCornerRadius);

            // Dark ink: the palette is a light surface.
            const auto ink = (active ? Theme::text() : Theme::textOnPanel()).withMultipliedAlpha(live ? 1.0f : 0.35f);

            // Symbol in a square on the left, name beside it.
            auto symbolArea = bounds.removeFromLeft(bounds.getHeight());

            if (isWire)
            {
                // An elbow, as the wire tool draws: a symbol like the parts' (elements/wire.svg).
                SymbolPainter::drawArtworkPreview(g, "wire", symbolArea, ink);
            }
            else
            {
                SymbolPainter::drawPreview(g, type, symbolArea, ink);
            }

            // Folded: the pill is just the symbol; the tooltip gives the name. Mid-fold the
            // name fades and is cut by the narrowing pill rather than shortened.
            if (! iconOnly && nameAlpha > 0.0f)
            {
                g.setColour(ink.withMultipliedAlpha(nameAlpha));
                g.setFont(Fonts::light(fontHeight));
                g.drawText(getLabel(), bounds, juce::Justification::centredLeft, nameAlpha >= 1.0f);
            }
        }

        /** The Library entry is words, as Undo and Redo are over the palette: a tile in a
            hairline frame, its name in spaced capitals, lit in the accent while the library is
            open. */
        void paintLibrary(juce::Graphics& g, bool highlighted, bool down)
        {
            const auto b = getLocalBounds().toFloat();

            g.setColour(Theme::phTile());
            g.fillRect(b);

            if (down || highlighted)
            {
                g.setColour(down ? Theme::phFill() : Theme::phTrack());
                g.fillRect(b);
            }

            g.setColour(active ? Theme::accent() : Theme::phRule());
            g.drawRect(b, 1.0f);

            Ui::text(g, "LIBRARY", b, Ui::spaced(Ui::medium(7.8f), 1.3f), active ? Theme::accent() : Theme::phInk(),
                     juce::Justification::centred);
        }

        ElementType type{};
        bool isWire = false;
        bool isLibrary = false;
        bool active = false;
        bool iconOnly = false;
        float nameAlpha = 1.0f;
    };

    /** The tab on the panel's edge that folds it to symbols and back. */
    class ElementPalette::CollapseTab : public juce::Button
    {
       public:
        CollapseTab() : juce::Button("Fold palette")
        {
            // The canvas keeps the keyboard.
            setWantsKeyboardFocus(false);
            setCollapsed(false);
        }

        void setCollapsed(bool isNowCollapsed)
        {
            collapsed = isNowCollapsed;
            setTooltip(collapsed ? "Show the parts' names" : "Show the parts as symbols only");
            repaint();
        }

        void paintButton(juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto bounds = getLocalBounds().toFloat();

            // Square where it meets the panel, rounded on the free side.
            juce::Path shape;
            shape.addRoundedRectangle(bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight(),
                                      paletteTabCornerRadius, paletteTabCornerRadius,
                                      false, true, false, true);

            // At rest the palette has already filled it, in one piece with the body (see
            // ElementPalette::paint); filling it again here would bring the seam back.
            if (down || highlighted)
            {
                g.setColour(down ? Theme::pill() : Theme::pill().brighter(0.4f));
                g.fillPath(shape);
            }

            // A chevron pointing the way the panel will move.
            Icons::draw(g, "chevron-right.svg", bounds, 10.0f, Theme::textOnPanel(), 1.0f, collapsed ? 0 : 2);
        }

       private:
        bool collapsed = false;
    };

    //==========================================================================

    ElementPalette::ElementPalette()
    {
        // Wire first.
        {
            auto* wire = entries.add(new Entry());
            wire->onClick = [this] { if (onWireChosen) onWireChosen(); };
            content.addAndMakeVisible(wire);
        }

        for (const auto type : paletteOrder)
        {
            auto* entry = entries.add(new Entry(type));
            entry->onClick = [this, type] { if (onTypeChosen) onTypeChosen(type); };
            content.addAndMakeVisible(entry);
        }

        // The Library last, on a row of its own: it adds nothing to the sheet, it opens the
        // models the parts can be.
        {
            auto* library = entries.add(new Entry(Entry::LibraryTag{}));
            library->onClick = [this] { if (onLibraryChosen) onLibraryChosen(); };
            content.addAndMakeVisible(library);
        }

        // One size for every name: the largest at which the longest fits its column.
        nameFontHeight = fittingFontHeight();

        for (auto* entry : entries)
            entry->fontHeight = nameFontHeight;

        // Vertical scrolling only.
        viewport.setViewedComponent(&content, false);
        viewport.setScrollBarsShown(true, false);
        viewport.setWantsKeyboardFocus(false);
        addAndMakeVisible(viewport);

        tab = std::make_unique<CollapseTab>();
        tab->onClick = [this]
        {
            animateCollapsed(! collapsed);

            if (onCollapsedChanged)
                onCollapsedChanged();
        };
        addAndMakeVisible(*tab);

        // Not opaque: rounded corners and the tab let the sheet show.
        setOpaque(false);
    }

    ElementPalette::~ElementPalette() = default;

    void ElementPalette::setActive(const ElementType* type, bool wire)
    {
        for (auto* entry : entries)
            if (! entry->isLibrary)
                entry->active = entry->isWire ? wire
                                              : (type != nullptr && entry->type == *type);

        repaint();
    }

    void ElementPalette::setLibraryOpen(bool open)
    {
        for (auto* entry : entries)
            if (entry->isLibrary && entry->active != open)
            {
                entry->active = open;
                entry->repaint();
            }
    }

    void ElementPalette::setTracePartsAvailable(bool available)
    {
        for (auto* entry : entries)
        {
            if (entry->isWire || entry->isLibrary || ! isTracePart(entry->type) || entry->isEnabled() == available)
                continue;

            entry->setEnabled(available);
            entry->setTooltip(available ? entry->getLabel()
                                        : entry->getLabel() + ": " + juce::String(maxTraceParts)
                                              + " probes and scopes at most; delete one to add another");
        }
    }

    void ElementPalette::setCollapsed(bool shouldBeCollapsed)
    {
        if (collapsed == shouldBeCollapsed)
            return;

        collapsed = shouldBeCollapsed;
        tab->setCollapsed(collapsed);

        // At once: this is the fold being restored, not clicked.
        unfold.setTarget(collapsed ? 0.0f : 1.0f, false);
        applyUnfold();
    }

    void ElementPalette::animateCollapsed(bool shouldBeCollapsed)
    {
        if (! isShowing())
        {
            setCollapsed(shouldBeCollapsed);
            return;
        }

        collapsed = shouldBeCollapsed;
        tab->setCollapsed(collapsed);
        unfold.setTarget(collapsed ? 0.0f : 1.0f, true);
    }

    void ElementPalette::stepFold()
    {
        if (! unfold.tick())
            return;

        applyUnfold();

        if (onSizeChanging)
            onSizeChanging();
    }

    void ElementPalette::applyUnfold()
    {
        for (auto* entry : entries)
        {
            const float u = unfold.get();
            entry->iconOnly = u <= 0.0f;
            entry->nameAlpha = u * u; // the names come in late and go out early
            entry->repaint();
        }

        resized();
        repaint();
    }

    int ElementPalette::columnWidth() const
    {
        // Already eased (Motion::Tween).
        const float u = unfold.get();
        return juce::roundToInt(static_cast<float>(paletteEntryHeight)
                                + u * static_cast<float>(Theme::paletteColumnWidth - paletteEntryHeight));
    }

    float ElementPalette::fittingFontHeight() const
    {
        // A name's room: the column less the symbol square and trailing space.
        constexpr float room = static_cast<float>(Theme::paletteColumnWidth - paletteEntryHeight - paletteTextTrailing);

        auto widest = [this](float height)
        {
            float width = 0.0f;

            for (const auto* entry : entries)
                width = juce::jmax(width, entry->getNameWidth(height));

            return width;
        };

        // Text width isn't exactly proportional to size (hinting), so step down by half a
        // point until the longest name fits.
        float height = Theme::paletteFontHeight;
        const float atFull = widest(height);

        if (atFull > room)
            height = std::floor(height * room / atFull * 2.0f) / 2.0f;

        while (height > 6.0f && widest(height) > room)
            height -= 0.5f;

        return height;
    }

    std::vector<juce::Rectangle<int>> ElementPalette::layOutGrid() const
    {
        // Always two to a row: symbol squares when folded, fixed columns otherwise.
        const int column = columnWidth();

        std::vector<juce::Rectangle<int>> cells;
        cells.reserve(static_cast<size_t>(entries.size()));

        // The Library, last, takes a row of its own, both columns wide.
        jassert(! entries.isEmpty() && entries.getLast()->isLibrary);
        const int parts = entries.size() - 1;

        for (int i = 0; i < parts; ++i)
            cells.push_back({palettePad + (i % 2) * (column + paletteColumnGap),
                             palettePad + (i / 2) * Theme::paletteRowHeight,
                             column, paletteEntryHeight});

        cells.push_back({palettePad, palettePad + ((parts + 1) / 2) * Theme::paletteRowHeight,
                         2 * column + paletteColumnGap, paletteEntryHeight});

        return cells;
    }

    int ElementPalette::listWidth() const
    {
        const int column = columnWidth();
        return 2 * palettePad + 2 * column + paletteColumnGap;
    }

    int ElementPalette::listHeight() const
    {
        const auto cells = layOutGrid();
        const int lastBottom = cells.empty() ? palettePad : cells.back().getBottom();
        return lastBottom + palettePad;
    }

    juce::Point<int> ElementPalette::getPreferredSize(int maxHeight) const
    {
        const int height = listHeight();

        if (height <= maxHeight)
            return {listWidth() + paletteTabWidth, height};

        // The scrollbar sits beside the rows.
        return {listWidth() + viewport.getScrollBarThickness() + paletteTabWidth, juce::jmax(0, maxHeight)};
    }

    int ElementPalette::getFoldedBodyWidth() noexcept
    {
        return 2 * palettePad + 2 * paletteEntryHeight + paletteColumnGap;
    }

    int ElementPalette::getMaximumWidth() const
    {
        return 2 * palettePad + 2 * Theme::paletteColumnWidth + paletteColumnGap
               + viewport.getScrollBarThickness() + paletteTabWidth;
    }

    bool ElementPalette::isScrolling() const
    {
        return listHeight() > getHeight();
    }

    juce::Rectangle<int> ElementPalette::getBodyBounds() const
    {
        return getLocalBounds().withTrimmedRight(paletteTabWidth);
    }

    bool ElementPalette::hitTest(int x, int y)
    {
        return getBodyBounds().contains(x, y) || tab->getBounds().contains(x, y);
    }

    void ElementPalette::paint(juce::Graphics& g)
    {
        // The body and the tab at rest are one fill. Filled apart, as they used to be, their
        // shared edge falls mid-pixel at a fractional display scale (125%, 150% on Windows),
        // each side anti-aliases it to half coverage, and the sheet shows through as a dark
        // seam between them. The tab's subpath reaches a pixel into the body so the two
        // overlap rather than meet; one fill, non-zero winding, so the overlap is not doubled.
        const auto body = getBodyBounds().toFloat();
        const auto tabArea = tab->getBounds().toFloat().withLeft(body.getRight() - 1.0f);

        juce::Path shape;
        shape.addRoundedRectangle(body, Theme::paletteCornerRadius);
        shape.addRoundedRectangle(tabArea.getX(), tabArea.getY(), tabArea.getWidth(), tabArea.getHeight(),
                                  paletteTabCornerRadius, paletteTabCornerRadius,
                                  false, true, false, true);

        g.setColour(Theme::panel());
        g.fillPath(shape);
    }

    void ElementPalette::resized()
    {
        const auto body = getBodyBounds();

        viewport.setBounds(body);
        content.setSize(listWidth(), listHeight());

        const auto cells = layOutGrid();

        for (int i = 0; i < entries.size(); ++i)
            entries[i]->setBounds(cells[static_cast<size_t>(i)]);

        // Vertically centred on the edge, or the whole height if the panel is shorter.
        const int tabHeight = juce::jmin(paletteTabHeight, body.getHeight());
        tab->setBounds(body.getRight(), body.getCentreY() - tabHeight / 2, paletteTabWidth, tabHeight);
    }

    //==========================================================================
    // Inspector
    //==========================================================================

    std::array<juce::Label*, 14> ElementInspector::captionLabels()
    {
        return {&valueCaption, &valueCaptionB, &labelCaption, &modelCaption, &taperCaption,
                &orderCaption, &knobCaption, &widthCaption, &heightCaption,
                &cabFileCaption, &inputFileCaption, &actionCaption, &traceKindCaption,
                &sourceKindCaption};
    }

    void ElementInspector::chooseTraceKind(int itemId)
    {
        auto* element = currentElement();
        if (element == nullptr || ! isTracePart(element->type))
            return;

        const auto target = itemId == 2 ? ElementType::Scope : ElementType::Probe;
        if (element->type == target)
            return;

        // The probe's tip and the scope's first pin are not at the same place on the symbol,
        // so the part moves to keep its first pin on the node it reads; otherwise changing
        // the type would take it off its wire.
        const auto tip = element->getPinPosition(0);
        element->type = target;
        const auto moved = element->getPinPosition(0);
        element->x += tip.x - moved.x;
        element->y += tip.y - moved.y;

        setElement(element);

        if (onEdited)
            onEdited();
    }

    void ElementInspector::chooseSourceKind(int itemId)
    {
        auto* element = currentElement();
        if (element == nullptr || ! isSourcePart(element->type))
            return;

        const auto target = itemId == 2 ? ElementType::LfoSource
                          : itemId == 3 ? ElementType::CurrentSource
                                        : ElementType::VoltageSource;
        if (element->type == target)
            return;

        // The three share their pins, so the part stays on its wires. Volts carry over between
        // the voltage source and the LFO's amplitude; amps are another quantity, so to or from
        // the current source the value starts again at zero, red until it is entered. So does
        // the LFO's frequency: a number left over from another part would look like an answer.
        const bool sameUnit = target != ElementType::CurrentSource && element->type != ElementType::CurrentSource;

        element->type = target;

        if (! sameUnit)
            element->value = 0.0;

        element->valueB = getElementInfo(target).defaultValueB;
        element->modelIndex = 0;
        element->unresolvedModelId.clear();

        // A different part now: its heading, its fields.
        setElement(element);

        if (onEdited)
            onEdited();
    }

    void ElementInspector::chooseSwitchKind(int itemId)
    {
        auto* element = currentElement();
        if (element == nullptr)
            return;

        // Within the changeover's own actions: reshape it.
        if (itemId > 1 && element->type == ElementType::Spdt)
            return reshapeSwitch(static_cast<SwitchAction>(itemId - 2));

        if (itemId == 1 && element->type == ElementType::Spdt)
        {
            // To the plain switch: made on throw A, open anywhere else.
            const bool onA = element->getThrowAt(element->switchPosition) == 0;
            element->type = ElementType::Switch;
            element->closed = onA;
        }
        else if (itemId > 1 && element->type == ElementType::Switch)
        {
            // To the changeover: closed is throw A, at the top; open is the middle where
            // the action has an off, else throw B.
            element->type = ElementType::Spdt;
            element->switchAction = static_cast<SwitchAction>(itemId - 2);
            const int top = element->getSwitchPositions() - 1;
            element->switchPosition = element->closed ? top : element->switchAction == SwitchAction::OnOffOn ? 1 : 0;
            element->closed = element->switchPosition == top;
        }
        else
        {
            return;
        }

        // A different part now: its heading, its fields, its pins.
        setElement(element);

        if (onEdited)
            onEdited();
    }

    void ElementInspector::reshapeSwitch(SwitchAction action)
    {
        auto* element = currentElement();
        if (element == nullptr || element->type != ElementType::Spdt)
            return;

        // Keep the lever on the same throw in the new action (or the middle, if it was off
        // and the new action has an off).
        const int wasOn = element->getThrowAt(element->switchPosition);

        element->switchAction = action;

        const int top = element->getSwitchPositions() - 1;
        int position = top;

        for (int k = 0; k <= top; ++k)
            if (element->getThrowAt(k) == wasOn)
                position = k;

        element->switchPosition = position;
        element->closed = position == top;

        headerSubtitle = headerSubtitleFor(*element);
        repaint();

        if (onEdited)
            onEdited();
    }

    void ElementInspector::applyColours()
    {
        // The card is a light surface: dark ink, fields one step off the card.
        const auto ink = Theme::textOnPanel();
        const auto well = Theme::pill().withMultipliedAlpha(0.7f);

        for (auto* caption : captionLabels())
            caption->setColour(juce::Label::textColourId, ink.withAlpha(0.55f));

        for (auto* editor : {&valueEditor, &valueEditorB, &labelEditor, &orderEditor, &knobEditor,
                             &widthEditor, &heightEditor})
        {
            editor->setColour(juce::TextEditor::backgroundColourId, well);
            editor->setColour(juce::TextEditor::textColourId, ink);
            editor->setColour(juce::TextEditor::highlightColourId, Theme::accent().withAlpha(0.3f));
            editor->setColour(juce::TextEditor::highlightedTextColourId, ink);
            editor->setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
            editor->setColour(juce::TextEditor::focusedOutlineColourId, Theme::accent());
            editor->setColour(juce::CaretComponent::caretColourId, ink);
            editor->applyColourToAllText(ink);
        }

        // Value fields still at zero go red, box and lettering.
        markUnsetFields();

        for (auto* box : {&modelBox, &taperBox, &actionBox, &traceKindBox, &sourceKindBox})
        {
            box->setColour(juce::ComboBox::backgroundColourId, well);
            box->setColour(juce::ComboBox::textColourId, ink);
            box->setColour(juce::ComboBox::arrowColourId, ink.withAlpha(0.5f));
            box->setColour(juce::ComboBox::outlineColourId, ink);
        }

        for (auto* button : {&cabFileButton, &inputFileButton, &playButton, &stopButton})
        {
            button->setColour(juce::TextButton::buttonColourId, well);
            button->setColour(juce::TextButton::textColourOffId, ink);
        }

        // Play lights while the file runs.
        playButton.setColour(juce::TextButton::buttonOnColourId, Theme::accent());
        playButton.setColour(juce::TextButton::textColourOnId, Theme::panel());

        for (auto* toggle : {&polarisedButton, &centreTapButton, &cabButton, &fileInputButton, &loopButton})
            toggle->setColour(juce::ToggleButton::textColourId, ink);

        modelDescription.setColour(juce::Label::textColourId, Theme::captionUnset());
        hintLabel.setColour(juce::Label::textColourId, ink.withAlpha(0.6f));

        viewport.getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId, ink.withAlpha(0.25f));
        repaint();
    }

    void ElementInspector::markUnsetFields()
    {
        const auto mark = [](juce::TextEditor& editor, bool unset)
        {
            const auto ink = unset ? Theme::captionUnset() : Theme::textOnPanel();
            editor.setColour(juce::TextEditor::textColourId, ink);
            editor.applyColourToAllText(ink);
            editor.setColour(juce::TextEditor::outlineColourId,
                             unset ? Theme::captionUnset().withAlpha(0.6f) : juce::Colours::transparentBlack);
            editor.repaint();
        };

        const auto* element = currentElement();
        const bool numeric = element != nullptr && element->hasNumericValue();
        mark(valueEditor, numeric && element->value <= 0.0);
        mark(valueEditorB, numeric && element->hasSecondValue() && ! element->isSecondValueRail()
                               && element->valueB <= 0.0);
    }

    ElementInspector::ElementInspector()
    {
        viewport.setViewedComponent(&content, false);
        viewport.setScrollBarsShown(true, false);
        viewport.setWantsKeyboardFocus(false);
        addAndMakeVisible(viewport);

        // Small-capital captions, flush with the field's left edge.
        for (auto* caption : captionLabels())
        {
            caption->setFont(Fonts::bold(11.0f).withExtraKerningFactor(0.08f));
            caption->setBorderSize(juce::BorderSize<int>(0));
            content.addAndMakeVisible(caption);
        }

        for (auto* editor : {&valueEditor, &valueEditorB, &labelEditor, &orderEditor, &knobEditor,
                             &widthEditor, &heightEditor})
        {
            editor->setFont(Fonts::light(14.0f));
            editor->setIndents(10, 0);
            editor->setJustification(juce::Justification::centredLeft);
            editor->getProperties().set(inspectorFieldProperty, true);
        }

        for (juce::Component* c : std::initializer_list<juce::Component*>{
                 &modelBox, &taperBox, &actionBox, &traceKindBox, &sourceKindBox, &polarisedButton, &centreTapButton, &cabButton,
                 &fileInputButton, &loopButton})
        {
            c->getProperties().set(inspectorFieldProperty, true);
            c->setWantsKeyboardFocus(false);
        }

        for (juce::Component* c : std::initializer_list<juce::Component*>{
                 &cabFileButton, &inputFileButton, &playButton, &stopButton})
            c->setWantsKeyboardFocus(false);

        valueCaption.setText("Value", juce::dontSendNotification);
        labelCaption.setText("Label", juce::dontSendNotification);
        modelCaption.setText("Model", juce::dontSendNotification);
        taperCaption.setText("Taper", juce::dontSendNotification);
        actionCaption.setText("Action", juce::dontSendNotification);
        traceKindCaption.setText("Type", juce::dontSendNotification);

        // One Probe in the palette: Probe (single-ended to ground) or Scope (differential).
        traceKindBox.addItem("Probe", 1);
        traceKindBox.addItem("Scope", 2);
        traceKindBox.onChange = [this]
        {
            if (currentElement() != nullptr && traceKindBox.getSelectedId() > 0)
                chooseTraceKind(traceKindBox.getSelectedId());
        };
        content.addAndMakeVisible(traceKindBox);

        // One Voltage source in the palette: a voltage source, an LFO or a current source.
        sourceKindCaption.setText("Type", juce::dontSendNotification);
        sourceKindBox.addItem("Voltage source", 1);
        sourceKindBox.addItem("LFO", 2);
        sourceKindBox.addItem("Current source", 3);
        sourceKindBox.onChange = [this]
        {
            if (currentElement() != nullptr && sourceKindBox.getSelectedId() > 0)
                chooseSourceKind(sourceKindBox.getSelectedId());
        };
        content.addAndMakeVisible(sourceKindBox);

        // One Switch in the palette, its kind chosen here: ON-OFF is the plain switch (two
        // pins), the rest the changeover in its three actions. Choosing across the two turns
        // the part into the other type where it stands (chooseSwitchKind).
        actionBox.addItem("ON-OFF", 1);
        for (const auto& name : getSwitchActionNames())
            actionBox.addItem(name, actionBox.getNumItems() + 1);

        actionBox.onChange = [this]
        {
            if (currentElement() != nullptr && actionBox.getSelectedId() > 0)
                chooseSwitchKind(actionBox.getSelectedId());
        };
        content.addAndMakeVisible(actionBox);

        // Commit on Enter and on focus loss.
        valueEditor.onReturnKey = [this] { commitValue(); };
        valueEditor.onFocusLost = [this] { commitValue(); };
        content.addAndMakeVisible(valueEditor);

        valueEditorB.onReturnKey = [this] { commitValue(); };
        valueEditorB.onFocusLost = [this] { commitValue(); };
        content.addAndMakeVisible(valueEditorB);

        orderCaption.setText("Panel position", juce::dontSendNotification);
        orderEditor.onReturnKey = [this] { commitOrder(); };
        orderEditor.onFocusLost = [this] { commitOrder(); };
        content.addAndMakeVisible(orderEditor);

        knobCaption.setText("Knob position (%)", juce::dontSendNotification);
        knobEditor.onReturnKey = [this] { commitKnob(); };
        knobEditor.onFocusLost = [this] { commitKnob(); };
        content.addAndMakeVisible(knobEditor);

        widthCaption.setText("Width (squares)", juce::dontSendNotification);
        heightCaption.setText("Height (squares)", juce::dontSendNotification);

        for (auto* editor : {&widthEditor, &heightEditor})
        {
            editor->onReturnKey = [this] { commitSize(); };
            editor->onFocusLost = [this] { commitSize(); };
            content.addAndMakeVisible(editor);
        }

        labelEditor.onReturnKey = [this] { labelEditor.giveAwayKeyboardFocus(); };
        labelEditor.onTextChange = [this]
        {
            if (auto* element = currentElement())
            {
                const auto text = labelEditor.getText();
                if (element->label != text)
                {
                    element->label = text;

                    if (onEdited)
                        onEdited();
                }
            }
        };
        content.addAndMakeVisible(labelEditor);

        modelBox.onChange = [this]
        {
            // The missing-model entry is disabled, so its id never arrives here.
            if (auto* element = currentElement();
                element != nullptr && modelBox.getSelectedId() > 0
                && modelBox.getSelectedId() != missingModelItemId)
            {
                element->modelIndex = modelBox.getSelectedId() - 1;

                // Choosing any model clears the unresolved one.
                element->unresolvedModelId.clear();
                headerSubtitle = headerSubtitleFor(*element);
                modelDescription.setText({}, juce::dontSendNotification);
                showFieldsFor();
                contentChanged();
                repaint();

                if (onEdited)
                    onEdited();
            }
        };
        content.addAndMakeVisible(modelBox);

        modelDescription.setFont(Fonts::light(12.0f));
        modelDescription.setBorderSize(juce::BorderSize<int>(0));
        modelDescription.setJustificationType(juce::Justification::topLeft);
        content.addAndMakeVisible(modelDescription);

        for (const auto& name : getTaperNames())
            taperBox.addItem(name, taperBox.getNumItems() + 1);

        taperBox.onChange = [this]
        {
            if (auto* element = currentElement(); element != nullptr && taperBox.getSelectedId() > 0)
            {
                element->taper = static_cast<Taper>(taperBox.getSelectedId() - 1);

                if (onEdited)
                    onEdited();
            }
        };
        content.addAndMakeVisible(taperBox);

        polarisedButton.getProperties().set(pillSwitchProperty, true);
        cabButton.getProperties().set(pillSwitchProperty, true);
        polarisedButton.onClick = [this]
        {
            if (auto* element = currentElement())
            {
                element->polarised = polarisedButton.getToggleState();

                if (onEdited)
                    onEdited();
            }
        };
        content.addAndMakeVisible(polarisedButton);

        // The transformer's centre tap turns it into the other type where it stands, model
        // (Ideal or Real) and turns kept: the two types list their models in the same order.
        centreTapButton.getProperties().set(pillSwitchProperty, true);
        centreTapButton.onClick = [this]
        {
            auto* element = currentElement();
            if (element == nullptr
                || (element->type != ElementType::Transformer && element->type != ElementType::CenterTapTransformer))
                return;

            element->type = centreTapButton.getToggleState() ? ElementType::CenterTapTransformer : ElementType::Transformer;
            setElement(element);

            if (onEdited)
                onEdited();
        };
        content.addAndMakeVisible(centreTapButton);

        // The cabinet has its own callback, so it doesn't light Rebuild (see
        // ElementInspector::onCabChanged).
        cabButton.onClick = [this]
        {
            auto* element = currentElement();
            if (element == nullptr || element->type != ElementType::Output)
                return;

            element->cabEnabled = cabButton.getToggleState();

            if (onCabChanged)
                onCabChanged();
        };
        content.addAndMakeVisible(cabButton);

        content.addAndMakeVisible(currentView);

        cabFileCaption.setText("File", juce::dontSendNotification);
        cabFileButton.onClick = [this] { if (onCabFileRequested) onCabFileRequested(); };
        content.addAndMakeVisible(cabFileCaption);
        content.addAndMakeVisible(cabFileButton);

        // The file player. Buttons act on the player, then re-read it, so the panel shows
        // the player's state.
        fileInputButton.getProperties().set(pillSwitchProperty, true);
        loopButton.getProperties().set(pillSwitchProperty, true);

        fileInputButton.setTooltip("Feed the circuit from the loaded file instead of the input. "
                                   "Not saved with the sheet");
        inputFileButton.setTooltip("Choose an audio file to play through the circuit");
        loopButton.setTooltip("Play the file over and over instead of once");
        playButton.setTooltip("Play the file through the circuit");
        stopButton.setTooltip("Stop the file and go back to its start");

        fileInputButton.onClick = [this]
        {
            if (filePlayer != nullptr)
                filePlayer->setFileMode(fileInputButton.getToggleState());

            syncFilePlayer();
        };

        loopButton.onClick = [this]
        {
            if (filePlayer != nullptr)
                filePlayer->setLooping(loopButton.getToggleState());

            syncFilePlayer();
        };

        playButton.onClick = [this]
        {
            if (filePlayer != nullptr)
                filePlayer->play();

            syncFilePlayer();
        };

        stopButton.onClick = [this]
        {
            if (filePlayer != nullptr)
                filePlayer->stop();

            syncFilePlayer();
        };

        inputFileCaption.setText("File", juce::dontSendNotification);
        inputFileButton.onClick = [this] { if (onInputFileRequested) onInputFileRequested(); };

        for (juce::Component* c : std::initializer_list<juce::Component*>{
                 &fileInputButton, &inputFileButton, &loopButton, &playButton, &stopButton, &transportView})
            content.addAndMakeVisible(c);

        hintLabel.setFont(Fonts::light(hintFontHeight));
        hintLabel.setJustificationType(juce::Justification::topLeft);
        content.addAndMakeVisible(hintLabel);

        // A rounded card: the sheet shows at the corners.
        setOpaque(false);

        applyColours();
        setElement(nullptr);
    }

    void ElementInspector::setElement(Element* newElement)
    {
        elementId = newElement != nullptr ? newElement->id : 0;
        directElement = schematic == nullptr ? newElement : nullptr;

        // Before announcing the size, so the layout knows whether the card is shown.
        setVisible(wantsToShow());
        rebuildForElement();
        contentChanged();
        repaint();
    }

    void ElementInspector::refreshControlPosition()
    {
        if (const auto* element = currentElement();
            element != nullptr && element->type == ElementType::Potentiometer && ! knobEditor.hasKeyboardFocus(true))
        {
            knobEditor.setText(juce::String(juce::roundToInt(element->controlPosition * 100.0)),
                               juce::dontSendNotification);
        }
    }

    void ElementInspector::setMouseHints(const juce::String& hints)
    {
        if (mouseHints == hints)
            return;

        mouseHints = hints;

        // Re-read the list if it is the one showing.
        if (currentElement() == nullptr)
            setElement(nullptr);
    }

    void ElementInspector::setShortcutsShown(bool shouldShow)
    {
        if (shortcutsShown == shouldShow)
            return;

        shortcutsShown = shouldShow;
        setVisible(wantsToShow());
        contentChanged();
    }

    void ElementInspector::contentChanged()
    {
        resized();

        if (onPreferredSizeChanged)
            onPreferredSizeChanged();
    }

    juce::String ElementInspector::headerSubtitleFor(const Element& part)
    {
        // A switch is named as sold: "DPDT, ON-OFF-ON".
        if (part.type == ElementType::Spdt)
            return part.getSwitchKindName() + ", "
                   + getSwitchActionNames()[static_cast<int>(part.switchAction)];

        // No description for a box (its models are colours). A missing model is described
        // under the model box instead, in red.
        if (! part.hasModelChoice() || part.type == ElementType::Rectangle
            || part.unresolvedModelId.isNotEmpty())
            return {};

        return getModelDescription(part.type, part.modelIndex);
    }

    void ElementInspector::showNothingSelected()
    {
        headerTitle = "Nothing selected";
        headerSubtitle = "Keyboard and mouse shortcuts";
        headerHasSymbol = false;
        hintLabel.setText(  "S  select tool\n"
                            "X  delete tool\n"
                            "F  fit to screen\n\n"
                            "W  wire\n"
                            "G  ground\n"
                            "I  input\n"
                            "O  output\n\n"
                            "R  resistor\n"
                            "C  capacitor\n"
                            "L  inductor\n"
                            "D  diode\n"
                            "T  transistor\n"
                            "B  box\n\n"
                            "Cmd/Ctrl+R  rotate\n"
                            "Cmd/Ctrl+F  flip\n\n"
                            "Delete  removes the selection.\n\n"
                            + mouseHints,
                            juce::dontSendNotification);

        fitHintToWidth();
    }

    /** Fills the model dropdown, grouped as the table groups it and sorted naturally
        (1N914 before 1N4148) within each group, except LFO waveforms which keep the
        table's Sine / Triangle / Saw / Square order. Item ids stay `index + 1`. Group
        order is the table's. */
    void ElementInspector::populateModelBox(const Element& part)
    {
        const auto choices = getModelChoices(part.type);
        const auto groups = getModelGroups(part.type);
        modelBox.clear(juce::dontSendNotification);

        const auto byName = [&choices](int a, int b)
        { return choices[a].compareNatural(choices[b]) < 0; };

        std::vector<int> order(static_cast<size_t>(choices.size()));
        std::iota(order.begin(), order.end(), 0);
        if (part.type != ElementType::LfoSource)
            std::sort(order.begin(), order.end(), byName);

        if (groups.isEmpty())
        {
            for (const auto i : order)
                modelBox.addItem(choices[i], i + 1);
        }
        else
        {
            for (const auto& group : groups)
            {
                modelBox.addSectionHeading(group);

                for (const auto i : order)
                    if (getModelGroup(part.type, i) == group)
                        modelBox.addItem(choices[i], i + 1);
            }
        }

        // The user's own models after the factory's (ModelLibrary.h): every library model of
        // the type, and the model a sheet brought when this part uses one.
        if (supportsLibraryModels(part.type))
        {
            const auto& library = ModelLibrary::instance();
            const int factory = getFactoryModelCount(part.type);
            std::vector<std::pair<juce::String, int>> mine, sheet;

            for (int slot = 0; slot < library.getSlotCount(part.type); ++slot)
            {
                const auto model = library.get(part.type, slot);

                if (! model.has_value())
                    continue;

                if (library.getOrigin(part.type, slot) == ModelLibrary::Origin::library)
                    mine.emplace_back(model->name, factory + slot);
                else if (part.modelIndex == factory + slot && part.unresolvedModelId.isEmpty())
                    sheet.emplace_back(model->name, factory + slot);
            }

            const auto byModelName = [](const auto& a, const auto& b) { return a.first.compareNatural(b.first) < 0; };
            std::sort(mine.begin(), mine.end(), byModelName);

            // Disambiguate duplicate library model names by appending author (and short id
            // suffix if both name and author collide).
            std::map<juce::String, int> nameCounts;
            std::map<juce::String, int> nameAuthorCounts;
            const auto authorOf = [&](int idx)
            {
                auto a = getModelAuthor(part.type, idx);
                if (a.isEmpty())
                    a = authorOfModelId(getModelId(part.type, idx));
                return a.isNotEmpty() ? a : juce::String("anonymous");
            };

            for (const auto& [name, index] : mine)
            {
                ++nameCounts[name.toLowerCase()];
                ++nameAuthorCounts[(name + "|" + authorOf(index)).toLowerCase()];
            }

            if (! mine.empty())
            {
                modelBox.addSectionHeading("Library");

                for (const auto& [name, index] : mine)
                {
                    auto label = name;
                    if (nameCounts[name.toLowerCase()] > 1)
                    {
                        const auto author = authorOf(index);
                        label << " (" << author;
                        if (nameAuthorCounts[(name + "|" + author).toLowerCase()] > 1)
                            label << " #" << getModelId(part.type, index).getLastCharacters(4);
                        label << ")";
                    }
                    modelBox.addItem(label, index + 1);
                }
            }

            if (! sheet.empty())
            {
                modelBox.addSectionHeading("From this sheet");

                for (const auto& [name, index] : sheet)
                    modelBox.addItem(name, index + 1);
            }
        }

        // A model this build couldn't find gets a greyed, disabled entry at the top.
        if (part.unresolvedModelId.isNotEmpty())
        {
            modelBox.addItem(part.unresolvedModelId + " (missing)", missingModelItemId);
            modelBox.setItemEnabled(missingModelItemId, false);
            modelBox.setSelectedId(missingModelItemId, juce::dontSendNotification);
            modelDescription.setText("Saved as \"" + part.unresolvedModelId + "\", a model this build "
                                         "doesn't have. The part is using " + choices[0] + " instead.",
                                     juce::dontSendNotification);
        }
        else
        {
            modelBox.setSelectedId(part.modelIndex + 1, juce::dontSendNotification);
            modelDescription.setText({}, juce::dontSendNotification);
        }
    }

    void ElementInspector::fillFieldsFrom(const Element& part)
    {
        const auto& info = getElementInfo(part.type);
        headerTitle = info.name;
        headerSubtitle = headerSubtitleFor(part);
        headerHasSymbol = part.getPinCount() > 0 || part.type == ElementType::Rectangle;
        headerType = part.type;
        hintLabel.setText({}, juce::dontSendNotification);
        modelDescription.setText({}, juce::dontSendNotification);

        if (part.hasNumericValue())
        {
            valueCaption.setText(info.valueLabel, juce::dontSendNotification);

            if (part.hasSecondValue())
            {
                valueCaptionB.setText(info.valueLabelB, juce::dontSendNotification);
                valueEditorB.setText(secondValueText(part), juce::dontSendNotification);
            }

            valueEditor.setText(valueTextFor(part), juce::dontSendNotification);
        }

        labelEditor.setText(part.label, juce::dontSendNotification);

        if (part.hasModelChoice())
            populateModelBox(part);

        taperBox.setSelectedId(static_cast<int>(part.taper) + 1, juce::dontSendNotification);
        actionBox.setSelectedId(part.type == ElementType::Switch ? 1 : static_cast<int>(part.switchAction) + 2,
                                juce::dontSendNotification);
        traceKindBox.setSelectedId(part.type == ElementType::Scope ? 2 : 1, juce::dontSendNotification);
        sourceKindBox.setSelectedId(part.type == ElementType::LfoSource       ? 2
                                    : part.type == ElementType::CurrentSource ? 3
                                                                              : 1,
                                    juce::dontSendNotification);
        polarisedButton.setToggleState(part.polarised, juce::dontSendNotification);
        centreTapButton.setToggleState(part.type == ElementType::CenterTapTransformer, juce::dontSendNotification);
    }

    /** Which fields this part has, and their values. */
    void ElementInspector::showFieldsFor()
    {
        const auto* element = currentElement();
        const bool has = element != nullptr;

        const bool numeric = has && element->hasNumericValue();
        const bool models = has && element->hasModelChoice();
        const bool isPot = has && element->type == ElementType::Potentiometer;

        const bool isControl = has && (element->type == ElementType::Potentiometer
                                       || isSwitch(element->type));

        if (isControl)
            orderEditor.setText(juce::String(element->controlOrder), juce::dontSendNotification);

        orderCaption.setVisible(isControl);
        orderEditor.setVisible(isControl);

        if (isPot)
            knobEditor.setText(juce::String(juce::roundToInt(element->controlPosition * 100.0)),
                               juce::dontSendNotification);

        knobCaption.setVisible(isPot);
        knobEditor.setVisible(isPot);

        const bool isOutput = has && element->type == ElementType::Output;

        if (isOutput)
        {
            cabButton.setToggleState(element->cabEnabled, juce::dontSendNotification);

            // Shows the file's name, and says so if the file is missing.
            const juce::File file = juce::File::isAbsolutePath(element->cabFile)
                                        ? juce::File(element->cabFile)
                                        : juce::File{};

            cabFileButton.setButtonText(element->cabFile.isEmpty() ? "Choose..."
                                        : file.existsAsFile()      ? file.getFileName()
                                        : file != juce::File{}     ? file.getFileName() + "  (missing)"
                                                                   : element->cabFile + "  (missing)");
        }

        // Only parts that can have a reading; current only for resistors.
        currentView.setVisible(has && element->type == ElementType::Resistor);

        if (onInspectedElementChanged)
            onInspectedElementChanged(currentView.isVisible() ? element->id : 0);

        cabButton.setVisible(isOutput);
        cabFileCaption.setVisible(isOutput);
        cabFileButton.setVisible(isOutput);

        const bool isInput = has && element->type == ElementType::Input;

        for (juce::Component* c : std::initializer_list<juce::Component*>{
                 &fileInputButton, &inputFileCaption, &inputFileButton, &loopButton,
                 &playButton, &stopButton, &transportView})
            c->setVisible(isInput);

        if (isInput)
            syncFilePlayer();

        const bool isBox = has && element->type == ElementType::Rectangle;

        if (isBox)
        {
            // Show the clamped size, not what was typed.
            const auto box = element->getRectangleBounds();
            widthEditor.setText(juce::String(box.getWidth()), juce::dontSendNotification);
            heightEditor.setText(juce::String(box.getHeight()), juce::dontSendNotification);
        }

        widthCaption.setVisible(isBox);
        widthEditor.setVisible(isBox);
        heightCaption.setVisible(isBox);
        heightEditor.setVisible(isBox);

        const bool twoValues = has && element->hasSecondValue();

        valueCaption.setVisible(numeric);
        valueEditor.setVisible(numeric);
        valueCaptionB.setVisible(twoValues);
        valueEditorB.setVisible(twoValues);
        // A group box's models are colours, an LFO's waveforms.
        modelCaption.setText(isBox                                              ? "Colour"
                             : has && element->type == ElementType::LfoSource ? "Waveform"
                                                                              : "Model",
                             juce::dontSendNotification);
        modelCaption.setVisible(models);
        modelBox.setVisible(models);

        // No line when there is nothing to say.
        modelDescription.setVisible(models && modelDescription.getText().isNotEmpty());
        taperCaption.setVisible(isPot);

        const bool isAnySwitch = has && (element->type == ElementType::Switch || element->type == ElementType::Spdt);
        actionCaption.setVisible(isAnySwitch);
        actionBox.setVisible(isAnySwitch);

        const bool isTrace = has && isTracePart(element->type);
        traceKindCaption.setVisible(isTrace);
        traceKindBox.setVisible(isTrace);

        const bool isSource = has && isSourcePart(element->type);
        sourceKindCaption.setVisible(isSource);
        sourceKindBox.setVisible(isSource);
        taperBox.setVisible(isPot);
        labelCaption.setText(has && element->type == ElementType::Text     ? "Text"
                             : isBox                                      ? "Title"
                                                                          : "Label",
                             juce::dontSendNotification);
        labelCaption.setVisible(has);
        labelEditor.setVisible(has);
        polarisedButton.setVisible(has && element->type == ElementType::Capacitor);
        centreTapButton.setVisible(has && (element->type == ElementType::Transformer
                                           || element->type == ElementType::CenterTapTransformer));

        // Switch position, rotate, flip and delete are not here: the switch is in the
        // control strip, the rest in the toolbar.
        hintLabel.setVisible(! has);

        // Captions in small capitals, applied here once.
        for (auto* caption : captionLabels())
            caption->setText(caption->getText().toUpperCase(), juce::dontSendNotification);

        markUnsetFields();
    }

    void ElementInspector::rebuildForElement()
    {
        if (const auto* element = currentElement(); element == nullptr)
            showNothingSelected();
        else
            fillFieldsFrom(*element);

        showFieldsFor();
    }

    void ElementInspector::repaintReadouts()
    {
        if (! isVisible())
            return;

        if (transportView.isVisible())
            syncFilePlayer();

        if (currentView.isVisible())
            currentView.repaint();
    }

    void ElementInspector::syncFilePlayer()
    {
        const bool have = filePlayer != nullptr;
        const auto status = have ? filePlayer->getStatus() : InputFilePlayer::Status{};
        const bool loaded = status.length > 0;

        // Repaint only when the transport display changes.
        const bool transportMoved = status.position != fileStatus.position
                                 || status.length != fileStatus.length
                                 || status.loading != fileStatus.loading
                                 || status.fileMode != fileStatus.fileMode
                                 || ! juce::exactlyEqual(status.sampleRate, fileStatus.sampleRate);

        fileStatus = status;

        // These are no-ops when nothing changed, so they can run every tick.
        fileInputButton.setToggleState(status.fileMode, juce::dontSendNotification);
        loopButton.setToggleState(status.looping, juce::dontSendNotification);
        playButton.setToggleState(status.playing, juce::dontSendNotification);

        fileInputButton.setEnabled(have);
        loopButton.setEnabled(have);
        inputFileButton.setEnabled(have);
        playButton.setEnabled(loaded);
        stopButton.setEnabled(loaded);

        // Shows the file's name.
        inputFileButton.setButtonText(status.file == juce::File{} ? juce::String("Choose...")
                                                                   : status.file.getFileName());

        if (transportMoved)
            transportView.repaint();
    }

    void ElementInspector::TransportView::paint(juce::Graphics& g)
    {
        auto bounds = getLocalBounds().toFloat();

        const auto& status = owner.fileStatus;

        // Minutes, seconds and tenths.
        const auto clock = [&status](juce::int64 samples)
        {
            const double seconds = status.sampleRate > 0.0 ? (double) samples / status.sampleRate : 0.0;
            const auto tenths = (int) std::floor(seconds * 10.0);
            return juce::String(tenths / 600) + ":" + juce::String((tenths / 10) % 60).paddedLeft('0', 2)
                 + "." + juce::String(tenths % 10);
        };

        juce::String text;

        if (status.loading)
            text = "Loading...";
        else if (status.length == 0)
            text = "No file loaded";
        else
            text = clock(status.position) + " / " + clock(status.length)
                 + (status.fileMode ? juce::String() : juce::String("   (live input)"));

        g.setColour(Theme::textOnPanel().withAlpha(0.6f));
        g.setFont(Fonts::light(12.0f));
        g.drawText(text, bounds.removeFromTop(16.0f), juce::Justification::centredLeft, false);

        auto track = bounds.withSizeKeepingCentre(bounds.getWidth(), 4.0f);
        g.setColour(Theme::pill().darker(0.12f));
        g.fillRoundedRectangle(track, 2.0f);

        if (status.length > 0)
        {
            const auto done = juce::jlimit(0.0f, 1.0f, (float) ((double) status.position / (double) status.length));
            g.setColour(Theme::accent());
            g.fillRoundedRectangle(track.withWidth(track.getWidth() * done), 2.0f);
        }
    }

    void ElementInspector::CurrentView::paint(juce::Graphics& g)
    {
        auto bounds = getLocalBounds().toFloat();

        // A well behind the readings, like the fields.
        g.setColour(Theme::pill().withMultipliedAlpha(0.7f));
        g.fillRoundedRectangle(bounds, Theme::cornerRadius);
        bounds = bounds.reduced(4.0f, 6.0f);

        float amps = 0.0f, watts = 0.0f, peak = 0.0f;
        const bool got = owner.currentReader && owner.currentReader(amps, watts, peak);

        const auto dim = Theme::textOnPanel().withAlpha(0.5f);
        g.setColour(dim);
        g.setFont(Fonts::light(12.0f));

        if (! got)
        {
            g.drawText("Press Rebuild to measure this part", bounds,
                       juce::Justification::centred, false);
            return;
        }

        // Mean current, power, and peak current over the window.
        auto cell = [&](juce::Rectangle<float> box, const juce::String& caption,
                        const juce::String& value, juce::Colour colour)
        {
            g.setColour(dim);
            g.setFont(Fonts::bold(10.0f).withExtraKerningFactor(0.08f));
            g.drawText(caption, box.removeFromTop(13.0f), juce::Justification::centred, false);

            g.setColour(colour);
            drawReading(g, value, box, 15.0f);
        };

        const auto third = bounds.getWidth() / 3.0f;
        const auto ink = Theme::textOnPanel();

        cell(bounds.removeFromLeft(third), "CURRENT", ElementInspector::formatReading(amps, "A"), ink);
        cell(bounds.removeFromLeft(third), "POWER", ElementInspector::formatReading(watts, "W"), ink);
        cell(bounds, "PEAK", ElementInspector::formatReading(peak, "A"), ink);
    }

    /** What the value box shows for a part; used for both typing and echoing back. */
    juce::String ElementInspector::valueTextFor(const Element& e)
    {
        if (e.type == ElementType::Potentiometer)
            return SymbolPainter::formatPotValue(e.value, e.taper);

        return SymbolPainter::formatValue(e.value, getElementInfo(e.type).unit);
    }

    /** The same for the second box: a rail shows a signed voltage, a frequency its hz, a
        turns count a bare number. */
    juce::String ElementInspector::secondValueText(const Element& e)
    {
        const auto& info = getElementInfo(e.type);
        return SymbolPainter::formatValue(e.valueB, e.isSecondValueRail() ? info.unit : info.unitB);
    }

    void ElementInspector::commitValue()
    {
        auto* element = currentElement();
        if (element == nullptr || ! element->hasNumericValue())
            return;

        double parsed = 0.0;
        bool changed = false;

        if (element->type == ElementType::Potentiometer)
        {
            // "A250K" sets taper and resistance together; a bare "250k" only the resistance (see
            // parsePotValue).
            auto taper = element->taper;
            bool taperGiven = false;

            if (SymbolPainter::parsePotValue(valueEditor.getText(), parsed, taper, taperGiven)
                && parsed > 0.0)
            {
                if (! juce::exactlyEqual(element->value, parsed))
                {
                    element->value = parsed;
                    changed = true;
                }

                if (taperGiven && taper != element->taper)
                {
                    element->taper = taper;
                    changed = true;
                    rebuildForElement();   // the taper box has to follow the text
                }
            }
        }
        else if (SymbolPainter::parseValue(valueEditor.getText(), parsed) && parsed > 0.0)
        {
            if (! juce::exactlyEqual(element->value, parsed))
            {
                element->value = parsed;
                changed = true;
            }
        }

        if (element->hasSecondValue() && SymbolPainter::parseValue(valueEditorB.getText(), parsed))
        {
            // A rail accepts zero and either sign; a turns count or a frequency must be positive.
            if (element->isSecondValueRail())
            {
                const double rail = Element::railBelowGround(parsed);
                if (! juce::exactlyEqual(element->valueB, rail))
                {
                    element->valueB = rail;
                    changed = true;
                }
            }
            else if (parsed > 0.0)
            {
                if (! juce::exactlyEqual(element->valueB, parsed))
                {
                    element->valueB = parsed;
                    changed = true;
                }
            }
        }

        if (changed && onEdited)
            onEdited();

        // Show the actual values, so a rejected entry snaps back.
        valueEditor.setText(valueTextFor(*element), juce::dontSendNotification);

        if (element->hasSecondValue())
            valueEditorB.setText(secondValueText(*element), juce::dontSendNotification);

        markUnsetFields();
    }

    void ElementInspector::commitOrder()
    {
        auto* element = currentElement();
        if (element == nullptr)
            return;

        // Any integer, negative included.
        const int nextOrder = orderEditor.getText().trim().getIntValue();
        const bool changed = nextOrder != element->controlOrder;
        element->controlOrder = nextOrder;
        orderEditor.setText(juce::String(element->controlOrder), juce::dontSendNotification);

        if (changed && onEdited)
            onEdited();
    }

    void ElementInspector::commitKnob()
    {
        auto* element = currentElement();
        if (element == nullptr)
            return;

        // Clamped rather than refused.
        const double previous = element->controlPosition;
        element->setControlPosition(static_cast<float>(knobEditor.getText().trim().getIntValue()) * 0.01f);
        knobEditor.setText(juce::String(juce::roundToInt(element->controlPosition * 100.0)),
                           juce::dontSendNotification);

        if (! juce::exactlyEqual(element->controlPosition, previous) && onControlEdited)
            onControlEdited();
    }

    void ElementInspector::commitSize()
    {
        auto* element = currentElement();
        if (element == nullptr || element->type != ElementType::Rectangle)
            return;

        // Plain integers in grid squares; getRectangleBounds clamps to the minimum.
        const int previousW = element->width;
        const int previousH = element->height;
        element->width = widthEditor.getText().trim().getIntValue();
        element->height = heightEditor.getText().trim().getIntValue();

        const auto box = element->getRectangleBounds();
        element->width = box.getWidth();
        element->height = box.getHeight();

        widthEditor.setText(juce::String(element->width), juce::dontSendNotification);
        heightEditor.setText(juce::String(element->height), juce::dontSendNotification);

        if ((element->width != previousW || element->height != previousH) && onEdited)
            onEdited();
    }

    namespace
    {
        /** Padding between the card's edge and the fields, all four sides. */
        constexpr int inspectorPad = 14;

        /** The heading: symbol tile, name and model, and the rule under it. */
        constexpr int headerHeight = 60;
        constexpr int headerTile = 36;

        /** A field, its caption above it, and the gap to the next. */
        constexpr int fieldHeight = 32;
        constexpr int captionHeight = 13;
        constexpr int captionGap = 6;
        constexpr int fieldGap = 14;

        /** A Label's own border either side of its text. */
        constexpr int labelBorderX = 5;

    } // namespace

    juce::Rectangle<int> ElementInspector::getHeaderBounds() const
    {
        return getLocalBounds().removeFromTop(headerHeight);
    }

    void ElementInspector::paint(juce::Graphics& g)
    {
        // The light card, no outline.
        const auto card = getLocalBounds().toFloat();
        g.setColour(Theme::panel());
        g.fillRoundedRectangle(card, Theme::inspectorCornerRadius);

        const auto ink = Theme::textOnPanel();
        auto header = getHeaderBounds().reduced(inspectorPad, 0).toFloat();

        if (headerHasSymbol)
        {
            const auto tile = header.removeFromLeft((float) headerTile)
                                  .withSizeKeepingCentre((float) headerTile, (float) headerTile);
            g.setColour(Theme::pill());
            g.fillRoundedRectangle(tile, 8.0f);
            SymbolPainter::drawPreview(g, headerType, tile, ink);
            header.removeFromLeft(12.0f);
        }

        const bool twoLines = headerSubtitle.isNotEmpty();
        auto titleArea = header.withSizeKeepingCentre(header.getWidth(), twoLines ? 38.0f : 22.0f);

        g.setColour(ink);
        g.setFont(Fonts::bold(16.5f));
        g.drawText(headerTitle, titleArea.removeFromTop(21.0f), juce::Justification::centredLeft, true);

        if (twoLines)
        {
            // The accent, as the canvas has it: what the card is showing, under its name.
            g.setColour(Theme::accent());
            g.setFont(Fonts::light(12.5f));
            g.drawFittedText(headerSubtitle, titleArea.toNearestInt(), juce::Justification::centredLeft, 1, 0.9f);
        }

        // The rule under the heading, edge to edge, in the accent.
        g.setColour(Theme::accent());
        g.fillRect(card.getX(), (float) headerHeight - 1.0f, card.getWidth(), 1.0f);
    }

    std::pair<juce::String, juce::String> ElementInspector::ShortcutList::split(const juce::String& line)
    {
        const int gap = line.indexOf("  ");

        // A key is short; a sentence with a double space in it is not a shortcut.
        if (gap <= 0 || gap > 12)
            return {{}, line};

        return {line.substring(0, gap), line.substring(gap)};
    }

    float ElementInspector::ShortcutList::lineWidth(const juce::String& line) const
    {
        const auto [key, rest] = split(line);
        const auto height = getFont().getHeight();

        return juce::GlyphArrangement::getStringWidth(Fonts::bold(height), key)
             + juce::GlyphArrangement::getStringWidth(Fonts::light(height), rest);
    }

    namespace
    {
        /** The list's measures, as the design draws them. */
        constexpr float listHeaderHeight = 14.0f, headerGap = 4.0f, rowHeight = 18.0f, sectionGap = 10.0f;

        /** A key, as a keycap: its letters in bold mono on a control tile with a rule round it. */
        float drawKeycap(juce::Graphics& g, const juce::String& key, juce::Point<float> at)
        {
            const auto font = Fonts::font(Fonts::Weight::MonoBold, 11.2f);

            // A modifier symbol and its letter are set apart: the mono face has no command
            // sign, and the one it falls back on runs into the letter.
            const juce::String command = juce::String::fromUTF8("\xe2\x8c\x98");
            const bool modified = key.startsWith(command) && key.length() > 1;
            const auto first = modified ? command : key;
            const auto rest = modified ? key.substring(1) : juce::String();
            constexpr float modifierGap = 2.5f;

            const float firstWidth = juce::GlyphArrangement::getStringWidth(font, first);
            const float restWidth = modified ? modifierGap + juce::GlyphArrangement::getStringWidth(font, rest) : 0.0f;
            const float width = juce::jmax(16.0f, firstWidth + restWidth + 7.0f);
            const auto cap = juce::Rectangle<float>(at.x, at.y - 7.0f, width, 14.0f);

            g.setColour(Theme::phControl());
            g.fillRect(cap);
            g.setColour(Theme::phFaint());
            g.drawRect(cap, 1.0f);

            if (! modified)
            {
                Ui::text(g, key, cap, font, Theme::phInk(), juce::Justification::centred);
                return width;
            }

            auto inside = cap.withSizeKeepingCentre(firstWidth + restWidth, cap.getHeight());
            Ui::text(g, first, inside.removeFromLeft(firstWidth), font, Theme::phInk(), juce::Justification::centred);
            inside.removeFromLeft(modifierGap);
            Ui::text(g, rest, inside, font, Theme::phInk(), juce::Justification::centred);
            return width;
        }

        /** A tool's icon (assets/icons), in a 12 by 12 square whose left edge is at `at`,
            centred on it. */
        void drawIcon(juce::Graphics& g, const juce::String& file, juce::Point<float> at, juce::Colour colour)
        {
            Icons::draw(g, file, { at.x, at.y - 6.0f, 12.0f, 12.0f }, 11.0f, colour);
        }

        /** A mouse, its buttons and wheel drawn in grey and the one that does the thing in the
            accent; or a trackpad with the fingers on it. */
        enum class Gesture { rightDrag, wheel, rightClick, middleClick, twoFingers, pinch };

        void drawGesture(juce::Graphics& g, Gesture gesture, juce::Point<float> at)
        {
            // Each is two drawings in one 14 by 16 box (assets/icons): the mouse or trackpad
            // in grey, and over it what does the thing in the accent.
            const juce::Rectangle<float> box { at.x, at.y - 8.0f, 14.0f, 16.0f };
            const auto grey = Theme::phDim();
            const auto accent = Theme::accent();

            const auto layer = [&](const char* file, juce::Colour colour) { Icons::drawBox(g, file, box, colour); };

            switch (gesture)
            {
                case Gesture::twoFingers:  layer("trackpad.svg", grey);         layer("trackpad-two-fingers.svg", accent); break;
                case Gesture::pinch:       layer("trackpad.svg", grey);         layer("trackpad-pinch.svg", accent);       break;
                case Gesture::rightDrag:   layer("mouse-buttons.svg", grey);    layer("mouse-right-button.svg", accent);   break;
                case Gesture::rightClick:  layer("mouse-buttons.svg", grey);    layer("mouse-right-button.svg", accent);
                                           layer("mouse-click.svg", accent);                                               break;
                case Gesture::wheel:       layer("mouse-wheel-body.svg", grey); layer("mouse-wheel.svg", accent);          break;
                case Gesture::middleClick: layer("mouse-wheel-body.svg", grey); layer("mouse-wheel.svg", accent);
                                           layer("mouse-click.svg", accent);                                               break;
            }
        }
    } // namespace

    int ElementInspector::ShortcutList::preferredHeight()
    {
        // Tools (3 rows), the parts (5 rows of two), editing (1), the mouse (3 rows of two).
        const float sections = 4.0f * (listHeaderHeight + headerGap) + 3.0f * sectionGap;
        return (int) std::ceil(sections + (3.0f + 5.0f + 1.0f + 3.0f) * rowHeight) + 4;
    }

    void ElementInspector::ShortcutList::paint(juce::Graphics& g)
    {
        // Grouped by what the keys do, each group a small heading over a purple rule; keys as
        // keycaps, the tools and the mouse with a small drawing each, what they do in grey.
        const auto body = Ui::medium(8.3f);
        const auto header = Ui::spaced(Ui::medium(7.4f), 1.2f);
        const auto width = (float) getWidth();
        float y = 0.0f;

        const auto section = [&](const juce::String& title)
        {
            Ui::textOnCaps(g, title, { 0.0f, y, width, listHeaderHeight - 1.0f }, header, Theme::phInk());
            g.setColour(Theme::accent().withAlpha(0.55f));
            g.fillRect(0.0f, y + listHeaderHeight - 1.0f, width, 1.0f);
            y += listHeaderHeight + headerGap;
        };

        const auto words = [&](const juce::String& text, float x, float rowY, float right)
        {
            Ui::text(g, text, { x, rowY - rowHeight * 0.5f, right - x, rowHeight }, body, Theme::phDim());
        };

        // Tools.
        section("TOOLS");
        {
            struct Tool { const char* key; const char* icon; const char* name; };
            const Tool tools[] = {
                { "S", "arrow-pointer-solid-full.svg", "Select" },
                { "X", "trash-can-solid-full.svg", "Delete tool" },
                { "F", "tool-fit.svg", "Fit to screen" },
            };

            for (const auto& tool : tools)
            {
                const float mid = y + rowHeight * 0.5f;
                const float cap = drawKeycap(g, tool.key, { 0.0f, mid });
                drawIcon(g, tool.icon, { cap + 8.0f, mid }, Theme::accent());
                words(tool.name, cap + 28.0f, mid, width);
                y += rowHeight;
            }
        }

        y += sectionGap;
        section("PLACE A PART");
        {
            const char* parts[][2] = { { "W", "Wire" }, { "G", "Ground" }, { "I", "Input" }, { "O", "Output" },
                                       { "R", "Resistor" }, { "C", "Capacitor" }, { "L", "Inductor" }, { "D", "Diode" },
                                       { "T", "Transistor" }, { "B", "Box" } };

            for (int i = 0; i < 10; ++i)
            {
                const float x = (i % 2) * width * 0.5f;
                const float mid = y + (float) (i / 2) * rowHeight + rowHeight * 0.5f;
                const float cap = drawKeycap(g, parts[i][0], { x, mid });
                words(parts[i][1], x + cap + 8.0f, mid, x + width * 0.5f);
            }

            y += 5.0f * rowHeight;
        }

        y += sectionGap;
        section("EDIT");
        {
           #if JUCE_MAC
            const juce::String modifier = juce::String::fromUTF8("\xe2\x8c\x98");
           #else
            const juce::String modifier = "CTRL ";
           #endif
            const juce::String keys[] = { modifier + "R", modifier + "F", "DEL" };
            const char* names[] = { "Rotate", "Flip", "Remove" };
            const float mid = y + rowHeight * 0.5f;

            for (int i = 0; i < 3; ++i)
            {
                const float x = (float) i * width / 3.0f;
                const float cap = drawKeycap(g, keys[i], { x, mid });
                words(names[i], x + cap + 5.0f, mid, x + width / 3.0f);
            }

            y += rowHeight;
        }

        y += sectionGap;
        section("MOUSE AND TRACKPAD");
        {
            struct Row { Gesture gesture; const char* name; };
            const Row rows[] = { { Gesture::rightDrag, "Right-drag pans" },        { Gesture::wheel, "Wheel zooms" },
                                 { Gesture::rightClick, "Right-click: actions" },  { Gesture::middleClick, "Middle-click: copy" },
                                 { Gesture::twoFingers, "Two fingers pan" },       { Gesture::pinch, "Pinch zooms" } };

            for (int i = 0; i < 6; ++i)
            {
                const float x = (i % 2) * width * 0.5f;
                const float mid = y + (float) (i / 2) * rowHeight + rowHeight * 0.5f;
                drawGesture(g, rows[i].gesture, { x, mid });
                words(rows[i].name, x + 21.0f, mid, x + width * 0.5f);
            }
        }
    }

    int ElementInspector::hintWidth() const
    {
        float widest = 0.0f;

        for (const auto& line : juce::StringArray::fromLines(hintLabel.getText()))
            widest = juce::jmax(widest, hintLabel.lineWidth(line));

        return juce::roundToInt(std::ceil(widest)) + 2 * labelBorderX;
    }

    int ElementInspector::hintHeight() const
    {
        // The grouped list draws at one size; the card is sized so all of it shows.
        return ShortcutList::preferredHeight();
    }

    int ElementInspector::contentWidth() const
    {
        // A fixed width, so the card doesn't move with the selection.
        return Theme::inspectorWidth - 2 * inspectorPad;
    }

    void ElementInspector::fitHintToWidth()
    {
        // A hint line's room: the field column less a scrollbar's width, so the text doesn't
        // wrap when the list scrolls.
        const int room = contentWidth() - viewport.getScrollBarThickness();

        // The largest size, in half-point steps, at which the longest line fits (measured,
        // since hinting isn't proportional).
        float height = hintFontHeight;
        hintLabel.setFont(Fonts::light(height));

        while (height > 8.0f && hintWidth() > room)
        {
            height -= 0.5f;
            hintLabel.setFont(Fonts::light(height));
        }
    }

    juce::Point<int> ElementInspector::getPreferredSize()
    {
        const int width = contentWidth();
        const int height = layOutFields(width);

        // Measuring laid the fields out in a scratch area; put them back.
        resized();

        return {width + 2 * inspectorPad, headerHeight + height + 2 * inspectorPad};
    }

    int ElementInspector::layOutFields(int width)
    {
        // Laid out in a tall area, because removeFromTop clamps and could never report more
        // than the visible height.
        constexpr int roomToMeasureIn = 4000;
        content.setSize(width, roomToMeasureIn);

        auto area = content.getLocalBounds();
        bool first = true;

        // The gap goes before each row, so the last leaves none.
        const auto next = [&](int height)
        {
            if (! first)
                area.removeFromTop(fieldGap);

            first = false;
            return area.removeFromTop(height);
        };

        const auto field = [&](juce::Component& caption, juce::Component& control)
        {
            if (! control.isVisible())
                return;

            auto cell = next(captionHeight + captionGap + fieldHeight);
            caption.setBounds(cell.removeFromTop(captionHeight));
            cell.removeFromTop(captionGap);
            control.setBounds(cell);
        };

        // Two fields side by side.
        const auto pair = [&](juce::Component& captionA, juce::Component& controlA,
                              juce::Component& captionB, juce::Component& controlB)
        {
            if (! controlA.isVisible() && ! controlB.isVisible())
                return;

            auto cell = next(captionHeight + captionGap + fieldHeight);
            auto left = cell.removeFromLeft((cell.getWidth() - 12) / 2);
            cell.removeFromLeft(12);

            for (auto [caption, control, box] : {std::tuple{&captionA, &controlA, left},
                                                  std::tuple{&captionB, &controlB, cell}})
            {
                if (! control->isVisible())
                    continue;

                caption->setBounds(box.removeFromTop(captionHeight));
                box.removeFromTop(captionGap);
                control->setBounds(box);
            }
        };

        const auto row = [&](juce::Component& c, int height)
        {
            if (c.isVisible())
                c.setBounds(next(height));
        };

        // Label, then type (for grouped parts), then model, then value.
        field(labelCaption, labelEditor);
        field(sourceKindCaption, sourceKindBox);
        field(traceKindCaption, traceKindBox);
        field(modelCaption, modelBox);

        if (modelDescription.isVisible())
        {
            // As many lines as the note wraps to at this width.
            const auto font = modelDescription.getFont();
            juce::AttributedString text;
            text.append(modelDescription.getText(), font);
            juce::TextLayout layout;
            layout.createLayout(text, static_cast<float>(area.getWidth()));

            const int lines = juce::jmax(1, layout.getNumLines());
            area.removeFromTop(6);
            modelDescription.setBounds(area.removeFromTop(
                juce::roundToInt(std::ceil(static_cast<float>(lines) * font.getHeight())) + 2));
        }

        pair(widthCaption, widthEditor, heightCaption, heightEditor);
        field(valueCaption, valueEditor);
        field(valueCaptionB, valueEditorB);
        field(taperCaption, taperBox);
        field(actionCaption, actionBox);
        field(knobCaption, knobEditor);
        row(polarisedButton, 24);
        row(centreTapButton, 24);
        field(orderCaption, orderEditor);

        // Directly under its switch: the file is what the switch switches in.
        row(cabButton, 24);
        field(cabFileCaption, cabFileButton);

        // The file player, in order of use: live or file, which file, repeat, transport,
        // position.
        row(fileInputButton, 24);
        field(inputFileCaption, inputFileButton);

        if (loopButton.isVisible())
        {
            row(loopButton, 24);

            auto buttons = next(fieldHeight);
            playButton.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2 - 4));
            stopButton.setBounds(buttons.removeFromRight(buttons.getWidth() - 8));

            row(transportView, 30);
        }

        row(currentView, 52);

        // The hint only shows when nothing is selected; as tall as its lines.
        if (hintLabel.isVisible())
            hintLabel.setBounds(next(hintHeight()));

        return area.getY();
    }

    void ElementInspector::resized()
    {
        // At the height it is heading for, so nothing reflows while it moves there.
        const auto area = getLocalBounds().withHeight(juce::jmax(getHeight(), layoutHeight));
        viewport.setBounds(area.withTrimmedTop(headerHeight).reduced(inspectorPad));

        // Two passes: whether a scrollbar is needed depends on height. Field heights don't
        // depend on width, so the second pass lays out at the final width.
        const int full = juce::jmax(80, viewport.getWidth());
        int width = full;
        int used = layOutFields(width);

        if (used > viewport.getHeight())
        {
            width = juce::jmax(80, full - viewport.getScrollBarThickness());
            used = layOutFields(width);
        }

        content.setSize(width, juce::jmax(used, viewport.getHeight()));
    }

    //==========================================================================
    // Message console
    //==========================================================================

    namespace
    {

        constexpr int rowPadding = 5;

        /** The left gutter holding the prompt glyph, and the glyph's size. Rows start after
            it. */
        constexpr int gutterWidth = 60;
        constexpr int promptLeft = 16;
        constexpr int promptSize = 26;
        constexpr int promptTop = 7;

        /** The rows' list inside the pill; one message gives a 43 px pill. The right-hand
            margin holds the close cross. */
        constexpr int listTop = 7;
        constexpr int listBottom = 4;
        constexpr int listRight = 34;

        /** The close cross's square, its right edge and top in the pill: centred on the
            first row, level with the prompt. */
        constexpr int closeSize = 22;
        constexpr int closeRight = 8;
        constexpr int closeTop = 9;

        /** Narrowest a message column may be. */
        constexpr int minimumTextWidth = 97;

        static_assert(MessageConsole::minimumWidth == gutterWidth + 2 * rowPadding + listRight + minimumTextWidth,
                      "the console's published minimum must be what it actually lays out at");

        /** How often to re-check while the pointer rests on the console. */
        constexpr int hoverRecheckMs = 1000;

        /** Fade-out duration. */
        constexpr int fadeOutMs = 400;

        juce::Font consoleFont() { return Fonts::light(13.5f); }
    } // namespace

    MessageConsole::MessageConsole()
    {
        viewport.setViewedComponent(&rowList, false);
        viewport.setScrollBarsShown(true, false);
        viewport.setWantsKeyboardFocus(false);
        addAndMakeVisible(viewport);

        closeButton.onClick = [this] { dismiss(); };
        addAndMakeVisible(closeButton);

        // A rounded, translucent pill.
        setOpaque(false);

        // Hidden until there is something to say.
        setVisible(false);

        applyColours();
    }

    bool MessageConsole::hasProblems() const
    {
        if (statusIsError || statusIsWarning)
            return true;

        return std::any_of(messages.begin(), messages.end(), [](const SchematicModel::Diagnostic& m)
                           { return m.severity == SchematicModel::Diagnostic::Severity::Error
                                    || m.severity == SchematicModel::Diagnostic::Severity::Warning; });
    }

    void MessageConsole::announce()
    {
        // A fade still running would hide the console when it ends, over this message.
        juce::Desktop::getInstance().getAnimator().cancelAnimation(this, false);
        setAlpha(1.0f);
        setVisible(true);

        // Errors and warnings keep the console up until replaced; anything else fades.
        if (hasProblems())
            stopTimer();
        else
            startTimer(hideDelayMs);

        if (onPreferredSizeChanged)
            onPreferredSizeChanged();
    }

    void MessageConsole::dismiss()
    {
        stopTimer();

        if (isVisible())
            juce::Desktop::getInstance().getAnimator().fadeOut(this, fadeOutMs);
    }

    MessageConsole::CloseButton::CloseButton() : juce::Button("Hide the console")
    {
        setTooltip("Hide the console");
        // The sheet keeps the keyboard: its shortcuts must not stop working after a click here.
        setWantsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void MessageConsole::CloseButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
    {
        const auto bounds = getLocalBounds().toFloat();

        if (highlighted || down)
        {
            g.setColour(Theme::text().withAlpha(down ? 0.16f : 0.1f));
            g.fillRoundedRectangle(bounds, 4.0f);
        }

        Icons::draw(g, "xmark-solid-full.svg", bounds, 11.0f, Theme::text(), highlighted || down ? 0.95f : 0.5f);
    }

    void MessageConsole::timerCallback()
    {
        // Stay up while the pointer is over it.
        if (isMouseOverOrDragging(true))
        {
            startTimer(hoverRecheckMs);
            return;
        }

        stopTimer();

        // Fades a stand-in and hides this immediately.
        juce::Desktop::getInstance().getAnimator().fadeOut(this, fadeOutMs);
    }

    juce::Point<int> MessageConsole::getPreferredSize(int maxWidth)
    {
        // Every row on one line, to find the widest.
        measureRows(1 << 16);

        float widest = 0.0f;

        for (const auto& row : rows)
            widest = juce::jmax(widest, juce::GlyphArrangement::getStringWidth(consoleFont(), row.text));

        const int chrome = gutterWidth + 2 * rowPadding + listRight;

        // A couple of pixels' slack so the last word doesn't wrap when laid out again.
        const int natural = juce::roundToInt(std::ceil(widest)) + 2;
        const int textWidth = juce::jmax(minimumTextWidth, juce::jmin(natural, maxWidth - chrome));
        const int listHeight = measureRows(textWidth);

        // Measuring replaced the rows; lay them out for the actual size.
        layOutRows();

        return {textWidth + chrome, listTop + listHeight + listBottom};
    }

    juce::Colour MessageConsole::severityColour() const
    {
        if (statusIsError)
            return Theme::error();

        for (const auto& message : messages)
            if (message.severity == SchematicModel::Diagnostic::Severity::Error)
                return Theme::error();

        if (statusIsWarning)
            return Theme::warning();

        for (const auto& message : messages)
            if (message.severity == SchematicModel::Diagnostic::Severity::Warning)
                return Theme::warning();

        return Theme::accent();
    }

    void MessageConsole::refreshPromptIcon(bool force)
    {
        const auto target = severityColour();
        if (! force && promptIcon != nullptr && promptIconColour == target)
            return;

        promptIcon = Assets::drawable("terminal-solid-full.svg");
        promptIconColour = target;

        if (promptIcon != nullptr)
            Assets::tint(*promptIcon, target);
    }

    void MessageConsole::applyColours()
    {
        refreshPromptIcon(true);
        layOutRows();
        repaint();
    }

    void MessageConsole::setMessages(juce::String newStatus, bool isError,
                                     const std::vector<SchematicModel::Diagnostic>& newMessages)
    {
        status = std::move(newStatus);
        statusIsError = isError;
        statusIsWarning = false;
        messages = newMessages;

        refreshPromptIcon();
        layOutRows();
        repaint();
        announce();
    }

    void MessageConsole::setHeadline(juce::String text, bool isError)
    {
        status = std::move(text);
        statusIsError = isError;
        statusIsWarning = false;
        refreshPromptIcon();
        layOutRows();
        repaint();
        announce();
    }

    void MessageConsole::setWarningHeadline(juce::String text)
    {
        status = std::move(text);
        statusIsError = false;
        statusIsWarning = true;
        refreshPromptIcon();
        layOutRows();
        repaint();
        announce();
    }

    int MessageConsole::measureRows(int width)
    {
        rows.clear();

        const juce::Font font(consoleFont());
        int y = rowPadding;

        // Measures a row and advances down the list. Everything goes through here, so no box
        // is shorter than its text.
        auto addRow = [&](juce::String text, juce::Colour colour, int elementId)
        {
            juce::AttributedString wrapped;
            wrapped.append(text, font);
            juce::TextLayout layout;
            layout.createLayout(wrapped, static_cast<float>(width));

            Row row;
            row.text = std::move(text);
            row.colour = colour;
            row.elementId = elementId;
            row.y = y;
            row.height = juce::jmax(16, juce::roundToInt(layout.getHeight())) + rowPadding;
            y += row.height;

            rows.push_back(std::move(row));
        };

        // The status line is the first row, beside the prompt glyph.
        if (status.isNotEmpty())
            addRow(status, statusIsError     ? Theme::error()
                           : statusIsWarning ? Theme::warning()
                                             : Theme::text().withAlpha(0.8f),
                   -1);

        if (messages.empty() && status.isEmpty())
            addRow("Nothing to report.", Theme::text().withAlpha(0.35f), -1);

        for (const auto& message : messages)
        {
            const auto colour =
                message.severity == SchematicModel::Diagnostic::Severity::Error     ? Theme::error()
                : message.severity == SchematicModel::Diagnostic::Severity::Warning ? Theme::warning()
                                                                                    : Theme::notice();

            // "R4 (35,-67)  Pin 2 touches nothing else.": the part first.
            juce::String line;

            if (message.subject.isNotEmpty())
                line << message.subject;

            if (message.hasPosition)
                line << " (" << message.position.x << "," << message.position.y << ")";

            if (line.isNotEmpty())
                line << "  ";

            addRow(line + message.text, colour, message.elementId);
        }

        return y + rowPadding;
    }

    void MessageConsole::layOutRows()
    {
        // Two passes: measure without a scrollbar; if that overflows, measure again in the
        // width that is left.
        const int full = juce::jmax(60, viewport.getWidth() - 2 * rowPadding);
        int width = full;
        int total = measureRows(width);

        if (total > viewport.getHeight())
        {
            width = juce::jmax(60, full - viewport.getScrollBarThickness());
            total = measureRows(width);
        }

        rowList.setSize(width + 2 * rowPadding, juce::jmax(total, viewport.getHeight()));
        rowList.repaint();
    }

    void MessageConsole::resized()
    {
        viewport.setBounds(getLocalBounds()
                               .withTrimmedLeft(gutterWidth)
                               .withTrimmedTop(listTop)
                               .withTrimmedBottom(listBottom)
                               .withTrimmedRight(listRight));
        closeButton.setBounds(getWidth() - closeRight - closeSize, closeTop, closeSize, closeSize);
        layOutRows();
    }

    void MessageConsole::paint(juce::Graphics& g)
    {
        const auto bounds = getLocalBounds().toFloat();
        const auto statusCol = severityColour();
        const float radius = Theme::consoleCornerRadius;

        // Same console frame grammar as Bench/Render: dark translucent ground, severity-tinted
        // hairline border, crisp 2 px left status stripe, and matching tinted prompt glyph.
        g.setColour(Theme::consoleBackground().withMultipliedAlpha(0.90f));
        g.fillRoundedRectangle(bounds, radius);

        g.setColour(statusCol.withAlpha(0.55f));
        g.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1.0f);

        g.setColour(statusCol);
        g.fillRect(bounds.getX() + 1.0f, bounds.getY() + 1.0f, 2.0f, bounds.getHeight() - 2.0f);

        if (promptIcon != nullptr)
            promptIcon->drawWithin(g,
                                   juce::Rectangle<float>(static_cast<float>(promptLeft),
                                                          static_cast<float>(promptTop),
                                                          static_cast<float>(promptSize),
                                                          static_cast<float>(promptSize)),
                                   juce::RectanglePlacement::centred, 1.0f);
    }

    void MessageConsole::mouseDown(const juce::MouseEvent&) {}

    void MessageConsole::Rows::paint(juce::Graphics& g)
    {
        g.setFont(consoleFont());

        for (const auto& row : owner.rows)
        {
            g.setColour(row.colour);
            g.drawFittedText(row.text,
                             juce::Rectangle<int>(rowPadding, row.y, getWidth() - 2 * rowPadding,
                                                  row.height - rowPadding),
                             juce::Justification::topLeft, 6);
        }

    }

    void MessageConsole::Rows::mouseDown(const juce::MouseEvent& e)
    {
        for (const auto& row : owner.rows)
        {
            if (e.y >= row.y && e.y < row.y + row.height && row.elementId >= 0)
            {
                if (owner.onMessageClicked)
                    owner.onMessageClicked(row.elementId);

                return;
            }
        }
    }
} // namespace Celine
