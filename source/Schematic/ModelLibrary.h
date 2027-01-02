#pragma once

#include "SpiceParameters.h"

#include <array>
#include <optional>

/** The user's own models: SPICE cards for the semiconductors (supportsLibraryModels()),
    typed into the Library panel, kept on this machine and carried by every sheet that uses
    one.

    **Where they live.** One file per machine, beside the preset folder's settings
    (`ModelLibrary::fileBeside()`), never in a document: a library describes the machine,
    as the preset folder does. A sheet carries a copy of each library model it uses (its
    `MODELS` child, written by Schematic::toValueTree()), so it builds wherever it is
    opened.

    **Ids.** `author:name:hash`, worked out once, when the model is made, and never again:
    renaming a model is a display change, and every sheet that names it still finds it. The
    `celine:` prefix is the factory's and never minted here.

    **In memory, a model is a slot.** `Element::modelIndex` stays an index: the factory's
    models first, then this process's slots for the type, so index `factoryCount + slot`
    is slot `slot`. Slots only ever grow, for the life of the process: a model deleted from
    the library stays in its slot as a sheet's model, so a part already using it keeps its
    index and its values, and the sheet still carries it when saved. Two kinds of slot:

    - **library**: in the file, editable in the panel, offered in every part's dropdown;
    - **sheet**: brought in by a sheet that carries a model this machine's library lacks.
      Read-only, used by the parts that name it, and kept into the library only when
      somebody says so (`keep()`), from the panel. A sheet restored by a host must never
      write to the library on its own, and nothing about whether it plays depends on it.

    When the library and a sheet both have an id with different values, the sheet plays from
    its own snapshot: opening an old sheet never silently alters its sound. From the panel,
    the user can add the sheet's copy to their library as a separate model without overwriting
    the existing library entry.

    Thread-safe: hosts restore state on other threads and BENCH builds on its own. Every
    read copies out under the lock. */
namespace SchematicModel
{
    /** One user model. */
    struct UserModel
    {
        ElementType type = ElementType::Diode;

        /** `author:name:hash`. Fixed when the model is made. */
        juce::String id;

        /** The part number shown in the dropdown and under the part. */
        juce::String name;

        /** A few words for the inspector, as the factory's descriptions. May be empty. */
        juce::String description;

        /** Who made it, as they wrote their name. */
        juce::String author;

        /** What is not a number (getModelKinds()): a diode's symbol, a transistor's polarity
            and whether it is a Darlington pair, a FET's channel. Also its group, which is what
            polarity and symbols are read from everywhere. */
        juce::String kind;

        /** The card, by SPICE name. A name missing takes its default. */
        SpiceValues parameters;

        /** A factory model as a library model: its kind, its figures and its description,
            named "<name> copy". Not yet in the library: no id. */
        static UserModel duplicateOf(ElementType type, int factoryIndex);

        /** A copy of this one to put in the library, named "<name> copy", with no id. */
        UserModel duplicated() const;

        /** Whether the card holds anything the build refuses. */
        const SpiceParameter* findInvalidValue() const { return findInvalidSpiceValue(type, parameters); }

        /** Deterministic 16-char hex hash of the model's simulation identity (`type`, `kind`,
            and exact IEEE-754 parameter bits). Used to detect when a sheet's embedded copy
            differs from the library's version of the same id. */
        juce::String contentHash() const;

        /** Legacy 15-digit decimal hash used by sheets saved before exact IEEE-754 hashing.
            Retained solely so older `.celsch` files still match their embedded `modelHash`. */
        juce::String legacyContentHash() const;

        /** Exact simulation identity match (`type`, `kind`, and all canonical parameter values,
            normalising `-0.0` to `+0.0` and filling omitted known parameters with defaults). */
        bool sameSimulationAs(const UserModel& other) const;

        /** Everything but the id the same. */
        bool sameAs(const UserModel& other) const;

        /** As a `MODEL` tree, which the file and a sheet's MODELS child both hold. */
        juce::ValueTree toValueTree() const;

        /** False for a tree that is not a usable model: no id, a `celine:` id, a type with no
            library models, or no name. A kind the type has not is its first. */
        static bool fromValueTree(const juce::ValueTree& tree, UserModel& out);
    };

    /** A fresh `author:name:hash`: each part lower case, spaces as hyphens, nothing but
        letters, digits, `-`, `.` and `_`; an empty author is "anonymous". */
    juce::String makeUserModelId(const juce::String& author, const juce::String& name);

    /** The author part of a model id, for a message about a model nobody here has. */
    juce::String authorOfModelId(const juce::String& id);

    //==========================================================================
    class ModelLibrary : public juce::ChangeBroadcaster
    {
       public:
        enum class Origin
        {
            library,
            sheet
        };

        /** One per process. */
        static ModelLibrary& instance();

        /** The library file beside a settings file. */
        static juce::File fileBeside(const juce::File& settingsFile);

