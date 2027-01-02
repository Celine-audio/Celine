#include "OfflineRenderer.h"
#include "OfflineRenderInternal.h"

#include <CelineEngine/Components/Finite.h>

#include <cmath>

namespace OfflineRender
{
    namespace
    {
        constexpr int maxStepsPerCell = 101;

        void skipSpaces(const juce::String& s, int& pos) noexcept
        {
            while (pos < s.length() && juce::CharacterFunctions::isWhitespace(s[pos]))
                ++pos;
        }

        bool matchWordCI(const juce::String& s, int& pos, const char* word)
        {
            const int start = pos;
            int i = 0;
            while (word[i] != '\0')
            {
                if (pos >= s.length()
                    || juce::CharacterFunctions::toLowerCase(s[pos]) != static_cast<juce::juce_wchar>(word[i]))
                {
                    pos = start;
                    return false;
                }
                ++pos;
                ++i;
            }

            if (pos < s.length() && juce::CharacterFunctions::isLetter(s[pos]))
            {
                pos = start;
                return false;
            }

            return true;
        }

        bool parseSignedNumber(const juce::String& s, int& pos, double& valueOut, bool allowPercent,
                               double minVal, double maxVal)
        {
            skipSpaces(s, pos);
            const int start = pos;
            if (pos >= s.length())
                return false;

            if (s[pos] == '+' || s[pos] == '-')
                ++pos;

            bool hasDigits = false;
            while (pos < s.length() && juce::CharacterFunctions::isDigit(s[pos]))
            {
                hasDigits = true;
                ++pos;
            }

            if (pos < s.length() && s[pos] == '.'
                && ! (pos + 1 < s.length() && s[pos + 1] == '.'))
            {
                ++pos;
                while (pos < s.length() && juce::CharacterFunctions::isDigit(s[pos]))
                {
                    hasDigits = true;
                    ++pos;
                }
            }

            if (! hasDigits)
            {
                pos = start;
                return false;
            }

            const juce::String slice = s.substring(start, pos);
            auto ptr = slice.getCharPointer();
            const double parsed = juce::CharacterFunctions::readDoubleValue(ptr);
            if (! ptr.isEmpty() || ! CircuitComponents::Finite::isFinite(parsed))
            {
                pos = start;
                return false;
            }

            if (allowPercent && pos < s.length() && s[pos] == '%')
            {
                ++pos;
                valueOut = minVal + (parsed / 100.0) * (maxVal - minVal);
            }
            else
            {
                valueOut = parsed;
            }

            return true;
        }

        double cleanFloat(double v) noexcept
        {
            if (! CircuitComponents::Finite::isFinite(v))
                return 0.0;
            const double rounded = std::round(v * 1.0e6) / 1.0e6;
            return std::abs(rounded) < 1.0e-9 ? 0.0 : rounded;
        }

        juce::String formatCompactNumber(double v)
        {
            if (! CircuitComponents::Finite::isFinite(v))
                return "0";

            const double c = cleanFloat(v);
            if (std::abs(c) < 1.0e15 && std::abs(c - std::round(c)) < 1.0e-5)
                return juce::String(static_cast<juce::int64>(std::llround(c)));

            juce::String s(c, 2);
            while (s.containsChar('.') && (s.endsWithChar('0') || s.endsWithChar('.')))
                s = s.dropLastCharacters(1);
            return s;
        }

