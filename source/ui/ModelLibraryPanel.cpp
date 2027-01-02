#include "ModelLibraryPanel.h"

#include "PluginLookAndFeel.h"
#include "SchematicSymbols.h"

namespace Celine
{
    using namespace SchematicModel;

    namespace
    {
        constexpr int topBarHeight = 44;
        constexpr int typeListWidth = 176;
        constexpr int typeRowHeight = 44;
        constexpr int headerHeight = 26;
        constexpr int rowHeight = 28;
        constexpr int newRowHeight = rowHeight + 4;
        constexpr int headingHeight = 26;
        constexpr int statusHeight = 32;
        constexpr int cellInset = 2;
        constexpr int actionColumnWidth = 118;
        constexpr int nameColumnWidth = 128;
        constexpr int kindColumnWidth = 130;
        constexpr int descriptionColumnWidth = 168;
        constexpr int authorColumnWidth = 92;
        constexpr int parameterColumnWidth = 80;
        constexpr int fixedColumnsWidth = actionColumnWidth + nameColumnWidth + kindColumnWidth
                                        + descriptionColumnWidth + authorColumnWidth;

        /** Parses a SPICE value string and checks it against `parameter`'s allowed range. */
        bool parseValidatedParameter(const SpiceParameter& parameter, const juce::String& typed,
                                     double& valueOut, juce::String& errorOut)
        {
            if (! parseSpiceValue(typed, valueOut))
            {
                errorOut = "Invalid value \"" + typed + "\" for " + juce::String(parameter.name)
                           + ". Use a number like 10k or 4.7p.";
                return false;
            }

            if (! isValidSpiceValue(parameter, valueOut))
            {
                errorOut = describeSpiceRange(parameter) + ".";
                return false;
            }

            return true;
        }

        const juce::String nameKey { "NAME" };
        const juce::String kindKey { "KIND" };
        const juce::String descriptionKey { "DESCRIPTION" };
        const juce::String authorKey { "AUTHOR" };
        const juce::String actionKey { "ACTION" };

        juce::String typeTitle(ElementType type)
        {
            // Ifs rather than a switch: every other type is named by the table, which a switch
            // over the whole enum would have to list.
            if (type == ElementType::Diode)       return "Diodes";
            if (type == ElementType::Transistor)  return "BJTs";
            if (type == ElementType::Jfet)        return "JFETs";
            if (type == ElementType::Mosfet)      return "MOSFETs";
            if (type == ElementType::Triode)      return "Triodes";
            if (type == ElementType::Pentode)     return "Pentodes";
            if (type == ElementType::VacuumDiode) return "Rectifiers";
            return getElementInfo(type).name;
        }

        juce::String kindTooltipFor(ElementType type)
        {
            if (type == ElementType::Diode)       return "Diode type and schematic symbol";
            if (type == ElementType::Transistor)  return "Polarity and Darlington configuration";
            if (type == ElementType::Jfet || type == ElementType::Mosfet) return "Channel type (N-channel or P-channel)";
            if (type == ElementType::Triode)      return "Valve equation set (Koren or Dempwolf-Zolzer)";
            if (type == ElementType::Pentode)     return "Valve equation set (Koren)";
            if (type == ElementType::VacuumDiode) return "Rectifier equation set (Child-Langmuir)";
            return "Device kind and symbol";
        }

        juce::Font nameFont() { return Ui::medium(10.0f); }
        juce::Font valueFont() { return Ui::mono(7.6f); }
        juce::Font captionFont() { return Ui::spaced(Ui::medium(7.0f), 1.0f); }

        void styleField(juce::TextEditor& editor, bool numeric)
        {
            editor.setFont(numeric ? valueFont() : nameFont());
            editor.setIndents(6, 0);
            editor.setJustification(juce::Justification::centredLeft);
            editor.setSelectAllWhenFocused(true);
            editor.setColour(juce::TextEditor::backgroundColourId, Theme::phWell());
            editor.setColour(juce::TextEditor::textColourId, Theme::phInk());
            editor.setColour(juce::TextEditor::highlightColourId, Theme::accent().withAlpha(0.35f));
            editor.setColour(juce::TextEditor::highlightedTextColourId, Theme::phInk());
            editor.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
            editor.setColour(juce::TextEditor::focusedOutlineColourId, Theme::accent());
            editor.setColour(juce::CaretComponent::caretColourId, Theme::phInk());
            editor.applyColourToAllText(Theme::phInk());
        }

        /** Draws a cell's text, cut with an ellipsis when it does not fit. */
        void cellText(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> cell, juce::Font font, juce::Colour colour)
        {
            g.setFont(font);
            g.setColour(colour);
            g.drawText(text, cell.reduced(cellInset + 6, 0), juce::Justification::centredLeft, true);
        }

        /** Take out, or close: Font Awesome's xmark, as the plugin's other crosses. */
        void drawCross(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour, float opacity = 1.0f)
        {
            Icons::draw(g, "xmark-solid-full.svg", area, 11.0f, colour, opacity);
        }

        /** Duplicate: the floating actions' own icon. */
        void drawDuplicate(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour, float opacity = 1.0f)
        {
            Icons::draw(g, "copy.svg", area, 13.0f, colour, opacity);
        }

        void styleKindBox(juce::ComboBox& box)
        {
            box.getProperties().set(inspectorFieldProperty, true);
            box.setWantsKeyboardFocus(false);
            box.setColour(juce::ComboBox::backgroundColourId, Theme::phWell());
            box.setColour(juce::ComboBox::textColourId, Theme::phInk());
            box.setColour(juce::ComboBox::arrowColourId, Theme::phDim());
            box.setColour(juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
        }

        /** A type's kinds, the first chosen. */
        void fillKinds(juce::ComboBox& box, ElementType type)
        {
            box.clear(juce::dontSendNotification);
            box.addItemList(getModelKinds(type), 1);
            box.setSelectedItemIndex(0, juce::dontSendNotification);
            styleKindBox(box);
        }

        /** Draws single-line text vertically centred on its real cap height at `midY`,
            truncating with "..." when `maxWidth > 0`. */
        void drawCapCentredText(juce::Graphics& g, const juce::Font& font, const juce::String& text,
                                float x, float midY, juce::Colour colour, bool rightAlign = false,
                                float maxWidth = 0.0f)
        {
            auto display = text;
            if (maxWidth > 0.0f && juce::GlyphArrangement::getStringWidth(font, display) > maxWidth)
            {
                constexpr const char* ellipsis = "...";
                while (display.isNotEmpty()
                       && juce::GlyphArrangement::getStringWidth(font, display + ellipsis) > maxWidth)
                    display = display.dropLastCharacters(1);
                display = display.trimEnd() + ellipsis;
            }

            const float drawX = rightAlign
                                    ? x - juce::GlyphArrangement::getStringWidth(font, display)
                                    : x;
            juce::GlyphArrangement glyphs;
            glyphs.addLineOfText(font, display, drawX, midY + Ui::capHeight(font) * 0.5f);
            g.setColour(colour);
            glyphs.draw(g);
        }

        /** A word in a small field: ADD. */
        void drawWordButton(juce::Graphics& g, juce::Rectangle<float> area, const juce::String& word, bool filled,
                            bool hovered, bool down)
        {
            const auto box = area.reduced(4.0f, 4.0f);
            auto fill = filled ? Theme::accent() : Theme::phControl();

            if (down)
                fill = fill.darker(0.15f);
            else if (hovered)
                fill = fill.brighter(0.12f);

            g.setColour(fill);
            g.fillRect(box);
            Ui::text(g, word, box, Ui::spaced(Ui::bold(7.0f), 1.0f), filled ? juce::Colours::white : Theme::phInk(),
                     juce::Justification::centred);
        }

        /** Lightweight ghost word button for per-row SPICE export: stays subtle across many rows
            and lights up cleanly on hover/press. */
        void drawSpiceCopyButton(juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
        {
            const auto box = area.reduced(2.0f, 5.0f);

            if (down)
            {
                g.setColour(Theme::accent());
                g.fillRect(box);
            }
            else if (hovered)
            {
                g.setColour(Theme::phControl());
                g.fillRect(box);
            }

            g.setColour(down    ? Theme::accent()
                      : hovered ? Theme::accent().withAlpha(0.6f)
                                : Theme::phRule().withMultipliedAlpha(0.8f));
            g.drawRect(box, 1.0f);

            Ui::text(g, "SPICE", box, Ui::spaced(Ui::bold(6.4f), 0.7f),
                     down    ? juce::Colours::white
                   : hovered ? Theme::phInk()
                             : Theme::phInk().withMultipliedAlpha(0.72f),
                     juce::Justification::centred);
        }
    } // namespace

    //==========================================================================
    class ModelLibraryPanel::TypeButton : public juce::Button
    {
       public:
        explicit TypeButton(ElementType t) : juce::Button(typeTitle(t)), type(t)
        {
            setTooltip("Show " + typeTitle(t) + " models");
            setWantsKeyboardFocus(false);
            setMouseClickGrabsKeyboardFocus(false);
        }

        void paintButton(juce::Graphics& g, bool hovered, bool down) override
        {
            auto area = getLocalBounds().toFloat();

            if (selected || hovered || down)
            {
                g.setColour(selected ? Theme::phControl() : Theme::phControl().withMultipliedAlpha(down ? 0.8f : 0.5f));
                g.fillRect(area);
            }

            // The shown type is marked as BENCH's tabs mark theirs: a bar in the accent.
            if (selected)
            {
                g.setColour(Theme::accent());
                g.fillRect(area.removeFromLeft(2.0f));
            }
            else
            {
                area.removeFromLeft(2.0f);
            }

            const auto symbol = area.removeFromLeft(area.getHeight()).reduced(6.0f);
            SymbolPainter::drawPreview(g, type, symbol, selected ? Theme::phInk() : Theme::phDim());

            const auto countArea = area.removeFromRight(40.0f);
            const float midY = area.getCentreY();
            drawCapCentredText(g, Ui::medium(10.5f), typeTitle(type), area.getX() + 4.0f, midY,
                               selected ? Theme::phInk() : Theme::phDim());
            drawCapCentredText(g, Ui::mono(7.4f), juce::String(count), countArea.getRight() - 12.0f, midY,
                               Theme::phDim(), true);
        }

        ElementType type;
        bool selected = false;
        int count = 0;
    };

    //==========================================================================
    /** The column titles, kept in line with the table as it scrolls sideways. Twice: over the
        table, and again over the new model's row, whose empty fields they name. A label per
        column, for its tooltip. */
    class ModelLibraryPanel::Header : public juce::Component
    {
       public:
        /** Ruled off from what is above it rather than below: over the new row. */
        explicit Header(bool ruledAbove) : ruleAtTop(ruledAbove) {}

        void setColumns(const std::vector<Column>& columns)
        {
            titles.clear();
            int x = 0;

            for (const auto& column : columns)
            {
                auto* title = titles.add(new juce::Label({}, column.title));
                title->setFont(captionFont());
                title->setColour(juce::Label::textColourId, Theme::phDim());
                title->setJustificationType(juce::Justification::centredLeft);
                title->setBorderSize({ 0, cellInset + 6, 0, 0 });
                title->setTooltip(column.tooltip);
                title->setWantsKeyboardFocus(false);
                title->setBounds(x, 0, column.width, headerHeight);
                addAndMakeVisible(title);
                x += column.width;
            }

            setSize(x, headerHeight);
        }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(Theme::phTile());
            g.setColour(Theme::phRule());
            g.fillRect(0, ruleAtTop ? 0 : getHeight() - 1, getWidth(), 1);
        }

       private:
        bool ruleAtTop = false;
        juce::OwnedArray<juce::Label> titles;
    };

