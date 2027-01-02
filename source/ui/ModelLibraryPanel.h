#pragma once

#include "Icons.h"

#include "Lean.h"
#include "Schematic/ModelLibrary.h"

#include <CelineUI/Theme.h>

namespace Celine
{
    //==========================================================================
    /** The model library: the panel the palette's Library entry slides in from the window's
        right-hand edge, as BENCH's bench slides in (PluginEditor::placeLibrary()).

        Down its left, the part types that take a SPICE card (supportsLibraryModels()); on the
        right, a table of the chosen type's models, a column per parameter (SpiceParameters.h),
        and its kind (polarity, Darlington, a diode's symbol):

        - **Factory**: the table's models, with their own figures for each parameter. Read
          only.
        - **Your library**: the user's models (ModelLibrary), every cell but the author typed
          into or chosen; a value its parameter cannot take is refused and the cell put back.
          The cross takes the model out of the library.
        - **Not in your library**: models a sheet brought (or one just taken out), playing
          from the sheet's copy. Read only; ADD puts one into the library (keeping its id
          when absent, or adding a separate copy when the library already holds another
          version under that id).
        - **The last row**, pinned under the table, is a new model: a name, a kind, a
          description, and any values, the empty fields showing greyed the default they get.
          ADD, or Return in any of its fields, puts it in the library.

        Every row has a duplicate button: it puts a copy, "<name> copy", into the library, a
        factory model's to the bit, so a model of one's own can start from any other.

        It changes nothing on the sheet itself: an edit reaches the parts through the
        library, and the editor, told by onModelChanged, asks for a rebuild when the sheet
        uses the model. */
    /** A field of the library's. It lets go of its selection with the keyboard: a JUCE text
        box keeps drawing what was selected after it loses focus, so a field clicked into and
        then clicked away from stayed half lit. */
    class LibraryField : public juce::TextEditor
    {
       public:
        using juce::TextEditor::TextEditor;

        void focusLost(FocusChangeType cause) override
        {
            setHighlightedRegion({});
            juce::TextEditor::focusLost(cause);
        }
    };

