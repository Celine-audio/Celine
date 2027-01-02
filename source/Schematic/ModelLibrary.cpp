#include "ModelLibrary.h"

#include <CelineEngine/Components/Finite.h>

#include <cerrno>
#include <cstdlib>
#if defined (_WIN32)
 #include <locale.h>
#elif defined (__APPLE__)
 #include <xlocale.h>
#else
 #include <locale.h>
#endif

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

        bool isValidUserModelId(const juce::String& id)
        {
            return id.isNotEmpty() && ! id.startsWith("celine:") && ! id.containsAnyOf("|; ");
        }

        juce::String normaliseKind(ElementType type, const juce::String& kind)
        {
            const auto kinds = getModelKinds(type);
            return kinds.contains(kind) ? kind : kinds[0];
        }

        bool isValidLibraryCandidate(const UserModel& model)
        {
            return supportsLibraryModels(model.type) && model.name.trim().isNotEmpty()
                && model.findInvalidValue() == nullptr;
        }

        juce::InterProcessLock& libraryProcessLock()
        {
            static juce::InterProcessLock processLock("CelineModelLibraryLock");
            return processLock;
        }

        struct ScopedLibraryFileLock
        {
            bool locked = false;

            explicit ScopedLibraryFileLock(int timeoutMs = 5000)
                : locked(libraryProcessLock().enter(timeoutMs))
            {
            }

            ~ScopedLibraryFileLock()
            {
                if (locked)
                    libraryProcessLock().exit();
            }
        };

        /** Parses a library XML file and extracts its deduplicated (first-wins) models. */
        bool parseLibraryFile(const juce::File& file, juce::String& authorOut,
                              std::vector<UserModel>& modelsOut, juce::StringArray& keysOut)
        {
            const auto xml = juce::XmlDocument::parse(file);
            if (xml == nullptr)
                return false;

            const auto tree = juce::ValueTree::fromXml(*xml);
            if (! tree.hasType(libraryTag))
                return false;

            authorOut = tree.getProperty("author").toString();
            modelsOut.clear();
            keysOut.clear();

            for (const auto& child : tree)
            {
                UserModel model;
                if (! UserModel::fromValueTree(child, model))
                    continue;

                const auto key = modelKey(model.type, model.id);
                if (keysOut.contains(key))
                    continue; // Always keep the first occurrence of a duplicate (type, id).

                keysOut.add(key);
                modelsOut.push_back(std::move(model));
            }

            return true;
        }

        /** Formats a finite IEEE-754 double at full 17-significant-digit round-trip precision
            so XML serialisation recovers the exact bit pattern via C-locale `strtod`. */
        juce::String formatExactDouble(double v)
        {
            if (juce::exactlyEqual(v, 0.0))
                v = 0.0; // normalise -0.0 to +0.0

            char buf[40] = {};
            std::snprintf(buf, sizeof(buf), "%.17g", v);

            for (char* p = buf; *p != '\0'; ++p)
                if (*p == ',')
                    *p = '.';

            return juce::String(buf);
        }

        double canonicalZero(double v) noexcept
        {
            return juce::exactlyEqual(v, 0.0) ? 0.0 : v;
        }

        /** A number from a tree: a double in memory, its text once it has been through XML.
            Strictly rejects partial/malformed text such as "1.2.3", "1e", or "abc". */
        bool readNumber(const juce::var& value, double& out)
        {
            if (value.isDouble() || value.isInt() || value.isInt64())
            {
                const double parsed = static_cast<double>(value);
                if (! CircuitComponents::Finite::isFinite(parsed))
                    return false;
                out = parsed;
                return true;
            }

            if (! value.isString())
                return false;

            const auto text = value.toString().trim();
            if (text.isEmpty())
                return false;

            // Validate strict decimal/scientific syntax and parse locale-independently
            // (DAW hosts may set LC_NUMERIC to a comma-decimal locale).
            int i = 0;
            const int len = text.length();
            if (i < len && (text[i] == '+' || text[i] == '-'))
                ++i;
            bool anyDigit = false;
            while (i < len && juce::CharacterFunctions::isDigit(text[i]))
            {
                anyDigit = true;
                ++i;
            }
            if (i < len && text[i] == '.')
            {
                ++i;
                while (i < len && juce::CharacterFunctions::isDigit(text[i]))
                {
                    anyDigit = true;
                    ++i;
                }
            }
            if (! anyDigit)
                return false;
            if (i < len && (text[i] == 'e' || text[i] == 'E'))
            {
                ++i;
                if (i < len && (text[i] == '+' || text[i] == '-'))
                    ++i;
                bool anyExp = false;
                while (i < len && juce::CharacterFunctions::isDigit(text[i]))
                {
                    anyExp = true;
                    ++i;
                }
                if (! anyExp)
                    return false;
            }
            if (i != len)
                return false;

            const auto utf8 = text.toStdString();
            char* end = nullptr;
            errno = 0;
           #if defined (_WIN32)
            static const _locale_t cLocale = _create_locale(LC_NUMERIC, "C");
            const double parsed = cLocale != nullptr ? _strtod_l(utf8.c_str(), &end, cLocale) : std::strtod(utf8.c_str(), &end);
           #else
            static const locale_t cLocale = newlocale(LC_NUMERIC_MASK, "C", static_cast<locale_t>(nullptr));
            const double parsed = cLocale != nullptr ? strtod_l(utf8.c_str(), &end, cLocale) : std::strtod(utf8.c_str(), &end);
           #endif
            if (end == utf8.c_str() || *end != '\0' || ! CircuitComponents::Finite::isFinite(parsed))
                return false;

            bool nonZeroMantissa = false;
            for (int k = 0; k < len && text[k] != 'e' && text[k] != 'E'; ++k)
                if (text[k] >= '1' && text[k] <= '9')
                {
                    nonZeroMantissa = true;
                    break;
                }
            if (nonZeroMantissa && parsed == 0.0)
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
        // FNV-1a 64-bit over canonical type, kind, and exact IEEE-754 64-bit parameter bits.
        // Defaults are filled for omitted known parameters and -0.0 is normalised to +0.0 so
        // adjacent distinct IEEE-754 doubles never collide while XML round-trips bit-exact.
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
        const auto mixVal = [&mixBytes, &mixSep] (double v)
        {
            v = canonicalZero(v);
            juce::uint64 bits = 0;
            static_assert(sizeof(bits) == sizeof(v));
            std::memcpy(&bits, &v, sizeof(bits));

            // Canonical little-endian byte order for cross-platform determinism.
            unsigned char bytes[8];
            for (int b = 0; b < 8; ++b)
                bytes[b] = static_cast<unsigned char>((bits >> (b * 8)) & 0xffu);

            mixBytes(bytes, sizeof(bytes));
            mixSep();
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

    juce::String UserModel::legacyContentHash() const
    {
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
            v = canonicalZero(v);
            char buf[32] = {};
            std::snprintf(buf, sizeof(buf), "%.14e", v);
            for (char* p = buf; *p != '\0'; ++p)
                if (*p == ',')
                    *p = '.';
            mixStr(juce::String(buf));
        };

        mixStr(juce::String(static_cast<int>(type)));
        mixStr(kind);

        juce::StringArray seen;
        for (const auto& parameter : getSpiceParameters(type))
        {
            const juce::String paramName(parameter.name);
            seen.add(paramName);
            const auto found = parameters.find(paramName);
            mixStr(paramName);
            mixVal(found != parameters.end() ? found->second : parameter.defaultValue);
        }

        for (const auto& [key, val] : parameters)
        {
            if (seen.contains(key))
                continue;
            mixStr(key);
            mixVal(val);
        }

        return juce::String::toHexString(static_cast<juce::int64>(h)).paddedLeft('0', 16);
    }

    bool UserModel::sameSimulationAs(const UserModel& other) const
    {
        if (type != other.type || kind != other.kind)
            return false;

        juce::StringArray seen;
        for (const auto& parameter : getSpiceParameters(type))
        {
            const juce::String paramName(parameter.name);
            seen.add(paramName);
            const auto aIt = parameters.find(paramName);
            const auto bIt = other.parameters.find(paramName);
            const double aVal = canonicalZero(aIt != parameters.end() ? aIt->second : parameter.defaultValue);
            const double bVal = canonicalZero(bIt != other.parameters.end() ? bIt->second : parameter.defaultValue);
            if (! juce::exactlyEqual(aVal, bVal))
                return false;
        }

        // Compare any extra/unknown parameters saved by newer builds.
        auto extraCount = [&seen] (const SpiceValues& values)
        {
            size_t count = 0;
            for (const auto& [key, _] : values)
                if (! seen.contains(key))
                    ++count;
            return count;
        };

        if (extraCount(parameters) != extraCount(other.parameters))
            return false;

        for (const auto& [key, val] : parameters)
        {
            if (seen.contains(key))
                continue;
            const auto bIt = other.parameters.find(key);
            if (bIt == other.parameters.end()
                || ! juce::exactlyEqual(canonicalZero(val), canonicalZero(bIt->second)))
                return false;
        }

        return true;
    }

    bool UserModel::sameAs(const UserModel& other) const
    {
        return type == other.type && name == other.name && description == other.description
            && author == other.author && kind == other.kind && sameSimulationAs(other);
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

        // One property per value, under its SPICE name. Stored at full 17-digit IEEE-754
        // round-trip precision so XML save/reload never collapses adjacent doubles.
        juce::ValueTree card(cardTag);

        for (const auto& [parameter, value] : parameters)
            card.setProperty(juce::Identifier(parameter), formatExactDouble(value), nullptr);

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
        model.kind = normaliseKind(model.type, tree.getProperty("kind").toString());

        // The factory's namespace is never a user model's: one claiming it would shadow a
        // shipped part, or be shadowed by one added later.
        if (model.name.isEmpty() || ! isValidUserModelId(model.id))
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
            for (auto& typeSlots : slots)
                for (auto& slot : typeSlots)
                    if (slot.origin == Origin::library)
                    {
                        slot.origin = Origin::sheet;
                        changed = true;
                    }
            changed = readLocked() || changed;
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

    bool ModelLibrary::promoteMatchingSheetLocked(const UserModel& model)
    {
        for (auto& slot : slots[static_cast<size_t>(model.type)])
        {
            if (slot.origin == Origin::sheet && slot.model.id == model.id
                && slot.model.sameSimulationAs(model))
            {
                slot.model = model;
                slot.origin = Origin::library;
                return true;
            }
        }
        return false;
    }

    bool ModelLibrary::saveChangeLocked(const juce::String& key, bool isDelete, const juce::String& rejectDiskKey)
    {
        const auto prevDirty = dirtyIds;
        const auto prevDeleted = deletedIds;

        if (isDelete)
        {
            deletedIds.addIfNotAlreadyThere(key);
            dirtyIds.removeString(key);
        }
        else
        {
            dirtyIds.addIfNotAlreadyThere(key);
            deletedIds.removeString(key);
        }

        if (saveLocked(rejectDiskKey))
            return true;

        dirtyIds = prevDirty;
        deletedIds = prevDeleted;
        return false;
    }

    bool ModelLibrary::readLocked()
    {
        if (file == juce::File{} || ! file.existsAsFile())
            return false;

        const ScopedLibraryFileLock fileGuard;
        if (! fileGuard.locked)
            return false;

        juce::String diskAuthor;
        std::vector<UserModel> diskModels;
        juce::StringArray newBaseline;
        if (! parseLibraryFile(file, diskAuthor, diskModels, newBaseline))
            return false;

        bool changed = false;

        if (! authorDirty && diskAuthor != author)
        {
            author = diskAuthor;
            changed = true;
        }

        std::array<juce::StringArray, numElementTypes> inFile;

        for (const auto& model : diskModels)
        {
            const auto key = modelKey(model.type, model.id);
            inFile[static_cast<size_t>(model.type)].add(model.id);

            // Preserve local unsaved edits/deletions if a prior save failed.
            if (dirtyIds.contains(key) || deletedIds.contains(key))
                continue;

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
                if (! promoteMatchingSheetLocked(model))
                    slots[static_cast<size_t>(model.type)].push_back({model, Origin::library});
                changed = true;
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

        const ScopedLibraryFileLock fileGuard;
        if (! fileGuard.locked)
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
            if (! parseLibraryFile(file, diskAuthor, diskModels, diskKeys))
                return false;
            hasDiskTree = true;
        }

        if (rejectDiskKey.isNotEmpty() && diskKeys.contains(rejectDiskKey) && ! deletedIds.contains(rejectDiskKey))
            return false;

        const juce::String mergedAuthor = (hasDiskTree && ! authorDirty) ? diskAuthor : author;

        juce::ValueTree tree(libraryTag);
        tree.setProperty("author", mergedAuthor, nullptr);

        juce::StringArray writtenKeys;
        juce::StringArray mergedBaseline;

        // Stage disk-merge slot mutations and apply them only after writeTo(file) succeeds,
        // so a failed disk save leaves in-memory state cleanly intact for caller rollback.
        std::vector<UserModel> diskToAdopt;
        std::vector<std::pair<size_t, size_t>> slotsToDemote;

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
                diskToAdopt.push_back(diskModel);
            }
        }

        // 2. Write local library models that are dirty (or absent from baseline when no disk file).
        for (size_t t = 0; t < slots.size(); ++t)
        {
            const auto type = static_cast<ElementType>(t);
            for (size_t s = 0; s < slots[t].size(); ++s)
            {
                const auto& slot = slots[t][s];
                if (slot.origin != Origin::library)
                    continue;

                const auto key = modelKey(type, slot.model.id);
                if (writtenKeys.contains(key))
                    continue;

                // Untouched model that existed in baseline but is now gone from disk -> deleted by another instance.
                if (hasDiskTree && ! dirtyIds.contains(key) && baselineIds.contains(key) && ! diskKeys.contains(key))
                {
                    slotsToDemote.emplace_back(t, s);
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
                author = mergedAuthor;
                for (const auto& [t, s] : slotsToDemote)
                    slots[t][s].origin = Origin::sheet;
                for (const auto& diskModel : diskToAdopt)
                {
                    if (auto* existing = findLibraryLocked(diskModel.type, diskModel.id))
                        existing->model = diskModel;
                    else if (! promoteMatchingSheetLocked(diskModel))
                        slots[static_cast<size_t>(diskModel.type)].push_back({diskModel, Origin::library});
                }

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

        for (const auto& candidate : typeSlots)
            if (candidate.origin == Origin::library && candidate.model.id == target.model.id)
                return ! candidate.model.sameSimulationAs(target.model);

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

        if (! isValidLibraryCandidate(model))
            return {};

        if (model.author.isEmpty())
            model.author = author;

        model.kind = normaliseKind(model.type, model.kind);

        // Fresh ids practically never meet; drawn again if one does.
        do
            model.id = makeUserModelId(model.author, model.name);
        while (! isValidUserModelId(model.id) || findLocked(model.type, model.id) != nullptr);

        auto& typeSlots = slots[static_cast<size_t>(model.type)];
        const size_t prevCount = typeSlots.size();
        typeSlots.push_back({model, Origin::library});

        if (! saveChangeLocked(modelKey(model.type, model.id), false))
        {
            typeSlots.resize(prevCount);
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

        if (! isValidLibraryCandidate(normalised))
            return false;

        normalised.kind = normaliseKind(normalised.type, normalised.kind);

        {
            const juce::ScopedLock guard(lock);
            auto* slot = findLibraryLocked(normalised.type, normalised.id);

            if (slot == nullptr)
                return false;

            // The id, type and author stay as they were made.
            normalised.author = slot->model.author;

            if (slot->model.sameAs(normalised))
                return true;

            const auto prevModel = slot->model;
            slot->model = std::move(normalised);

            if (! saveChangeLocked(modelKey(prevModel.type, prevModel.id), false))
            {
                // Re-lookup in case saveLocked() reallocated slots before failing.
                if (auto* restored = findLibraryLocked(prevModel.type, prevModel.id))
                    restored->model = prevModel;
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

            if (to == Origin::library && ! isValidLibraryCandidate(slot->model))
                return false;

            const size_t slotIndex = static_cast<size_t>(slot - typeSlots.data());
            const auto key = modelKey(type, id);
            slot->origin = to;

            if (! saveChangeLocked(key, to != Origin::library, to == Origin::library ? key : juce::String{}))
            {
                // Index rather than pointer: saveLocked() may append to typeSlots before failing.
                typeSlots[slotIndex].origin = from;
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
        if (! supportsLibraryModels(model.type) || model.name.trim().isEmpty() || ! isValidUserModelId(model.id))
            return -1;

        int slot = -1;
        {
            const juce::ScopedLock guard(lock);
            auto& typeSlots = slots[static_cast<size_t>(model.type)];

            // 1. Exact id + exact simulation values match with the library wins.
            for (size_t i = 0; i < typeSlots.size(); ++i)
                if (typeSlots[i].origin == Origin::library
                    && typeSlots[i].model.id == model.id
                    && typeSlots[i].model.sameSimulationAs(model))
                    return static_cast<int>(i);

            // 2. Reuse an existing identical sheet snapshot if already loaded.
            for (size_t i = 0; i < typeSlots.size(); ++i)
                if (typeSlots[i].origin == Origin::sheet
                    && typeSlots[i].model.id == model.id
                    && typeSlots[i].model.sameSimulationAs(model))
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

            if (! isValidLibraryCandidate(slot.model))
                return false;

            // Never silently overwrite an existing library entry sharing this id.
            for (const auto& other : typeSlots)
                if (&other != &slot && other.origin == Origin::library && other.model.id == slot.model.id)
                    return false;

            const auto key = modelKey(type, slot.model.id);
            slot.origin = Origin::library;

            if (! saveChangeLocked(key, false, key))
            {
                typeSlots[static_cast<size_t>(slotIndex)].origin = Origin::sheet;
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