    //==========================================================================
    /** Moves the header sideways with the table. */
    class ModelLibraryPanel::TableViewport : public juce::Viewport
    {
       public:
        std::function<void(int)> onScrolledTo;

        // Viewport's constructor makes its bars before this class exists to make them.
        TableViewport() { recreateScrollbars(); }

        /** A scroll bar a plain mouse wheel moves too: JUCE's horizontal one reads only a
            sideways wheel, so a wheel turned over it did nothing. */
        struct WheelScrollBar : public juce::ScrollBar
        {
            using juce::ScrollBar::ScrollBar;

            void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
            {
                auto turned = wheel;

                if (! isVertical() && juce::approximatelyEqual(turned.deltaX, 0.0f))
                    turned.deltaX = turned.deltaY;

                juce::ScrollBar::mouseWheelMove(e, turned);
            }
        };

        juce::ScrollBar* createScrollBarComponent(bool isVertical) override
        {
            return new WheelScrollBar(isVertical);
        }

        void visibleAreaChanged(const juce::Rectangle<int>& area) override
        {
            if (onScrolledTo)
                onScrolledTo(area.getX());
        }
    };

    //==========================================================================
    /** The rows' ground, and the section headings between them. */
    class ModelLibraryPanel::Table : public juce::Component
    {
       public:
        explicit Table(ModelLibraryPanel& p) : panel(p) {}

        void paint(juce::Graphics& g) override
        {
            g.fillAll(Theme::phPage());

            for (const auto& [y, words] : panel.headings)
            {
                const auto band = juce::Rectangle<int>(0, y, getWidth(), headingHeight);
                Ui::text(g, words, band.toFloat().withTrimmedLeft(cellInset + 6.0f).withTrimmedTop(6.0f),
                         captionFont(), Theme::phLabel());
                g.setColour(Theme::phRule());
                g.fillRect(0, band.getBottom() - 1, getWidth(), 1);
            }
        }

       private:
        ModelLibraryPanel& panel;
    };

    //==========================================================================
    /** A model's row. A factory or a sheet model is painted; a library model is fields. Every
        row can be duplicated into the library. */
    class ModelLibraryPanel::Row : public juce::Component
    {
       public:
        Row(ModelLibraryPanel& p, RowKind k, std::vector<Column> cols, UserModel m, int factory, int slotIndex)
            : panel(p), kind(k), columns(std::move(cols)), model(std::move(m)), factoryIndex(factory), modelSlot(slotIndex)
        {
            setWantsKeyboardFocus(false);

            const auto activeKind = kind == RowKind::factory ? getFactoryModelKind(model.type, factoryIndex) : model.kind;
            copySpice.setTooltip(usesSpiceSubcircuit(model.type, activeKind)
                                     ? "Copy SPICE .subckt card to clipboard"
                                     : "Copy SPICE .model card to clipboard");

            if (kind == RowKind::library)
            {
                for (const auto& column : columns)
                {
                    if (column.key == kindKey || column.key == authorKey || column.key == actionKey)
                        continue;

                    auto* field = fields.add(new LibraryField(column.key));
                    field->setName(column.key);
                    styleField(*field, column.key != nameKey && column.key != descriptionKey);
                    field->setTooltip(column.tooltip);
                    field->onTextChange = [this, field, key = column.key]
                    {
                        dirtyKeys.addIfNotAlreadyThere(key);
                        panel.pendingLibraryDrafts[{ model.type, modelSlot, key }] = field->getText();
                    };
                    field->onReturnKey = [this, key = column.key] { commit(key); };
                    field->onFocusLost = [this, key = column.key] { commit(key); };
                    field->onEscapeKey = [this, key = column.key] { revert(key); };
                    addAndMakeVisible(field);
                }

                fillKinds(kindBox, model.type);
                kindBox.setTooltip(kindTooltipFor(model.type));
                kindBox.onChange = [this] { commitKind(); };
                addAndMakeVisible(kindBox);

                other.setTooltip("Remove from library");
                other.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
                {
                    drawCross(g, area, Theme::danger(), down ? 0.7f : hovered ? 1.0f : 0.8f);
                };
                other.onClick = [this] { panel.confirmRemoveModel(model.id); };
                addAndMakeVisible(other);
            }
            else if (kind == RowKind::sheet)
            {
                addAndMakeVisible(other);
            }

            duplicate.setTooltip("Duplicate to your library");
            duplicate.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
            {
                drawDuplicate(g, area, Theme::phInk(), down ? 0.6f : hovered ? 1.0f : 0.7f);
            };
            duplicate.onClick = [this] { panel.duplicateRow(*this); };
            addAndMakeVisible(duplicate);

            copySpice.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
            {
                drawSpiceCopyButton(g, area, hovered, down);
            };
            copySpice.onClick = [this] { panel.copySpiceCardForRow(*this); };
            addAndMakeVisible(copySpice);

            show(model);
        }

        ~Row() override
        {
            // A field that has the keyboard as the row goes would commit into half a row.
            for (auto* field : fields)
                field->onFocusLost = nullptr;
        }

        RowKind getKind() const noexcept { return kind; }
        const UserModel& getModel() const noexcept { return model; }
        int getFactoryIndex() const noexcept { return factoryIndex; }
        int getModelSlot() const noexcept { return modelSlot; }

        void restoreDrafts()
        {
            if (kind != RowKind::library)
                return;

            for (auto* field : fields)
            {
                const auto key = field->getName();
                if (const auto it = panel.pendingLibraryDrafts.find({ model.type, modelSlot, key });
                    it != panel.pendingLibraryDrafts.end())
                {
                    field->setText(it->second, juce::dontSendNotification);
                    dirtyKeys.addIfNotAlreadyThere(key);
                }
            }
        }

        void saveDrafts() const
        {
            if (kind != RowKind::library)
                return;

            for (auto* field : fields)
            {
                const auto key = field->getName();
                if (dirtyKeys.contains(key))
                    panel.pendingLibraryDrafts[{ model.type, modelSlot, key }] = field->getText();
            }
        }

