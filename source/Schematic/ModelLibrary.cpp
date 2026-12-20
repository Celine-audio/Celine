#include "ModelLibrary.h"

namespace SchematicModel
{
    namespace
    {
        const juce::Identifier libraryTag { "MODELLIBRARY" };
        const juce::Identifier modelTag { "MODEL" };
        const juce::Identifier cardTag { "SPICE" };

        /** Lower case, spaces as hyphens, nothing an id may not hold: the factory's ids are
            written this way, and `|`, `;`, `:` and spaces would break the records or the
            id's own parts. */
        juce::String idPart(const juce::String& text)
        {
            juce::String part;

            for (const auto c : text.trim().toLowerCase())
            {
                if (juce::CharacterFunctions::isLetterOrDigit(c) && c < 128)
                    part += juce::String::charToString(c);
                else if (c == '-' || c == '.' || c == '_')
                    part += juce::String::charToString(c);
                else if (juce::CharacterFunctions::isWhitespace(c) && ! part.endsWithChar('-'))
                    part += "-";
            }

            return part.trimCharactersAtEnd("-");
        }

        /** A number from a tree: a double in memory, its text once it has been through XML. */
        bool readNumber(const juce::var& value, double& out)
        {
            const auto text = value.toString().trim();
            const bool isNumber = value.isDouble() || value.isInt() || value.isInt64()
                               || (text.containsOnly("0123456789.+-eE") && text.containsAnyOf("0123456789"));

            if (! isNumber)
                return false;

            out = static_cast<double>(value);
            return std::isfinite(out);
        }
    } // namespace

    //==========================================================================
    UserModel UserModel::duplicateOf(ElementType type, int factoryIndex)
    {
        UserModel model;
        model.type = type;
        model.name = getModelName(type, factoryIndex) + " copy";
        model.description = getModelDescription(type, factoryIndex);
        model.kind = getFactoryModelKind(type, factoryIndex);
        model.parameters = getFactorySpiceValues(type, factoryIndex);
        return model;
    }

    UserModel UserModel::duplicated() const
    {
        auto copy = *this;
        copy.id.clear();
        copy.author.clear();
        copy.name = name + " copy";
        return copy;
    }

    bool UserModel::sameAs(const UserModel& other) const
    {
        return type == other.type && name == other.name && description == other.description
            && author == other.author && kind == other.kind && parameters == other.parameters;
    }

    juce::ValueTree UserModel::toValueTree() const
    {
        juce::ValueTree tree(modelTag);
        tree.setProperty("type", static_cast<int>(type), nullptr);
        tree.setProperty("id", id, nullptr);
        tree.setProperty("name", name, nullptr);

        if (description.isNotEmpty())
            tree.setProperty("description", description, nullptr);

        tree.setProperty("author", author, nullptr);
        tree.setProperty("kind", kind, nullptr);

        // One property per value, under its SPICE name. Every name held is written, those this
        // build does not know included.
        juce::ValueTree card(cardTag);

        for (const auto& [parameter, value] : parameters)
            card.setProperty(juce::Identifier(parameter), value, nullptr);

        tree.appendChild(card, nullptr);
        return tree;
    }

    bool UserModel::fromValueTree(const juce::ValueTree& tree, UserModel& out)
    {
        if (! tree.hasType(modelTag))
            return false;

        const int type = tree.getProperty("type", -1);

        if (! juce::isPositiveAndBelow(type, numElementTypes)
            || ! supportsLibraryModels(static_cast<ElementType>(type)))
            return false;

        UserModel model;
        model.type = static_cast<ElementType>(type);
        model.id = tree.getProperty("id").toString().trim();
        model.name = tree.getProperty("name").toString().trim();
        model.description = tree.getProperty("description").toString();
        model.author = tree.getProperty("author").toString();
        model.kind = tree.getProperty("kind").toString();

        if (const auto kinds = getModelKinds(model.type); ! kinds.contains(model.kind))
            model.kind = kinds[0];

        // The factory's namespace is never a user model's: one claiming it would shadow a
        // shipped part, or be shadowed by one added later.
        if (model.id.isEmpty() || model.name.isEmpty() || model.id.startsWith("celine:")
            || model.id.containsAnyOf("|; "))
            return false;

        const auto card = tree.getChildWithName(cardTag);

        for (int p = 0; p < card.getNumProperties(); ++p)
        {
            const auto name = card.getPropertyName(p);

            if (double number = 0.0; readNumber(card.getProperty(name), number))
                model.parameters[name.toString().toUpperCase()] = number;
        }

        out = std::move(model);
        return true;
    }

