#include "OfflineRenderer.h"
#include "OfflineRenderInternal.h"

namespace OfflineRender
{
    namespace Detail
    {
        juce::String truncateStemToMaxBytes(const juce::String& stem, int maxBytes)
        {
            if (static_cast<int>(stem.getNumBytesAsUTF8()) <= maxBytes)
                return stem;

            juce::String out;
            int bytes = 0;
            for (auto ptr = stem.getCharPointer(); ! ptr.isEmpty(); ++ptr)
            {
                const auto cp = *ptr;
                const int cpBytes = static_cast<int>(juce::CharPointer_UTF8::getBytesRequiredFor(cp));
                if (bytes + cpBytes > maxBytes)
                    break;
                out << juce::String::charToString(cp);
                bytes += cpBytes;
            }
            return out.trim().trimCharactersAtEnd("_.-");
        }

        juce::String sanitiseReadablePart(const juce::String& raw)
        {
            juce::String out;
            bool lastSpace = false;

            for (int i = 0; i < raw.length(); ++i)
            {
                const auto c = raw[i];
                if (c == ':')
                {
                    out << '_';
                    lastSpace = false;
                }
                else if (juce::CharacterFunctions::isLetterOrDigit(c)
                         || c == '-' || c == '_' || c == '+' || c == '.' || c == '(' || c == ')')
                {
                    out << juce::String::charToString(c);
                    lastSpace = false;
                }
                else if (juce::CharacterFunctions::isWhitespace(c)
                         || c == '/' || c == '\\' || c == '|' || c == ',' || c == ';')
                {
                    if (! lastSpace && out.isNotEmpty())
                    {
                        out << ' ';
                        lastSpace = true;
                    }
                }
            }

            return out.trim().trimCharactersAtStart(".").trimCharactersAtEnd(".");
        }

        juce::String sanitiseFileStem(const juce::String& raw, bool keepDots)
        {
            juce::String out;
            bool lastUnderscore = false;

            for (int i = 0; i < raw.length(); ++i)
            {
                const auto c = raw[i];
                if (juce::CharacterFunctions::isLetterOrDigit(c) || c == '-' || c == '_' || c == '+'
                    || (keepDots && c == '.'))
                {
                    out << juce::String::charToString(c);
                    lastUnderscore = false;
                }
                else if (! lastUnderscore && out.isNotEmpty())
                {
                    out << '_';
                    lastUnderscore = true;
                }
            }

            return out.trimCharactersAtStart("_.").trimCharactersAtEnd("_.");
        }
    } // namespace Detail

    //==========================================================================
    juce::String formatOutputFileName(const juce::String& rawStem, OutputFormat format)
    {
        const auto& spec = formatSpec(format);
        const auto base = Detail::truncateStemToMaxBytes(Detail::sanitiseReadablePart(rawStem));
        const auto safeBase = base.isNotEmpty() ? base : juce::String("Celine");
        return safeBase + spec.extension;
    }

    juce::File appendSettingsToFile(const juce::File& chosenFile,
                                    const juce::String& settingsTag,
                                    OutputFormat format)
    {
        if (chosenFile == juce::File{})
            return chosenFile;

        const auto& spec = formatSpec(format);
        const auto dir = chosenFile.getParentDirectory();
        auto stem = Detail::sanitiseReadablePart(chosenFile.getFileNameWithoutExtension());
        const auto cleanTag = Detail::sanitiseReadablePart(settingsTag);

        if (cleanTag.isNotEmpty()
            && ! stem.endsWithIgnoreCase(" - " + cleanTag)
            && ! stem.equalsIgnoreCase(cleanTag))
        {
            stem = stem.isNotEmpty() ? (stem + " - " + cleanTag) : cleanTag;
        }

        stem = Detail::truncateStemToMaxBytes(stem);
        if (stem.isEmpty())
            stem = "Celine";

        return dir.getChildFile(stem + spec.extension);
    }

    juce::File uniqueOutputFileFromStem(const juce::File& outputDirectory,
                                        const juce::String& rawStem,
                                        OutputFormat format,
                                        std::set<juce::String>& usedNamesLower)
    {
        const auto& spec = formatSpec(format);
        const auto base = Detail::truncateStemToMaxBytes(Detail::sanitiseReadablePart(rawStem));
        const auto safeBase = base.isNotEmpty() ? base : juce::String("Celine");
        const auto dir = outputDirectory != juce::File{}
                             ? outputDirectory
                             : juce::File::getCurrentWorkingDirectory();

        juce::String candidate = safeBase + spec.extension;
        int suffix = 2;
        while (usedNamesLower.count(candidate.toLowerCase()) > 0
               || dir.getChildFile(candidate).exists())
            candidate = safeBase + " (" + juce::String(suffix++) + ")" + spec.extension;

        usedNamesLower.insert(candidate.toLowerCase());
        return dir.getChildFile(candidate);
    }

    juce::File uniqueBatchOutputFile(const juce::File& inputFile,
                                     const juce::File& outputDirectory,
                                     const juce::String& entryName,
                                     OutputFormat format,
                                     std::set<juce::String>& usedNamesLower)
    {
        const auto& spec = formatSpec(format);
        const auto dir = outputDirectory != juce::File{}
                             ? outputDirectory
                       : inputFile != juce::File{}
                             ? inputFile.getParentDirectory()
                             : juce::File::getCurrentWorkingDirectory();
        const auto stem = (inputFile != juce::File{} && inputFile.getFileNameWithoutExtension().isNotEmpty())
                              ? inputFile.getFileNameWithoutExtension()
                              : juce::String("render");
        const auto tag = Detail::sanitiseFileStem(entryName, true);
        const auto base = Detail::truncateStemToMaxBytes(tag.isNotEmpty() ? (stem + "_" + tag) : (stem + "_setting"));
        const auto safeBase = base.isNotEmpty() ? base : juce::String("render");

        juce::String candidate = safeBase + spec.extension;
        int suffix = 2;
        while (usedNamesLower.count(candidate.toLowerCase()) > 0
               || dir.getChildFile(candidate).exists())
            candidate = safeBase + "_" + juce::String(suffix++) + spec.extension;

        usedNamesLower.insert(candidate.toLowerCase());
        return dir.getChildFile(candidate);
    }
} // namespace OfflineRender
