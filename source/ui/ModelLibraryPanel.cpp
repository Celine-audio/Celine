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
        constexpr int statusHeight = 30;
        constexpr int cellInset = 2;
        constexpr int actionColumnWidth = 88;
        constexpr int nameColumnWidth = 128;
        constexpr int kindColumnWidth = 118;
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
                errorOut = "\"" + typed + "\" is not a value " + juce::String(parameter.name) + " can read.";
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
            if (type == ElementType::Diode)      return "Diodes";
            if (type == ElementType::Transistor) return "BJTs";
            if (type == ElementType::Jfet)       return "JFETs";
            if (type == ElementType::Mosfet)     return "MOSFETs";
            return getElementInfo(type).name;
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

        /** A word in a small field: ADD, KEEP. */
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
            Ui::text(g, word, box, Ui::spaced(Ui::bold(7.0f), 1.0f), filled ? Theme::text() : Theme::phInk(),
                     juce::Justification::centred);
        }
    } // namespace

    //==========================================================================
    class ModelLibraryPanel::TypeButton : public juce::Button
    {
       public:
        explicit TypeButton(ElementType t) : juce::Button(typeTitle(t)), type(t)
        {
            setTooltip(typeTitle(t));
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
            Ui::text(g, typeTitle(type), area.withTrimmedLeft(4.0f), Ui::medium(10.5f),
                     selected ? Theme::phInk() : Theme::phDim());
            Ui::text(g, juce::String(count), countArea.withTrimmedRight(12.0f), Ui::mono(7.4f), Theme::phDim(),
                     juce::Justification::centredRight);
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
        Row(ModelLibraryPanel& p, RowKind k, std::vector<Column> cols, UserModel m, int factory)
            : panel(p), kind(k), columns(std::move(cols)), model(std::move(m)), factoryIndex(factory)
        {
            setWantsKeyboardFocus(false);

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
                    field->onReturnKey = [this, key = column.key] { commit(key); };
                    field->onFocusLost = [this, key = column.key] { commit(key); };
                    field->onEscapeKey = [this, key = column.key] { revert(key); };
                    addAndMakeVisible(field);
                }

                fillKinds(kindBox, model.type);
                kindBox.setTooltip("What it is: its polarity and its symbol");
                kindBox.onChange = [this] { commitKind(); };
                addAndMakeVisible(kindBox);

                other.setTooltip("Take out of the library");
                other.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
                {
                    drawCross(g, area, Theme::danger(), down ? 0.7f : hovered ? 1.0f : 0.8f);
                };
                other.onClick = [this] { panel.removeModel(model.id); };
                addAndMakeVisible(other);
            }
            else if (kind == RowKind::sheet)
            {
                other.setTooltip("Keep in the library");
                other.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
                {
                    drawWordButton(g, area, "KEEP", false, hovered, down);
                };
                other.onClick = [this] { panel.keepModel(model.id); };
                addAndMakeVisible(other);
            }

            duplicate.setTooltip("Duplicate into the library");
            duplicate.painter = [](juce::Graphics& g, juce::Rectangle<float> area, bool hovered, bool down)
            {
                drawDuplicate(g, area, Theme::phInk(), down ? 0.6f : hovered ? 1.0f : 0.7f);
            };
            duplicate.onClick = [this] { panel.duplicateRow(*this); };
            addAndMakeVisible(duplicate);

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

        /** Shows a model's figures, leaving a field being typed into alone. */
        void show(const UserModel& shown)
        {
            model = shown;

            for (auto* field : fields)
                if (! field->hasKeyboardFocus(true))
                    field->setText(textFor(field->getName()), juce::dontSendNotification);

            if (kind == RowKind::library)
                kindBox.setSelectedItemIndex(juce::jmax(0, getModelKinds(model.type).indexOf(model.kind)), juce::dontSendNotification);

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

            // Clicking into a formatted cell and leaving without changing it must not overwrite
            // the full-precision stored double with its 4-significant-figure display text.
            if (typed == textFor(key))
                return;

            if (key == nameKey)
            {
                if (typed.isEmpty())
                {
                    revert(key);
                    panel.setStatus("A model needs a name.", true);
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
                panel.setStatus("Could not save changes to " + model.name + ".", true);

            field->setText(textFor(key), juce::dontSendNotification);
        }

        void revert(const juce::String& key)
        {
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
                    // Two equal halves: duplicate in the left on every row, so the duplicates
                    // line up down the table, and what is particular to the row in the right.
                    auto actions = cell.reduced(cellInset, 0);
                    duplicate.setBounds(actions.removeFromLeft(actions.getWidth() / 2));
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
            int x = 0;

            for (const auto& column : columns)
            {
                const auto cell = juce::Rectangle<int>(x, 0, column.width, getHeight());
                x += column.width;

                if (fieldFor(column.key) != nullptr || column.key == actionKey
                    || (column.key == kindKey && kind == RowKind::library))
                    continue;

                const bool numeric = column.parameter != nullptr;
                const bool dim = column.key == kindKey || column.key == authorKey || column.key == descriptionKey;
                cellText(g, textFor(column.key), cell, numeric ? valueFont() : nameFont(), dim ? Theme::phDim() : ink);
            }
        }

       private:
        void commitKind()
        {
            auto edited = model;
            edited.kind = kindBox.getText();
            store(edited);
        }

        bool store(const UserModel& edited)
        {
            if (edited.sameAs(model))
                return true;

            if (! ModelLibrary::instance().update(edited))
                return false;

            model = edited;
            panel.setStatus(model.name + " changed.", false);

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
        mutable std::optional<SpiceValues> factoryFigures;

        juce::OwnedArray<juce::TextEditor> fields;
        juce::ComboBox kindBox { "Kind" };
        Ui::PaintedButton duplicate { "Duplicate model" }, other { "Model action" };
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

            name.setTooltip("New model's name");
            description.setTooltip("New model's description");

            kindBox.setTooltip("What it is: its polarity and its symbol");
            addAndMakeVisible(kindBox);

            add.setTooltip("Add to the library");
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
                addAndMakeVisible(field);
            }

            fillKinds(kindBox, type);
            name.clear();
            description.clear();
            applyColours();
            resized();
        }

        void clear()
        {
            name.clear();
            description.clear();

            for (auto* field : values)
                field->clear();
        }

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
        static const std::vector<ElementType> types { ElementType::Diode, ElementType::Transistor,
                                                      ElementType::Jfet, ElementType::Mosfet };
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
        authorField.setTooltip("Your name, in the ids of the models you make");
        authorField.setTextToShowWhenEmpty("Your name", Theme::phDim());
        authorField.setText(ModelLibrary::instance().getAuthor(), juce::dontSendNotification);
        authorField.onReturnKey = [this] { storeAuthor(); };
        authorField.onFocusLost = [this] { storeAuthor(); };
        addAndMakeVisible(authorField);

        closeButton.setTooltip("Close the library (Escape)");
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
        // A field that has the keyboard as the panel goes would commit into half a panel.
        authorField.onFocusLost = nullptr;
        ModelLibrary::instance().removeChangeListener(this);
    }

    //==========================================================================
    std::vector<ModelLibraryPanel::Column> ModelLibraryPanel::columns() const
    {
        return columnsFor(shownType);
    }

    std::vector<ModelLibraryPanel::Column> ModelLibraryPanel::columnsFor(ElementType type)
    {
        // The actions first, where they are in view however far the parameters run.
        std::vector<Column> list {
            { {}, {}, actionKey, actionColumnWidth, nullptr },
            { "NAME", "Part number", nameKey, nameColumnWidth, nullptr },
            { "KIND", "What it is: its polarity and its symbol", kindKey, kindColumnWidth, nullptr },
            { "DESCRIPTION", "A few words for the inspector", descriptionKey, descriptionColumnWidth, nullptr },
            { "AUTHOR", "Who made it", authorKey, authorColumnWidth, nullptr },
        };

        for (const auto& parameter : getSpiceParameters(type))
        {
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

    int ModelLibraryPanel::tableWidthFor(ElementType type)
    {
        return fixedColumnsWidth + static_cast<int>(getSpiceParameters(type).size()) * parameterColumnWidth;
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
        viewport->setViewPosition(0, 0);
        builtFor.clear();
        refresh();
        showHint();
    }

    void ModelLibraryPanel::refresh()
    {
        auto& library = ModelLibrary::instance();
        const auto mine = library.getLibraryModels(shownType);
        const auto brought = library.getSheetModels(shownType);

        // Counts on the type list: every model a part of that type can be.
        for (auto* button : typeButtons)
        {
            button->count = getFactoryModelCount(button->type)
                          + library.getLibraryModelCount(button->type);
            button->repaint();
        }

        juce::StringArray signature { juce::String(static_cast<int>(shownType)) };
        for (const auto& model : mine)
            signature.add("L" + model.id);
        for (const auto& model : brought)
            signature.add("S" + model.id);

        // The same rows in the same order: only what they show changes, so a field being typed
        // into keeps the keyboard.
        if (signature == builtFor && ! rows.isEmpty())
        {
            size_t libIdx = 0, sheetIdx = 0;

            for (auto* row : rows)
            {
                if (row->getKind() == RowKind::library && libIdx < mine.size())
                    row->show(mine[libIdx++]);
                else if (row->getKind() == RowKind::sheet && sheetIdx < brought.size())
                    row->show(brought[sheetIdx++]);
            }

            return;
        }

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

        const auto addRow = [&](RowKind kind, UserModel model, int factoryIndex)
        {
            auto* row = rows.add(new Row(*this, kind, cols, std::move(model), factoryIndex));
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
            addRow(RowKind::factory, model, i);
        }

        addHeading("YOUR LIBRARY");

        for (const auto& model : mine)
            addRow(RowKind::library, model, -1);

        if (! brought.empty())
        {
            addHeading("NOT IN YOUR LIBRARY");

            for (const auto& model : brought)
                addRow(RowKind::sheet, model, -1);
        }

        table->setSize(table->getWidth(), y);

        // Now that the rows' height is known: size rows, titles, and new row once.
        layOutTable();
        table->repaint();
    }

    //==========================================================================
    void ModelLibraryPanel::setStatus(const juce::String& text, bool isError)
    {
        status = text;
        statusIsError = isError;
        repaint(statusArea);
    }

    void ModelLibraryPanel::showHint()
    {
        setStatus("Factory models are read only: duplicate one to start from it, or type a model "
                  "of your own in the last row, where a value left empty takes SPICE's default.", false);
    }

    juce::TextEditor& ModelLibraryPanel::getNewName() { return newRow->name; }
    juce::TextEditor& ModelLibraryPanel::getNewDescription() { return newRow->description; }
    juce::ComboBox& ModelLibraryPanel::getNewKind() { return newRow->kindBox; }
    juce::TextEditor* ModelLibraryPanel::getNewValueField(const juce::String& parameter) { return newRow->valueField(parameter); }

    void ModelLibraryPanel::storeAuthor()
    {
        ModelLibrary::instance().setAuthor(authorField.getText());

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

    std::optional<UserModel> ModelLibraryPanel::lookupModel(const juce::String& modelId) const
    {
        const auto slot = ModelLibrary::instance().find(shownType, modelId);
        return ModelLibrary::instance().get(shownType, slot);
    }

    bool ModelLibraryPanel::addNewModel()
    {
        storeAuthor();

        UserModel model;
        model.type = shownType;
        model.name = newRow->name.getText().trim();
        model.description = newRow->description.getText().trim();
        model.kind = newRow->getKind();
        model.author = ModelLibrary::instance().getAuthor();

        if (model.name.isEmpty())
        {
            setStatus("Name the model first.", true);
            return false;
        }

        // The defaults, then whatever was typed over them.
        model.parameters = getDefaultSpiceValues(shownType);

        for (const auto& parameter : getSpiceParameters(shownType))
        {
            auto* field = newRow->valueField(parameter.name);
            const auto typed = field != nullptr ? field->getText().trim() : juce::String();

            if (typed.isEmpty())
                continue;

            double value = 0.0;
            juce::String error;

            if (! parseValidatedParameter(parameter, typed, value, error))
            {
                setStatus(error, true);
                return false;
            }

            model.parameters[parameter.name] = value;
        }

        const auto id = ModelLibrary::instance().add(model);

        if (id.isEmpty())
        {
            setStatus("The model could not be added.", true);
            return false;
        }

        newRow->clear();
        refresh();
        setStatus(model.name + " added to your library.", false);

        if (onModelChanged)
            onModelChanged(id);

        return true;
    }

    bool ModelLibraryPanel::duplicateRow(const Row& row)
    {
        auto copy = row.getKind() == RowKind::factory ? UserModel::duplicateOf(shownType, row.getFactoryIndex())
                                                      : row.getModel().duplicated();
        copy.author = ModelLibrary::instance().getAuthor();

        const auto id = ModelLibrary::instance().add(copy);

        if (id.isEmpty())
        {
            setStatus("The model could not be duplicated.", true);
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
        const auto model = lookupModel(modelId);

        if (! model.has_value() || ! ModelLibrary::instance().remove(shownType, modelId))
            return false;

        scheduleRefresh();
        setStatus(model->name + " taken out of your library. Sheets using it still carry it; KEEP puts it back.", false);

        if (onModelChanged)
            onModelChanged(modelId);

        return true;
    }

    bool ModelLibraryPanel::keepModel(const juce::String& modelId)
    {
        const auto model = lookupModel(modelId);

        if (! model.has_value() || ! ModelLibrary::instance().keep(shownType, modelId))
            return false;

        scheduleRefresh();
        setStatus(model->name + " is in your library.", false);

        if (onModelChanged)
            onModelChanged(modelId);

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

        // The status under the table.
        g.setColour(Theme::phRule());
        g.fillRect(statusArea.getX(), statusArea.getY(), statusArea.getWidth(), 1);
        g.setFont(Ui::mono(7.0f));
        g.setColour(statusIsError ? Theme::warning() : Theme::phDim());
        g.drawText(status, statusArea.withTrimmedLeft(Ui::Space::outer).withTrimmedRight(Ui::Space::outer),
                   juce::Justification::centredLeft, true);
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
            authorField.setBounds(bar.removeFromRight(170).withSizeKeepingCentre(170, 24));
            authorCaption.setBounds(bar.removeFromRight(70));
        }

        typeList = area.removeFromLeft(typeListWidth);
        {
            auto list = typeList.withTrimmedTop(Ui::Space::inner);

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

    void ModelLibraryPanel::lookAndFeelChanged()
    {
        styleField(authorField, false);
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