        /** Shows a model's figures, leaving a field being typed into or with uncommitted edits alone. */
        void show(const UserModel& shown)
        {
            model = shown;

            for (auto* field : fields)
            {
                const auto key = field->getName();
                if (const auto* col = columnFor(key); col != nullptr && col->parameter != nullptr)
                {
                    const bool active = isParameterActiveForKind(model.type, model.kind, key);
                    field->setVisible(active);
                    field->setEnabled(active);
                }

                if (! field->hasKeyboardFocus(true) && ! dirtyKeys.contains(key))
                    field->setText(textFor(key), juce::dontSendNotification);
            }

            const auto activeKind = kind == RowKind::factory ? getFactoryModelKind(model.type, factoryIndex) : model.kind;
            copySpice.setTooltip(usesSpiceSubcircuit(model.type, activeKind)
                                     ? "Copy SPICE .subckt card to clipboard"
                                     : "Copy SPICE .model card to clipboard");

            if (kind == RowKind::library)
            {
                kindBox.setSelectedItemIndex(juce::jmax(0, getModelKinds(model.type).indexOf(model.kind)), juce::dontSendNotification);
            }
            else if (kind == RowKind::sheet)
            {
                const auto& library = ModelLibrary::instance();
                const bool differs = modelSlot >= 0 && library.differsFromLibrary(model.type, modelSlot);
                const bool matchesLibrary = ! differs && modelSlot >= 0
                                         && library.findLibrarySlot(model.type, model.id) >= 0;
                const bool alreadyHandled = panel.isSlotPendingAdd(model.type, modelSlot);
                other.setEnabled(! alreadyHandled);
                other.setTooltip(differs        ? "Add to your library as a separate model"
                               : matchesLibrary ? "Use the matching model in your library"
                                                : "Add to your library");
                other.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
                {
                    drawWordButton(g, area, "ADD", false, hovered, down);
                };
                other.onClick = [this, safeRow = juce::Component::SafePointer<Row>(this)]
                {
                    if (safeRow == nullptr)
                        return;

                    const auto type = model.type;
                    const int slot = modelSlot;
                    auto& owner = panel;

                    if (owner.isSlotPendingAdd(type, slot))
                        return;

                    bool handled = false;
                    if (slot >= 0 && ModelLibrary::instance().differsFromLibrary(type, slot))
                        handled = owner.addFromSheetSlot(slot);
                    else if (slot >= 0)
                        handled = owner.keepSlot(slot);
                    else
                        handled = owner.keepModel(model.id);

                    // Guard against double-clicking even across refreshes until the row leaves brought.
                    if (handled)
                    {
                        owner.pendingAddedSlots.emplace_back(type, slot);
                        if (safeRow != nullptr)
                            safeRow->other.setEnabled(false);
                    }
                };
                other.repaint();
            }

            repaint();
        }

        juce::TextEditor* fieldFor(const juce::String& key)
        {
            for (auto* field : fields)
                if (field->getName() == key)
                    return field;

            return nullptr;
        }

        juce::ComboBox& getKindBox() noexcept { return kindBox; }

        /** Reads a field into the model, or puts it back and says why. */
        void commit(const juce::String& key)
        {
            auto* field = fieldFor(key);

            if (field == nullptr || kind != RowKind::library)
                return;

            auto edited = model;
            const auto typed = field->getText().trim();
            const bool isDirty = dirtyKeys.contains(key);

            auto clearDirty = [this, &key]
            {
                dirtyKeys.removeString(key);
                panel.pendingLibraryDrafts.erase({ model.type, modelSlot, key });
            };

            // Clicking into a formatted cell and leaving without modifying it must not overwrite
            // the full-precision stored double with its 4-significant-figure display text.
            // Retyping the displayed value explicitly IS honoured (isDirty == true).
            if (! isDirty && typed == textFor(key))
            {
                if (field->getText() != typed)
                    field->setText(typed, juce::dontSendNotification);
                return;
            }

            clearDirty();

            if (key == nameKey)
            {
                if (typed.isEmpty())
                {
                    revert(key);
                    panel.setStatus("Enter a model name.", true);
                    return;
                }

                edited.name = typed;
            }
            else if (key == descriptionKey)
            {
                edited.description = typed;
            }
            else
            {
                const auto* parameter = findSpiceParameter(model.type, key);

                if (parameter == nullptr)
                    return;

                double value = 0.0;
                juce::String error;

                if (! parseValidatedParameter(*parameter, typed, value, error))
                {
                    revert(key);
                    panel.setStatus(error, true);
                    return;
                }

                edited.parameters[parameter->name] = value;
            }

            if (! store(edited))
            {
                panel.setStatus("Could not save " + model.name + ".", StatusKind::error);
            }
            else if (const auto* parameter = findSpiceParameter(model.type, key))
            {
                if (const auto warning = checkSpiceSoftRange(*parameter, edited.parameters[parameter->name]); warning.isNotEmpty())
                    panel.setStatus(model.name + " saved. " + warning + ".", StatusKind::warning);
            }

            field->setText(textFor(key), juce::dontSendNotification);
        }

        void revert(const juce::String& key)
        {
            dirtyKeys.removeString(key);
            panel.pendingLibraryDrafts.erase({ model.type, modelSlot, key });
            if (auto* field = fieldFor(key))
                field->setText(textFor(key), juce::dontSendNotification);
        }

        void resized() override
        {
            int x = 0;

            for (const auto& column : columns)
            {
                const auto cell = juce::Rectangle<int>(x, 0, column.width, getHeight());
                x += column.width;

                if (auto* field = fieldFor(column.key))
                {
                    field->setBounds(cell.reduced(cellInset, cellInset + 1));
                }
                else if (column.key == kindKey && kind == RowKind::library)
                {
                    kindBox.setBounds(cell.reduced(cellInset, cellInset + 1));
                }
                else if (column.key == actionKey)
                {
                    // Three aligned slots: duplicate icon, SPICE copy button, and the row's own
                    // action (remove cross on library rows, ADD on sheet rows, blank on factory).
                    auto actions = cell.reduced(cellInset, 0);
                    duplicate.setBounds(actions.removeFromLeft(28));
                    copySpice.setBounds(actions.removeFromLeft(44));
                    other.setBounds(actions);
                }
            }
        }

        void paint(juce::Graphics& g) override
        {
            g.setColour(Theme::phRule().withMultipliedAlpha(0.5f));
            g.fillRect(0, getHeight() - 1, getWidth(), 1);

            // A model nobody here can edit is read, dimmer than one that is yours.
            const auto ink = kind == RowKind::factory ? Theme::phInk().withMultipliedAlpha(0.8f) : Theme::phInk();
            const auto activeKind = kind == RowKind::factory ? getFactoryModelKind(model.type, factoryIndex) : model.kind;
            int x = 0;

            for (const auto& column : columns)
            {
                const auto cell = juce::Rectangle<int>(x, 0, column.width, getHeight());
                x += column.width;

                auto* field = fieldFor(column.key);
                if ((field != nullptr && field->isVisible()) || column.key == actionKey
                    || (column.key == kindKey && kind == RowKind::library))
                    continue;

                if (column.parameter != nullptr && ! isParameterActiveForKind(model.type, activeKind, column.parameter->name))
                {
                    cellText(g, juce::String::fromUTF8("\xe2\x80\x94"), cell, valueFont(),
                             Theme::phDim().withMultipliedAlpha(0.55f));
                    continue;
                }

                const bool numeric = column.parameter != nullptr;
                const bool dim = column.key == kindKey || column.key == authorKey || column.key == descriptionKey;
                cellText(g, textFor(column.key), cell, numeric ? valueFont() : nameFont(), dim ? Theme::phDim() : ink);
            }
        }

       private:
        void commitKind()
        {
            const auto nextKind = kindBox.getText();
            if (nextKind == model.kind)
                return;

            if (panel.isModelUsedByOpenSheet(model.id))
            {
                kindBox.setSelectedItemIndex(juce::jmax(0, getModelKinds(model.type).indexOf(model.kind)),
                                             juce::dontSendNotification);
                panel.confirmKindChange(model.id, nextKind);
                return;
            }

            auto edited = model;
            edited.kind = nextKind;
            if (! store(edited))
            {
                kindBox.setSelectedItemIndex(juce::jmax(0, getModelKinds(model.type).indexOf(model.kind)),
                                             juce::dontSendNotification);
                panel.setStatus("Could not save " + model.name + ".", StatusKind::error);
            }
            else
            {
                show(model);
                if (model.type == ElementType::Triode && nextKind.equalsIgnoreCase("Dempwolf-Zolzer")
                    && ! panel.isShowingAllParameters())
                {
                    panel.setStatus(model.name + " saved. Switch to ALL to edit Dempwolf-Zolzer parameters.",
                                    StatusKind::info);
                }
            }
        }

        bool store(const UserModel& edited)
        {
            if (edited.sameAs(model))
                return true;

            if (! ModelLibrary::instance().update(edited))
                return false;

            model = edited;
            panel.setStatus(model.name + " saved.", false);

            if (panel.onModelChanged)
                panel.onModelChanged(model.id);

            return true;
        }

        const Column* columnFor(const juce::String& key) const
        {
            for (const auto& column : columns)
                if (column.key == key)
                    return &column;

            return nullptr;
        }

        juce::String textFor(const juce::String& key) const
        {
            if (kind == RowKind::factory)
            {
                if (key == nameKey)        return getModelName(model.type, factoryIndex);
                if (key == descriptionKey) return getModelDescription(model.type, factoryIndex);
                if (key == authorKey)      return getModelAuthor(model.type, factoryIndex);
                if (key == kindKey)        return getFactoryModelKind(model.type, factoryIndex);
            }
            else
            {
                if (key == nameKey)        return model.name;
                if (key == descriptionKey) return model.description;
                if (key == authorKey)      return model.author.isNotEmpty() ? model.author : authorOfModelId(model.id);
                if (key == kindKey)        return model.kind;
            }

            if (const auto* col = columnFor(key); col != nullptr && col->parameter != nullptr)
            {
                const auto* parameter = col->parameter;
                const auto& values = kind == RowKind::factory ? factoryValues() : model.parameters;
                const auto found = values.find(parameter->name);

                // Not on the card: its default.
                return formatSpiceValue(found != values.end() ? found->second : parameter->defaultValue, parameter->getUnit());
            }

            return {};
        }

