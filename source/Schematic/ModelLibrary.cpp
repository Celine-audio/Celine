#include "ModelLibrary.h"

#include <cerrno>
#include <cstdlib>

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

        /** Canonical per-type model key for baseline/dirty/deleted tracking so a diode and
            a transistor sharing the same crafted id never interfere with each other. */
        juce::String modelKey(ElementType type, const juce::String& id)
        {
            return juce::String(static_cast<int>(type)) + ":" + id;
        }

        /** A number from a tree: a double in memory, its text once it has been through XML.
            Strictly rejects partial/malformed text such as "1.2.3", "1e", or "abc". */
        bool readNumber(const juce::var& value, double& out)
        {
            if (value.isDouble() || value.isInt() || value.isInt64())
            {
                out = static_cast<double>(value);
                return std::isfinite(out);
            }

            if (! value.isString())
                return false;

            const auto text = value.toString().trim();
            if (text.isEmpty())
                return false;

            const auto* start = text.toRawUTF8();
            char* end = nullptr;
            errno = 0;
            const double parsed = std::strtod(start, &end);

            if (end == start || *end != '\0' || errno == ERANGE || ! std::isfinite(parsed))
                return false;

            out = parsed;
            return true;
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

    juce::String UserModel::contentHash() const
    {
        // FNV-1a 64-bit over canonical type, kind, and sorted parameters.
        // Defaults are filled for omitted known parameters, -0.0 is normalised to +0.0,
        // and values are formatted to 13 significant digits so JUCE's 16-digit XML
        // serialisation round-trips with generous margin without producing false diffs.
        juce::uint64 h = 14695981039346656037ULL;
        const auto mixBytes = [&h] (const void* data, size_t size)
        {
            const auto* bytes = static_cast<const unsigned char*> (data);
            for (size_t i = 0; i < size; ++i)
            {
                h ^= bytes[i];
                h *= 1099511628211ULL;
            }
        };
        const auto mixSep = [&mixBytes] ()
        {
            const unsigned char sep = 0x1f;
            mixBytes(&sep, 1);
        };
        const auto mixStr = [&mixBytes, &mixSep] (const juce::String& s)
        {
            const auto utf8 = s.toRawUTF8();
            mixBytes(utf8, std::strlen(utf8));
            mixSep();
        };
        const auto mixVal = [&mixStr] (double v)
        {
            if (v == 0.0)
                v = 0.0; // normalise -0.0 to +0.0

            char buf[32] = {};
            std::snprintf(buf, sizeof(buf), "%.16e", v);

            // Normalise decimal separator in case a host altered LC_NUMERIC.
            for (char* p = buf; *p != '\0'; ++p)
                if (*p == ',')
                    *p = '.';

            mixStr(juce::String(buf));
        };

        mixStr(juce::String(static_cast<int>(type)));
        mixStr(kind);

        // Canonical known parameters (missing keys take their defaults).
        juce::StringArray seen;
        for (const auto& parameter : getSpiceParameters(type))
        {
            const juce::String paramName(parameter.name);
            seen.add(paramName);
            const auto found = parameters.find(paramName);
            mixStr(paramName);
            mixVal(found != parameters.end() ? found->second : parameter.defaultValue);
        }

        // Preserve any extra/unknown parameters saved by newer builds (std::map is sorted).
        for (const auto& [key, val] : parameters)
        {
            if (seen.contains(key))
                continue;
            mixStr(key);
            mixVal(val);
        }

        return juce::String::toHexString(static_cast<juce::int64>(h)).paddedLeft('0', 16);
    }

    bool UserModel::sameAs(const UserModel& other) const
    {
        return type == other.type && name == other.name && description == other.description
            && author == other.author && kind == other.kind && contentHash() == other.contentHash();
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
        model.author = tree.getProperty("author").toString().trim();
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
        else if (who == "celine")
            who = "celine-user"; // Reserve the `celine:` prefix exclusively for factory models.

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
            baselineIds.clear();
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
            changed = readLocked();
        }

        if (changed)
            sendChangeMessage();
    }

    bool ModelLibrary::readLocked()
    {
        if (file == juce::File{} || ! file.existsAsFile())
            return false;

        const auto xml = juce::XmlDocument::parse(file);

        if (xml == nullptr)
            return false;

        const auto tree = juce::ValueTree::fromXml(*xml);

        if (! tree.hasType(libraryTag))
            return false;

        bool changed = false;

        if (! authorDirty)
        {
            const auto newAuthor = tree.getProperty("author").toString();
            if (newAuthor != author)
            {
                author = newAuthor;
                changed = true;
            }
        }

        juce::StringArray newBaseline;
        std::array<juce::StringArray, numElementTypes> inFile;

        for (const auto& child : tree)
        {
            UserModel model;

            if (! UserModel::fromValueTree(child, model))
                continue;

            const auto key = modelKey(model.type, model.id);

            // Consistent with saveLocked(): keep the first occurrence of a duplicate (type, id).
            if (inFile[static_cast<size_t>(model.type)].contains(model.id))
                continue;

            newBaseline.addIfNotAlreadyThere(key);
            inFile[static_cast<size_t>(model.type)].add(model.id);

            // Preserve local unsaved edits/deletions if a prior save failed.
            if (dirtyIds.contains(key) || deletedIds.contains(key))
                continue;

            const auto hash = model.contentHash();

            if (auto* existing = findLibraryLocked(model.type, model.id))
            {
                if (! existing->model.sameAs(model))
                {
                    existing->model = model;
                    changed = true;
                }
            }
            else
            {
                // Promote any matching Origin::sheet slot (exact id + contentHash) rather
                // than pushing a duplicate library slot.
                Slot* matchingSheet = nullptr;
                for (auto& slot : slots[static_cast<size_t>(model.type)])
                {
                    if (slot.origin == Origin::sheet && slot.model.id == model.id
                        && slot.model.contentHash() == hash)
                    {
                        matchingSheet = &slot;
                        break;
                    }
                }

                if (matchingSheet != nullptr)
                {
                    matchingSheet->model = model;
                    matchingSheet->origin = Origin::library;
                    changed = true;
                }
                else
                {
                    slots[static_cast<size_t>(model.type)].push_back({model, Origin::library});
                    changed = true;
                }
            }
        }

        // Gone from the file: deleted by another instance. Kept as a sheet's model, since a
        // part here may be using it (skipping local unsaved dirtyIds).
        for (size_t t = 0; t < slots.size(); ++t)
            for (auto& slot : slots[t])
                if (slot.origin == Origin::library
                    && ! dirtyIds.contains(modelKey(static_cast<ElementType>(t), slot.model.id))
                    && ! inFile[t].contains(slot.model.id))
                {
                    slot.origin = Origin::sheet;
                    changed = true;
                }

        baselineIds = std::move(newBaseline);
        return changed;
    }

    bool ModelLibrary::saveLocked(const juce::String& rejectDiskKey)
    {
        if (file == juce::File{})
            return false;

        // 3-way merge-on-save: read disk first when present, refuse to overwrite an
        // unreadable/corrupt file, adopt concurrent disk changes for untouched ids,
        // and drop untouched local ids removed on disk.
        std::vector<UserModel> diskModels;
        juce::StringArray diskKeys;
        juce::String diskAuthor = author;
        bool hasDiskTree = false;

        if (file.existsAsFile())
        {
            const auto diskXml = juce::XmlDocument::parse(file);
            if (diskXml == nullptr)
                return false;

            const auto diskTree = juce::ValueTree::fromXml(*diskXml);
            if (! diskTree.hasType(libraryTag))
                return false;

            hasDiskTree = true;
            diskAuthor = diskTree.getProperty("author").toString();

            for (const auto& child : diskTree)
            {
                UserModel diskModel;
                if (UserModel::fromValueTree(child, diskModel))
                {
                    const auto key = modelKey(diskModel.type, diskModel.id);
                    if (diskKeys.contains(key))
                        continue; // Keep the first occurrence, matching readLocked().
                    diskKeys.add(key);
                    diskModels.push_back(std::move(diskModel));
                }
            }
        }

        if (rejectDiskKey.isNotEmpty() && diskKeys.contains(rejectDiskKey) && ! deletedIds.contains(rejectDiskKey))
            return false;

        if (hasDiskTree && ! authorDirty)
            author = diskAuthor;

        juce::ValueTree tree(libraryTag);
        tree.setProperty("author", author, nullptr);

        juce::StringArray writtenKeys;
        juce::StringArray mergedBaseline;

        // 1. Walk disk models in order: drop locally deleted ones, write local dirty edits
        //    in-place so editing a model never shuffles library order, and adopt untouched disk state.
        if (hasDiskTree)
        {
            for (const auto& diskModel : diskModels)
            {
                const auto key = modelKey(diskModel.type, diskModel.id);
                if (deletedIds.contains(key) || writtenKeys.contains(key))
                    continue;

                if (dirtyIds.contains(key))
                {
                    if (auto* local = findLibraryLocked(diskModel.type, diskModel.id))
                    {
                        writtenKeys.add(key);
                        mergedBaseline.add(key);
                        tree.appendChild(local->model.toValueTree(), nullptr);
                    }
                    continue;
                }

                writtenKeys.add(key);
                mergedBaseline.add(key);
                tree.appendChild(diskModel.toValueTree(), nullptr);

                // Keep in-memory slots aligned with accepted disk state.
                if (auto* existing = findLibraryLocked(diskModel.type, diskModel.id))
                {
                    existing->model = diskModel;
                }
                else
                {
                    bool promoted = false;
                    const auto hash = diskModel.contentHash();
                    for (auto& slot : slots[static_cast<size_t>(diskModel.type)])
                    {
                        if (slot.origin == Origin::sheet && slot.model.id == diskModel.id
                            && slot.model.contentHash() == hash)
                        {
                            slot.model = diskModel;
                            slot.origin = Origin::library;
                            promoted = true;
                            break;
                        }
                    }
                    if (! promoted)
                        slots[static_cast<size_t>(diskModel.type)].push_back({diskModel, Origin::library});
                }
            }
        }

        // 2. Write local library models that are dirty (or absent from baseline when no disk file).
        for (size_t t = 0; t < slots.size(); ++t)
        {
            const auto type = static_cast<ElementType>(t);
            for (auto& slot : slots[t])
            {
                if (slot.origin != Origin::library)
                    continue;

                const auto key = modelKey(type, slot.model.id);
                if (writtenKeys.contains(key))
                    continue;

                // Untouched model that existed in baseline but is now gone from disk -> deleted by another instance.
                if (hasDiskTree && ! dirtyIds.contains(key) && baselineIds.contains(key) && ! diskKeys.contains(key))
                {
                    slot.origin = Origin::sheet;
                    continue;
                }

                writtenKeys.add(key);
                mergedBaseline.add(key);
                tree.appendChild(slot.model.toValueTree(), nullptr);
            }
        }

        if (! file.getParentDirectory().createDirectory())
            return false;

        if (const auto xml = tree.createXml())
        {
            if (xml->writeTo(file))
            {
                baselineIds = std::move(mergedBaseline);
                dirtyIds.clear();
                deletedIds.clear();
                authorDirty = false;
                return true;
            }
        }

        return false;
    }

    void ModelLibrary::resetForTesting(const juce::File& newFile)
    {
        {
            const juce::ScopedLock guard(lock);

            for (auto& typeSlots : slots)
                typeSlots.clear();

            author.clear();
            authorDirty = false;
            baselineIds.clear();
            dirtyIds.clear();
            deletedIds.clear();
            file = newFile;
            readLocked();
        }

        sendChangeMessage();
    }

    //==========================================================================
    ModelLibrary::Slot* ModelLibrary::findLibraryLocked(ElementType type, const juce::String& id)
    {
        if (id.isEmpty())
            return nullptr;

        for (auto& slot : slots[static_cast<size_t>(type)])
            if (slot.origin == Origin::library && slot.model.id == id)
                return &slot;

        return nullptr;
    }

    ModelLibrary::Slot* ModelLibrary::findLocked(ElementType type, const juce::String& id)
    {
        if (id.isEmpty())
            return nullptr;

        if (auto* lib = findLibraryLocked(type, id))
            return lib;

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
        int fallback = -1;

        for (size_t i = 0; i < typeSlots.size(); ++i)
        {
            if (typeSlots[i].model.id == id)
            {
                if (typeSlots[i].origin == Origin::library)
                    return static_cast<int>(i);

                if (fallback < 0)
                    fallback = static_cast<int>(i);
            }
        }

        return fallback;
    }

    int ModelLibrary::findLibrarySlot(ElementType type, const juce::String& id) const
    {
        const juce::ScopedLock guard(lock);
        const auto& typeSlots = slots[static_cast<size_t>(type)];

        for (size_t i = 0; i < typeSlots.size(); ++i)
            if (typeSlots[i].origin == Origin::library && typeSlots[i].model.id == id)
                return static_cast<int>(i);

        return -1;
    }

    bool ModelLibrary::differsFromLibrary(ElementType type, int slot) const
    {
        const juce::ScopedLock guard(lock);
        const auto& typeSlots = slots[static_cast<size_t>(type)];

        if (! juce::isPositiveAndBelow(slot, static_cast<int>(typeSlots.size())))
            return false;

        const auto& target = typeSlots[static_cast<size_t>(slot)];
        if (target.origin != Origin::sheet)
            return false;

        const auto targetHash = target.model.contentHash();

        for (const auto& candidate : typeSlots)
            if (candidate.origin == Origin::library && candidate.model.id == target.model.id)
                return candidate.model.contentHash() != targetHash;

        return false;
    }

    juce::String ModelLibrary::uniqueCopyName(ElementType type, const juce::String& baseName) const
    {
        const juce::ScopedLock guard(lock);
        return uniqueCopyNameLocked(type, baseName);
    }

    juce::String ModelLibrary::uniqueCopyNameLocked(ElementType type, const juce::String& baseName) const
    {
        // Strip trailing " copy" or " copy N" (repeatedly, e.g. "Foo copy 2 copy") so
        // repeated duplicates number cleanly as "Foo copy", "Foo copy 2", "Foo copy 3".
        auto stem = baseName.trim();
        for (;;)
        {
            const int copyPos = stem.lastIndexOfIgnoreCase(" copy");
            if (copyPos <= 0)
                break;

            const auto tail = stem.substring(copyPos + 5);
            if (tail.isEmpty() || (tail.startsWithChar(' ') && tail.trim().containsOnly("0123456789")))
                stem = stem.substring(0, copyPos).trim();
            else
                break;
        }

        if (stem.isEmpty())
            stem = "Model";

        const auto& typeSlots = slots[static_cast<size_t>(type)];
        auto taken = [&typeSlots] (const juce::String& candidate)
        {
            for (const auto& s : typeSlots)
                if (s.origin == Origin::library && s.model.name.equalsIgnoreCase(candidate))
                    return true;
            return false;
        };

        auto first = stem + " copy";
        if (! taken(first))
            return first;

        for (int n = 2;; ++n)
        {
            auto next = stem + " copy " + juce::String(n);
            if (! taken(next))
                return next;
        }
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
    juce::String ModelLibrary::addLocked(UserModel model)
    {
        model.name = model.name.trim();

        if (! supportsLibraryModels(model.type) || model.name.isEmpty() || model.findInvalidValue() != nullptr)
            return {};

        if (model.author.isEmpty())
            model.author = author;

        if (const auto kinds = getModelKinds(model.type); ! kinds.contains(model.kind))
            model.kind = kinds[0];

        // Fresh ids practically never meet; drawn again if one does.
        do
            model.id = makeUserModelId(model.author, model.name);
        while (model.id.startsWith("celine:") || model.id.containsAnyOf("|; ")
               || findLocked(model.type, model.id) != nullptr);

        const auto key = modelKey(model.type, model.id);
        const auto prevDirty = dirtyIds;
        const auto prevDeleted = deletedIds;
        auto& typeSlots = slots[static_cast<size_t>(model.type)];
        const size_t prevCount = typeSlots.size();

        typeSlots.push_back({model, Origin::library});
        dirtyIds.addIfNotAlreadyThere(key);
        deletedIds.removeString(key);

        if (! saveLocked())
        {
            typeSlots.resize(prevCount);
            dirtyIds = prevDirty;
            deletedIds = prevDeleted;
            return {};
        }

        return model.id;
    }

    juce::String ModelLibrary::add(UserModel model)
    {
        juce::String id;
        {
            const juce::ScopedLock guard(lock);
            id = addLocked(std::move(model));
        }

        if (id.isNotEmpty())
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
            auto* slot = findLibraryLocked(normalised.type, normalised.id);

            if (slot == nullptr)
                return false;

            // The id, type and author stay as they were made.
            normalised.author = slot->model.author;

            if (slot->model.sameAs(normalised))
                return true;

            const auto key = modelKey(normalised.type, normalised.id);
            const auto prevModel = slot->model;
            const auto prevDirty = dirtyIds;
            const auto prevDeleted = deletedIds;

            slot->model = std::move(normalised);
            dirtyIds.addIfNotAlreadyThere(key);
            deletedIds.removeString(key);

            if (! saveLocked())
            {
                // Re-lookup in case saveLocked() reallocated slots before failing.
                if (auto* restored = findLibraryLocked(prevModel.type, prevModel.id))
                    restored->model = prevModel;
                dirtyIds = prevDirty;
                deletedIds = prevDeleted;
                return false;
            }
        }

        sendChangeMessage();
        return true;
    }

    bool ModelLibrary::setOrigin(ElementType type, const juce::String& id, Origin from, Origin to)
    {
        {
            const juce::ScopedLock guard(lock);
            auto& typeSlots = slots[static_cast<size_t>(type)];
            Slot* slot = from == Origin::library ? findLibraryLocked(type, id) : findLocked(type, id);

            if (slot == nullptr || slot->origin != from)
                return false;

            if (to == Origin::library && (slot->model.name.trim().isEmpty() || slot->model.findInvalidValue() != nullptr))
                return false;

            const size_t slotIndex = static_cast<size_t>(slot - typeSlots.data());
            const auto key = modelKey(type, id);
            const auto prevDirty = dirtyIds;
            const auto prevDeleted = deletedIds;

            slot->origin = to;
            if (to == Origin::library)
            {
                dirtyIds.addIfNotAlreadyThere(key);
                deletedIds.removeString(key);
            }
            else
            {
                deletedIds.addIfNotAlreadyThere(key);
                dirtyIds.removeString(key);
            }

            if (! saveLocked(to == Origin::library ? key : juce::String{}))
            {
                // Index rather than pointer: saveLocked() may append to typeSlots before failing.
                typeSlots[slotIndex].origin = from;
                dirtyIds = prevDirty;
                deletedIds = prevDeleted;
                return false;
            }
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
        if (! supportsLibraryModels(model.type) || model.id.isEmpty() || model.name.trim().isEmpty()
            || model.id.startsWith("celine:") || model.id.containsAnyOf("|; "))
            return -1;

        const auto hash = model.contentHash();
        int slot = -1;
        {
            const juce::ScopedLock guard(lock);
            auto& typeSlots = slots[static_cast<size_t>(model.type)];

            // 1. Exact id + contentHash match with the library wins.
            for (size_t i = 0; i < typeSlots.size(); ++i)
                if (typeSlots[i].origin == Origin::library
                    && typeSlots[i].model.id == model.id
                    && typeSlots[i].model.contentHash() == hash)
                    return static_cast<int>(i);

            // 2. Reuse an existing identical sheet snapshot if already loaded.
            for (size_t i = 0; i < typeSlots.size(); ++i)
                if (typeSlots[i].origin == Origin::sheet
                    && typeSlots[i].model.id == model.id
                    && typeSlots[i].model.contentHash() == hash)
                    return static_cast<int>(i);

            // 3. Otherwise keep the sheet's own snapshot so opening an old sheet never silently
            //    changes its tone when the library copy was edited later (or belongs to another id).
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

    bool ModelLibrary::keepSlot(ElementType type, int slotIndex)
    {
        {
            const juce::ScopedLock guard(lock);
            auto& typeSlots = slots[static_cast<size_t>(type)];

            if (! juce::isPositiveAndBelow(slotIndex, static_cast<int>(typeSlots.size())))
                return false;

            auto& slot = typeSlots[static_cast<size_t>(slotIndex)];
            if (slot.origin == Origin::library)
                return false;

            if (slot.model.name.trim().isEmpty() || slot.model.findInvalidValue() != nullptr)
                return false;

            // Never silently overwrite an existing library entry sharing this id.
            for (const auto& other : typeSlots)
                if (&other != &slot && other.origin == Origin::library && other.model.id == slot.model.id)
                    return false;

            const auto key = modelKey(type, slot.model.id);
            const auto prevDirty = dirtyIds;
            const auto prevDeleted = deletedIds;

            slot.origin = Origin::library;
            dirtyIds.addIfNotAlreadyThere(key);
            deletedIds.removeString(key);

            if (! saveLocked(key))
            {
                slots[static_cast<size_t>(type)][static_cast<size_t>(slotIndex)].origin = Origin::sheet;
                dirtyIds = prevDirty;
                deletedIds = prevDeleted;
                return false;
            }
        }

        sendChangeMessage();
        return true;
    }

    juce::String ModelLibrary::addCopyFromSheetSlot(ElementType type, int slotIndex)
    {
        juce::String newId;
        {
            const juce::ScopedLock guard(lock);
            const auto& typeSlots = slots[static_cast<size_t>(type)];

            if (! juce::isPositiveAndBelow(slotIndex, static_cast<int>(typeSlots.size())))
                return {};

            const auto& slot = typeSlots[static_cast<size_t>(slotIndex)];
            if (slot.origin != Origin::sheet)
                return {};

            auto copy = slot.model;
            copy.id = {};
            copy.name = copy.name.trim();

            bool nameTaken = false;
            for (const auto& existing : typeSlots)
                if (existing.origin == Origin::library && existing.model.name.equalsIgnoreCase(copy.name))
                {
                    nameTaken = true;
                    break;
                }

            if (nameTaken)
                copy.name = uniqueCopyNameLocked(type, copy.name);

            newId = addLocked(std::move(copy));
        }

        if (newId.isNotEmpty())
            sendChangeMessage();
        return newId;
    }

    juce::String ModelLibrary::getAuthor() const
    {
        const juce::ScopedLock guard(lock);
        return author;
    }

    bool ModelLibrary::setAuthor(const juce::String& newAuthor)
    {
        {
            const juce::ScopedLock guard(lock);
            const auto trimmed = newAuthor.trim();

            if (author == trimmed)
                return true;

            const auto prevAuthor = author;
            const bool prevDirty = authorDirty;
            author = trimmed;
            authorDirty = true;

            if (! saveLocked())
            {
                author = prevAuthor;
                authorDirty = prevDirty;
                return false;
            }
        }

        sendChangeMessage();
        return true;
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