        juce::StringArray computeControlTags(const std::vector<SchematicModel::LiveControl>& controls)
        {
            struct ParsedName
            {
                juce::String letters;
                juce::String suffix;
            };

            std::vector<ParsedName> parsed;
            parsed.reserve(controls.size());

            for (const auto& control : controls)
            {
                const auto raw = control.name.trim();
                int digitEnd = raw.length();
                int digitStart = digitEnd;
                while (digitStart > 0 && juce::CharacterFunctions::isDigit(raw[digitStart - 1]))
                    --digitStart;

                const auto suffix = raw.substring(digitStart, digitEnd);
                const auto head = raw.substring(0, digitStart);

                juce::String letters;
                for (int i = 0; i < head.length(); ++i)
                    if (juce::CharacterFunctions::isLetter(head[i]))
                        letters << juce::String::charToString(juce::CharacterFunctions::toUpperCase(head[i]));

                if (letters.isEmpty())
                    letters = control.kind == SchematicModel::LiveControl::Kind::Pot ? "K" : "S";

                parsed.push_back({ std::move(letters), std::move(suffix) });
            }

            std::vector<int> prefixLen(parsed.size(), 1);
            for (int len = 1; len < 4; ++len)
            {
                std::vector<bool> collides(parsed.size(), false);
                bool any = false;

                for (size_t i = 0; i < parsed.size(); ++i)
                {
                    const auto tagI = parsed[i].letters.substring(0, prefixLen[i]) + parsed[i].suffix;
                    for (size_t j = i + 1; j < parsed.size(); ++j)
                    {
                        const auto tagJ = parsed[j].letters.substring(0, prefixLen[j]) + parsed[j].suffix;
                        if (tagI == tagJ)
                        {
                            collides[i] = true;
                            collides[j] = true;
                            any = true;
                        }
                    }
                }

                if (! any)
                    break;

                for (size_t i = 0; i < parsed.size(); ++i)
                    if (collides[i] && prefixLen[i] < parsed[i].letters.length())
                        ++prefixLen[i];
            }

            juce::StringArray tags;
            for (size_t i = 0; i < parsed.size(); ++i)
                tags.add(parsed[i].letters.substring(0, prefixLen[i]) + parsed[i].suffix);
            return tags;
        }

        juce::String formatSingleControlToken(const SchematicModel::LiveControl& control,
                                              const juce::String& tag,
                                              float pos)
        {
            const float clamped = juce::jlimit(0.0f, 1.0f, pos);
            const bool needsSep = tag.isNotEmpty()
                               && juce::CharacterFunctions::isDigit(tag[tag.length() - 1]);

            if (control.kind == SchematicModel::LiveControl::Kind::Pot)
            {
                const juce::String val = formatCompactNumber(static_cast<double>(clamped) * 10.0);
                return needsSep ? (tag + ":" + val) : (tag + val);
            }

            if (control.positions <= 2)
                return tag + ":" + (clamped >= 0.5f ? "ON" : "OFF");

            const int index = SchematicModel::Element::positionForValue(clamped, control.positions);
            return tag + ":" + juce::String(index + 1);
        }
    } // namespace

