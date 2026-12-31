#include "PresetLibrary.h"

#include "PluginProcessor.h"
#include "ProductInfo.h"
#include <CelineUI/UpdateCheck.h>

namespace
{
    // Keys in the settings file.
    const juce::String directoryKey { "presetDirectory" };
    const juce::String offeredKey { "presetDirectoryOffered" };
    const juce::String benchDisclaimerKey { "benchDisclaimerShown" };

    /** Natural order, case-insensitive: "Bass 9" before "Bass 10". */
    struct PresetNameComparator
    {
        static int compareElements (const juce::File& a, const juce::File& b)
        {
            return a.getFileNameWithoutExtension().compareNatural (b.getFileNameWithoutExtension());
        }
    };
} // namespace

//==============================================================================
namespace
{
    /** Set by redirectSettingsForTesting. */
    juce::File& getSettingsOverride()
    {
        static juce::File override;
        return override;
    }

    juce::InterProcessLock& settingsProcessLock()
    {
        static juce::InterProcessLock lock ("CelineSettingsLock");
        return lock;
    }

    juce::PropertiesFile::Options makeSettingsOptions()
    {
        juce::PropertiesFile::Options options;
        options.applicationName = PresetLibrary::getProductName();
        options.filenameSuffix = "settings";

        // The company folder, shared by all the house plugins.
        options.folderName = juce::String (juce::CharPointer_UTF8 (ProductInfo::companyName));
        options.osxLibrarySubFolder = "Application Support";
        options.processLock = &settingsProcessLock();

        return options;
    }

    /** The old location, under the plugin's own name. Read once to migrate. */
    juce::File legacySettingsFile()
    {
        juce::PropertiesFile::Options options = makeSettingsOptions();
        options.folderName = PresetLibrary::getProductName();

        return options.getDefaultFile();
    }

    bool readBoolSetting (const juce::File& file, const juce::String& key)
    {
        const juce::PropertiesFile props (file, makeSettingsOptions());
        return props.getBoolValue (key, false);
    }

    void writeBoolSetting (const juce::File& file, const juce::String& key, bool value)
    {
        juce::PropertiesFile props (file, makeSettingsOptions());
        props.setValue (key, value);
        props.saveIfNeeded();
    }

    juce::File defaultSettingsFile()
    {
        const auto file = makeSettingsOptions().getDefaultFile();

        if (! file.existsAsFile())
            if (const auto legacy = legacySettingsFile(); legacy.existsAsFile())
            {
                const juce::InterProcessLock::ScopedLockType guard (settingsProcessLock());
                if (! file.existsAsFile())
                {
                    file.getParentDirectory().createDirectory();
                    juce::TemporaryFile temp (file);
                    if (legacy.copyFileTo (temp.getFile()))
                        temp.overwriteTargetFileWithTemporary();
                }
            }

        return file;
    }
} // namespace

PresetLibrary::PresetLibrary()
    : settingsFile (getSettingsOverride() != juce::File{} ? getSettingsOverride()
                                                          : defaultSettingsFile())
{
}

void PresetLibrary::redirectSettingsForTesting (const juce::File& settingsFile)
{
    getSettingsOverride() = settingsFile;

    // The update check keeps its answers in the same file.
    Celine::UpdateCheck::Preferences::useFileForTesting (settingsFile);
}

juce::PropertiesFile::Options PresetLibrary::getSettingsOptions()
{
    return makeSettingsOptions();
}

PresetLibrary::PresetLibrary (const juce::File& file)
    : settingsFile (file)
{
}

//==============================================================================
/* Opened for each read and write, never held open: every instance shares the file,
   and a held copy would go stale. */
juce::File PresetLibrary::getDirectory() const
{
    const juce::PropertiesFile file (settingsFile, makeSettingsOptions());
    const auto path = file.getValue (directoryKey).trim();

    return juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File{};
}

bool PresetLibrary::hasDirectory() const
{
    const auto folder = getDirectory();
    return folder != juce::File{} && folder.isDirectory();
}

bool PresetLibrary::setDirectory (const juce::File& folder)
{
    juce::PropertiesFile file (settingsFile, makeSettingsOptions());
    file.setValue (directoryKey, folder.getFullPathName());

    // Saved immediately, so other instances see the change.
    return file.saveIfNeeded();
}

//==============================================================================
bool PresetLibrary::hasBeenOffered() const
{
    return readBoolSetting (settingsFile, offeredKey);
}

void PresetLibrary::markOffered()
{
    writeBoolSetting (settingsFile, offeredKey, true);
}

bool PresetLibrary::hasSeenBenchDisclaimer() const
{
    return readBoolSetting (settingsFile, benchDisclaimerKey);
}

void PresetLibrary::markBenchDisclaimerShown()
{
    writeBoolSetting (settingsFile, benchDisclaimerKey, true);
}

//==============================================================================
juce::Array<juce::File> PresetLibrary::getPresets() const
{
    const auto folder = getDirectory();

    if (folder == juce::File{} || ! folder.isDirectory())
        return {};

    // One wildcard: findChildFiles does not split on ";".
    auto found = folder.findChildFiles (juce::File::findFiles, false,
                                        juce::String ("*")
                                            + PluginProcessor::circuitFileExtension);

    found.removeIf ([] (const juce::File& file) { return isHidden (file); });

    PresetNameComparator comparator;
    found.sort (comparator);

    return found;
}

bool PresetLibrary::isHidden (const juce::File& file)
{
    return file.isHidden() || file.getFileName().startsWithChar ('.');
}

//==============================================================================
juce::String PresetLibrary::getProductName()
{
    return juce::String::fromUTF8 (PRODUCT_NAME_WITHOUT_VERSION);
}

juce::File PresetLibrary::getSuggestedDirectory()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
        .getChildFile (getProductName() + " Presets");
}
