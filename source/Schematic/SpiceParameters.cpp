#include "SpiceParameters.h"

#include "ModelLibrary.h"
#include "SchematicBuilder.h"

#include <CelineEngine/Components/Finite.h>

#include <cerrno>
#include <cmath>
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
        bool parseCLocaleDouble(const char* text, double& out) noexcept
        {
            char* end = nullptr;
            errno = 0;
           #if defined (_WIN32)
            static const _locale_t cLocale = _create_locale(LC_NUMERIC, "C");
            const double v = cLocale != nullptr ? _strtod_l(text, &end, cLocale) : std::strtod(text, &end);
           #else
            static const locale_t cLocale = newlocale(LC_NUMERIC_MASK, "C", static_cast<locale_t>(nullptr));
            const double v = cLocale != nullptr ? strtod_l(text, &end, cLocale) : std::strtod(text, &end);
           #endif
            if (end == text || *end != '\0' || ! CircuitComponents::Finite::isFinite(v))
                return false;
            out = v;
            return true;
        }
        /** One parameter of one kind of device: what the panel shows, and where it lives on
            the engine's model. Read and written through the same pair, so the figure a factory
            row shows and the one a card builds with can never be two fields. */
        template <typename Model>
        struct Field
        {
            SpiceParameter parameter;
            double (*get)(const Model&);
            void (*set)(Model&, double);
        };

        using DiodeModel = Circuit::DiodeModel;
        using BjtModel = Circuit::BjtModel;
        using JfetModel = Circuit::JfetModel;
        using MosfetModel = Circuit::MosfetModel;

        using Range = SpiceRange;

        // Units, in UTF-8.
        const char* const ohms = "\xce\xa9";
        const char* const perVoltSquared = "A/V\xc2\xb2";

        // Every field the engine's diode has but its thermal voltage, which every model shares:
        // a factory diode duplicated is that diode to the bit. ISR and NR are the second
        // junction a Schottky's guard ring is (SPICE's recombination current has the same form).
        const std::vector<Field<DiodeModel>>& diodeFields()
        {
            static const std::vector<Field<DiodeModel>> fields {
                {{"IS", "A", "Saturation current (sets forward voltage)", Range::positive, 1.0e-14},
                 [](const DiodeModel& m) { return m.saturationCurrent; },
                 [](DiodeModel& m, double v) { m.saturationCurrent = v; }},
                {{"N", "", "Emission coefficient (controls knee softness)", Range::positive, 1.0},
                 [](const DiodeModel& m) { return m.emissionCoefficient; },
                 [](DiodeModel& m, double v) { m.emissionCoefficient = v; }},
                {{"RS", ohms, "Series resistance (0 = disabled)", Range::nonNegative, 0.0},
                 [](const DiodeModel& m) { return m.seriesResistance; },
                 [](DiodeModel& m, double v) { m.seriesResistance = v; }},
                {{"CJO", "F", "Zero-bias junction capacitance (0 = disabled)", Range::nonNegative, 0.0},
                 [](const DiodeModel& m) { return m.junctionCapacitance; },
                 [](DiodeModel& m, double v) { m.junctionCapacitance = v; }},
                {{"TT", "s", "Transit time / reverse recovery (0 = disabled)", Range::nonNegative, 0.0},
                 [](const DiodeModel& m) { return m.transitTime; },
                 [](DiodeModel& m, double v) { m.transitTime = v; }},
                {{"BV", "V", "Reverse breakdown voltage, e.g. Zener (0 = disabled)", Range::nonNegative, 0.0},
                 [](const DiodeModel& m) { return m.breakdownVoltage; },
                 [](DiodeModel& m, double v) { m.breakdownVoltage = v; }},
                {{"IBV", "A", "Test current at breakdown voltage", Range::positive, 1.0e-3},
                 [](const DiodeModel& m) { return m.breakdownCurrent; },
                 [](DiodeModel& m, double v) { m.breakdownCurrent = v; }},
                {{"NBV", "", "Breakdown emission coefficient (knee softness)", Range::positive, 1.0},
                 [](const DiodeModel& m) { return m.breakdownEmission; },
                 [](DiodeModel& m, double v) { m.breakdownEmission = v; }},
                {{"ISR", "A", "Recombination / guard-ring saturation current (0 = disabled)", Range::nonNegative, 0.0},
                 [](const DiodeModel& m) { return m.guardRingSaturationCurrent; },
                 [](DiodeModel& m, double v) { m.guardRingSaturationCurrent = v; }},
                {{"NR", "", "Recombination / guard-ring emission coefficient", Range::positive, 2.0},
                 [](const DiodeModel& m) { return m.guardRingEmission; },
                 [](DiodeModel& m, double v) { m.guardRingEmission = v; }},
            };

            return fields;
        }

        // Gummel-Poon as the engine has it: every field but the polarity and the Darlington
        // pair, which are the model's kind.
        const std::vector<Field<BjtModel>>& bjtFields()
        {
            static const std::vector<Field<BjtModel>> fields {
                {{"IS", "A", "Saturation current (sets base-emitter voltage)", Range::positive, 1.0e-16},
                 [](const BjtModel& m) { return m.saturationCurrent; },
                 [](BjtModel& m, double v) { m.saturationCurrent = v; }},
                {{"BF", "", "Forward current gain (beta / hFE)", Range::positive, 100.0},
                 [](const BjtModel& m) { return m.forwardBeta; },
                 [](BjtModel& m, double v) { m.forwardBeta = v; }},
                {{"BR", "", "Reverse current gain", Range::positive, 1.0},
                 [](const BjtModel& m) { return m.reverseBeta; },
                 [](BjtModel& m, double v) { m.reverseBeta = v; }},
                {{"NF", "", "Forward emission coefficient", Range::positive, 1.0},
                 [](const BjtModel& m) { return m.forwardEmission; },
                 [](BjtModel& m, double v) { m.forwardEmission = v; }},
                {{"NR", "", "Reverse emission coefficient", Range::positive, 1.0},
                 [](const BjtModel& m) { return m.reverseEmission; },
                 [](BjtModel& m, double v) { m.reverseEmission = v; }},
                {{"VAF", "V", "Forward Early voltage (0 = disabled)", Range::nonNegative, 0.0},
                 [](const BjtModel& m) { return m.forwardEarlyVoltage; },
                 [](BjtModel& m, double v) { m.forwardEarlyVoltage = v; }},
                {{"IKF", "A", "Forward knee current for gain roll-off (0 = disabled)", Range::nonNegative, 0.0},
                 [](const BjtModel& m) { return m.forwardKneeCurrent; },
                 [](BjtModel& m, double v) { m.forwardKneeCurrent = v; }},
                {{"ISE", "A", "Base-emitter leakage current (0 = disabled)", Range::nonNegative, 0.0},
                 [](const BjtModel& m) { return m.baseEmitterLeakage; },
                 [](BjtModel& m, double v) { m.baseEmitterLeakage = v; }},
                {{"NE", "", "Base-emitter leakage emission coefficient", Range::positive, 1.5},
                 [](const BjtModel& m) { return m.baseEmitterLeakageEmission; },
                 [](BjtModel& m, double v) { m.baseEmitterLeakageEmission = v; }},
                {{"ISC", "A", "Base-collector leakage current (0 = disabled)", Range::nonNegative, 0.0},
                 [](const BjtModel& m) { return m.baseCollectorLeakage; },
                 [](BjtModel& m, double v) { m.baseCollectorLeakage = v; }},
                {{"NC", "", "Base-collector leakage emission coefficient", Range::positive, 2.0},
                 [](const BjtModel& m) { return m.baseCollectorLeakageEmission; },
                 [](BjtModel& m, double v) { m.baseCollectorLeakageEmission = v; }},
                {{"CJE", "F", "Base-emitter junction capacitance (0 = disabled)", Range::nonNegative, 0.0},
                 [](const BjtModel& m) { return m.capBaseEmitter; },
                 [](BjtModel& m, double v) { m.capBaseEmitter = v; }},
                {{"CJC", "F", "Base-collector junction capacitance (0 = disabled)", Range::nonNegative, 0.0},
                 [](const BjtModel& m) { return m.capBaseCollector; },
                 [](BjtModel& m, double v) { m.capBaseCollector = v; }},
            };

            return fields;
        }

        // Shichman-Hodges with its gate junction and the two capacitances.
        const std::vector<Field<JfetModel>>& jfetFields()
        {
            static const std::vector<Field<JfetModel>> fields {
                {{"VTO", "V", "Pinch-off voltage", Range::any, -2.0},
                 [](const JfetModel& m) { return m.threshold; },
                 [](JfetModel& m, double v) { m.threshold = v; }},
                {{"BETA", perVoltSquared, "Transconductance parameter", Range::positive, 1.0e-4},
                 [](const JfetModel& m) { return m.beta; },
                 [](JfetModel& m, double v) { m.beta = v; }},
                {{"LAMBDA", "/V", "Channel-length modulation (0 = disabled)", Range::nonNegative, 0.0},
                 [](const JfetModel& m) { return m.lambda; },
                 [](JfetModel& m, double v) { m.lambda = v; }},
                {{"IS", "A", "Gate junction saturation current", Range::positive, 1.0e-14},
                 [](const JfetModel& m) { return m.gateSaturationCurrent; },
                 [](JfetModel& m, double v) { m.gateSaturationCurrent = v; }},
                {{"N", "", "Gate junction emission coefficient", Range::positive, 1.0},
                 [](const JfetModel& m) { return m.gateEmission; },
                 [](JfetModel& m, double v) { m.gateEmission = v; }},
                {{"CGS", "F", "Gate-source capacitance (0 = disabled)", Range::nonNegative, 0.0},
                 [](const JfetModel& m) { return m.capGateSource; },
                 [](JfetModel& m, double v) { m.capGateSource = v; }},
                {{"CGD", "F", "Gate-drain capacitance (0 = disabled)", Range::nonNegative, 0.0},
                 [](const JfetModel& m) { return m.capGateDrain; },
                 [](JfetModel& m, double v) { m.capGateDrain = v; }},
            };

            return fields;
        }

        // A VDMOS card, its body diode included. The engine keeps the threshold as a
        // magnitude; SPICE writes a P-channel part's negative, and so does this. NSUB is not
        // SPICE's: it is how the engine rounds the channel's turn-on (its subthreshold slope).
        const std::vector<Field<MosfetModel>>& mosfetFields()
        {
            static const std::vector<Field<MosfetModel>> fields {
                {{"VTO", "V", "Threshold voltage (negative for P-channel)", Range::any, 0.0},
                 [](const MosfetModel& m) { return m.polaritySign() * m.threshold; },
                 [](MosfetModel& m, double v) { m.threshold = m.polaritySign() * v; }},
                {{"KP", perVoltSquared, "Transconductance parameter", Range::positive, 1.0},
                 [](const MosfetModel& m) { return m.transconductance; },
                 [](MosfetModel& m, double v) { m.transconductance = v; }},
                {{"LAMBDA", "/V", "Channel-length modulation (0 = disabled)", Range::nonNegative, 0.0},
                 [](const MosfetModel& m) { return m.lambda; },
                 [](MosfetModel& m, double v) { m.lambda = v; }},
                {{"RS", ohms, "Source resistance (0 = disabled)", Range::nonNegative, 0.0},
                 [](const MosfetModel& m) { return m.sourceResistance; },
                 [](MosfetModel& m, double v) { m.sourceResistance = v; }},
                {{"NSUB", "", "Subthreshold slope (controls turn-on softness)", Range::positive, 1.5},
                 [](const MosfetModel& m) { return m.subthresholdSlope; },
                 [](MosfetModel& m, double v) { m.subthresholdSlope = v; }},
                {{"IS", "A", "Body diode saturation current", Range::positive, 1.0e-14},
                 [](const MosfetModel& m) { return m.bodyDiodeSaturationCurrent; },
                 [](MosfetModel& m, double v) { m.bodyDiodeSaturationCurrent = v; }},
                {{"N", "", "Body diode emission coefficient", Range::positive, 1.0},
                 [](const MosfetModel& m) { return m.bodyDiodeEmission; },
                 [](MosfetModel& m, double v) { m.bodyDiodeEmission = v; }},
                {{"CGS", "F", "Gate-source capacitance (0 = disabled)", Range::nonNegative, 0.0},
                 [](const MosfetModel& m) { return m.capGateSource; },
                 [](MosfetModel& m, double v) { m.capGateSource = v; }},
                {{"CGD", "F", "Gate-drain capacitance (0 = disabled)", Range::nonNegative, 0.0},
                 [](const MosfetModel& m) { return m.capGateDrain; },
                 [](MosfetModel& m, double v) { m.capGateDrain = v; }},
            };

            return fields;
        }

        template <typename Model>
        std::vector<SpiceParameter> parametersOf(const std::vector<Field<Model>>& fields)
        {
            std::vector<SpiceParameter> parameters;
            for (const auto& field : fields)
                parameters.push_back(field.parameter);
            return parameters;
        }

        /** The card's value of `name`, or its default where it has none. */
        double valueOr(const SpiceValues& values, const SpiceParameter& parameter)
        {
            const auto found = values.find(parameter.name);
            return found != values.end() ? found->second : parameter.defaultValue;
        }

        /** `blank` (the engine's model with the kind already set on it), each field set to the
            card's value for it. */
        template <typename Model>
        Model cardModel(const SpiceValues& values, const std::vector<Field<Model>>& fields, Model blank)
        {
            for (const auto& field : fields)
                field.set(blank, valueOr(values, field.parameter));

            return blank;
        }

        template <typename Model>
        SpiceValues figuresOf(const std::vector<Field<Model>>& fields, const Model& model)
        {
            SpiceValues values;

            for (const auto& field : fields)
                values[field.parameter.name] = field.get(model);

            return values;
        }

        /** The library model a part names, or none: a factory model, or a library model this
            process no longer knows. */
        std::optional<UserModel> libraryModelOf(const Element& element)
        {
            if (! isUserModelIndex(element.type, element.modelIndex) || element.unresolvedModelId.isNotEmpty())
                return std::nullopt;

            return ModelLibrary::instance().get(element.type, element.modelIndex - getFactoryModelCount(element.type));
        }

        bool isReverseKind(const juce::String& kind)
        {
            return kind.startsWithIgnoreCase("PNP") || kind.startsWithIgnoreCase("P-channel");
        }

        bool isDarlingtonKind(const juce::String& kind)
        {
            return kind.containsIgnoreCase("Darlington");
        }
    } // namespace

    const std::vector<SpiceParameter>& getSpiceParameters(ElementType type)
    {
        static const std::vector<SpiceParameter> diode = parametersOf(diodeFields());
        static const std::vector<SpiceParameter> bjt = parametersOf(bjtFields());
        static const std::vector<SpiceParameter> jfet = parametersOf(jfetFields());
        static const std::vector<SpiceParameter> mosfet = parametersOf(mosfetFields());
        static const std::vector<SpiceParameter> none;

        // Ifs rather than a switch: every other type has none, which a switch over the whole
        // enum would have to list.
        if (type == ElementType::Diode)      return diode;
        if (type == ElementType::Transistor) return bjt;
        if (type == ElementType::Jfet)       return jfet;
        if (type == ElementType::Mosfet)     return mosfet;
        return none;
    }

    const SpiceParameter* findSpiceParameter(ElementType type, const juce::String& name)
    {
        for (const auto& parameter : getSpiceParameters(type))
            if (name == parameter.name)
                return &parameter;

        return nullptr;
    }

    bool isValidSpiceValue(const SpiceParameter& parameter, double value) noexcept
    {
        if (! CircuitComponents::Finite::isFinite(value))
            return false;

        switch (parameter.range)
        {
            case SpiceRange::positive:    return value > 0.0;
            case SpiceRange::nonNegative: return value >= 0.0;
            case SpiceRange::any:         return true;
        }

        return false;
    }

    juce::String describeSpiceRange(const SpiceParameter& parameter)
    {
        switch (parameter.range)
        {
            case SpiceRange::positive:    return juce::String(parameter.name) + " must be above zero";
            case SpiceRange::nonNegative: return juce::String(parameter.name) + " must be zero or more";
            case SpiceRange::any:         break;
        }

        return juce::String(parameter.name) + " must be a valid number";
    }

    SpiceValues getDefaultSpiceValues(ElementType type)
    {
        SpiceValues values;

        for (const auto& parameter : getSpiceParameters(type))
            values[parameter.name] = parameter.defaultValue;

        return values;
    }

    SpiceValues getFactorySpiceValues(ElementType type, int factoryIndex)
    {
        if (type == ElementType::Diode)      return figuresOf(diodeFields(), diodeModelFor(factoryIndex));
        if (type == ElementType::Transistor) return figuresOf(bjtFields(), transistorModelFor(factoryIndex));
        if (type == ElementType::Jfet)       return figuresOf(jfetFields(), jfetModelFor(factoryIndex));
        if (type == ElementType::Mosfet)     return figuresOf(mosfetFields(), mosfetModelFor(factoryIndex));
        return {};
    }

    const SpiceParameter* findInvalidSpiceValue(ElementType type, const SpiceValues& values)
    {
        for (const auto& parameter : getSpiceParameters(type))
            if (const auto found = values.find(parameter.name);
                found != values.end() && ! isValidSpiceValue(parameter, found->second))
                return &parameter;

        return nullptr;
    }

    bool isBasicSpiceParameter(ElementType type, const juce::String& name)
    {
        if (type == ElementType::Diode)
            return name == "IS" || name == "N" || name == "RS" || name == "CJO" || name == "BV";
        if (type == ElementType::Transistor)
            return name == "IS" || name == "BF" || name == "VAF" || name == "CJE" || name == "CJC";
        if (type == ElementType::Jfet)
            return name == "VTO" || name == "BETA" || name == "LAMBDA" || name == "CGS" || name == "CGD";
        if (type == ElementType::Mosfet)
            return name == "VTO" || name == "KP" || name == "LAMBDA" || name == "RS" || name == "CGS" || name == "CGD";
        return false;
    }

    juce::String checkSpiceSoftRange(const SpiceParameter& parameter, double value)
    {
        const juce::String name (parameter.name);
        auto warn = [&name] (const char* detailUtf8)
        {
            return name + " " + juce::String::fromUTF8 (detailUtf8);
        };

        struct SoftLimit
        {
            const char* name;
            double minValue;
            double maxValue;
            bool checkAbs;
            bool positiveOnlyMin;
            const char* messageUtf8;
        };

        static constexpr SoftLimit limits[] = {
            { "IS",     1.0e-24, 1.0e-2, false, true,  "is outside the usual range (1e-24 to 1e-2 A)" },
            { "ISR",    1.0e-24, 1.0e-2, false, true,  "is outside the usual range (1e-24 to 1e-2 A)" },
            { "ISE",    1.0e-24, 1.0e-2, false, true,  "is outside the usual range (1e-24 to 1e-2 A)" },
            { "ISC",    1.0e-24, 1.0e-2, false, true,  "is outside the usual range (1e-24 to 1e-2 A)" },
            { "IBV",   -1.0e300, 100.0,  false, false, "is unusually high (over 100 A)" },
            { "IKF",   -1.0e300, 100.0,  false, false, "is unusually high (over 100 A)" },
            { "VTO",    0.0,     50.0,   true,  false, "is unusually high (over 50 V)" },
            { "BF",     1.0,     5000.0, false, false, "is outside the usual range (1 to 5000)" },
            { "BR",     0.01,    500.0,  false, false, "is outside the usual range (0.01 to 500)" },
            { "N",      0.2,     15.0,   false, false, "is outside the usual range (0.2 to 15)" },
            { "NF",     0.2,     15.0,   false, false, "is outside the usual range (0.2 to 15)" },
            { "NR",     0.2,     15.0,   false, false, "is outside the usual range (0.2 to 15)" },
            { "NE",     0.2,     15.0,   false, false, "is outside the usual range (0.2 to 15)" },
            { "NC",     0.2,     15.0,   false, false, "is outside the usual range (0.2 to 15)" },
            { "NBV",    0.2,     15.0,   false, false, "is outside the usual range (0.2 to 15)" },
            { "NSUB",   0.2,     15.0,   false, false, "is outside the usual range (0.2 to 15)" },
            { "CJO",   -1.0e300, 1.0e-6, false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CJE",   -1.0e300, 1.0e-6, false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CJC",   -1.0e300, 1.0e-6, false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CGS",   -1.0e300, 1.0e-6, false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CGD",   -1.0e300, 1.0e-6, false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "RS",    -1.0e300, 1.0e4,  false, false, "is unusually high (over 10 k\xce\xa9)" },
            { "BV",    -1.0e300, 2000.0, false, false, "is unusually high (over 2000 V)" },
            { "VAF",   -1.0e300, 2000.0, false, false, "is unusually high (over 2000 V)" },
            { "BETA",  -1.0e300, 100.0,  false, false, "is unusually high (over 100 A/V\xc2\xb2)" },
            { "KP",    -1.0e300, 1000.0, false, false, "is unusually high (over 1000 A/V\xc2\xb2)" },
            { "LAMBDA",-1.0e300, 1.0,    false, false, "is unusually high (over 1 /V)" },
            { "TT",    -1.0e300, 1.0e-3, false, false, "is unusually high (over 1 ms)" },
        };

        for (const auto& rule : limits)
        {
            if (name != rule.name)
                continue;

            const double tested = rule.checkAbs ? std::abs(value) : value;
            if (rule.positiveOnlyMin)
            {
                if (tested > 0.0 && (tested < rule.minValue || tested > rule.maxValue))
                    return warn(rule.messageUtf8);
            }
            else if (tested < rule.minValue || tested > rule.maxValue)
            {
                return warn(rule.messageUtf8);
            }
            break;
        }

        return {};
    }

    bool parseSpiceModelCard(const juce::String& cardText, UserModel& out,
                             juce::StringArray& ignoredOut, juce::String& errorOut)
    {
        ignoredOut.clear();
        errorOut.clear();

        // Skip blank lines, `*` comments, and any header text before the first `.model` line;
        // join `+` continuation lines and strip inline `;` or `$` comments.
        juce::String joined;
        const auto lines = juce::StringArray::fromLines(cardText);

        for (const auto& rawLine : lines)
        {
            auto line = rawLine.trim();
            if (line.isEmpty() || line.startsWithChar('*'))
                continue;

            for (const auto commentChar : { ';', '$' })
                if (const int pos = line.indexOfChar(commentChar); pos >= 0)
                    line = line.substring(0, pos).trim();

            if (line.isEmpty())
                continue;

            if (joined.isEmpty())
            {
                if (line.startsWithIgnoreCase(".model")
                    && (line.length() == 6 || juce::CharacterFunctions::isWhitespace(line[6])))
                    joined = line;
            }
            else if (line.startsWithChar('+'))
            {
                joined << " " << line.substring(1).trim();
            }
            else
            {
                break; // Only parse the first .model card.
            }
        }

        if (joined.isEmpty())
        {
            errorOut = "No SPICE .model card found in the clipboard.";
            return false;
        }

        // Tokenise while treating whitespace, `(`, `)`, and `,` as separators,
        // and emitting `=` as its own token so KEY=VAL, KEY = VAL, KEY =VAL, KEY= VAL all parse.
        juce::StringArray tokens;
        {
            juce::String current;
            auto flush = [&]
            {
                if (current.isNotEmpty())
                {
                    tokens.add(current);
                    current.clear();
                }
            };

            for (const auto c : joined)
            {
                if (juce::CharacterFunctions::isWhitespace(c) || c == '(' || c == ')' || c == ',')
                {
                    flush();
                }
                else if (c == '=')
                {
                    flush();
                    tokens.add("=");
                }
                else
                {
                    current += juce::String::charToString(c);
                }
            }
            flush();
        }

        if (tokens.size() < 3 || ! tokens[0].equalsIgnoreCase(".model"))
        {
            errorOut = "Invalid .model line. Expected .model NAME TYPE (PARAM=VALUE).";
            return false;
        }

        const auto name = tokens[1].trim();
        const auto deviceType = tokens[2].toUpperCase();

        UserModel model;
        model.name = name;

        if (deviceType == "D")
        {
            model.type = ElementType::Diode;
            model.kind = "Silicon";
        }
        else if (deviceType == "NPN")
        {
            model.type = ElementType::Transistor;
            model.kind = "NPN";
        }
        else if (deviceType == "PNP")
        {
            model.type = ElementType::Transistor;
            model.kind = "PNP";
        }
        else if (deviceType == "NJF")
        {
            model.type = ElementType::Jfet;
            model.kind = "N-channel";
        }
        else if (deviceType == "PJF")
        {
            model.type = ElementType::Jfet;
            model.kind = "P-channel";
        }
        else if (deviceType == "NMOS" || deviceType == "VDMOS")
        {
            model.type = ElementType::Mosfet;
            model.kind = "N-channel";
        }
        else if (deviceType == "PMOS")
        {
            model.type = ElementType::Mosfet;
            model.kind = "P-channel";
        }
        else
        {
            errorOut = "Unsupported device type \"" + tokens[2] + "\" in .model card.";
            return false;
        }

        model.parameters = getDefaultSpiceValues(model.type);

        // Because `=` is emitted as its own token, every KEY=VAL form arrives as [KEY, "=", VAL].
        for (int i = 3; i < tokens.size(); ++i)
        {
            const auto token = tokens[i].toUpperCase();

            // Bare LTspice VDMOS channel flags (no `=`).
            if (token == "PCHAN")
            {
                if (model.type == ElementType::Mosfet)
                    model.kind = "P-channel";
                continue;
            }
            if (token == "NCHAN")
            {
                if (model.type == ElementType::Mosfet)
                    model.kind = "N-channel";
                continue;
            }

            if (i + 1 >= tokens.size() || tokens[i + 1] != "=")
                continue;

            if (i + 2 >= tokens.size())
            {
                ignoredOut.addIfNotAlreadyThere(token + " (missing value)");
                ++i;
                continue;
            }

            const auto nextUpper = tokens[i + 2].toUpperCase();
            const bool nextIsFlag = (nextUpper == "PCHAN" || nextUpper == "NCHAN");
            const bool nextIsKeyVal = (i + 3 < tokens.size() && tokens[i + 3] == "=");
            if (nextIsFlag || nextIsKeyVal || tokens[i + 2] == "=")
            {
                ignoredOut.addIfNotAlreadyThere(token + " (missing value)");
                ++i; // Consume only "=", leaving the next parameter or flag intact.
                continue;
            }

            const auto key = token;
            const auto valText = tokens[i + 2].trim();
            i += 2;

            // In standard SPICE MOSFET .model cards, NSUB is substrate doping (~1e16 cm^-3),
            // whereas Céline's NSUB is a custom subthreshold slope factor (~1.5). Ignore it on
            // pasted SPICE cards so manufacturer models don't blow up subthreshold smoothing.
            if (model.type == ElementType::Mosfet && key.equalsIgnoreCase("NSUB"))
            {
                ignoredOut.addIfNotAlreadyThere(key);
                continue;
            }

            const auto* parameter = findSpiceParameter(model.type, key);
            if (parameter == nullptr)
            {
                ignoredOut.addIfNotAlreadyThere(key);
                continue;
            }

            double parsed = 0.0;
            if (! parseSpiceValue(valText, parsed))
            {
                ignoredOut.addIfNotAlreadyThere(key + " (invalid value)");
                continue;
            }

            if (! isValidSpiceValue(*parameter, parsed))
            {
                ignoredOut.addIfNotAlreadyThere(key + " (out of range)");
                continue;
            }

            model.parameters[parameter->name] = parsed;
        }

        out = std::move(model);
        return true;
    }

    //==========================================================================
    juce::StringArray getModelKinds(ElementType type)
    {
        if (type == ElementType::Diode)      return { "Silicon", "Germanium", "Schottky", "LED", "Zener" };
        if (type == ElementType::Transistor) return { "NPN", "PNP", "NPN Darlington", "PNP Darlington" };
        if (type == ElementType::Jfet || type == ElementType::Mosfet) return { "N-channel", "P-channel" };
        return {};
    }

    juce::String getFactoryModelKind(ElementType type, int factoryIndex)
    {
        const auto group = getModelGroup(type, factoryIndex);

        if (type == ElementType::Transistor && transistorModelFor(factoryIndex).darlington)
            return group + " Darlington";

        return group;
    }

    int getClosestFactoryModel(ElementType type, const juce::String& kind)
    {
        // The same kind exactly (a Darlington's polarity and its pair); else the same
        // polarity; else the type's first.
        for (int i = 0; i < getFactoryModelCount(type); ++i)
            if (getFactoryModelKind(type, i) == kind)
                return i;

        for (int i = 0; i < getFactoryModelCount(type); ++i)
            if (isReversePolarity(type, i) == isReverseKind(kind))
                return i;

        return 0;
    }

    //==========================================================================
    Circuit::DiodeModel diodeModelFrom(const SpiceValues& values, const juce::String&)
    {
        // The kind is the symbol only: a Zener is a diode with a BV.
        return cardModel(values, diodeFields(), DiodeModel {});
    }

    Circuit::BjtModel transistorModelFrom(const SpiceValues& values, const juce::String& kind)
    {
        BjtModel blank;
        blank.polarity = isReverseKind(kind) ? BjtModel::Polarity::PNP : BjtModel::Polarity::NPN;
        blank.darlington = isDarlingtonKind(kind);
        return cardModel(values, bjtFields(), blank);
    }

    Circuit::JfetModel jfetModelFrom(const SpiceValues& values, const juce::String& kind)
    {
        JfetModel blank;
        blank.channel = isReverseKind(kind) ? JfetModel::Channel::P : JfetModel::Channel::N;
        return cardModel(values, jfetFields(), blank);
    }

    Circuit::MosfetModel mosfetModelFrom(const SpiceValues& values, const juce::String& kind)
    {
        // The channel first: VTO's sign is read against it.
        MosfetModel blank;
        blank.channel = isReverseKind(kind) ? MosfetModel::Channel::P : MosfetModel::Channel::N;
        return cardModel(values, mosfetFields(), blank);
    }

    //==========================================================================
    Circuit::DiodeModel diodeModelOf(const Element& element)
    {
        if (const auto model = libraryModelOf(element))
            return diodeModelFrom(model->parameters, model->kind);

        return diodeModelFor(element.modelIndex);
    }

    Circuit::BjtModel transistorModelOf(const Element& element)
    {
        if (const auto model = libraryModelOf(element))
            return transistorModelFrom(model->parameters, model->kind);

        return transistorModelFor(element.modelIndex);
    }

    Circuit::JfetModel jfetModelOf(const Element& element)
    {
        if (const auto model = libraryModelOf(element))
            return jfetModelFrom(model->parameters, model->kind);

        return jfetModelFor(element.modelIndex);
    }

    Circuit::MosfetModel mosfetModelOf(const Element& element)
    {
        if (const auto model = libraryModelOf(element))
            return mosfetModelFrom(model->parameters, model->kind);

        return mosfetModelFor(element.modelIndex);
    }

    //==========================================================================
    juce::String formatSpiceValue(double value, const juce::String& unit)
    {
        if (! CircuitComponents::Finite::isFinite(value))
            return "?";

        if (value == 0.0)
            return "0" + unit;

        struct Scale
        {
            double factor;
            const char* letter;
        };

        // SPICE's own letters: "meg", since "M" is milli to SPICE.
        static const Scale scales[] = {
            {1.0e12, "T"}, {1.0e9, "G"}, {1.0e6, "meg"}, {1.0e3, "k"}, {1.0, ""},
            {1.0e-3, "m"}, {1.0e-6, "u"}, {1.0e-9, "n"}, {1.0e-12, "p"}, {1.0e-15, "f"},
        };

        const double magnitude = std::abs(value);

        // Four significant figures, without trailing zeros.
        const auto figures = [](double scaled)
        {
            const double size = std::abs(scaled);
            const int decimals = size >= 100.0 ? 1 : size >= 10.0 ? 2 : 3;
            auto text = juce::String(scaled, decimals);

            while (text.containsChar('.') && text.endsWithChar('0'))
                text = text.dropLastCharacters(1);

            if (text.endsWithChar('.'))
                text = text.dropLastCharacters(1);

            return text;
        };

        // A unit that begins with a scale letter goes only after a scale letter of its own:
        // to SPICE "220F" is 220 femtofarads, and what is written must read back as itself.
        // Only a farad or more, or less than a femtofarad, is written without one.
        double scaled = 0.0;
        const bool unitReadsAsScale = unit.isNotEmpty() && parseSpiceValue("1" + unit, scaled)
                                   && ! juce::exactlyEqual(scaled, 1.0);
        const auto bareUnit = unitReadsAsScale ? juce::String() : unit;

        // Up to 1000 in units, so a gain or an Early voltage reads as a number.
        // Never attach a scale-conflicting bare unit like "F" without a prefix.
        if (magnitude >= 1.0 && magnitude < 1.0e3)
            return figures(value) + bareUnit;

        // Above tera (1e15): use scientific notation instead of overflowing into dozens of digits.
        if (magnitude >= 1.0e15)
        {
            const int exponent = static_cast<int>(std::floor(std::log10(magnitude)));
            const double mantissa = value / std::pow(10.0, exponent);
            return figures(mantissa) + "e" + juce::String(exponent) + bareUnit;
        }

        for (const auto& scale : scales)
            if (magnitude >= scale.factor * 0.9999999)
                return figures(value / scale.factor) + scale.letter + (scale.letter[0] == '\0' ? bareUnit : unit);

        // Below a femto: an exponent, four figures (guard subnormals like DBL_TRUE_MIN so
        // std::pow(10, -324) == 0 never divides by zero).
        const int exponent = static_cast<int>(std::floor(std::log10(magnitude)));
        const double scalePow = std::pow(10.0, exponent);
        const double mantissa = scalePow > 0.0
                                    ? (value / scalePow)
                                    : (value * 1.0e100 / std::pow(10.0, exponent + 100));
        return figures(mantissa) + "e" + juce::String(exponent) + bareUnit;
    }

    bool parseSpiceValue(const juce::String& text, double& valueOut)
    {
        // A pasted micro sign is a u. Character by character: String::replace() with the
        // Greek mu was found to take the omega of an ohm with it.
        juce::String mapped;
        for (const auto c : text.trim())
            mapped += juce::String::charToString((c == 0xb5 || c == 0x3bc) ? static_cast<juce::juce_wchar>('u') : c);

        const auto source = mapped.toLowerCase();

        // The number: sign, digits with an optional point, an optional exponent.
        int i = 0;
        const int length = source.length();
        const auto digitAt = [&source, length](int k) { return k < length && juce::CharacterFunctions::isDigit(source[k]); };

        if (i < length && (source[i] == '+' || source[i] == '-'))
            ++i;

        const int mantissaStart = i;
        while (digitAt(i))
            ++i;

        if (i < length && source[i] == '.')
        {
            ++i;
            while (digitAt(i))
                ++i;
        }

        // At least one digit, before or after the point.
        bool anyDigit = false;
        for (int k = mantissaStart; k < i; ++k)
            anyDigit = anyDigit || juce::CharacterFunctions::isDigit(source[k]);

        if (! anyDigit)
            return false;

        // An exponent only where digits follow the e; "5ev" is 5 and letters.
        if (i < length && source[i] == 'e')
        {
            int k = i + 1;
            if (k < length && (source[k] == '+' || source[k] == '-'))
                ++k;

            if (digitAt(k))
            {
                while (digitAt(k))
                    ++k;
                i = k;
            }
        }

        const auto numText = source.substring(0, i);
        bool anyNonZeroDigit = false;
        for (int k = mantissaStart; k < i; ++k)
        {
            const auto ch = source[k];
            if (ch == 'e')
                break;
            if (ch >= '1' && ch <= '9')
            {
                anyNonZeroDigit = true;
                break;
            }
        }

        // Parse locale-independently and fold power-of-10 metric suffixes into the decimal
        // exponent before conversion so values like "2.2p" yield the exact IEEE-754 double
        // matching XML serialisation ("2.2e-12") without 1-ULP multiply drift.
        auto rest = source.substring(i);

        struct Scale
        {
            const char* letters;
            int expDelta;
            double extraFactor;
        };

        // Longest first: meg and mil before m.
        static const Scale scales[] = {
            {"meg", 6,   1.0},   {"mil", -6, 25.4}, {"t", 12,  1.0}, {"g", 9,   1.0},
            {"k",   3,   1.0},   {"m",   -3, 1.0},  {"u", -6,  1.0}, {"n", -9,  1.0},
            {"p",   -12, 1.0},   {"f",   -15, 1.0},
        };

        int expDelta = 0;
        double extraFactor = 1.0;

        for (const auto& scale : scales)
        {
            if (rest.startsWith(scale.letters))
            {
                expDelta = scale.expDelta;
                extraFactor = scale.extraFactor;
                rest = rest.substring(juce::String(scale.letters).length());
                break;
            }
        }

        // Then nothing but the unit: letters, and the signs units are written with (an ohm,
        // either way it is typed and lower-cased, a slash, a square).
        const auto isUnitCharacter = [](juce::juce_wchar c)
        {
            return (c >= 'a' && c <= 'z') || c == '/' || c == 0xb2 || c == 0x3a9 || c == 0x3c9 || c == 0x2126;
        };

        for (const auto c : rest)
            if (! isUnitCharacter(c))
                return false;

        // Combine any explicit exponent with the suffix's power-of-10 delta when possible.
        juce::String parseStr = numText;
        if (expDelta != 0)
        {
            const int ePos = numText.indexOfChar('e');
            if (ePos < 0)
            {
                parseStr = numText + "e" + juce::String(expDelta);
            }
            else
            {
                const auto expPart = numText.substring(ePos + 1);
                if (expPart.length() <= 6)
                {
                    const int combined = expPart.getIntValue() + expDelta;
                    parseStr = numText.substring(0, ePos) + "e" + juce::String(combined);
                    expDelta = 0;
                }
            }
        }

        double value = 0.0;
        const auto utf8 = parseStr.toStdString();
        if (! parseCLocaleDouble(utf8.c_str(), value))
            return false;

        if (expDelta != 0 && parseStr == numText)
            value *= std::pow(10.0, expDelta);
        if (extraFactor != 1.0)
            value *= extraFactor;

        if (! CircuitComponents::Finite::isFinite(value))
            return false;

        // Reject true underflow (e.g. 1e-999) that collapsed a non-zero mantissa to 0.
        if (anyNonZeroDigit && value == 0.0)
            return false;

        valueOut = value;
        return true;
    }
} // namespace SchematicModel