    //==========================================================================
    ParsedValues parseNumericRangeSpec(const juce::String& text,
                                       double minVal,
                                       double maxVal,
                                       double defaultValue,
                                       double defaultStep,
                                       bool allowPercent)
    {
        ParsedValues out;
        const auto trimmed = text.trim();
        if (trimmed.isEmpty())
        {
            out.values.push_back(cleanFloat(juce::jlimit(minVal, maxVal, defaultValue)));
            return out;
        }

        const auto rangeDesc = formatCompactNumber(minVal) + " to " + formatCompactNumber(maxVal);
        juce::StringArray parts;
        parts.addTokens(trimmed, ",;", "");

        for (const auto& rawPart : parts)
        {
            const auto part = rawPart.trim();
            if (part.isEmpty())
                continue;

            int pos = 0;
            double first = 0.0;
            if (! parseSignedNumber(part, pos, first, allowPercent, minVal, maxVal))
            {
                out.error = "Invalid value '" + part + "'";
                out.values.clear();
                return out;
            }

            skipSpaces(part, pos);
            if (pos >= part.length())
            {
                if (first < minVal - 1.0e-6 || first > maxVal + 1.0e-6)
                {
                    out.error = "Value " + formatCompactNumber(first) + " out of range (" + rangeDesc + ")";
                    out.values.clear();
                    return out;
                }

                if (static_cast<int>(out.values.size()) >= maxStepsPerCell)
                {
                    out.error = "Too many values in one cell (max " + juce::String(maxStepsPerCell) + ")";
                    out.values.clear();
                    return out;
                }

                out.values.push_back(cleanFloat(juce::jlimit(minVal, maxVal, first)));
                continue;
            }

            // Parse range separator: "..", "-", or "to".
            bool matchedRangeSep = false;
            if (pos + 1 < part.length() && part[pos] == '.' && part[pos + 1] == '.')
            {
                pos += 2;
                matchedRangeSep = true;
            }
            else if (part[pos] == '-')
            {
                ++pos;
                matchedRangeSep = true;
            }
            else if (matchWordCI(part, pos, "to"))
            {
                matchedRangeSep = true;
            }

            if (! matchedRangeSep)
            {
                out.error = "Invalid range syntax in '" + part + "' (use start-end-step, e.g. 5-9-.5)";
                out.values.clear();
                return out;
            }

            double second = 0.0;
            if (! parseSignedNumber(part, pos, second, allowPercent, minVal, maxVal))
            {
                out.error = "Expected range end in '" + part + "'";
                out.values.clear();
                return out;
            }

            double step = defaultStep > 0.0 ? defaultStep : 1.0;
            skipSpaces(part, pos);
            if (pos < part.length())
            {
                bool matchedStepSep = false;
                if (part[pos] == '-' || part[pos] == ':' || part[pos] == '/')
                {
                    ++pos;
                    matchedStepSep = true;
                }
                else if (matchWordCI(part, pos, "step"))
                {
                    matchedStepSep = true;
                }

                if (! matchedStepSep)
                {
                    out.error = "Invalid step separator in '" + part + "'";
                    out.values.clear();
                    return out;
                }

                if (! parseSignedNumber(part, pos, step, allowPercent, 0.0, maxVal - minVal))
                {
                    out.error = "Expected step size in '" + part + "'";
                    out.values.clear();
                    return out;
                }

                skipSpaces(part, pos);
                if (pos < part.length())
                {
                    out.error = "Unexpected text in '" + part + "'";
                    out.values.clear();
                    return out;
                }
            }

            if (! CircuitComponents::Finite::isFinite(step) || step <= 0.0)
            {
                out.error = "Step must be greater than 0";
                out.values.clear();
                return out;
            }

            // cleanFloat rounds to 6 decimal places (1e-6 quantum), so smaller steps
            // would collapse distinct steps into duplicate captures.
            constexpr double minRangeStep = 1.0e-6;
            if (step < minRangeStep)
            {
                out.error = "Step is too small (minimum 0.000001)";
                out.values.clear();
                return out;
            }

            if (first < minVal - 1.0e-6 || first > maxVal + 1.0e-6
                || second < minVal - 1.0e-6 || second > maxVal + 1.0e-6)
            {
                out.error = "Range out of bounds (" + rangeDesc + ")";
                out.values.clear();
                return out;
            }

            const double span = std::abs(second - first);
            const double dir = second >= first ? 1.0 : -1.0;
            const double rawCount = std::floor((span + 1.0e-6 * step) / step) + 1.0;

            if (! CircuitComponents::Finite::isFinite(rawCount) || rawCount <= 0.0
                || rawCount > static_cast<double>(maxStepsPerCell))
            {
                out.error = "Too many steps in one cell (max " + juce::String(maxStepsPerCell) + ")";
                out.values.clear();
                return out;
            }

            const auto count = static_cast<long long>(rawCount);
            if (count + static_cast<long long>(out.values.size()) > maxStepsPerCell)
            {
                out.error = "Too many steps in one cell (max " + juce::String(maxStepsPerCell) + ")";
                out.values.clear();
                return out;
            }

            double prevCleaned = 0.0;
            for (long long k = 0; k < count; ++k)
            {
                const double dist = static_cast<double>(k) * step;
                const double v = (k == count - 1 && std::abs(span - dist) <= 1.0e-5 * step)
                                     ? second
                                     : (first + dir * dist);
                const double cleaned = cleanFloat(juce::jlimit(minVal, maxVal, v));
                if (k > 0 && std::abs(cleaned - prevCleaned) < 1.0e-9)
                {
                    out.error = "Step is too small to produce distinct values";
                    out.values.clear();
                    return out;
                }
                prevCleaned = cleaned;
                out.values.push_back(cleaned);
            }
        }

        if (out.values.empty())
            out.error = "Empty value list";

        return out;
    }