        const SpiceValues& factoryValues() const
        {
            if (! factoryFigures.has_value())
                factoryFigures = getFactorySpiceValues(model.type, factoryIndex);

            return *factoryFigures;
        }

        ModelLibraryPanel& panel;
        RowKind kind;
        std::vector<Column> columns;
        UserModel model;
        int factoryIndex = -1;
        int modelSlot = -1;
        mutable std::optional<SpiceValues> factoryFigures;

        juce::OwnedArray<juce::TextEditor> fields;
        juce::StringArray dirtyKeys;
        juce::ComboBox kindBox { "Kind" };
        Ui::PaintedButton duplicate { "Duplicate model" }, copySpice { "Copy SPICE card" }, other { "Model action" };
    };

    //==========================================================================
    /** The last row: a model to be. */
    class ModelLibraryPanel::NewRow : public juce::Component
    {
       public:
        explicit NewRow(ModelLibraryPanel& p) : panel(p)
        {
            setWantsKeyboardFocus(false);

            for (auto* field : { &name, &description })
            {
                styleField(*field, false);
                field->onReturnKey = [this] { panel.addNewModel(); };
                addAndMakeVisible(field);
            }

            name.setTooltip("Model name (or paste a SPICE card and press Enter)");
            description.setTooltip("Optional note shown in the inspector");

            kindBox.setTooltip(kindTooltipFor(type));
            kindBox.onChange = [this] { updateActiveParameterFields(true); };
            addAndMakeVisible(kindBox);

            add.setTooltip("Add model to your library (Enter)");
            add.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
            {
                drawWordButton(g, area, "ADD", true, hovered, down);
            };
            add.onClick = [this] { panel.addNewModel(); };
            addAndMakeVisible(add);
        }

        /** A new type: its parameters and its kinds. Clears the row. */
        void setType(ElementType newType, std::vector<Column> cols)
        {
            type = newType;
            pendingValues.clear();
            draftText.clear();
            rebuildValueFields(std::move(cols));
            fillKinds(kindBox, type);
            kindBox.setTooltip(kindTooltipFor(type));
            name.clear();
            description.clear();
            applyColours();
            updateActiveParameterFields(false);
            resized();
        }

        /** Updates visible columns (BASIC <-> ALL) while preserving everything typed or pasted. */
        void setColumnsPreservingDraft(std::vector<Column> cols)
        {
            for (auto* field : values)
                draftText[field->getName()] = field->getText();

            rebuildValueFields(std::move(cols));
            applyColours();
            updateActiveParameterFields(false);
            resized();
        }

        void updateActiveParameterFields(bool notifyHint)
        {
            const auto currentKind = getKind();

            for (auto* field : values)
            {
                const bool active = isParameterActiveForKind(type, currentKind, field->getName());
                field->setVisible(active);
                field->setEnabled(active);
            }

            if (notifyHint && type == ElementType::Triode
                && currentKind.equalsIgnoreCase("Dempwolf-Zolzer")
                && ! panel.isShowingAllParameters())
            {
                panel.setStatus("Switch to ALL to edit Dempwolf-Zolzer parameters.", StatusKind::info);
            }

            repaint();
        }

        void rebuildValueFields(std::vector<Column> cols)
        {
            columns = std::move(cols);
            values.clear();

            for (const auto& column : columns)
            {
                if (column.parameter == nullptr)
                    continue;

                auto* field = values.add(new LibraryField(column.key));
                field->setName(column.key);
                styleField(*field, true);
                field->setTooltip(column.tooltip);
                field->onReturnKey = [this] { panel.addNewModel(); };

                if (const auto it = draftText.find(column.key); it != draftText.end())
                {
                    field->setText(it->second, juce::dontSendNotification);
                }
                else if (const auto pit = pendingValues.find(column.key); pit != pendingValues.end())
                {
                    field->setText(formatSpiceValue(pit->second, column.parameter->getUnit()), juce::dontSendNotification);
                }

                addAndMakeVisible(field);
            }
        }

        void clear()
        {
            name.clear();
            description.clear();
            pendingValues.clear();
            draftText.clear();

            for (auto* field : values)
                field->clear();
        }

        /** Full-precision values pasted from a SPICE .model card (including hidden non-BASIC
            parameters). Fields edited afterwards override their matching entry. */
        SpiceValues pendingValues;
        std::map<juce::String, juce::String> draftText;

        juce::TextEditor* valueField(const juce::String& key)
        {
            for (auto* field : values)
                if (field->getName() == key)
                    return field;

            return nullptr;
        }

        juce::String getKind() const { return kindBox.getText(); }

        void applyColours()
        {
            styleField(name, false);
            styleField(description, false);
            name.setTextToShowWhenEmpty("New model", Theme::phDim());
            description.setTextToShowWhenEmpty("Description", Theme::phDim());

            for (auto* field : values)
                styleField(*field, true);

            styleKindBox(kindBox);

            // Each empty field shows, greyed, the default it would get.
            for (const auto& parameter : getSpiceParameters(type))
                if (auto* field = valueField(parameter.name))
                    field->setTextToShowWhenEmpty(formatSpiceValue(parameter.defaultValue, parameter.getUnit()),
                                                  Theme::phDim().withMultipliedAlpha(0.8f));
        }

        void resized() override
        {
            int x = 0;

            for (const auto& column : columns)
            {
                const auto cell = juce::Rectangle<int>(x, 0, column.width, getHeight());
                const auto inner = cell.reduced(cellInset, cellInset + 1);
                x += column.width;

                if (column.key == nameKey)             name.setBounds(inner);
                else if (column.key == descriptionKey) description.setBounds(inner);
                else if (column.key == kindKey)        kindBox.setBounds(inner);
                else if (column.key == actionKey)      add.setBounds(cell);
                else if (auto* field = valueField(column.key)) field->setBounds(inner);
                else if (column.key == authorKey)      authorCell = cell;
            }
        }

        void paint(juce::Graphics& g) override
        {
            g.setColour(Theme::phTile());
            g.fillRect(getLocalBounds());

            auto who = ModelLibrary::instance().getAuthor();
            cellText(g, who.isNotEmpty() ? who : juce::String("anonymous"), authorCell, nameFont(), Theme::phDim());

            const auto currentKind = getKind();
            int x = 0;

            for (const auto& column : columns)
            {
                const auto cell = juce::Rectangle<int>(x, 0, column.width, getHeight());
                x += column.width;

                if (column.parameter != nullptr
                    && ! isParameterActiveForKind(type, currentKind, column.parameter->name))
                {
                    cellText(g, juce::String::fromUTF8("\xe2\x80\x94"), cell, valueFont(),
                             Theme::phDim().withMultipliedAlpha(0.55f));
                }
            }
        }

        LibraryField name { "New name" }, description { "New description" };
        juce::ComboBox kindBox { "Kind" };

       private:
        ModelLibraryPanel& panel;
        ElementType type = ElementType::Diode;
        std::vector<Column> columns;
        juce::OwnedArray<juce::TextEditor> values;
        Ui::PaintedButton add { "Add model" };
        juce::Rectangle<int> authorCell;
    };

    //==========================================================================
    const std::vector<ElementType>& ModelLibraryPanel::getTypes()
    {
        static const std::vector<ElementType> types {
            ElementType::Diode, ElementType::Transistor, ElementType::Jfet, ElementType::Mosfet,
            ElementType::Triode, ElementType::Pentode, ElementType::VacuumDiode
        };
        return types;
    }

