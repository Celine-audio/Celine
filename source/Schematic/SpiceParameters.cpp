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
        using TriodeModel = Circuit::TriodeModel;
        using PentodeModel = Circuit::PentodeModel;
        using VacuumDiodeModel = Circuit::VacuumDiodeModel;

        using Range = SpiceRange;

        // Units, in UTF-8.
        constexpr const char* ohms = "\xce\xa9";
        constexpr const char* perVoltSquared = "A/V\xc2\xb2";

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

        // Koren and Dempwolf-Zolzer triode parameters together, plus the shared interelectrode
        // capacitances. Both sets live on TriodeModel so duplicating any factory triode of
        // either formulation reproduces it to the bit.
        const std::vector<Field<TriodeModel>>& triodeFields()
        {
            static const std::vector<Field<TriodeModel>> fields {
                {{"MU", "", "Amplification factor (voltage gain limit)", Range::positive, 100.0},
                 [](const TriodeModel& m) { return m.mu; },
                 [](TriodeModel& m, double v) { m.mu = v; }},
                {{"EX", "", "Koren current-law exponent", Range::positive, 1.4},
                 [](const TriodeModel& m) { return m.ex; },
                 [](TriodeModel& m, double v) { m.ex = v; }},
                {{"KG1", "", "Koren plate current scale (smaller = more current)", Range::positive, 1060.0},
                 [](const TriodeModel& m) { return m.kg1; },
                 [](TriodeModel& m, double v) { m.kg1 = v; }},
                {{"KP", "", "Koren cutoff sharpness", Range::positive, 600.0},
                 [](const TriodeModel& m) { return m.kp; },
                 [](TriodeModel& m, double v) { m.kp = v; }},
                {{"KVB", "", "Koren low-plate-voltage knee shaping", Range::positive, 300.0},
                 [](const TriodeModel& m) { return m.kvb; },
                 [](TriodeModel& m, double v) { m.kvb = v; }},
                {{"GGRID", "", "Koren positive-grid conduction perveance (0 = disabled)", Range::nonNegative, 1.0e-3},
                 [](const TriodeModel& m) { return m.gridPerveance; },
                 [](TriodeModel& m, double v) { m.gridPerveance = v; }},
                {{"CGK", "F", "Grid-to-cathode capacitance (0 = disabled)", Range::nonNegative, 1.6e-12},
                 [](const TriodeModel& m) { return m.capGridCathode; },
                 [](TriodeModel& m, double v) { m.capGridCathode = v; }},
                {{"CGP", "F", "Grid-to-plate Miller capacitance (0 = disabled)", Range::nonNegative, 1.7e-12},
                 [](const TriodeModel& m) { return m.capGridPlate; },
                 [](TriodeModel& m, double v) { m.capGridPlate = v; }},
                {{"CPK", "F", "Plate-to-cathode capacitance (0 = disabled)", Range::nonNegative, 0.33e-12},
                 [](const TriodeModel& m) { return m.capPlateCathode; },
                 [](TriodeModel& m, double v) { m.capPlateCathode = v; }},
                {{"G", "", "Dempwolf-Zolzer cathode current perveance", Range::positive, 2.242e-3},
                 [](const TriodeModel& m) { return m.dzG; },
                 [](TriodeModel& m, double v) { m.dzG = v; }},
                {{"C", "/V", "Dempwolf-Zolzer cathode current knee sharpness", Range::positive, 3.40},
                 [](const TriodeModel& m) { return m.dzC; },
                 [](TriodeModel& m, double v) { m.dzC = v; }},
                {{"GAMMA", "", "Dempwolf-Zolzer cathode current exponent", Range::positive, 1.26},
                 [](const TriodeModel& m) { return m.dzGamma; },
                 [](TriodeModel& m, double v) { m.dzGamma = v; }},
                {{"GG", "", "Dempwolf-Zolzer grid current perveance (0 = disabled)", Range::nonNegative, 6.177e-4},
                 [](const TriodeModel& m) { return m.dzGg; },
                 [](TriodeModel& m, double v) { m.dzGg = v; }},
                {{"CG", "/V", "Dempwolf-Zolzer grid current knee sharpness", Range::positive, 9.901},
                 [](const TriodeModel& m) { return m.dzCg; },
                 [](TriodeModel& m, double v) { m.dzCg = v; }},
                {{"XI", "", "Dempwolf-Zolzer grid current exponent", Range::positive, 1.314},
                 [](const TriodeModel& m) { return m.dzXi; },
                 [](TriodeModel& m, double v) { m.dzXi = v; }},
                {{"IG0", "A", "Dempwolf-Zolzer standing grid current offset (0 = disabled)", Range::nonNegative, 8.025e-8},
                 [](const TriodeModel& m) { return m.dzIg0; },
                 [](TriodeModel& m, double v) { m.dzIg0 = v; }},
            };

            return fields;
        }

        // Koren pentode with optional plate-slope voltage VA and interelectrode capacitances.
        const std::vector<Field<PentodeModel>>& pentodeFields()
        {
            static const std::vector<Field<PentodeModel>> fields {
                {{"MU", "", "Control-grid to screen amplification factor", Range::positive, 11.0},
                 [](const PentodeModel& m) { return m.mu; },
                 [](PentodeModel& m, double v) { m.mu = v; }},
                {{"EX", "", "Current-law exponent", Range::positive, 1.35},
                 [](const PentodeModel& m) { return m.ex; },
                 [](PentodeModel& m, double v) { m.ex = v; }},
                {{"KG1", "", "Plate current scale (smaller = more current)", Range::positive, 650.0},
                 [](const PentodeModel& m) { return m.kg1; },
                 [](PentodeModel& m, double v) { m.kg1 = v; }},
                {{"KG2", "", "Screen current scale (smaller = more screen current)", Range::positive, 4200.0},
                 [](const PentodeModel& m) { return m.kg2; },
                 [](PentodeModel& m, double v) { m.kg2 = v; }},
                {{"KP", "", "Cutoff sharpness", Range::positive, 60.0},
                 [](const PentodeModel& m) { return m.kp; },
                 [](PentodeModel& m, double v) { m.kp = v; }},
                {{"KVB", "V", "Plate knee voltage where curves flatten", Range::positive, 24.0},
                 [](const PentodeModel& m) { return m.kvb; },
                 [](PentodeModel& m, double v) { m.kvb = v; }},
                {{"VA", "V", "Plate slope voltage above knee (0 = classic Koren)", Range::nonNegative, 0.0},
                 [](const PentodeModel& m) { return m.plateSlopeVoltage; },
                 [](PentodeModel& m, double v) { m.plateSlopeVoltage = v; }},
                {{"GGRID", "", "Positive-grid conduction perveance (0 = disabled)", Range::nonNegative, 1.0e-3},
                 [](const PentodeModel& m) { return m.gridPerveance; },
                 [](PentodeModel& m, double v) { m.gridPerveance = v; }},
                {{"CGK", "F", "Control-grid capacitance (0 = disabled)", Range::nonNegative, 15.5e-12},
                 [](const PentodeModel& m) { return m.capGridCathode; },
                 [](PentodeModel& m, double v) { m.capGridCathode = v; }},
                {{"CGP", "F", "Grid-to-plate Miller capacitance (0 = disabled)", Range::nonNegative, 1.3e-12},
                 [](const PentodeModel& m) { return m.capGridPlate; },
                 [](PentodeModel& m, double v) { m.capGridPlate = v; }},
                {{"CPK", "F", "Plate-to-cathode capacitance (0 = disabled)", Range::nonNegative, 10.0e-12},
                 [](const PentodeModel& m) { return m.capPlateCathode; },
                 [](PentodeModel& m, double v) { m.capPlateCathode = v; }},
            };

            return fields;
        }

        // Child-Langmuir space-charge rectifier valve: i = PERV * v^1.5.
        const std::vector<Field<VacuumDiodeModel>>& vacuumDiodeFields()
        {
            static const std::vector<Field<VacuumDiodeModel>> fields {
                {{"PERV", "", "Space-charge perveance in A/V^1.5 (higher = less sag)", Range::positive, 7.07e-4},
                 [](const VacuumDiodeModel& m) { return m.perveance; },
                 [](VacuumDiodeModel& m, double v) { m.perveance = v; }},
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

        bool isDempwolfZolzerKind(const juce::String& kind)
        {
            return kind.equalsIgnoreCase("Dempwolf-Zolzer");
        }

        bool isKorenOnlyTriodeParam(const juce::String& name)
        {
            return name == "EX" || name == "KG1" || name == "KP" || name == "KVB" || name == "GGRID";
        }

        bool isDempwolfZolzerOnlyTriodeParam(const juce::String& name)
        {
            return name == "G" || name == "C" || name == "GAMMA"
                || name == "GG" || name == "CG" || name == "XI" || name == "IG0";
        }

        juce::String canonicalSpiceParamKey(ElementType type, const juce::String& upperKey)
        {
            if (type == ElementType::Triode || type == ElementType::Pentode)
            {
                if (upperKey == "CCG" || upperKey == "CCG1")
                    return "CGK";
                if (upperKey == "CGA" || upperKey == "CG1P" || upperKey == "CAG")
                    return "CGP";
                if (upperKey == "CCP" || upperKey == "CAK" || upperKey == "CPA")
                    return "CPK";
            }
            else if (type == ElementType::VacuumDiode)
            {
                if (upperKey == "PERVEANCE" || upperKey == "K")
                    return "PERV";
            }

            return upperKey;
        }

        juce::StringArray tokeniseSpiceText(const juce::String& text)
        {
            juce::StringArray tokens;
            juce::String current;
            auto flush = [&]
            {
                if (current.isNotEmpty())
                {
                    tokens.add(current);
                    current.clear();
                }
            };

            for (const auto c : text)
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
            return tokens;
        }

        void parseKeyValueTokens(const juce::StringArray& tokens, int startIndex,
                                 UserModel& model, juce::StringArray& ignoredOut)
        {
            bool explicitDzFlag = false;
            bool sawKorenOnly = false;
            bool sawDzOnly = false;
            bool sawCgdExplicit = false;
            bool sawCgdMax = false;
            double cgdMaxVal = 0.0;

            for (int i = startIndex; i < tokens.size(); ++i)
            {
                const auto token = tokens[i].toUpperCase();

                // Bare LTspice VDMOS channel flags and Triode formulation flags (no `=`).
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
                if (model.type == ElementType::Triode
                    && (token == "DZ" || token == "DEMPWOLF" || token == "DEMPWOLF-ZOLZER"))
                {
                    explicitDzFlag = true;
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
                const bool nextIsFlag = (nextUpper == "PCHAN" || nextUpper == "NCHAN"
                                         || (model.type == ElementType::Triode
                                             && (nextUpper == "DZ" || nextUpper == "DEMPWOLF"
                                                 || nextUpper == "DEMPWOLF-ZOLZER")));
                const bool nextIsKeyVal = (i + 3 < tokens.size() && tokens[i + 3] == "=");
                if (nextIsFlag || nextIsKeyVal || tokens[i + 2] == "=")
                {
                    ignoredOut.addIfNotAlreadyThere(token + " (missing value)");
                    ++i; // Consume only "=", leaving the next parameter or flag intact.
                    continue;
                }

                const auto valText = tokens[i + 2].trim();
                i += 2;

                // LTspice/ngspice VDMOS models specify gate-drain capacitance as CGDMAX/CGDMIN
                // rather than a single CGD parameter. Map CGDMAX (or sole CGDMIN) onto CGD,
                // and silently accept matching CGDMIN == CGDMAX from exported cards.
                if (model.type == ElementType::Mosfet && (token == "CGDMAX" || token == "CGDMIN"))
                {
                    const auto* cgdParam = findSpiceParameter(ElementType::Mosfet, "CGD");
                    double parsed = 0.0;
                    if (cgdParam == nullptr || ! parseSpiceValue(valText, parsed))
                    {
                        ignoredOut.addIfNotAlreadyThere(token + " (invalid value)");
                        continue;
                    }
                    if (! isValidSpiceValue(*cgdParam, parsed))
                    {
                        ignoredOut.addIfNotAlreadyThere(token + " (out of range)");
                        continue;
                    }

                    if (token == "CGDMAX")
                    {
                        if (! sawCgdExplicit)
                            model.parameters["CGD"] = parsed;
                        sawCgdMax = true;
                        cgdMaxVal = parsed;
                    }
                    else
                    {
                        if (! sawCgdExplicit && ! sawCgdMax)
                            model.parameters["CGD"] = parsed;
                        else if (sawCgdMax && ! juce::approximatelyEqual(parsed, cgdMaxVal))
                            ignoredOut.addIfNotAlreadyThere(token);
                    }
                    continue;
                }

                const auto key = canonicalSpiceParamKey(model.type, token);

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
                    ignoredOut.addIfNotAlreadyThere(token);
                    continue;
                }

                double parsed = 0.0;
                if (! parseSpiceValue(valText, parsed))
                {
                    ignoredOut.addIfNotAlreadyThere(token + " (invalid value)");
                    continue;
                }

                if (! isValidSpiceValue(*parameter, parsed))
                {
                    ignoredOut.addIfNotAlreadyThere(token + " (out of range)");
                    continue;
                }

                model.parameters[parameter->name] = parsed;
                if (model.type == ElementType::Mosfet && key == "CGD")
                    sawCgdExplicit = true;

                if (model.type == ElementType::Triode)
                {
                    if (isKorenOnlyTriodeParam(parameter->name))
                        sawKorenOnly = true;
                    else if (isDempwolfZolzerOnlyTriodeParam(parameter->name))
                        sawDzOnly = true;
                }
            }

            if (model.type == ElementType::Triode && (explicitDzFlag || (sawDzOnly && ! sawKorenOnly)))
                model.kind = "Dempwolf-Zolzer";
        }

        /** Formats a finite double in C locale at 15 significant digits for SPICE cards. */
        juce::String formatSpiceCardNumber(double value)
        {
            if (! CircuitComponents::Finite::isFinite(value) || juce::exactlyEqual(value, 0.0))
                return "0";

            char buf[40] = {};
            std::snprintf(buf, sizeof(buf), "%.15g", value);

            for (char* p = buf; *p != '\0'; ++p)
                if (*p == ',')
                    *p = '.';

            return juce::String(buf);
        }

        /** Sanitises a display name into a valid single-token SPICE model/subcircuit identifier. */
        juce::String spiceIdentifier(const juce::String& rawName)
        {
            juce::String out;
            bool lastUnderscore = false;

            for (const auto c : rawName.trim())
            {
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                    || (c >= '0' && c <= '9') || c == '-' || c == '.')
                {
                    out += juce::String::charToString(c);
                    lastUnderscore = false;
                }
                else if (out.isNotEmpty() && ! lastUnderscore)
                {
                    out += "_";
                    lastUnderscore = true;
                }
            }

            out = out.trimCharactersAtEnd("_");
            return out.isNotEmpty() ? out : juce::String("MODEL");
        }

        /** Reads optional `* celine: key=value` metadata comments emitted by formatSpiceCard()
            so Céline-specific fields (diode symbol kind, MOSFET subthreshold slope NSUB) survive
            Céline-to-Céline copy/paste while external SPICE engines ignore them as comments. */
        void extractCelineCommentHints(const juce::String& cardText,
                                       juce::String& kindHintOut,
                                       std::optional<double>& nsubHintOut)
        {
            for (const auto& rawLine : juce::StringArray::fromLines(cardText))
            {
                const auto trimmed = rawLine.trim();
                if (! trimmed.startsWithChar('*'))
                    continue;

                const auto afterStar = trimmed.substring(1).trim();
                if (! afterStar.startsWithIgnoreCase("celine:"))
                    continue;

                const auto body = afterStar.substring(7).trim();
                const int eq = body.indexOfChar('=');
                if (eq <= 0)
                    continue;

                const auto key = body.substring(0, eq).trim().toLowerCase();
                const auto val = body.substring(eq + 1).trim();

                if (key == "kind" && val.isNotEmpty())
                {
                    kindHintOut = val;
                }
                else if (key == "nsub")
                {
                    double parsed = 0.0;
                    if (parseSpiceValue(val, parsed))
                        nsubHintOut = parsed;
                }
            }
        }
    } // namespace

    const std::vector<SpiceParameter>& getSpiceParameters(ElementType type)
    {
        static const std::vector<SpiceParameter> diode = parametersOf(diodeFields());
        static const std::vector<SpiceParameter> bjt = parametersOf(bjtFields());
        static const std::vector<SpiceParameter> jfet = parametersOf(jfetFields());
        static const std::vector<SpiceParameter> mosfet = parametersOf(mosfetFields());
        static const std::vector<SpiceParameter> triode = parametersOf(triodeFields());
        static const std::vector<SpiceParameter> pentode = parametersOf(pentodeFields());
        static const std::vector<SpiceParameter> vacuumDiode = parametersOf(vacuumDiodeFields());
        static const std::vector<SpiceParameter> none;

        // Ifs rather than a switch: every other type has none, which a switch over the whole
        // enum would have to list.
        if (type == ElementType::Diode)       return diode;
        if (type == ElementType::Transistor)  return bjt;
        if (type == ElementType::Jfet)        return jfet;
        if (type == ElementType::Mosfet)      return mosfet;
        if (type == ElementType::Triode)      return triode;
        if (type == ElementType::Pentode)     return pentode;
        if (type == ElementType::VacuumDiode) return vacuumDiode;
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
        if (type == ElementType::Diode)       return figuresOf(diodeFields(), diodeModelFor(factoryIndex));
        if (type == ElementType::Transistor)  return figuresOf(bjtFields(), transistorModelFor(factoryIndex));
        if (type == ElementType::Jfet)        return figuresOf(jfetFields(), jfetModelFor(factoryIndex));
        if (type == ElementType::Mosfet)      return figuresOf(mosfetFields(), mosfetModelFor(factoryIndex));
        if (type == ElementType::Triode)      return figuresOf(triodeFields(), triodeModelFor(factoryIndex));
        if (type == ElementType::Pentode)     return figuresOf(pentodeFields(), pentodeModelFor(factoryIndex));
        if (type == ElementType::VacuumDiode) return figuresOf(vacuumDiodeFields(), rectifierModelFor(factoryIndex));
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
        if (type == ElementType::Triode)
            return name == "MU" || name == "EX" || name == "KG1" || name == "KP" || name == "KVB";
        if (type == ElementType::Pentode)
            return name == "MU" || name == "EX" || name == "KG1" || name == "KG2" || name == "KP" || name == "KVB";
        if (type == ElementType::VacuumDiode)
            return name == "PERV";
        return false;
    }

    bool isParameterActiveForKind(ElementType type, const juce::String& kind, const juce::String& name)
    {
        if (type != ElementType::Triode)
            return true;

        if (isDempwolfZolzerKind(kind))
            return ! isKorenOnlyTriodeParam(name);

        return ! isDempwolfZolzerOnlyTriodeParam(name);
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
            const char* unitFilter; // nullptr matches any unit; otherwise must match parameter.unit
            double minValue;
            double maxValue;
            bool checkAbs;
            bool positiveOnlyMin;
            const char* messageUtf8;
        };

        static constexpr SoftLimit limits[] = {
            { "IS",     nullptr,         1.0e-24, 1.0e-2,   false, true,  "is outside the usual range (1e-24 to 1e-2 A)" },
            { "ISR",    nullptr,         1.0e-24, 1.0e-2,   false, true,  "is outside the usual range (1e-24 to 1e-2 A)" },
            { "ISE",    nullptr,         1.0e-24, 1.0e-2,   false, true,  "is outside the usual range (1e-24 to 1e-2 A)" },
            { "ISC",    nullptr,         1.0e-24, 1.0e-2,   false, true,  "is outside the usual range (1e-24 to 1e-2 A)" },
            { "IBV",    nullptr,        -1.0e300, 100.0,    false, false, "is unusually high (over 100 A)" },
            { "IKF",    nullptr,        -1.0e300, 100.0,    false, false, "is unusually high (over 100 A)" },
            { "VTO",    nullptr,         0.0,     50.0,     true,  false, "is unusually high (over 50 V)" },
            { "BF",     nullptr,         1.0,     5000.0,   false, false, "is outside the usual range (1 to 5000)" },
            { "BR",     nullptr,         0.01,    500.0,    false, false, "is outside the usual range (0.01 to 500)" },
            { "N",      nullptr,         0.2,     15.0,     false, false, "is outside the usual range (0.2 to 15)" },
            { "NF",     nullptr,         0.2,     15.0,     false, false, "is outside the usual range (0.2 to 15)" },
            { "NR",     nullptr,         0.2,     15.0,     false, false, "is outside the usual range (0.2 to 15)" },
            { "NE",     nullptr,         0.2,     15.0,     false, false, "is outside the usual range (0.2 to 15)" },
            { "NC",     nullptr,         0.2,     15.0,     false, false, "is outside the usual range (0.2 to 15)" },
            { "NBV",    nullptr,         0.2,     15.0,     false, false, "is outside the usual range (0.2 to 15)" },
            { "NSUB",   nullptr,         0.2,     15.0,     false, false, "is outside the usual range (0.2 to 15)" },
            { "CJO",    nullptr,        -1.0e300, 1.0e-6,   false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CJE",    nullptr,        -1.0e300, 1.0e-6,   false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CJC",    nullptr,        -1.0e300, 1.0e-6,   false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CGS",    nullptr,        -1.0e300, 1.0e-6,   false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CGD",    nullptr,        -1.0e300, 1.0e-6,   false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CGK",    nullptr,        -1.0e300, 1.0e-6,   false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CGP",    nullptr,        -1.0e300, 1.0e-6,   false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "CPK",    nullptr,        -1.0e300, 1.0e-6,   false, false, "is unusually high (over 1 \xc2\xb5" "F)" },
            { "RS",     nullptr,        -1.0e300, 1.0e4,    false, false, "is unusually high (over 10 k\xce\xa9)" },
            { "BV",     nullptr,        -1.0e300, 2000.0,   false, false, "is unusually high (over 2000 V)" },
            { "VAF",    nullptr,        -1.0e300, 2000.0,   false, false, "is unusually high (over 2000 V)" },
            { "BETA",   nullptr,        -1.0e300, 100.0,    false, false, "is unusually high (over 100 A/V\xc2\xb2)" },
            { "KP",     perVoltSquared, -1.0e300, 1000.0,   false, false, "is unusually high (over 1000 A/V\xc2\xb2)" },
            { "KP",     "",              1.0,     50000.0,  false, false, "is outside the usual range (1 to 50000)" },
            { "LAMBDA", nullptr,        -1.0e300, 1.0,      false, false, "is unusually high (over 1 /V)" },
            { "TT",     nullptr,        -1.0e300, 1.0e-3,   false, false, "is unusually high (over 1 ms)" },
            { "MU",     nullptr,         0.5,     1000.0,   false, false, "is outside the usual range (0.5 to 1000)" },
            { "EX",     nullptr,         0.5,     5.0,      false, false, "is outside the usual range (0.5 to 5)" },
            { "KG1",    nullptr,         1.0,     1.0e6,    false, false, "is outside the usual range (1 to 1e6)" },
            { "KG2",    nullptr,         1.0,     1.0e7,    false, false, "is outside the usual range (1 to 1e7)" },
            { "KVB",    "V",             0.1,     2000.0,   false, false, "is outside the usual range (0.1 to 2000 V)" },
            { "KVB",    "",              1.0,     1.0e6,    false, false, "is outside the usual range (1 to 1e6)" },
            { "VA",     nullptr,         10.0,    1.0e7,    false, true,  "is outside the usual range (10 V to 10 MV)" },
            { "GGRID",  nullptr,        -1.0e300, 1.0,      false, false, "is unusually high (over 1)" },
            { "PERV",   nullptr,         1.0e-6,  1.0,      false, false, "is outside the usual range (1u to 1)" },
            { "G",      nullptr,         1.0e-6,  1.0,      false, false, "is outside the usual range (1u to 1)" },
            { "C",      nullptr,         0.05,    100.0,    false, false, "is outside the usual range (0.05 to 100 /V)" },
            { "GAMMA",  nullptr,         0.5,     5.0,      false, false, "is outside the usual range (0.5 to 5)" },
            { "GG",     nullptr,        -1.0e300, 1.0,      false, false, "is unusually high (over 1)" },
            { "CG",     nullptr,         0.05,    100.0,    false, false, "is outside the usual range (0.05 to 100 /V)" },
            { "XI",     nullptr,         0.5,     5.0,      false, false, "is outside the usual range (0.5 to 5)" },
            { "IG0",    nullptr,        -1.0e300, 1.0e-2,   false, false, "is unusually high (over 10 mA)" },
        };

        for (const auto& rule : limits)
        {
            if (name != rule.name)
                continue;
            if (rule.unitFilter != nullptr && std::strcmp (parameter.unit, rule.unitFilter) != 0)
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

        juce::String kindHint;
        std::optional<double> nsubHint;
        extractCelineCommentHints(cardText, kindHint, nsubHint);

        auto applyCommentHints = [&](UserModel& model)
        {
            if (kindHint.isNotEmpty() && getModelKinds(model.type).contains(kindHint))
                model.kind = kindHint;

            if (model.type == ElementType::Mosfet && nsubHint.has_value())
                if (const auto* nsubParam = findSpiceParameter(ElementType::Mosfet, "NSUB");
                    nsubParam != nullptr && isValidSpiceValue(*nsubParam, *nsubHint))
                    model.parameters["NSUB"] = *nsubHint;
        };

        // Strip `*` comments and inline `;`/`$` comments, then join `+` continuation lines into
        // logical SPICE statements.
        juce::StringArray statements;
        for (const auto& rawLine : juce::StringArray::fromLines(cardText))
        {
            auto line = rawLine.trim();
            if (line.isEmpty() || line.startsWithChar('*'))
                continue;

            for (const auto commentChar : { ';', '$' })
                if (const int pos = line.indexOfChar(commentChar); pos >= 0)
                    line = line.substring(0, pos).trim();

            if (line.isEmpty())
                continue;

            if (line.startsWithChar('+') && ! statements.isEmpty())
                statements.getReference(statements.size() - 1) << " " << line.substring(1).trim();
            else
                statements.add(line);
        }

        // Check for a Darlington `.subckt` wrapping two BJTs and an inner `.model ... NPN|PNP(...)`
        // before inspecting bare `.model` lines so the subcircuit name and Darlington kind are kept.
        int subcktStart = -1;
        for (int i = 0; i < statements.size(); ++i)
        {
            const auto& stmt = statements[i];
            if (stmt.startsWithIgnoreCase(".subckt")
                && (stmt.length() == 7 || juce::CharacterFunctions::isWhitespace(stmt[7])))
            {
                subcktStart = i;
                break;
            }
        }

        if (subcktStart >= 0)
        {
            int qDevices = 0;
            juce::String innerModelLine;
            for (int i = subcktStart + 1; i < statements.size(); ++i)
            {
                const auto& stmt = statements[i];
                if (stmt.startsWithIgnoreCase(".ends")
                    && (stmt.length() == 5 || juce::CharacterFunctions::isWhitespace(stmt[5])))
                    break;

                if (stmt.startsWithIgnoreCase("q") && stmt.length() > 1
                    && ! juce::CharacterFunctions::isWhitespace(stmt[1]))
                    ++qDevices;
                else if (innerModelLine.isEmpty() && stmt.startsWithIgnoreCase(".model")
                         && (stmt.length() == 6 || juce::CharacterFunctions::isWhitespace(stmt[6])))
                    innerModelLine = stmt;
            }

            if (qDevices >= 2 && innerModelLine.isNotEmpty())
            {
                const auto headerTokens = tokeniseSpiceText(statements[subcktStart]);
                const auto modelTokens = tokeniseSpiceText(innerModelLine);
                if (headerTokens.size() >= 2 && modelTokens.size() >= 3)
                {
                    const auto innerType = modelTokens[2].toUpperCase();
                    if (innerType == "NPN" || innerType == "PNP")
                    {
                        UserModel model;
                        model.type = ElementType::Transistor;
                        model.name = headerTokens[1].trim();
                        model.kind = innerType == "PNP" ? "PNP Darlington" : "NPN Darlington";
                        model.parameters = getDefaultSpiceValues(model.type);
                        parseKeyValueTokens(modelTokens, 3, model, ignoredOut);
                        applyCommentHints(model);
                        out = std::move(model);
                        return true;
                    }
                }
            }
        }

        // Next look for a `.model` statement.
        juce::String modelLine;
        for (const auto& stmt : statements)
        {
            if (stmt.startsWithIgnoreCase(".model")
                && (stmt.length() == 6 || juce::CharacterFunctions::isWhitespace(stmt[6])))
            {
                modelLine = stmt;
                break;
            }
        }

        if (modelLine.isNotEmpty())
        {
            const auto tokens = tokeniseSpiceText(modelLine);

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
            else if (deviceType == "TRIODE")
            {
                model.type = ElementType::Triode;
                model.kind = "Koren";
            }
            else if (deviceType == "PENTODE" || deviceType == "TETRODE")
            {
                model.type = ElementType::Pentode;
                model.kind = "Koren";
            }
            else if (deviceType == "VDIODE" || deviceType == "VACUUMDIODE" || deviceType == "RECTIFIER")
            {
                model.type = ElementType::VacuumDiode;
                model.kind = "Child-Langmuir";
            }
            else
            {
                errorOut = "Unsupported device type \"" + tokens[2] + "\" in .model card.";
                return false;
            }

            model.parameters = getDefaultSpiceValues(model.type);
            parseKeyValueTokens(tokens, 3, model, ignoredOut);
            applyCommentHints(model);
            out = std::move(model);
            return true;
        }

        // Otherwise look for a Koren / Dempwolf-Zolzer tube `.subckt ... PARAMS: ...` card.
        if (subcktStart < 0)
        {
            errorOut = "No SPICE .model or tube .subckt card found in the clipboard.";
            return false;
        }

        const auto headerTokens = tokeniseSpiceText(statements[subcktStart]);
        if (headerTokens.size() < 2)
        {
            errorOut = "Invalid .subckt line. Expected .subckt NAME ... PARAMS: KEY=VALUE.";
            return false;
        }

        const auto name = headerTokens[1].trim();
        juce::StringArray paramTokens;
        juce::StringArray hintTokens;

        auto collectParamsFromStatement = [&](const juce::String& stmt, bool isHeader)
        {
            const auto toks = tokeniseSpiceText(stmt);
            for (const auto& t : toks)
                hintTokens.add(t.toUpperCase());

            if (! isHeader && ! toks.isEmpty() && toks[0].equalsIgnoreCase(".param"))
            {
                for (int k = 1; k < toks.size(); ++k)
                    paramTokens.add(toks[k]);
                return;
            }

            for (int k = 0; k < toks.size(); ++k)
            {
                const auto upper = toks[k].toUpperCase();
                if (upper == "PARAMS:" || (upper == "PARAMS" && k + 1 < toks.size() && toks[k + 1] == ":"))
                {
                    int start = upper == "PARAMS:" ? k + 1 : k + 2;
                    for (int j = start; j < toks.size(); ++j)
                        paramTokens.add(toks[j]);
                    break;
                }
                if (upper.startsWith("PARAMS:"))
                {
                    const auto tail = toks[k].substring(7);
                    if (tail.isNotEmpty())
                        paramTokens.add(tail);
                    for (int j = k + 1; j < toks.size(); ++j)
                        paramTokens.add(toks[j]);
                    break;
                }
            }
        };

        collectParamsFromStatement(statements[subcktStart], true);
        for (int i = subcktStart + 1; i < statements.size(); ++i)
        {
            const auto& stmt = statements[i];
            if (stmt.startsWithIgnoreCase(".ends")
                && (stmt.length() == 5 || juce::CharacterFunctions::isWhitespace(stmt[5])))
                break;

            collectParamsFromStatement(stmt, false);
        }

        // Inspect parameter keys to infer which tube type this subcircuit describes.
        bool hasKg2 = false, hasTubeCurveParam = false, hasPervParam = false;
        for (int i = 0; i + 2 < paramTokens.size(); ++i)
        {
            if (paramTokens[i + 1] != "=")
                continue;
            const auto key = paramTokens[i].toUpperCase();
            if (key == "KG2")
                hasKg2 = true;
            if (key == "MU" || key == "EX" || key == "KG1" || key == "KP" || key == "KVB"
                || key == "G" || key == "GAMMA")
                hasTubeCurveParam = true;
            if (key == "PERV" || key == "PERVEANCE")
                hasPervParam = true;
        }

        const bool mentionsPentode = hintTokens.contains("PENTODE") || hintTokens.contains("TETRODE");
        const bool mentionsTriode = hintTokens.contains("TRIODE");
        const bool mentionsRectifier = hintTokens.contains("VDIODE") || hintTokens.contains("VACUUMDIODE")
                                    || hintTokens.contains("RECTIFIER");

        UserModel model;
        model.name = name;

        if (hasKg2 || (mentionsPentode && hasTubeCurveParam))
        {
            model.type = ElementType::Pentode;
            model.kind = "Koren";
        }
        else if ((mentionsRectifier && (hasPervParam || ! paramTokens.isEmpty()))
                 || (hasPervParam && ! hasTubeCurveParam))
        {
            model.type = ElementType::VacuumDiode;
            model.kind = "Child-Langmuir";
        }
        else if (hasTubeCurveParam || mentionsTriode)
        {
            model.type = ElementType::Triode;
            model.kind = "Koren";
        }
        else
        {
            errorOut = "Unsupported .subckt card. Expected a tube .subckt with PARAMS: values.";
            return false;
        }

        if (paramTokens.isEmpty())
        {
            errorOut = "No PARAMS: values found in .subckt \"" + name + "\".";
            return false;
        }

        model.parameters = getDefaultSpiceValues(model.type);
        parseKeyValueTokens(paramTokens, 0, model, ignoredOut);
        applyCommentHints(model);
        out = std::move(model);
        return true;
    }

    //==========================================================================
    bool usesSpiceSubcircuit(ElementType type, const juce::String& kind)
    {
        return type == ElementType::Triode || type == ElementType::Pentode
            || type == ElementType::VacuumDiode
            || (type == ElementType::Transistor && isDarlingtonKind(kind));
    }

    juce::String formatSpiceCard(ElementType type, const juce::String& name,
                                 const juce::String& kind, const SpiceValues& values)
    {
        if (! supportsLibraryModels(type))
            return {};

        const auto id = spiceIdentifier(name);
        const auto display = name.trim().isNotEmpty() ? name.trim() : id;

        const auto getVal = [&](const char* paramName) -> double
        {
            if (const auto it = values.find(paramName); it != values.end())
                return it->second;
            if (const auto* p = findSpiceParameter(type, paramName))
                return p->defaultValue;
            return 0.0;
        };

        const auto defaultOf = [&](const char* paramName) -> double
        {
            if (const auto* p = findSpiceParameter(type, paramName))
                return p->defaultValue;
            return 0.0;
        };

        const auto addPair = [](juce::StringArray& out, const char* key, double v)
        {
            out.add(juce::String(key) + "=" + formatSpiceCardNumber(v));
        };

        juce::StringArray lines;

        if (type == ElementType::Diode)
        {
            const auto resolvedKind = kind.isNotEmpty() ? kind : juce::String("Silicon");
            lines.add("* " + display + " - " + resolvedKind + " diode (Celine)");
            if (! resolvedKind.equalsIgnoreCase("Silicon"))
                lines.add("* celine: kind=" + resolvedKind);

            juce::StringArray params;
            addPair(params, "IS", getVal("IS"));
            addPair(params, "N", getVal("N"));
            if (! juce::exactlyEqual(getVal("RS"), 0.0))  addPair(params, "RS", getVal("RS"));
            if (! juce::exactlyEqual(getVal("CJO"), 0.0)) addPair(params, "CJO", getVal("CJO"));
            if (! juce::exactlyEqual(getVal("TT"), 0.0))  addPair(params, "TT", getVal("TT"));

            const double bv = getVal("BV");
            if (! juce::exactlyEqual(bv, 0.0))
            {
                addPair(params, "BV", bv);
                addPair(params, "IBV", getVal("IBV"));
                addPair(params, "NBV", getVal("NBV"));
            }
            else
            {
                if (! juce::exactlyEqual(getVal("IBV"), defaultOf("IBV"))) addPair(params, "IBV", getVal("IBV"));
                if (! juce::exactlyEqual(getVal("NBV"), defaultOf("NBV"))) addPair(params, "NBV", getVal("NBV"));
            }

            const double isr = getVal("ISR");
            if (! juce::exactlyEqual(isr, 0.0))
            {
                addPair(params, "ISR", isr);
                addPair(params, "NR", getVal("NR"));
            }
            else if (! juce::exactlyEqual(getVal("NR"), defaultOf("NR")))
            {
                addPair(params, "NR", getVal("NR"));
            }

            lines.add(".model " + id + " D(" + params.joinIntoString(" ") + ")");
            return lines.joinIntoString("\n");
        }

        if (type == ElementType::Transistor)
        {
            const bool pnp = isReverseKind(kind);
            const bool darlington = isDarlingtonKind(kind);
            const juce::String pol = pnp ? "PNP" : "NPN";

            juce::StringArray params;
            addPair(params, "IS", getVal("IS"));
            addPair(params, "BF", getVal("BF"));
            addPair(params, "BR", getVal("BR"));
            addPair(params, "NF", getVal("NF"));
            addPair(params, "NR", getVal("NR"));
            if (! juce::exactlyEqual(getVal("VAF"), 0.0)) addPair(params, "VAF", getVal("VAF"));
            if (! juce::exactlyEqual(getVal("IKF"), 0.0)) addPair(params, "IKF", getVal("IKF"));

            const double ise = getVal("ISE");
            if (! juce::exactlyEqual(ise, 0.0))
            {
                addPair(params, "ISE", ise);
                addPair(params, "NE", getVal("NE"));
            }
            else if (! juce::exactlyEqual(getVal("NE"), defaultOf("NE")))
            {
                addPair(params, "NE", getVal("NE"));
            }

            const double isc = getVal("ISC");
            if (! juce::exactlyEqual(isc, 0.0))
            {
                addPair(params, "ISC", isc);
                addPair(params, "NC", getVal("NC"));
            }
            else if (! juce::exactlyEqual(getVal("NC"), defaultOf("NC")))
            {
                addPair(params, "NC", getVal("NC"));
            }

            if (! juce::exactlyEqual(getVal("CJE"), 0.0)) addPair(params, "CJE", getVal("CJE"));
            if (! juce::exactlyEqual(getVal("CJC"), 0.0)) addPair(params, "CJC", getVal("CJC"));

            if (darlington)
            {
                lines.add("* " + display + " - " + pol + " Darlington (Celine)");
                lines.add("* Pins: C (collector), B (base), E (emitter)");
                lines.add(".SUBCKT " + id + " C B E");
                lines.add("Q1 C B INT " + id + "_DIE");
                lines.add("Q2 C INT E " + id + "_DIE");
                lines.add(".model " + id + "_DIE " + pol + "(" + params.joinIntoString(" ") + ")");
                lines.add(".ENDS " + id);
            }
            else
            {
                lines.add("* " + display + " - " + pol + " BJT (Celine)");
                lines.add(".model " + id + " " + pol + "(" + params.joinIntoString(" ") + ")");
            }

            return lines.joinIntoString("\n");
        }

        if (type == ElementType::Jfet)
        {
            const bool pCh = isReverseKind(kind);
            lines.add("* " + display + " - " + (pCh ? "P-channel" : "N-channel") + " JFET (Celine)");

            juce::StringArray params;
            addPair(params, "VTO", getVal("VTO"));
            addPair(params, "BETA", getVal("BETA"));
            if (! juce::exactlyEqual(getVal("LAMBDA"), 0.0)) addPair(params, "LAMBDA", getVal("LAMBDA"));
            addPair(params, "IS", getVal("IS"));
            addPair(params, "N", getVal("N"));
            if (! juce::exactlyEqual(getVal("CGS"), 0.0)) addPair(params, "CGS", getVal("CGS"));
            if (! juce::exactlyEqual(getVal("CGD"), 0.0)) addPair(params, "CGD", getVal("CGD"));

            lines.add(".model " + id + " " + (pCh ? "PJF" : "NJF") + "(" + params.joinIntoString(" ") + ")");
            return lines.joinIntoString("\n");
        }

        if (type == ElementType::Mosfet)
        {
            const bool pCh = isReverseKind(kind);
            lines.add("* " + display + " - " + (pCh ? "P-channel" : "N-channel") + " MOSFET (Celine)");

            const double nsub = getVal("NSUB");
            if (! juce::exactlyEqual(nsub, defaultOf("NSUB")))
                lines.add("* celine: nsub=" + formatSpiceCardNumber(nsub));

            juce::StringArray params;
            if (pCh)
                params.add("PCHAN");
            addPair(params, "VTO", getVal("VTO"));
            addPair(params, "KP", getVal("KP"));
            if (! juce::exactlyEqual(getVal("LAMBDA"), 0.0)) addPair(params, "LAMBDA", getVal("LAMBDA"));
            if (! juce::exactlyEqual(getVal("RS"), 0.0))     addPair(params, "RS", getVal("RS"));
            addPair(params, "IS", getVal("IS"));
            addPair(params, "N", getVal("N"));
            if (! juce::exactlyEqual(getVal("CGS"), 0.0)) addPair(params, "CGS", getVal("CGS"));

            const double cgd = getVal("CGD");
            if (! juce::exactlyEqual(cgd, 0.0))
            {
                addPair(params, "CGDMAX", cgd);
                addPair(params, "CGDMIN", cgd);
            }

            lines.add(".model " + id + " VDMOS(" + params.joinIntoString(" ") + ")");
            return lines.joinIntoString("\n");
        }

        if (type == ElementType::Triode)
        {
            const bool dz = isDempwolfZolzerKind(kind);
            const double cgk = getVal("CGK");
            const double cgp = getVal("CGP");
            const double cpk = getVal("CPK");

            if (dz)
            {
                lines.add("* " + display + " - Dempwolf-Zolzer triode (Celine)");
                lines.add("* Pins: P (plate), G (grid), K (cathode)");

                juce::StringArray params;
                for (const char* key : { "MU", "G", "C", "GAMMA", "GG", "CG", "XI", "IG0", "CGK", "CGP", "CPK" })
                    addPair(params, key, getVal(key));

                lines.add(".SUBCKT " + id + " P G K PARAMS: " + params.joinIntoString(" "));
                lines.add("B1 Xk 0 V = {C} * (V(P,K)/{MU} + V(G,K))");
                lines.add("B2 Xg 0 V = {CG} * V(G,K)");
                lines.add("B3 Ik 0 V = {G} * pow((max(V(Xk), 0) + log(1 + exp(-abs(V(Xk))))) / {C}, {GAMMA})");
                lines.add("B4 Ig 0 V = {GG} * pow((max(V(Xg), 0) + log(1 + exp(-abs(V(Xg))))) / {CG}, {XI}) + {IG0}");
                lines.add("Bg G K I = V(Ig)");
                lines.add("Bp P K I = max(V(Ik) - V(Ig), 0)");
            }
            else
            {
                lines.add("* " + display + " - Koren triode (Celine)");
                lines.add("* Pins: P (plate), G (grid), K (cathode)");

                juce::StringArray params;
                for (const char* key : { "MU", "EX", "KG1", "KP", "KVB", "GGRID", "CGK", "CGP", "CPK" })
                    addPair(params, key, getVal(key));

                const double ggrid = getVal("GGRID");
                lines.add(".SUBCKT " + id + " P G K PARAMS: " + params.joinIntoString(" "));
                lines.add("B1 E1 0 V = (V(P,K)/{KP}) * (max({KP}*(1/{MU} + V(G,K)/sqrt({KVB} + V(P,K)*V(P,K))), 0) + log(1 + exp(-abs({KP}*(1/{MU} + V(G,K)/sqrt({KVB} + V(P,K)*V(P,K)))))))");
                if (ggrid > 0.0)
                {
                    lines.add("Bg G K I = {GGRID} * pow(max(V(G,K), 0), 1.5)");
                    lines.add("Bp P K I = max(2 * pow(max(V(E1), 0), {EX}) / {KG1} - {GGRID} * pow(max(V(G,K), 0), 1.5), 0)");
                }
                else
                {
                    lines.add("Bp P K I = 2 * pow(max(V(E1), 0), {EX}) / {KG1}");
                }
            }

            if (cgk > 0.0) lines.add("Cgk G K {CGK}");
            if (cgp > 0.0) lines.add("Cgp G P {CGP}");
            if (cpk > 0.0) lines.add("Cpk P K {CPK}");
            lines.add(".ENDS " + id);
            return lines.joinIntoString("\n");
        }

        if (type == ElementType::Pentode)
        {
            const double va = getVal("VA");
            const double ggrid = getVal("GGRID");
            const double cgk = getVal("CGK");
            const double cgp = getVal("CGP");
            const double cpk = getVal("CPK");

            lines.add("* " + display + " - Koren pentode (Celine)");
            lines.add("* Pins: P (plate), S (screen), G (control grid), K (cathode)");

            juce::StringArray params;
            for (const char* key : { "MU", "EX", "KG1", "KG2", "KP", "KVB" })
                addPair(params, key, getVal(key));
            if (va > 0.0)
                addPair(params, "VA", va);
            for (const char* key : { "GGRID", "CGK", "CGP", "CPK" })
                addPair(params, key, getVal(key));

            lines.add(".SUBCKT " + id + " P S G K PARAMS: " + params.joinIntoString(" "));
            lines.add("B1 X1 0 V = {KP} * (1/{MU} + V(G,K)/max(V(S,K), 1e-6))");
            lines.add("B2 E1 0 V = (max(V(S,K), 0)/{KP}) * (max(V(X1), 0) + log(1 + exp(-abs(V(X1)))))");
            if (ggrid > 0.0)
                lines.add("Bg G K I = {GGRID} * pow(max(V(G,K), 0), 1.5)");
            lines.add("Bs S K I = 2 * pow(max(V(E1), 0), {EX}) / {KG2}");
            if (va > 0.0)
                lines.add("Bp P K I = 2 * pow(max(V(E1), 0), {EX}) / {KG1} * atan(max(V(P,K), 0)/{KVB}) * (1 + max(V(P,K), 0)/{VA})");
            else
                lines.add("Bp P K I = 2 * pow(max(V(E1), 0), {EX}) / {KG1} * atan(max(V(P,K), 0)/{KVB})");

            if (cgk > 0.0) lines.add("Cgk G K {CGK}");
            if (cgp > 0.0) lines.add("Cgp G P {CGP}");
            if (cpk > 0.0) lines.add("Cpk P K {CPK}");
            lines.add(".ENDS " + id);
            return lines.joinIntoString("\n");
        }

        if (type == ElementType::VacuumDiode)
        {
            lines.add("* " + display + " - Child-Langmuir vacuum diode (Celine)");
            lines.add("* Pins: P (plate), K (cathode)");
            lines.add(".SUBCKT " + id + " P K PARAMS: PERV=" + formatSpiceCardNumber(getVal("PERV")));
            lines.add("Bp P K I = {PERV} * pow(max(V(P,K), 0), 1.5)");
            lines.add(".ENDS " + id);
            return lines.joinIntoString("\n");
        }

        return {};
    }

    juce::String formatSpiceCard(const UserModel& model)
    {
        return formatSpiceCard(model.type, model.name, model.kind, model.parameters);
    }

    juce::String formatFactorySpiceCard(ElementType type, int factoryIndex)
    {
        if (! supportsLibraryModels(type) || ! juce::isPositiveAndBelow(factoryIndex, getFactoryModelCount(type)))
            return {};

        return formatSpiceCard(type, getModelName(type, factoryIndex),
                               getFactoryModelKind(type, factoryIndex),
                               getFactorySpiceValues(type, factoryIndex));
    }

    //==========================================================================
    juce::StringArray getModelKinds(ElementType type)
    {
        if (type == ElementType::Diode)       return { "Silicon", "Germanium", "Schottky", "LED", "Zener" };
        if (type == ElementType::Transistor)  return { "NPN", "PNP", "NPN Darlington", "PNP Darlington" };
        if (type == ElementType::Jfet || type == ElementType::Mosfet) return { "N-channel", "P-channel" };
        if (type == ElementType::Triode)      return { "Koren", "Dempwolf-Zolzer" };
        if (type == ElementType::Pentode)     return { "Koren" };
        if (type == ElementType::VacuumDiode) return { "Child-Langmuir" };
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

    Circuit::TriodeModel triodeModelFrom(const SpiceValues& values, const juce::String& kind)
    {
        TriodeModel blank;
        blank.formulation = isDempwolfZolzerKind(kind) ? TriodeModel::Formulation::DempwolfZolzer
                                                       : TriodeModel::Formulation::Koren;
        return cardModel(values, triodeFields(), blank);
    }

    Circuit::PentodeModel pentodeModelFrom(const SpiceValues& values, const juce::String&)
    {
        return cardModel(values, pentodeFields(), PentodeModel {});
    }

    Circuit::VacuumDiodeModel rectifierModelFrom(const SpiceValues& values, const juce::String&)
    {
        return cardModel(values, vacuumDiodeFields(), VacuumDiodeModel {});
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

    Circuit::TriodeModel triodeModelOf(const Element& element)
    {
        if (const auto model = libraryModelOf(element))
            return triodeModelFrom(model->parameters, model->kind);

        return triodeModelFor(element.modelIndex);
    }

    Circuit::PentodeModel pentodeModelOf(const Element& element)
    {
        if (const auto model = libraryModelOf(element))
            return pentodeModelFrom(model->parameters, model->kind);

        return pentodeModelFor(element.modelIndex);
    }

    Circuit::VacuumDiodeModel rectifierModelOf(const Element& element)
    {
        if (const auto model = libraryModelOf(element))
            return rectifierModelFrom(model->parameters, model->kind);

        return rectifierModelFor(element.modelIndex);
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