    ParsedValues parseSwitchSpec(const juce::String& text,
                                 int numPositions,
                                 int defaultPositionIndex,
                                 int offPosition)
    {
        ParsedValues out;
        const int count = juce::jmax(2, numPositions);
        const auto trimmed = text.trim();

        if (trimmed.isEmpty())
        {
            out.values.push_back(static_cast<double>(juce::jlimit(0, count - 1, defaultPositionIndex)));
            return out;
        }

        const auto parseSingleSwitchAtom = [count, offPosition] (const juce::String& atom) -> int
        {
            const auto up = atom.trim().toUpperCase();
            if (count == 2)
            {
                if (up == "OFF" || up == "0" || up == "FALSE" || up == "OPEN")
                    return 0;
                if (up == "ON" || up == "1" || up == "TRUE" || up == "CLOSED")
                    return 1;
                return -1;
            }

            if (up == "OFF" && offPosition >= 0 && offPosition < count)
                return offPosition;

            if (up.containsOnly("0123456789") && up.isNotEmpty())
            {
                const int oneBased = up.getIntValue();
                if (oneBased >= 1 && oneBased <= count)
                    return oneBased - 1;
            }
            return -1;
        };

        juce::StringArray parts;
        parts.addTokens(trimmed, ",;", "");

        const auto appendSwitchValue = [&out] (int val) -> bool
        {
            if (static_cast<int>(out.values.size()) >= maxStepsPerCell)
            {
                out.error = "Too many values in one cell (max " + juce::String(maxStepsPerCell) + ")";
                out.values.clear();
                return false;
            }
            out.values.push_back(static_cast<double>(val));
            return true;
        };

        for (const auto& rawPart : parts)
        {
            const auto part = rawPart.trim();
            if (part.isEmpty())
                continue;

            const auto up = part.toUpperCase();
            if (up == "ALL" || up == "*" || (count == 2 && up == "BOTH"))
            {
                for (int i = 0; i < count; ++i)
                    if (! appendSwitchValue(i))
                        return out;
                continue;
            }

            const int single = parseSingleSwitchAtom(part);
            if (single >= 0)
            {
                if (! appendSwitchValue(single))
                    return out;
                continue;
            }

            // Check for range like "OFF-ON", "0-1", "1-3", "1..3".
            int sepIdx = part.indexOf("..");
            int sepLen = 2;
            if (sepIdx < 0)
            {
                sepIdx = part.indexOfChar('-');
                sepLen = 1;
            }

            if (sepIdx > 0 && sepIdx + sepLen < part.length())
            {
                const int a = parseSingleSwitchAtom(part.substring(0, sepIdx));
                const int b = parseSingleSwitchAtom(part.substring(sepIdx + sepLen));
                if (a >= 0 && b >= 0)
                {
                    const int step = b >= a ? 1 : -1;
                    for (int p = a; ; p += step)
                    {
                        if (! appendSwitchValue(p))
                            return out;
                        if (p == b)
                            break;
                    }
                    continue;
                }
            }

            out.error = count == 2
                            ? ("Invalid switch '" + part + "' (use OFF, ON, or ALL)")
                            : ("Invalid position '" + part + "' (use 1-" + juce::String(count) + " or ALL)");
            out.values.clear();
            return out;
        }

        if (out.values.empty())
            out.error = "Empty switch list";

        return out;
    }

    juce::String formatControlValueForCell(const SchematicModel::LiveControl& control, float position)
    {
        const float clamped = juce::jlimit(0.0f, 1.0f, position);
        if (control.kind == SchematicModel::LiveControl::Kind::Pot)
            return formatCompactNumber(static_cast<double>(clamped) * 10.0);

        if (control.positions <= 2)
            return clamped >= 0.5f ? "ON" : "OFF";

        const int idx = SchematicModel::Element::positionForValue(clamped, control.positions);
        return juce::String(idx + 1);
    }