    ModelLibraryPanel::ModelLibraryPanel()
    {
        setOpaque(true);

        // The sheet keeps the keyboard; only a field typed into takes it.
        setWantsKeyboardFocus(false);
        setMouseClickGrabsKeyboardFocus(false);

        authorCaption.setText("AUTHOR", juce::dontSendNotification);
        authorCaption.setFont(captionFont());
        authorCaption.setJustificationType(juce::Justification::centredRight);
        authorCaption.setWantsKeyboardFocus(false);
        addAndMakeVisible(authorCaption);

        styleField(authorField, false);
        authorField.setTooltip("Your name, saved as the author on new models");
        authorField.setTextToShowWhenEmpty("Your name", Theme::phDim());
        authorField.setText(ModelLibrary::instance().getAuthor(), juce::dontSendNotification);
        authorField.onReturnKey = [this] { storeAuthor(); };
        authorField.onFocusLost = [this] { storeAuthor(); };
        addAndMakeVisible(authorField);

        closeButton.setTooltip("Close library (Esc)");
        closeButton.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
        {
            if (hovered || down)
            {
                g.setColour(Theme::phControl().withMultipliedAlpha(down ? 1.0f : 0.7f));
                g.fillRect(area);
            }

            drawCross(g, area, Theme::phInk());
        };
        closeButton.onClick = [this] { if (onClose) onClose(); };
        addAndMakeVisible(closeButton);

        pasteButton.setTooltip("Paste a SPICE .model or tube .subckt card from the clipboard");
        pasteButton.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
        {
            drawWordButton(g, area, "PASTE", false, hovered, down);
        };
        pasteButton.onClick = [this] { pasteSpiceCard(juce::SystemClipboard::getTextFromClipboard()); };
        addAndMakeVisible(pasteButton);

        moreColumnsButton.setTooltip("Show all SPICE parameters");
        moreColumnsButton.painter = [this](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
        {
            drawWordButton(g, area, showAllParameters ? "BASIC" : "ALL", showAllParameters, hovered, down);
        };
        moreColumnsButton.onClick = [this] { setShowAllParameters(! showAllParameters); };
        addAndMakeVisible(moreColumnsButton);

        for (const auto type : getTypes())
        {
            auto* button = typeButtons.add(new TypeButton(type));
            button->onClick = [this, type] { showType(type); };
            addAndMakeVisible(button);
        }

        header = std::make_unique<Header>(false);
        newRowTitles = std::make_unique<Header>(true);
        table = std::make_unique<Table>(*this);
        viewport = std::make_unique<TableViewport>();
        viewport->setViewedComponent(table.get(), false);
        viewport->setScrollBarsShown(true, true);
        viewport->setWantsKeyboardFocus(false);
        viewport->onScrolledTo = [this](int x)
        {
            header->setTopLeftPosition(-x, 0);
            newRowTitles->setTopLeftPosition(-x, 0);
            newRow->setTopLeftPosition(-x, newRow->getY());
        };
        addAndMakeVisible(*viewport);

        for (auto [holder, titles] : { std::pair { &headerHolder, header.get() }, std::pair { &newRowTitlesHolder, newRowTitles.get() } })
        {
            holder->setInterceptsMouseClicks(false, true);
            holder->addAndMakeVisible(*titles);
            addAndMakeVisible(*holder);
        }

        // The model to be, pinned under the table so it is always in view, however many rows
        // the type has: still the list's last line.
        newRow = std::make_unique<NewRow>(*this);
        newRowHolder.addAndMakeVisible(*newRow);
        addAndMakeVisible(newRowHolder);

        ModelLibrary::instance().addChangeListener(this);
        showType(ElementType::Diode);
        showHint();
    }

    ModelLibraryPanel::~ModelLibraryPanel()
    {
        dismissPrompt();

        // A field that has the keyboard as the panel goes would commit into half a panel.
        authorField.onFocusLost = nullptr;
        ModelLibrary::instance().removeChangeListener(this);
    }

    void ModelLibraryPanel::dismissPrompt()
    {
        if (auto* prompt = confirmPrompt.getComponent())
            delete prompt;
    }

    //==========================================================================
    std::vector<ModelLibraryPanel::Column> ModelLibraryPanel::columns() const
    {
        return columnsFor(shownType);
    }

    std::vector<ModelLibraryPanel::Column> ModelLibraryPanel::columnsFor(ElementType type) const
    {
        // The actions first, where they are in view however far the parameters run.
        std::vector<Column> list {
            { {}, {}, actionKey, actionColumnWidth, nullptr },
            { "NAME", "Model name or part number", nameKey, nameColumnWidth, nullptr },
            { "KIND", kindTooltipFor(type), kindKey, kindColumnWidth, nullptr },
            { "DESCRIPTION", "Short note shown in the inspector", descriptionKey, descriptionColumnWidth, nullptr },
            { "AUTHOR", "Model author", authorKey, authorColumnWidth, nullptr },
        };

        for (const auto& parameter : getSpiceParameters(type))
        {
            if (! showAllParameters && ! isBasicSpiceParameter(type, parameter.name))
                continue;

            const auto unit = parameter.getUnit();
            list.push_back({ juce::String(parameter.name) + (unit.isNotEmpty() ? " (" + unit + ")" : juce::String()),
                             juce::String(parameter.tooltip), parameter.name, parameterColumnWidth, &parameter });
        }

        return list;
    }

    int ModelLibraryPanel::tableWidth() const
    {
        return tableWidthFor(shownType);
    }

    int ModelLibraryPanel::filledWidth() const
    {
        // Measured against the room with no sideways bar: the bar comes only when the
        // columns need more.
        const bool scrollsDown = table->getHeight() > viewport->getHeight();
        const int room = tableArea.getWidth() - (scrollsDown ? viewport->getScrollBarThickness() : 0);
        return juce::jmax(tableWidth(), room);
    }

    int ModelLibraryPanel::tableWidthFor(ElementType type) const
    {
        int paramCount = 0;

        for (const auto& parameter : getSpiceParameters(type))
            if (showAllParameters || isBasicSpiceParameter(type, parameter.name))
                ++paramCount;

        return fixedColumnsWidth + paramCount * parameterColumnWidth;
    }

    void ModelLibraryPanel::setShowAllParameters(bool showAll)
    {
        if (showAllParameters == showAll)
            return;

        showAllParameters = showAll;
        const auto cols = columns();
        header->setColumns(cols);
        newRowTitles->setColumns(cols);
        newRow->setColumnsPreservingDraft(cols);
        viewport->setViewPosition(0, viewport->getViewPositionY());
        builtFor.clear();
        refresh();
        moreColumnsButton.setTooltip(showAllParameters ? "Show basic SPICE parameters" : "Show all SPICE parameters");
        moreColumnsButton.repaint();

        if (onPreferredWidthChanged)
            onPreferredWidthChanged();
    }

    int ModelLibraryPanel::getPreferredWidth() const
    {
        // The widest type's, whichever is shown: a panel that changed width with the type
        // jumped when the next resize caught up with it.
        int widest = 0;

        for (auto type : getTypes())
            widest = juce::jmax(widest, tableWidthFor(type));

        return typeListWidth + widest + viewport->getScrollBarThickness() + 2;
    }

    void ModelLibraryPanel::showType(ElementType type)
    {
        if (! supportsLibraryModels(type))
            return;

        dismissPrompt();
        shownType = type;

        for (auto* button : typeButtons)
        {
            button->selected = button->type == type;
            button->repaint();
        }

        const auto cols = columns();
        header->setColumns(cols);
        newRowTitles->setColumns(cols);
        newRow->setType(type, cols);
        pendingIgnored.clear();
        viewport->setViewPosition(0, 0);
        builtFor.clear();
        refresh();
        showHint();
    }

    void ModelLibraryPanel::refresh()
    {
        auto& library = ModelLibrary::instance();

        // Collect models with their exact slot indices so Row actions (ADD) always
        // target the right slot even when multiple snapshots share an id.
        struct IndexedModel
        {
            UserModel model;
            int slot = -1;
            bool differs = false;
        };

        std::vector<IndexedModel> mine, brought;
        std::vector<std::pair<ElementType, int>> openSlots;
        const bool filterBySlots = getOpenSheetModelSlots != nullptr;
        if (filterBySlots)
            openSlots = getOpenSheetModelSlots();

        const int slotCount = library.getSlotCount(shownType);
        for (int s = 0; s < slotCount; ++s)
        {
            const auto model = library.get(shownType, s);
            if (! model.has_value())
                continue;

            const auto origin = library.getOrigin(shownType, s);
            if (origin == ModelLibrary::Origin::library)
            {
                mine.push_back({ *model, s, false });
            }
            else
            {
                if (filterBySlots)
                {
                    const std::pair<ElementType, int> key { shownType, s };
                    if (std::find(openSlots.begin(), openSlots.end(), key) == openSlots.end())
                        continue;
                }

                brought.push_back({ *model, s, library.differsFromLibrary(shownType, s) });
            }
        }

        // Counts on the type list: every model a part of that type can be.
        for (auto* button : typeButtons)
        {
            button->count = getFactoryModelCount(button->type)
                          + library.getLibraryModelCount(button->type);
            button->repaint();
        }

        juce::StringArray signature { juce::String(static_cast<int>(shownType)) };
        for (const auto& entry : mine)
            signature.add("L" + juce::String(entry.slot) + ":" + entry.model.id);
        for (const auto& entry : brought)
            signature.add("S" + juce::String(entry.slot) + ":" + entry.model.id);

        // Prune pendingAddedSlots entries that have left `brought`.
        pendingAddedSlots.erase(
            std::remove_if(pendingAddedSlots.begin(), pendingAddedSlots.end(),
                           [&](const std::pair<ElementType, int>& pending)
                           {
                               if (pending.first != shownType)
                                   return false;
                               return std::none_of(brought.begin(), brought.end(),
                                                   [&](const IndexedModel& entry) { return entry.slot == pending.second; });
                           }),
            pendingAddedSlots.end());

        // The same rows in the same order and state: only what they show changes, so a field
        // being typed into keeps the keyboard.
        if (signature == builtFor && ! rows.isEmpty())
        {
            size_t libIdx = 0, sheetIdx = 0;

            for (auto* row : rows)
            {
                if (row->getKind() == RowKind::library && libIdx < mine.size())
                    row->show(mine[libIdx++].model);
                else if (row->getKind() == RowKind::sheet && sheetIdx < brought.size())
                    row->show(brought[sheetIdx++].model);
            }

            return;
        }

        // Preserve any uncommitted inline edits before rebuilding rows (e.g. BASIC <-> ALL).
        for (const auto* row : rows)
            row->saveDrafts();

        builtFor = signature;
        rows.clear();
        headings.clear();

        const auto cols = columns();
        int y = 0;

        const auto addHeading = [&](const juce::String& words)
        {
            headings.emplace_back(y, words);
            y += headingHeight;
        };

        const auto addRow = [&](RowKind kind, UserModel model, int factoryIndex, int slotIndex)
        {
            auto* row = rows.add(new Row(*this, kind, cols, std::move(model), factoryIndex, slotIndex));
            row->restoreDrafts();
            row->setBounds(0, y, 0, rowHeight);
            table->addAndMakeVisible(row);
            y += rowHeight;
        };

        addHeading("FACTORY");

        for (int i = 0; i < getFactoryModelCount(shownType); ++i)
        {
            UserModel model;
            model.type = shownType;
            model.kind = getFactoryModelKind(shownType, i);
            addRow(RowKind::factory, model, i, -1);
        }

        addHeading("YOUR LIBRARY");

        for (const auto& entry : mine)
            addRow(RowKind::library, entry.model, -1, entry.slot);

        if (! brought.empty())
        {
            addHeading("NOT IN YOUR LIBRARY");

            for (const auto& entry : brought)
                addRow(RowKind::sheet, entry.model, -1, entry.slot);
        }

        table->setSize(table->getWidth(), y);

        // Now that the rows' height is known: size rows, titles, and new row once.
        layOutTable();
        table->repaint();
    }

    //==========================================================================
    void ModelLibraryPanel::setStatus(const juce::String& text, bool isError)
    {
        setStatus(text, isError ? StatusKind::error : StatusKind::info);
    }

    void ModelLibraryPanel::setStatus(const juce::String& text, StatusKind kind)
    {
        status = text;
        statusKind = kind;
        repaint(statusArea);
    }

    void ModelLibraryPanel::showHint()
    {
        setStatus("Factory models cannot be edited. Duplicate one or add your own below.", false);
    }

    juce::TextEditor& ModelLibraryPanel::getNewName() { return newRow->name; }
    juce::TextEditor& ModelLibraryPanel::getNewDescription() { return newRow->description; }
    juce::ComboBox& ModelLibraryPanel::getNewKind() { return newRow->kindBox; }
    juce::TextEditor* ModelLibraryPanel::getNewValueField(const juce::String& parameter) { return newRow->valueField(parameter); }

    void ModelLibraryPanel::storeAuthor()
    {
        if (! ModelLibrary::instance().setAuthor(authorField.getText()))
        {
            authorField.setText(ModelLibrary::instance().getAuthor(), juce::dontSendNotification);
            setStatus("Could not save author name.", StatusKind::error);
            return;
        }

        if (newRow != nullptr)
            newRow->repaint();
    }

    void ModelLibraryPanel::scheduleRefresh()
    {
        // Async, since the row whose button triggered this may be rebuilt.
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<ModelLibraryPanel>(this)]
        {
            if (safe != nullptr)
                safe->refresh();
        });
    }