    juce::String makeUserModelId(const juce::String& author, const juce::String& name)
    {
        auto who = idPart(author);
        if (who.isEmpty())
            who = "anonymous";

        auto what = idPart(name);
        if (what.isEmpty())
            what = "model";

        // Four bytes of randomness and the time: two models of one name by one author, even
        // on two machines, never share an id.
        auto& random = juce::Random::getSystemRandom();
        const auto seed = static_cast<juce::uint64>(juce::Time::currentTimeMillis())
                        ^ (static_cast<juce::uint64>(static_cast<juce::uint32>(random.nextInt())) << 20);
        const auto hash = juce::String::toHexString(static_cast<juce::int64>(seed ^ static_cast<juce::uint64>(random.nextInt64())))
                              .getLastCharacters(8)
                              .paddedLeft('0', 8);

        return who + ":" + what + ":" + hash;
    }

    juce::String authorOfModelId(const juce::String& id)
    {
        return id.containsChar(':') ? id.upToFirstOccurrenceOf(":", false, false) : juce::String();
    }

    //==========================================================================
    ModelLibrary& ModelLibrary::instance()
    {
        static ModelLibrary library;
        return library;
    }

    juce::File ModelLibrary::fileBeside(const juce::File& settingsFile)
    {
        return settingsFile.getSiblingFile(settingsFile.getFileNameWithoutExtension() + " models.xml");
    }

    void ModelLibrary::useFile(const juce::File& newFile)
    {
        bool changed = false;
        {
            const juce::ScopedLock guard(lock);

            if (file == newFile)
                return;

            file = newFile;
            fileStamp = {};
            changed = readLocked();
        }

        if (changed)
            sendChangeMessage();
    }

    juce::File ModelLibrary::getFile() const
    {
        const juce::ScopedLock guard(lock);
        return file;
    }

    void ModelLibrary::refreshFromDisk()
    {
        bool changed = false;
        {
            const juce::ScopedLock guard(lock);

            if (file == juce::File{} || ! file.existsAsFile())
                return;

            if (file.getLastModificationTime() == fileStamp)
                return;

            changed = readLocked();
        }

        if (changed)
            sendChangeMessage();
    }

    bool ModelLibrary::readLocked()
    {
        if (file == juce::File{} || ! file.existsAsFile())
            return false;

        fileStamp = file.getLastModificationTime();
        const auto xml = juce::XmlDocument::parse(file);

        if (xml == nullptr)
            return false;

        const auto tree = juce::ValueTree::fromXml(*xml);

        if (! tree.hasType(libraryTag))
            return false;

        bool changed = false;
        const auto newAuthor = tree.getProperty("author").toString();

        if (newAuthor != author)
        {
            author = newAuthor;
            changed = true;
        }

        std::array<juce::StringArray, numElementTypes> inFile;

        for (const auto& child : tree)
        {
            UserModel model;

            if (! UserModel::fromValueTree(child, model))
                continue;

            inFile[static_cast<size_t>(model.type)].add(model.id);

            if (auto* existing = findLocked(model.type, model.id))
            {
                if (existing->origin != Origin::library || ! existing->model.sameAs(model))
                {
                    existing->model = model;
                    existing->origin = Origin::library;
                    changed = true;
                }
            }
            else
            {
                slots[static_cast<size_t>(model.type)].push_back({model, Origin::library});
                changed = true;
            }
        }

        // Gone from the file: deleted by another instance. Kept as a sheet's model, since a
        // part here may be using it.
        for (size_t t = 0; t < slots.size(); ++t)
            for (auto& slot : slots[t])
                if (slot.origin == Origin::library && ! inFile[t].contains(slot.model.id))
                {
                    slot.origin = Origin::sheet;
                    changed = true;
                }

        return changed;
    }