        /** Reads the library from `file` and writes it there from now on. Reading again from
            the file already in use is refreshFromDisk(). */
        void useFile(const juce::File& file);
        juce::File getFile() const;

        /** Merges in what another instance (another plugin format is another copy of this
            library) may have saved: new models added, changed ones updated, and models gone
            from the file kept as sheet models, since a part may still be using them. */
        void refreshFromDisk();

        /** Empties everything, slots included, and forgets the file. Tests only: indices
            held by parts become meaningless. */
        void resetForTesting(const juce::File& file = {});

        //======================================================================
        int getSlotCount(ElementType type) const;
        std::optional<UserModel> get(ElementType type, int slot) const;
        Origin getOrigin(ElementType type, int slot) const;

        /** The slot holding `id` (preferring a library slot when both a library model and a
            sheet snapshot share the id), or -1. */
        int find(ElementType type, const juce::String& id) const;

        /** The library slot holding `id`, or -1 if none. */
        int findLibrarySlot(ElementType type, const juce::String& id) const;

        /** True when `slot` is a sheet snapshot whose id also exists in the library with
            different simulation values (`contentHash()`). */
        bool differsFromLibrary(ElementType type, int slot) const;

        /** Returns a copy name for `baseName` that does not collide with existing library
            models of `type` (e.g. "X copy", "X copy 2", "X copy 3"). */
        juce::String uniqueCopyName(ElementType type, const juce::String& baseName) const;

        /** The number of library models of a type, without copying them. */
        int getLibraryModelCount(ElementType type) const;

        /** The library models of a type, in the order they were made. */
        std::vector<UserModel> getLibraryModels(ElementType type) const;

        /** The sheet models of a type: carried by a sheet, not in the library. */
        std::vector<UserModel> getSheetModels(ElementType type) const;

        //======================================================================
        /** Adds a model to the library: its id minted from its author and name, and saved.
            Returns the id, or empty when the model is refused (no name, a value out of
            range, a type without library models). */
        juce::String add(UserModel model);

        /** Changes a library model's name, description, kind or values, by id. The id, type
            and author never change. False for a sheet model or an unknown id, or a value out of
            range. */
        bool update(const UserModel& model);

        /** Takes a model out of the library. It stays as a sheet model while this process
            runs, so a part using it keeps working. */
        bool remove(ElementType type, const juce::String& id);

        /** A model a sheet carries: returns the library slot if the library has the same id
            with identical content hash, an existing sheet snapshot with identical content hash,
            or a new sheet snapshot slot so the sheet always plays from its own copy.
            Never writes the file. */
        int carry(const UserModel& model);

        /** Puts a sheet model into the library, as it is (by id, promoting the first matching
            sheet slot). Prefer keepSlot() when multiple snapshots may share an id. */
        bool keep(ElementType type, const juce::String& id);

        /** Puts the specific sheet slot into the library, as it is. Refuses (returns false)
            if a different library slot already holds that id in memory or on disk so an
            existing library entry is never silently overwritten. */
        bool keepSlot(ElementType type, int slot);

        /** Copies the specified sheet slot into the library as a brand new model (with a
            fresh id, and a unique copy name when the sheet model's name is already taken in
            the library). Returns the new id, or empty on failure. */
        juce::String addCopyFromSheetSlot(ElementType type, int slot);

        //======================================================================
        /** The name new models are made under. Kept in the library file. Returns false if
            saving failed (leaving the previous author unchanged). */
        juce::String getAuthor() const;
        bool setAuthor(const juce::String& author);

       private:
        ModelLibrary() = default;

        struct Slot
        {
            UserModel model;
            Origin origin = Origin::library;
        };

        /** Writes the library models and the author, performing a 3-way merge against disk
            if another instance modified the file since our last read/save. Refuses to
            overwrite an unreadable/corrupt file. When `rejectDiskKey` is non-empty and
            already exists on disk (not deleted locally), returns false without writing.
            Called with the lock held. */
        bool saveLocked(const juce::String& rejectDiskKey = {});

        /** Reads the file into the slots. Returns true if anything changed. Called with the lock held. */
        bool readLocked();

        std::vector<UserModel> getModelsWithOrigin(ElementType type, Origin origin) const;
        bool setOrigin(ElementType type, const juce::String& id, Origin from, Origin to);
        juce::String uniqueCopyNameLocked(ElementType type, const juce::String& baseName) const;
        juce::String addLocked(UserModel model);

        Slot* findLocked(ElementType type, const juce::String& id);
        Slot* findLibraryLocked(ElementType type, const juce::String& id);
        bool promoteMatchingSheetLocked(const UserModel& model);
        bool saveChangeLocked(const juce::String& key, bool isDelete, const juce::String& rejectDiskKey = {});

        mutable juce::CriticalSection lock;
        std::array<std::vector<Slot>, numElementTypes> slots;
        juce::File file;
        juce::String author;
        bool authorDirty = false;
        juce::StringArray baselineIds;
        juce::StringArray dirtyIds;
        juce::StringArray deletedIds;
    };
} // namespace SchematicModel