    ModelLibraryPanel::Row* ModelLibraryPanel::findRow(const juce::String& modelId) const
    {
        for (auto* row : rows)
            if (row->getKind() != RowKind::factory && row->getModel().id == modelId)
                return row;

        return nullptr;
    }

    std::optional<UserModel> ModelLibraryPanel::lookupLibraryModel(const juce::String& modelId) const
    {
        const auto slot = ModelLibrary::instance().findLibrarySlot(shownType, modelId);
        return ModelLibrary::instance().get(shownType, slot);
    }

    std::optional<UserModel> ModelLibraryPanel::lookupSheetModel(const juce::String& modelId) const
    {
        const auto& library = ModelLibrary::instance();
        for (int slot = 0; slot < library.getSlotCount(shownType); ++slot)
        {
            if (library.getOrigin(shownType, slot) != ModelLibrary::Origin::sheet)
                continue;
            const auto model = library.get(shownType, slot);
            if (model.has_value() && model->id == modelId)
                return model;
        }
        return std::nullopt;
    }

    void ModelLibraryPanel::eraseDraftsForSlot(ElementType type, int slot)
    {
        if (slot < 0)
            return;

        for (auto it = pendingLibraryDrafts.begin(); it != pendingLibraryDrafts.end(); )
        {
            if (std::get<0>(it->first) == type && std::get<1>(it->first) == slot)
                it = pendingLibraryDrafts.erase(it);
            else
                ++it;
        }
    }

    bool ModelLibraryPanel::isModelUsedByOpenSheet(const juce::String& modelId) const
    {
        if (getOpenSheetModelSlots != nullptr)
        {
            const int libSlot = ModelLibrary::instance().findLibrarySlot(shownType, modelId);
            if (libSlot < 0)
                return false;

            const auto openSlots = getOpenSheetModelSlots();
            const std::pair<ElementType, int> key { shownType, libSlot };
            return std::find(openSlots.begin(), openSlots.end(), key) != openSlots.end();
        }

        return getOpenSheetModelIds != nullptr && getOpenSheetModelIds().contains(modelId);
    }

    void ModelLibraryPanel::confirmRemoveModel(const juce::String& modelId)
    {
        if (! isModelUsedByOpenSheet(modelId))
        {
            removeModel(modelId);
            return;
        }

        const auto type = shownType;
        const auto model = lookupLibraryModel(modelId);
        if (! model.has_value())
            return;

        dismissPrompt();

        confirmPrompt = Ui::showPrompt(
            this, "Model Library", "Remove model",
            model->name + " is used on the open sheet. The sheet will keep its own copy if you remove it.",
            { "Cancel", "Remove" },
            [safe = juce::Component::SafePointer<ModelLibraryPanel>(this), type, modelId, name = model->name](int choice)
            {
                if (choice != 1 || safe == nullptr)
                    return;

                const int libSlot = ModelLibrary::instance().findLibrarySlot(type, modelId);
                if (! ModelLibrary::instance().remove(type, modelId))
                {
                    safe->setStatus("Could not remove " + name + ".", StatusKind::error);
                    return;
                }

                safe->eraseDraftsForSlot(type, libSlot);
                safe->scheduleRefresh();
                safe->setStatus(name + " removed from your library. Open sheets keep their copy.", false);
                if (safe->onModelChanged)
                    safe->onModelChanged(modelId);
            });
    }

    void ModelLibraryPanel::confirmKindChange(const juce::String& modelId, const juce::String& newKind)
    {
        const auto type = shownType;
        const auto model = lookupLibraryModel(modelId);
        if (! model.has_value())
            return;

        dismissPrompt();

        const bool isValve = (type == ElementType::Triode || type == ElementType::Pentode
                              || type == ElementType::VacuumDiode);
        const auto promptText = isValve
                                    ? ("Changing " + model->name + " to " + newKind
                                       + " updates the valve formulation on every part using it.")
                                    : ("Changing " + model->name + " to " + newKind
                                       + " updates its symbol and polarity on every part using it.");

        confirmPrompt = Ui::showPrompt(
            this, "Model Library", "Change model kind", promptText,
            { "Cancel", "Change" },
            [safe = juce::Component::SafePointer<ModelLibraryPanel>(this), type, modelId, newKind](int choice)
            {
                if (choice != 1 || safe == nullptr)
                    return;

                const int slot = ModelLibrary::instance().findLibrarySlot(type, modelId);
                auto edited = ModelLibrary::instance().get(type, slot);
                if (! edited.has_value())
                    return;

                edited->kind = newKind;
                if (ModelLibrary::instance().update(*edited))
                {
                    safe->setStatus(edited->name + " changed to " + newKind + ".", false);
                    safe->refresh();
                    if (safe->onModelChanged)
                        safe->onModelChanged(edited->id);
                }
                else
                {
                    safe->setStatus("Could not save " + edited->name + ".", StatusKind::error);
                    safe->refresh();
                }
            });
    }

    bool ModelLibraryPanel::pasteSpiceCard(const juce::String& cardText)
    {
        UserModel parsed;
        juce::StringArray ignored;
        juce::String error;

        if (! parseSpiceModelCard(cardText, parsed, ignored, error))
        {
            setStatus(error, StatusKind::error);
            return false;
        }

        if (parsed.type != shownType)
            showType(parsed.type);

        // Store ALL recognised values (including hidden non-BASIC ones) at full double precision.
        newRow->pendingValues = parsed.parameters;
        newRow->draftText.clear();
        newRow->description.clear();
        pendingIgnored = ignored;
        newRow->name.setText(parsed.name, juce::dontSendNotification);
        newRow->kindBox.setSelectedItemIndex(juce::jmax(0, getModelKinds(parsed.type).indexOf(parsed.kind)),
                                             juce::dontSendNotification);
        newRow->updateActiveParameterFields(false);

        int hiddenSetCount = 0;
        const auto defaults = getDefaultSpiceValues(parsed.type);

        for (const auto& parameter : getSpiceParameters(parsed.type))
        {
            if (! isParameterActiveForKind(parsed.type, parsed.kind, parameter.name))
                continue;

            const auto found = parsed.parameters.find(parameter.name);
            if (auto* field = newRow->valueField(parameter.name))
            {
                if (found != parsed.parameters.end())
                    field->setText(formatSpiceValue(found->second, parameter.getUnit()), juce::dontSendNotification);
                else
                    field->clear();
            }
            else if (found != parsed.parameters.end())
            {
                const auto defIt = defaults.find(parameter.name);
                if (defIt == defaults.end() || ! juce::approximatelyEqual(found->second, defIt->second))
                    ++hiddenSetCount;
            }
        }

        auto msg = "Pasted " + parsed.name;
        if (hiddenSetCount > 0)
            msg << " with " << hiddenSetCount << " extra parameter" << (hiddenSetCount == 1 ? "" : "s");
        msg << ". Click ADD to save.";

        if (! ignored.isEmpty())
            msg << " Ignored " << ignored.joinIntoString(", ") << ".";

        setStatus(msg, ignored.isEmpty() ? StatusKind::info : StatusKind::warning);
        return true;
    }