    //==========================================================================
    double fullScaleSineDbu() noexcept
    {
        return -10.0 * std::log10(1.2);
    }

    double gainDbToUnit(double gainDb, bool isInput, LevelUnit unit) noexcept
    {
        const double clamped = juce::jlimit(-40.0, 40.0, gainDb);
        if (unit == LevelUnit::dbu)
            return isInput ? (fullScaleSineDbu() + clamped) : (fullScaleSineDbu() - clamped);
        return clamped;
    }

    double unitToGainDb(double value, bool isInput, LevelUnit unit) noexcept
    {
        if (unit == LevelUnit::dbu)
        {
            const double db = isInput ? (value - fullScaleSineDbu()) : (fullScaleSineDbu() - value);
            return juce::jlimit(-40.0, 40.0, db);
        }
        return juce::jlimit(-40.0, 40.0, value);
    }

    std::pair<double, double> gainUnitBounds(LevelUnit unit) noexcept
    {
        if (unit == LevelUnit::dbu)
            return { fullScaleSineDbu() - 40.05, fullScaleSineDbu() + 40.05 };
        return { -40.0, 40.0 };
    }

    juce::String levelUnitLabel(LevelUnit unit)
    {
        return unit == LevelUnit::dbu ? "dBu" : "dBFS";
    }

    juce::String formatGainInUnit(double gainDb, bool isInput, LevelUnit unit, bool includeUnitSuffix)
    {
        const double v = gainDbToUnit(gainDb, isInput, unit);
        const double tenths = std::round(v * 10.0) / 10.0;
        const double clean = std::abs(tenths) < 0.05 ? 0.0 : tenths;
        const juce::String sign = clean > 0.0 ? "+" : "";
        const juce::String num = sign + formatCompactNumber(clean);
        return includeUnitSuffix ? (num + levelUnitLabel(unit)) : num;
    }

    juce::String convertGainSpecBetweenUnits(const juce::String& spec,
                                             bool isInput,
                                             LevelUnit fromUnit,
                                             LevelUnit toUnit,
                                             double fallbackGainDb)
    {
        if (fromUnit == toUnit)
            return spec;

        if (spec.trim().isEmpty())
            return {};

        const auto [lo, hi] = gainUnitBounds(fromUnit);
        const double defaultInFrom = gainDbToUnit(fallbackGainDb, isInput, fromUnit);
        const auto parsed = parseNumericRangeSpec(spec, lo, hi, defaultInFrom, 3.0, false);
        if (! parsed.ok())
            return spec;

        juce::StringArray converted;
        for (const double val : parsed.values)
        {
            const double db = unitToGainDb(val, isInput, fromUnit);
            converted.add(formatGainInUnit(db, isInput, toUnit, false));
        }
        return converted.joinIntoString(", ");
    }