    class ModelLibraryPanel : public juce::Component,
                              private juce::ChangeListener
    {
       public:
        ModelLibraryPanel();
        ~ModelLibraryPanel() override;

        /** The close button, or Escape. */
        std::function<void()> onClose;

        /** A model was added, edited, taken out or kept, by its id. */
        std::function<void(const juce::String& modelId)> onModelChanged;

        /** Returns the user model ids used by the currently open sheet (for destructive-edit
            warnings), read safely under `documentLock`. */
        std::function<juce::StringArray()> getOpenSheetModelIds;

        /** Returns the exact `(type, slot)` pairs referenced by the open sheet, so
            "Not in your library" shows only unsaved models/snapshots this sheet actually uses. */
        std::function<std::vector<std::pair<SchematicModel::ElementType, int>>()> getOpenSheetModelSlots;

        /** Called when a differing sheet snapshot is added to the library as a new model,
            so the host can re-point the open sheet's parts from the snapshot slot to the new
            library entry without changing their sound. */
        std::function<void(SchematicModel::ElementType, int sheetSlot, const juce::String& newModelId)> onSheetModelAdded;

        /** Called when the panel's preferred width changes (toggling BASIC / ALL columns). */
        std::function<void()> onPreferredWidthChanged;

        /** Dismisses any open destructive-action confirmation prompt. */
        void dismissPrompt();

        /** Collapses or expands non-core SPICE parameter columns without clearing NewRow. */
        void setShowAllParameters(bool showAll);
        bool isShowingAllParameters() const noexcept { return showAllParameters; }

        /** Parses a SPICE `.model` card into the new-model row (switching type if needed),
            preserving all recognised parameters — including hidden non-BASIC ones — at full
            double precision. */
        bool pasteSpiceCard(const juce::String& cardText);

        /** The types the panel lists, in its order. */
        static const std::vector<SchematicModel::ElementType>& getTypes();

        void showType(SchematicModel::ElementType type);
        SchematicModel::ElementType getShownType() const noexcept { return shownType; }

        /** Reads the library again and rebuilds the rows. The new row keeps what is typed in it. */
        void refresh();

        /** The width at which the widest type's table needs no sideways scrolling, whichever
            type is shown, so the panel never changes width with the type. */
        int getPreferredWidth() const;

        enum class StatusKind
        {
            info,
            warning,
            error
        };

        /** What the last action had to say: an error, a warning, a confirmation, or the hint. */
        const juce::String& getStatus() const noexcept { return status; }
        StatusKind getStatusKind() const noexcept { return statusKind; }
        bool isStatusError() const noexcept { return statusKind == StatusKind::error; }

        //======================================================================
        // The new row and the actions, as a click or a keystroke would. For tests.

        juce::TextEditor& getNewName();
        juce::TextEditor& getNewDescription();
        juce::ComboBox& getNewKind();

        /** The new row's field for a SPICE name, or null. */
        juce::TextEditor* getNewValueField(const juce::String& parameter);

        /** ADD. False, with the status saying why, when the row cannot be a model. */
        bool addNewModel();

        /** A library row's field: "NAME", "DESCRIPTION" or a SPICE name. Null when the id is
            not a library model of the shown type. */
        juce::TextEditor* getLibraryField(const juce::String& modelId, const juce::String& column);

        /** Commits a library row's field, as Return does. */
        void commitLibraryField(const juce::String& modelId, const juce::String& column);

        /** A library row's kind box, or null. */
        juce::ComboBox* getLibraryKindBox(const juce::String& modelId);

        /** A row's duplicate: a factory model's by index, a library or sheet model's by id. */
        bool duplicateFactoryModel(int factoryIndex);
        bool duplicateModel(const juce::String& modelId);

        /** Copies a row's SPICE `.model` or `.subckt` card to the clipboard and returns it. */
        juce::String copyFactorySpiceCard(int factoryIndex);
        juce::String copyModelSpiceCard(const juce::String& modelId);

        bool removeModel(const juce::String& modelId);
        bool keepModel(const juce::String& modelId);
        bool keepSlot(int slot);
        bool addFromSheetSlot(int slot);

        enum class RowKind
        {
            factory,
            library,
            sheet
        };

        int countRows(RowKind kind) const;

        //======================================================================
        void paint(juce::Graphics&) override;
        void paintOverChildren(juce::Graphics&) override;
        void resized() override;
        bool keyPressed(const juce::KeyPress&) override;
        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
        void lookAndFeelChanged() override;
        void visibilityChanged() override;

       private:
        class TypeButton;
        class Row;
        class NewRow;
        class Header;
        class TableViewport;
        class Table;

        void changeListenerCallback(juce::ChangeBroadcaster*) override;

        void setStatus(const juce::String& text, bool isError);
        void setStatus(const juce::String& text, StatusKind kind);
        void storeAuthor();
        void scheduleRefresh();
        Row* findRow(const juce::String& modelId) const;
        std::optional<SchematicModel::UserModel> lookupLibraryModel(const juce::String& modelId) const;
        std::optional<SchematicModel::UserModel> lookupSheetModel(const juce::String& modelId) const;
        void eraseDraftsForSlot(SchematicModel::ElementType type, int slot);
        bool duplicateRow(const Row& row);
        juce::String copySpiceCardForRow(const Row& row);
        void showHint();
        void layOutTable();

        /** The columns of the shown type: name, base, description, author, one per parameter,
            and the action. */
        struct Column
        {
            juce::String title, tooltip, key;
            int width = 0;
            const SchematicModel::SpiceParameter* parameter = nullptr;
        };

        std::vector<Column> columns() const;
        std::vector<Column> columnsFor(SchematicModel::ElementType type) const;
        int tableWidthFor(SchematicModel::ElementType type) const;
        int tableWidth() const;

        /** The table's width, or the room's when that is wider. */
        int filledWidth() const;

        bool isModelUsedByOpenSheet(const juce::String& modelId) const;
        bool isSlotPendingAdd(SchematicModel::ElementType type, int slot) const;
        void reportSheetKeepFailure(const SchematicModel::UserModel& model);
        void confirmRemoveModel(const juce::String& modelId);
        void confirmKindChange(const juce::String& modelId, const juce::String& newKind);

        SchematicModel::ElementType shownType = SchematicModel::ElementType::Diode;
        bool showAllParameters = false;

        juce::String status;
        StatusKind statusKind = StatusKind::info;

        juce::Rectangle<int> topBar, typeList, statusArea, tableArea;

        juce::Label authorCaption;
        /** Keeps the icons' tinted copies while the panel is (Icons.h). */
        Icons::Keeper icons;

        LibraryField authorField;
        Ui::PaintedButton pasteButton { "Paste SPICE model" };
        Ui::PaintedButton moreColumnsButton { "Toggle all parameters" };
        Ui::PaintedButton closeButton { "Close the library" };
        juce::Component::SafePointer<juce::DocumentWindow> confirmPrompt;

        juce::OwnedArray<TypeButton> typeButtons;
        /** Clips the column titles over the table to its width as they scroll sideways with it. */
        juce::Component headerHolder;
        std::unique_ptr<Header> header;
        std::unique_ptr<TableViewport> viewport;
        std::unique_ptr<Table> table;
        juce::OwnedArray<Row> rows;
        std::unique_ptr<NewRow> newRow;

        /** Holds the new row under the table, always in view, moved sideways with it. */
        juce::Component newRowHolder;

        /** The column titles again, over the new row, whose empty fields they name. */
        juce::Component newRowTitlesHolder;
        std::unique_ptr<Header> newRowTitles;

        /** The section headings' places in the table, and their words. */
        std::vector<std::pair<int, juce::String>> headings;

        /** The rows' ids and kinds when they were built: a change of it rebuilds them, any
            other change only rewrites what they show. */
        juce::StringArray builtFor;

        /** Tracks uncommitted inline edits in library rows across refreshes / BASIC <-> ALL toggles. */
        std::map<std::tuple<SchematicModel::ElementType, int, juce::String>, juce::String> pendingLibraryDrafts;

        /** Sheet slots whose ADD button already succeeded, kept disabled until refresh removes them. */
        std::vector<std::pair<SchematicModel::ElementType, int>> pendingAddedSlots;

        /** Ignored/rejected parameters from the last pasted `.model` card, reported again on ADD. */
        juce::StringArray pendingIgnored;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ModelLibraryPanel)
    };
} // namespace Celine