    bool ModelLibraryPanel::addNewModel()
    {
        storeAuthor();

        const auto nameText = newRow->name.getText().trim();
        if (nameText.startsWithIgnoreCase(".model") || nameText.startsWithIgnoreCase(".subckt"))
        {
            pasteSpiceCard(nameText);
            return false; // Populated the row only; user reviews and clicks ADD.
        }

        UserModel model;
        model.type = shownType;
        model.name = nameText;
        model.description = newRow->description.getText().trim();
        model.kind = newRow->getKind();
        model.author = ModelLibrary::instance().getAuthor();

        if (model.name.isEmpty())
        {
            setStatus("Enter a model name.", StatusKind::error);
            return false;
        }

        // Start from defaults, overlay full-precision pasted values (visible AND hidden),
        // then apply any visible fields the user edited manually.
        model.parameters = getDefaultSpiceValues(shownType);
        for (const auto& [key, val] : newRow->pendingValues)
            model.parameters[key] = val;

        juce::StringArray warnings;

        for (const auto& parameter : getSpiceParameters(shownType))
        {
            if (! isParameterActiveForKind(shownType, model.kind, parameter.name))
                continue;

            auto* field = newRow->valueField(parameter.name);
            bool hasText = false;
            juce::String typed;

            if (field != nullptr)
            {
                hasText = true;
                typed = field->getText().trim();
            }
            else if (const auto it = newRow->draftText.find(parameter.name); it != newRow->draftText.end())
            {
                hasText = true;
                typed = it->second.trim();
            }

            if (! hasText)
            {
                // Hidden parameter never shown since paste/clear: keep pasted/default value and check soft range.
                if (const auto found = model.parameters.find(parameter.name); found != model.parameters.end())
                    if (const auto w = checkSpiceSoftRange(parameter, found->second); w.isNotEmpty())
                        warnings.add(w);
                continue;
            }

            const auto pendingIt = newRow->pendingValues.find(parameter.name);
            const bool hasPending = pendingIt != newRow->pendingValues.end();

            if (typed.isEmpty())
            {
                model.parameters[parameter.name] = parameter.defaultValue;
                continue;
            }

            // Preserve full double precision when the field still matches the pasted formatted text.
            if (hasPending && typed == formatSpiceValue(pendingIt->second, parameter.getUnit()))
            {
                if (const auto w = checkSpiceSoftRange(parameter, model.parameters[parameter.name]); w.isNotEmpty())
                    warnings.add(w);
                continue;
            }

            double value = 0.0;
            juce::String error;

            if (! parseValidatedParameter(parameter, typed, value, error))
            {
                setStatus(error, StatusKind::error);
                return false;
            }

            if (const auto w = checkSpiceSoftRange(parameter, value); w.isNotEmpty())
                warnings.add(w);

            model.parameters[parameter.name] = value;
        }

        const auto id = ModelLibrary::instance().add(model);

        if (id.isEmpty())
        {
            setStatus("Could not add " + model.name + ".", StatusKind::error);
            return false;
        }

        const auto ignoredNote = pendingIgnored;
        pendingIgnored.clear();
        newRow->clear();
        refresh();

        if (! warnings.isEmpty() || ! ignoredNote.isEmpty())
        {
            juce::String msg = model.name + " added.";
            if (! warnings.isEmpty())
                msg << " " << warnings.joinIntoString(", ") << ".";
            if (! ignoredNote.isEmpty())
                msg << " Ignored " << ignoredNote.joinIntoString(", ") << ".";
            setStatus(msg, StatusKind::warning);
        }
        else
        {
            setStatus(model.name + " added to your library.", StatusKind::info);
        }

        if (onModelChanged)
            onModelChanged(id);

        return true;
    }

    bool ModelLibraryPanel::duplicateRow(const Row& row)
    {
        storeAuthor();

        auto copy = row.getKind() == RowKind::factory ? UserModel::duplicateOf(shownType, row.getFactoryIndex())
                                                      : row.getModel().duplicated();
        copy.name = ModelLibrary::instance().uniqueCopyName(shownType, copy.name);
        copy.author = ModelLibrary::instance().getAuthor();

        const auto id = ModelLibrary::instance().add(copy);

        if (id.isEmpty())
        {
            setStatus("Could not duplicate this model.", true);
            return false;
        }

        scheduleRefresh();
        setStatus(copy.name + " added to your library.", false);

        if (onModelChanged)
            onModelChanged(id);

        return true;
    }

    bool ModelLibraryPanel::duplicateFactoryModel(int factoryIndex)
    {
        for (auto* row : rows)
            if (row->getKind() == RowKind::factory && row->getFactoryIndex() == factoryIndex)
                return duplicateRow(*row);

        return false;
    }

    bool ModelLibraryPanel::duplicateModel(const juce::String& modelId)
    {
        if (auto* row = findRow(modelId))
            return duplicateRow(*row);

        return false;
    }

    juce::String ModelLibraryPanel::copySpiceCardForRow(const Row& row)
    {
        const bool isFactory = row.getKind() == RowKind::factory;
        const auto card = isFactory ? formatFactorySpiceCard(shownType, row.getFactoryIndex())
                                    : formatSpiceCard(row.getModel());
        if (card.isEmpty())
            return {};

        const auto displayName = isFactory ? getModelName(shownType, row.getFactoryIndex())
                                           : row.getModel().name;
        const auto activeKind = isFactory ? getFactoryModelKind(shownType, row.getFactoryIndex())
                                          : row.getModel().kind;

        juce::SystemClipboard::copyTextToClipboard(card);
        setStatus("Copied SPICE " + juce::String(usesSpiceSubcircuit(shownType, activeKind) ? ".subckt" : ".model")
                      + " for " + displayName + ".",
                  StatusKind::info);
        return card;
    }

    juce::String ModelLibraryPanel::copyFactorySpiceCard(int factoryIndex)
    {
        for (auto* row : rows)
            if (row->getKind() == RowKind::factory && row->getFactoryIndex() == factoryIndex)
                return copySpiceCardForRow(*row);

        return {};
    }

    juce::String ModelLibraryPanel::copyModelSpiceCard(const juce::String& modelId)
    {
        if (auto* row = findRow(modelId))
            return copySpiceCardForRow(*row);

        return {};
    }

    juce::ComboBox* ModelLibraryPanel::getLibraryKindBox(const juce::String& modelId)
    {
        if (auto* row = findRow(modelId); row != nullptr && row->getKind() == RowKind::library)
            return &row->getKindBox();

        return nullptr;
    }

    juce::TextEditor* ModelLibraryPanel::getLibraryField(const juce::String& modelId, const juce::String& column)
    {
        if (auto* row = findRow(modelId); row != nullptr && row->getKind() == RowKind::library)
            return row->fieldFor(column);

        return nullptr;
    }

    void ModelLibraryPanel::commitLibraryField(const juce::String& modelId, const juce::String& column)
    {
        if (auto* row = findRow(modelId); row != nullptr && row->getKind() == RowKind::library)
            row->commit(column);
    }

    bool ModelLibraryPanel::removeModel(const juce::String& modelId)
    {
        const int libSlot = ModelLibrary::instance().findLibrarySlot(shownType, modelId);
        const auto model = ModelLibrary::instance().get(shownType, libSlot);

        if (! model.has_value() || ! ModelLibrary::instance().remove(shownType, modelId))
        {
            if (model.has_value())
                setStatus("Could not remove " + model->name + ".", StatusKind::error);
            return false;
        }

        eraseDraftsForSlot(shownType, libSlot);
        scheduleRefresh();
        setStatus(model->name + " removed from your library. Open sheets keep their copy.", false);

        if (onModelChanged)
            onModelChanged(modelId);

        return true;
    }

    bool ModelLibraryPanel::isSlotPendingAdd(ElementType type, int slot) const
    {
        const std::pair<ElementType, int> key { type, slot };
        return std::find(pendingAddedSlots.begin(), pendingAddedSlots.end(), key) != pendingAddedSlots.end();
    }

    void ModelLibraryPanel::reportSheetKeepFailure(const UserModel& model)
    {
        if (const auto* bad = model.findInvalidValue())
            setStatus("Cannot add " + model.name + ". " + describeSpiceRange(*bad) + ".", StatusKind::error);
        else
            setStatus("Could not add " + model.name + ".", StatusKind::error);
    }

    bool ModelLibraryPanel::keepModel(const juce::String& modelId)
    {
        const auto model = lookupSheetModel(modelId);

        if (! model.has_value())
            return false;

        if (! ModelLibrary::instance().keep(shownType, modelId))
        {
            reportSheetKeepFailure(*model);
            return false;
        }

        scheduleRefresh();
        setStatus(model->name + " added to your library.", StatusKind::info);

        if (onModelChanged)
            onModelChanged(modelId);

        return true;
    }