    //==========================================================================
    RowExpansion expandTableRow(const TableRow& row,
                                size_t rowIndex,
                                const std::vector<SchematicModel::LiveControl>& controls,
                                const std::vector<float>& livePositions,
                                double liveInputGainDb,
                                double liveOutputGainDb,
                                bool applyGains,
                                int maxRunsPerRow,
                                LevelUnit levelUnit,
                                const juce::String& defaultSchematicName)
    {
        RowExpansion expansion;
        const size_t numControls = controls.size();
        std::vector<std::vector<float>> controlGrid(numControls);

        for (size_t c = 0; c < numControls; ++c)
        {
            const auto& ctrl = controls[c];
            const float livePos = c < livePositions.size() ? juce::jlimit(0.0f, 1.0f, livePositions[c]) : 0.5f;
            const auto it = row.controlSpecs.find(ctrl.primaryElementId());
            const juce::String specText = it != row.controlSpecs.end() ? it->second : juce::String();

            if (ctrl.kind == SchematicModel::LiveControl::Kind::Pot)
            {
                const auto parsed = parseNumericRangeSpec(specText, 0.0, 10.0,
                                                          static_cast<double>(livePos) * 10.0, 1.0, true);
                if (! parsed.ok())
                {
                    expansion.error = ctrl.name + ": " + parsed.error;
                    expansion.errorColumn = static_cast<int>(c);
                    return expansion;
                }

                controlGrid[c].reserve(parsed.values.size());
                for (const double v : parsed.values)
                    controlGrid[c].push_back(static_cast<float>(juce::jlimit(0.0, 1.0, v / 10.0)));
            }
            else
            {
                const int defaultIdx = SchematicModel::Element::positionForValue(livePos, ctrl.positions);
                const auto parsed = parseSwitchSpec(specText, ctrl.positions, defaultIdx, ctrl.offPosition);
                if (! parsed.ok())
                {
                    expansion.error = ctrl.name + ": " + parsed.error;
                    expansion.errorColumn = static_cast<int>(c);
                    return expansion;
                }

                const int top = juce::jmax(1, ctrl.positions - 1);
                controlGrid[c].reserve(parsed.values.size());
                for (const double idx : parsed.values)
                    controlGrid[c].push_back(static_cast<float>(idx) / static_cast<float>(top));
            }
        }

        std::vector<double> inGains { 0.0 };
        std::vector<double> outGains { 0.0 };

        if (applyGains)
        {
            const auto [lo, hi] = gainUnitBounds(levelUnit);
            const auto unitLbl = levelUnitLabel(levelUnit);

            const auto parseGainCol = [&] (const juce::String& spec, bool isIn, double liveDb,
                                           int colIndex, std::vector<double>& target) -> bool
            {
                const auto parsed = parseNumericRangeSpec(
                    spec, lo, hi, gainDbToUnit(liveDb, isIn, levelUnit), 3.0, false);
                if (! parsed.ok())
                {
                    expansion.error = (isIn ? "IN " : "OUT ") + unitLbl + ": " + parsed.error;
                    expansion.errorColumn = colIndex;
                    return false;
                }
                target.clear();
                target.reserve(parsed.values.size());
                for (const double v : parsed.values)
                    target.push_back(unitToGainDb(v, isIn, levelUnit));
                return true;
            };

            if (! parseGainCol(row.inputGainSpec, true, liveInputGainDb, static_cast<int>(numControls), inGains)
                || ! parseGainCol(row.outputGainSpec, false, liveOutputGainDb, static_cast<int>(numControls) + 1, outGains))
                return expansion;
        }

        // Check total Cartesian product count before allocating.
        long long total = 1;
        const int cap = juce::jmax(1, maxRunsPerRow);
        const auto checkCap = [&] (size_t factor) -> bool
        {
            total *= static_cast<long long>(factor);
            if (total > cap)
            {
                expansion.error = "Row exceeds " + juce::String(cap) + " combinations";
                return false;
            }
            return true;
        };

        for (const auto& vals : controlGrid)
            if (! checkCap(vals.size()))
                return expansion;
        if (! checkCap(inGains.size()) || ! checkCap(outGains.size()))
            return expansion;

        const auto tags = computeControlTags(controls);
        const auto customLabel = row.label.trim();
        const auto baseLabel = customLabel.isNotEmpty()
                                   ? customLabel
                                   : (defaultSchematicName.trim().isNotEmpty() ? defaultSchematicName.trim()
                                                                               : juce::String("Celine"));
        const bool isMultiRun = total > 1;
        const auto unitStr = levelUnitLabel(levelUnit);

        expansion.entries.reserve(static_cast<size_t>(total));

        std::vector<float> currentPos(numControls, 0.5f);
        auto emit = [&] (double inDb, double outDb)
        {
            BatchEntry entry;
            entry.sourceRowIndex = rowIndex;
            entry.inputGainDb = inDb;
            entry.outputGainDb = outDb;

            for (size_t c = 0; c < numControls; ++c)
                for (const int elId : controls[c].elementIds)
                    entry.controlValues.emplace_back(elId, currentPos[c]);

            const double effInDb = applyGains ? inDb : 0.0;
            const double effOutDb = applyGains ? outDb : 0.0;
            const juce::String inTag = "IN" + formatGainInUnit(effInDb, true, levelUnit, true);
            const juce::String outTag = "OUT" + formatGainInUnit(effOutDb, false, levelUnit, true);
            const juce::String levelsTag = inTag + " " + outTag;

            // 1. All knob/switch values (always included in the filename).
            juce::StringArray knobTokens;
            for (size_t c = 0; c < numControls; ++c)
                knobTokens.add(Detail::sanitiseReadablePart(formatSingleControlToken(controls[c], tags[static_cast<int>(c)], currentPos[c])));
            const juce::String knobsTag = knobTokens.joinIntoString(" ");

            // 2. Settings portion: "<KNOBS> - <IN/OUT>" (or "<IN/OUT>" when no controls).
            entry.settingsTag = knobsTag.isNotEmpty()
                                    ? (knobsTag + " - " + levelsTag)
                                    : levelsTag;

            // 3. Complete filename stem: "<SchematicName|Custom> - <KNOBS> - <IN/OUT>" always.
            const auto cleanBaseLabel = Detail::sanitiseReadablePart(baseLabel);
            entry.fileStem = (cleanBaseLabel.isNotEmpty() ? cleanBaseLabel : juce::String("Celine"))
                           + " - " + entry.settingsTag;

            // 4. Concise display title for the Outputs list.
            juce::StringArray displayParts;
            if (customLabel.isNotEmpty())
                displayParts.add(customLabel);

            const bool onlyVaried = customLabel.isNotEmpty() && isMultiRun;
            if (customLabel.isEmpty() || isMultiRun)
            {
                for (size_t c = 0; c < numControls; ++c)
                    if (! onlyVaried || controlGrid[c].size() > 1)
                        displayParts.add(formatSingleControlToken(controls[c], tags[static_cast<int>(c)], currentPos[c]));

                if (applyGains && ((! onlyVaried && std::abs(inDb) >= 0.05) || inGains.size() > 1))
                    displayParts.add(inTag);
                if (applyGains && ((! onlyVaried && std::abs(outDb) >= 0.05) || outGains.size() > 1))
                    displayParts.add(outTag);
            }

            if (displayParts.isEmpty())
                displayParts.add(baseLabel);

            entry.name = displayParts.joinIntoString(" ");

            // 5. Readable per-capture settings summary line in the selected unit.
            juce::StringArray summaryParts;
            for (size_t c = 0; c < numControls; ++c)
                summaryParts.add(controls[c].name + " " + formatControlValueForCell(controls[c], currentPos[c]));
            summaryParts.add("IN " + formatGainInUnit(effInDb, true, levelUnit, false) + " " + unitStr);
            summaryParts.add("OUT " + formatGainInUnit(effOutDb, false, levelUnit, false) + " " + unitStr);

            entry.summary = summaryParts.joinIntoString(juce::String::fromUTF8("  \xc2\xb7  "));
            expansion.entries.push_back(std::move(entry));
        };

        std::function<void(size_t)> recurse = [&] (size_t col)
        {
            if (col == numControls)
            {
                for (const double inDb : inGains)
                    for (const double outDb : outGains)
                        emit(inDb, outDb);
                return;
            }

            for (const float p : controlGrid[col])
            {
                currentPos[col] = p;
                recurse(col + 1);
            }
        };

        recurse(0);
        return expansion;
    }

    juce::String formatControlSnapshot(const std::vector<SchematicModel::LiveControl>& controls,
                                       const std::vector<float>& positions)
    {
        if (controls.empty())
            return {};

        const auto tags = computeControlTags(controls);
        juce::StringArray tokens;
        for (size_t i = 0; i < controls.size(); ++i)
        {
            const float pos = i < positions.size()
                                  ? juce::jlimit(0.0f, 1.0f, positions[i])
                                  : 0.5f;
            tokens.add(formatSingleControlToken(controls[i], tags[static_cast<int>(i)], pos));
        }

        return tokens.joinIntoString(" ");
    }
} // namespace OfflineRender