    bool ModelLibrary::saveLocked() const
    {
        if (file == juce::File{})
            return false;

        juce::ValueTree tree(libraryTag);
        tree.setProperty("author", author, nullptr);

        for (const auto& typeSlots : slots)
            for (const auto& slot : typeSlots)
                if (slot.origin == Origin::library)
                    tree.appendChild(slot.model.toValueTree(), nullptr);

        if (! file.getParentDirectory().createDirectory())
            return false;

        if (const auto xml = tree.createXml())
            return xml->writeTo(file);

        return false;
    }

    void ModelLibrary::resetForTesting(const juce::File& newFile)
    {
        {
            const juce::ScopedLock guard(lock);

            for (auto& typeSlots : slots)
                typeSlots.clear();

            author.clear();
            file = newFile;
            fileStamp = {};
            readLocked();
        }

        sendChangeMessage();
    }

    //==========================================================================
    ModelLibrary::Slot* ModelLibrary::findLocked(ElementType type, const juce::String& id)
    {
        if (id.isEmpty())
            return nullptr;

        for (auto& slot : slots[static_cast<size_t>(type)])
            if (slot.model.id == id)
                return &slot;

        return nullptr;
    }

    int ModelLibrary::getSlotCount(ElementType type) const
    {
        const juce::ScopedLock guard(lock);
        return static_cast<int>(slots[static_cast<size_t>(type)].size());
    }

    std::optional<UserModel> ModelLibrary::get(ElementType type, int slot) const
    {
        const juce::ScopedLock guard(lock);
        const auto& typeSlots = slots[static_cast<size_t>(type)];

        if (! juce::isPositiveAndBelow(slot, static_cast<int>(typeSlots.size())))
            return std::nullopt;

        return typeSlots[static_cast<size_t>(slot)].model;
    }

    ModelLibrary::Origin ModelLibrary::getOrigin(ElementType type, int slot) const
    {
        const juce::ScopedLock guard(lock);
        const auto& typeSlots = slots[static_cast<size_t>(type)];

        if (! juce::isPositiveAndBelow(slot, static_cast<int>(typeSlots.size())))
            return Origin::sheet;

        return typeSlots[static_cast<size_t>(slot)].origin;
    }

    int ModelLibrary::find(ElementType type, const juce::String& id) const
    {
        const juce::ScopedLock guard(lock);
        const auto& typeSlots = slots[static_cast<size_t>(type)];

        for (size_t i = 0; i < typeSlots.size(); ++i)
            if (typeSlots[i].model.id == id)
                return static_cast<int>(i);

        return -1;
    }

    int ModelLibrary::getLibraryModelCount(ElementType type) const
    {
        const juce::ScopedLock guard(lock);
        int count = 0;

        for (const auto& slot : slots[static_cast<size_t>(type)])
            if (slot.origin == Origin::library)
                ++count;

        return count;
    }

    std::vector<UserModel> ModelLibrary::getModelsWithOrigin(ElementType type, Origin origin) const
    {
        const juce::ScopedLock guard(lock);
        std::vector<UserModel> models;

        for (const auto& slot : slots[static_cast<size_t>(type)])
            if (slot.origin == origin)
                models.push_back(slot.model);

        return models;
    }

    std::vector<UserModel> ModelLibrary::getLibraryModels(ElementType type) const
    {
        return getModelsWithOrigin(type, Origin::library);
    }

    std::vector<UserModel> ModelLibrary::getSheetModels(ElementType type) const
    {
        return getModelsWithOrigin(type, Origin::sheet);
    }