    bool ModelLibraryPanel::keepSlot(int slot)
    {
        auto& library = ModelLibrary::instance();
        const auto model = library.get(shownType, slot);

        if (! model.has_value())
            return false;

        if (! library.keepSlot(shownType, slot))
        {
            // If the library already holds this exact id with identical simulation values
            // (e.g. edited to match after the sheet loaded), re-link the sheet to that slot.
            const int existingLibSlot = library.findLibrarySlot(shownType, model->id);
            if (existingLibSlot >= 0 && ! library.differsFromLibrary(shownType, slot))
            {
                const auto libModel = library.get(shownType, existingLibSlot);
                const auto libName = libModel.has_value() ? libModel->name : model->name;

                if (onSheetModelAdded)
                    onSheetModelAdded(shownType, slot, model->id);

                scheduleRefresh();
                setStatus(libName + " already matches your library.", StatusKind::info);

                if (onModelChanged)
                    onModelChanged(model->id);

                return true;
            }

            reportSheetKeepFailure(*model);
            return false;
        }

        scheduleRefresh();
        setStatus(model->name + " added to your library.", StatusKind::info);

        if (onModelChanged)
            onModelChanged(model->id);

        return true;
    }

    bool ModelLibraryPanel::addFromSheetSlot(int slot)
    {
        auto& library = ModelLibrary::instance();
        const auto newId = library.addCopyFromSheetSlot(shownType, slot);

        if (newId.isEmpty())
        {
            setStatus("Could not add this model.", true);
            return false;
        }

        const int newSlot = library.findLibrarySlot(shownType, newId);
        const auto added = library.get(shownType, newSlot);
        const auto addedName = added.has_value() ? added->name : juce::String("Model");

        if (onSheetModelAdded)
            onSheetModelAdded(shownType, slot, newId);

        scheduleRefresh();
        setStatus(addedName + " added to your library.", StatusKind::info);

        if (onModelChanged)
            onModelChanged(newId);

        return true;
    }

    int ModelLibraryPanel::countRows(RowKind kind) const
    {
        int count = 0;

        for (const auto* row : rows)
            if (row->getKind() == kind)
                ++count;

        return count;
    }

    void ModelLibraryPanel::changeListenerCallback(juce::ChangeBroadcaster*)
    {
        refresh();

        if (! authorField.hasKeyboardFocus(true))
            authorField.setText(ModelLibrary::instance().getAuthor(), juce::dontSendNotification);
    }

    //==========================================================================
    void ModelLibraryPanel::paint(juce::Graphics& g)
    {
        g.fillAll(Theme::phPage());

        // The title in the top bar, over a hairline.
        Ui::text(g, "MODEL LIBRARY", topBar.toFloat().withTrimmedLeft(static_cast<float>(Ui::Space::outer)),
                 Ui::spaced(Ui::bold(8.0f), 1.6f), Theme::phInk());
        g.setColour(Theme::phRule());
        g.fillRect(topBar.getX(), topBar.getBottom() - 1, topBar.getWidth(), 1);

        // The type list on the tile, ruled off from the table.
        g.setColour(Theme::phTile());
        g.fillRect(typeList);
        g.setColour(Theme::phRule());
        g.fillRect(typeList.getRight(), typeList.getY(), 1, typeList.getHeight());

        // The new row's band and both rows of titles, on the tile.
        g.setColour(Theme::phTile());
        g.fillRect(newRowHolder.getBounds());
        g.fillRect(newRowTitlesHolder.getBounds());
        g.fillRect(headerHolder.getBounds());

        // The status bar under the table: tinted softly for warnings/errors, with an
        // indicator dot and label aligned on the exact interior vertical centre using
        // real cap height (not the font's full ascent/descent box).
        const auto barColour = statusKind == StatusKind::error   ? Theme::danger()
                             : statusKind == StatusKind::warning ? Theme::warning()
                                                                 : Theme::phDim();
        g.setColour(Theme::phTile());
        g.fillRect(statusArea);
        if (statusKind != StatusKind::info)
        {
            g.setColour(barColour.withAlpha(statusKind == StatusKind::error ? 0.08f : 0.07f));
            g.fillRect(statusArea);
        }
        g.setColour(Theme::phRule());
        g.fillRect(statusArea.getX(), statusArea.getY(), statusArea.getWidth(), 1);

        const auto inner = statusArea.withTrimmedTop(1).toFloat();
        const float midY = inner.getCentreY();
        const float leftX = inner.getX() + static_cast<float>(Ui::Space::outer);
        const float rightX = inner.getRight() - static_cast<float>(Ui::Space::outer);

        constexpr float dotSize = 5.0f;
        const juce::Rectangle<float> dot { leftX, midY - dotSize * 0.5f, dotSize, dotSize };
        g.setColour(statusKind == StatusKind::info ? Theme::phDim().withAlpha(0.55f) : barColour);
        g.fillEllipse(dot);

        const float textX = dot.getRight() + 8.0f;
        const float maxTextWidth = juce::jmax(0.0f, rightX - textX);
        drawCapCentredText(g, Ui::medium(9.5f), status, textX, midY,
                           statusKind == StatusKind::info ? Theme::phDim() : barColour,
                           false, maxTextWidth);
    }

    void ModelLibraryPanel::paintOverChildren(juce::Graphics& g)
    {
        // Its edges, as BENCH's: a rule along the top, the bottom and the sheet's side.
        g.setColour(Theme::phRule());
        g.fillRect(0, 0, getWidth(), 1);
        g.fillRect(0, getHeight() - 1, getWidth(), 1);
        g.fillRect(0, 0, 1, getHeight());
    }

    void ModelLibraryPanel::resized()
    {
        auto area = getLocalBounds().reduced(1);

        topBar = area.removeFromTop(topBarHeight);
        {
            auto bar = topBar.withTrimmedRight(Ui::Space::outer / 2);
            closeButton.setBounds(bar.removeFromRight(topBarHeight - 8).withSizeKeepingCentre(topBarHeight - 12, topBarHeight - 12));
            bar.removeFromRight(Ui::Space::gutter);
            moreColumnsButton.setBounds(bar.removeFromRight(58).withSizeKeepingCentre(58, 28));
            pasteButton.setBounds(bar.removeFromRight(62).withSizeKeepingCentre(62, 28));
            bar.removeFromRight(Ui::Space::gutter);

            // Leave room for the "MODEL LIBRARY" title so narrow panels never overlap it.
            constexpr int titleReserve = 148;
            const int available = juce::jmax(0, bar.getWidth() - titleReserve);
            const int fieldW = juce::jmin(170, juce::jmax(0, available - 70));
            const int captionW = available >= 70 ? 70 : 0;
            authorField.setBounds(bar.removeFromRight(fieldW).withSizeKeepingCentre(fieldW, 24));
            authorCaption.setBounds(bar.removeFromRight(captionW));
            authorField.setVisible(fieldW >= 60);
            authorCaption.setVisible(captionW > 0 && fieldW >= 60);
        }

        typeList = area.removeFromLeft(typeListWidth);
        {
            auto list = typeList;

            for (auto* button : typeButtons)
                button->setBounds(list.removeFromTop(typeRowHeight));
        }

        area.removeFromLeft(1);
        statusArea = area.removeFromBottom(statusHeight);
        tableArea = area;

        layOutTable();
    }

    void ModelLibraryPanel::layOutTable()
    {
        // The titles over the table; from the bottom, the new model's row and its titles.
        auto area = tableArea;
        const int x = -viewport->getViewPositionX();

        headerHolder.setBounds(area.removeFromTop(headerHeight));
        header->setTopLeftPosition(x, 0);

        newRowHolder.setBounds(area.removeFromBottom(newRowHeight + Ui::Space::cell));
        newRow->setTopLeftPosition(x, 0);

        newRowTitlesHolder.setBounds(area.removeFromBottom(headerHeight));
        newRowTitles->setTopLeftPosition(x, 0);

        viewport->setBounds(area);

        // A table narrower than its room runs its rules, its titles and its tile on to the
        // panel's edge rather than stopping where its last column does.
        const int width = filledWidth();

        for (auto* row : rows)
            row->setSize(width, row->getHeight());

        // The titles and the new row span the table's whole room, the vertical bar's column
        // too, so scrolled to the far right they still run on to the panel's edge.
        const int spanned = width + viewport->getScrollBarThickness();

        for (auto* titles : { header.get(), newRowTitles.get() })
            titles->setSize(spanned, titles->getHeight());

        newRow->setSize(spanned, newRowHeight);
        table->setSize(width, table->getHeight());
    }

    void ModelLibraryPanel::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
    {
        // A wheel over the column titles, the new row or the status line scrolls the table,
        // as one over the rows does: they are the table's, and scroll with it.
        if (e.getEventRelativeTo(this).x >= tableArea.getX()
            && viewport->useMouseWheelMoveIfNeeded(e, wheel))
            return;

        juce::Component::mouseWheelMove(e, wheel);
    }

    bool ModelLibraryPanel::keyPressed(const juce::KeyPress& key)
    {
        if (key == juce::KeyPress::escapeKey)
        {
            if (onClose)
                onClose();

            return true;
        }

        return false;
    }

    void ModelLibraryPanel::visibilityChanged()
    {
        if (! isVisible())
            dismissPrompt();
    }

    void ModelLibraryPanel::lookAndFeelChanged()
    {
        styleField(authorField, false);
        authorField.setTextToShowWhenEmpty("Your name", Theme::phDim());
        authorCaption.setColour(juce::Label::textColourId, Theme::phDim());
        newRow->applyColours();
        builtFor.clear();
        const auto cols = columns();
        header->setColumns(cols);
        newRowTitles->setColumns(cols);
        refresh();
        repaint();
    }
} // namespace Celine