    //==========================================================================
    juce::String ModelLibrary::add(UserModel model)
    {
        model.name = model.name.trim();

        if (! supportsLibraryModels(model.type) || model.name.isEmpty() || model.findInvalidValue() != nullptr)
            return {};

        juce::String id;
        {
            const juce::ScopedLock guard(lock);

            if (model.author.isEmpty())
                model.author = author;

            if (const auto kinds = getModelKinds(model.type); ! kinds.contains(model.kind))
                model.kind = kinds[0];

            // Fresh ids practically never meet; drawn again if one does.
            do
                model.id = makeUserModelId(model.author, model.name);
            while (findLocked(model.type, model.id) != nullptr);

            slots[static_cast<size_t>(model.type)].push_back({model, Origin::library});
            if (saveLocked())
                fileStamp = file.getLastModificationTime();
            id = model.id;
        }

        sendChangeMessage();
        return id;
    }

    bool ModelLibrary::update(const UserModel& model)
    {
        auto normalised = model;
        normalised.name = normalised.name.trim();

        if (! supportsLibraryModels(normalised.type) || normalised.name.isEmpty() || normalised.findInvalidValue() != nullptr)
            return false;

        if (const auto kinds = getModelKinds(normalised.type); ! kinds.contains(normalised.kind))
            normalised.kind = kinds[0];

        {
            const juce::ScopedLock guard(lock);
            auto* slot = findLocked(normalised.type, normalised.id);

            if (slot == nullptr || slot->origin != Origin::library)
                return false;

            // The id, type and author stay as they were made.
            normalised.author = slot->model.author;

            if (slot->model.sameAs(normalised))
                return true;

            slot->model = std::move(normalised);
            if (saveLocked())
                fileStamp = file.getLastModificationTime();
        }

        sendChangeMessage();
        return true;
    }

    bool ModelLibrary::setOrigin(ElementType type, const juce::String& id, Origin from, Origin to)
    {
        {
            const juce::ScopedLock guard(lock);
            auto* slot = findLocked(type, id);

            if (slot == nullptr || slot->origin != from)
                return false;

            slot->origin = to;
            if (saveLocked())
                fileStamp = file.getLastModificationTime();
        }

        sendChangeMessage();
        return true;
    }

    bool ModelLibrary::remove(ElementType type, const juce::String& id)
    {
        return setOrigin(type, id, Origin::library, Origin::sheet);
    }

    int ModelLibrary::carry(const UserModel& model)
    {
        if (! supportsLibraryModels(model.type))
            return -1;

        int slot = -1;
        {
            const juce::ScopedLock guard(lock);
            auto& typeSlots = slots[static_cast<size_t>(model.type)];

            for (size_t i = 0; i < typeSlots.size(); ++i)
                if (typeSlots[i].model.id == model.id)
                    return static_cast<int>(i);

            typeSlots.push_back({model, Origin::sheet});
            slot = static_cast<int>(typeSlots.size()) - 1;
        }

        sendChangeMessage();
        return slot;
    }

    bool ModelLibrary::keep(ElementType type, const juce::String& id)
    {
        return setOrigin(type, id, Origin::sheet, Origin::library);
    }

    juce::String ModelLibrary::getAuthor() const
    {
        const juce::ScopedLock guard(lock);
        return author;
    }

    void ModelLibrary::setAuthor(const juce::String& newAuthor)
    {
        const juce::ScopedLock guard(lock);

        if (author == newAuthor.trim())
            return;

        author = newAuthor.trim();
        if (saveLocked())
            fileStamp = file.getLastModificationTime();
    }

    //==========================================================================
    // Element.h's window on the slots.

    bool findUserModelSummary(ElementType type, int slot, UserModelSummary& out)
    {
        const auto model = ModelLibrary::instance().get(type, slot);

        if (! model.has_value())
            return false;

        out.id = model->id;
        out.name = model->name;
        out.description = model->description;
        out.author = model->author;
        out.group = model->kind;
        return true;
    }

    int findUserModelSlot(ElementType type, const juce::String& id)
    {
        return ModelLibrary::instance().find(type, id);
    }
} // namespace SchematicModel
