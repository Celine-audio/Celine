#include "OperatingPoint.h"
#include "Bench.h"

#include <CelineEngine/Components/Finite.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>

namespace Bench
{
    using namespace SchematicModel;

    namespace
    {
        juce::String elementTitle (const Element& e, const char* prefix, int ordinal)
        {
            const auto trimmed = e.label.trim();
            return trimmed.isNotEmpty() ? trimmed : juce::String (prefix) + juce::String (ordinal);
        }

        juce::String modelName (const Element& e)
        {
            if (! e.hasModelChoice())
                return {};

            return getModelName (e.type, e.modelIndex);
        }

        juce::String strategyName (Circuit::SolverStrategy s)
        {
            switch (s)
            {
                case Circuit::SolverStrategy::Auto:       return "AUTO";
                case Circuit::SolverStrategy::DiscreteK:  return "DISCRETE-K";
                case Circuit::SolverStrategy::FullNewton: return "FULL NEWTON";
            }

            return "UNKNOWN";
        }

        /** A part's value as the sheet writes it: "100k", "22nF", "4.7uH". */
        juce::String formatPartValue (double value, const juce::String& unit)
        {
            struct Prefix { double scale; const char* suffix; };
            static const Prefix prefixes[] = { { 1.0e6, "M" }, { 1.0e3, "k" }, { 1.0, "" },
                                               { 1.0e-3, "m" }, { 1.0e-6, "u" }, { 1.0e-9, "n" }, { 1.0e-12, "p" } };

            if (! (value > 0.0))
                return "0" + unit;

            for (const auto& prefix : prefixes)
            {
                if (value >= prefix.scale * 0.999)
                {
                    auto text = juce::String (value / prefix.scale, 2);
                    while (text.containsChar ('.') && (text.endsWithChar ('0') || text.endsWithChar ('.')))
                        text = text.dropLastCharacters (1);
                    return text + prefix.suffix + unit;
                }
            }

            return juce::String (value) + unit;
        }

        /** What a device's pin is called, for naming the net it is on. Empty for parts whose
            pins are not worth naming (a resistor's two ends). */
        juce::String pinName (ElementType type, int pin)
        {
            const auto pick = [pin] (std::initializer_list<const char*> names) -> juce::String
            {
                return juce::isPositiveAndBelow (pin, static_cast<int> (names.size())) ? juce::String (names.begin()[pin]) : juce::String();
            };

            if (type == ElementType::Triode)                                    return pick ({ "plate", "grid", "cathode" });
            if (type == ElementType::Pentode)                                   return pick ({ "plate", "screen", "grid", "cathode" });
            if (type == ElementType::VacuumDiode)                               return pick ({ "plate", "cathode" });
            if (type == ElementType::Transistor)                                return pick ({ "base", "collector", "emitter" });
            if (type == ElementType::Jfet || type == ElementType::Mosfet)       return pick ({ "drain", "gate", "source" });
            if (type == ElementType::OpAmp || type == ElementType::PowerAmp)    return pick ({ "+in", "-in", "out" });
            if (type == ElementType::Diode)                                     return pick ({ "anode", "cathode" });
            return {};
        }

        bool isEngineName (const juce::String& name)
        {
            return name.startsWithChar ('n') && name.length() > 1 && name.substring (1).containsOnly ("0123456789");
        }

        juce::String formatCapacitance (double farads)
        {
            if (farads >= 1.0e-6)
                return juce::String (farads * 1.0e6, farads >= 1.0e-4 ? 0 : 1) + " uF";
            if (farads >= 1.0e-9)
                return juce::String (farads * 1.0e9, 1) + " nF";
            return juce::String (farads * 1.0e12, 0) + " pF";
        }
    } // namespace

    juce::String formatVolts (double volts)
    {
        if (! CircuitComponents::Finite::isFinite (volts))
            return "NaN";

        if (std::abs (volts) < 0.0005)
            return "0.00 V";

        if (std::abs (volts) < 0.1)
            return juce::String (volts * 1000.0, 1) + " mV";

        if (std::abs (volts) >= 100.0)
            return juce::String (volts, 1) + " V";

        return juce::String (volts, 2) + " V";
    }

    OperatingPointResult analyseOperatingPoint (const Schematic& schematic,
                                                const std::vector<float>& positions,
                                                double sampleRate)
    {
        OperatingPointResult out;

        const double rate = CircuitComponents::Finite::isFinite (sampleRate) && sampleRate > 0.0
                                ? sampleRate
                                : 48000.0;
        const auto nets = schematic.extractNets();
        auto built = buildCircuits (schematic, rate, 1);

        if (! built.isValid() || built.circuits.empty())
        {
            out.error = built.error.isNotEmpty() ? built.error : juce::String ("The sheet could not be built.");
            return out;
        }

        auto& circuit = *built.circuits.front();

        setControls (built, circuit, schematic, positions);

        circuit.reset();

        out.converged = circuit.foundOperatingPoint();
        out.factorised = circuit.hasUsableFactorisation();
        out.solverStrategy = strategyName (circuit.getSolverStrategy());
        out.unknownCount = circuit.getNumUnknowns();
        out.reversedCapacitors = circuit.getReversedCapacitorCount();
        out.outputDcVolts = circuit.getNodeVoltage ("out");

        const auto& elements = schematic.getElements();

        auto pinVoltage = [&] (size_t elemIdx, int pin) -> double
        {
            if (elemIdx >= nets.netOfPin.size())
                return 0.0;

            const auto& elemPins = nets.netOfPin[elemIdx];
            if (pin < 0 || static_cast<size_t> (pin) >= elemPins.size())
                return 0.0;

            const int netIdx = elemPins[static_cast<size_t> (pin)];
            if (netIdx < 0 || static_cast<size_t> (netIdx) >= nets.netNames.size())
                return 0.0;

            return circuit.getNodeVoltage (nets.netNames[static_cast<size_t> (netIdx)]);
        };

        std::set<juce::String> railNets;
        std::map<int, juce::String> designators; // element id -> "V1", for naming nets
        int valveOrd = 0, transOrd = 0, diodeOrd = 0, opAmpOrd = 0, capOrd = 0;

        for (size_t i = 0; i < elements.size(); ++i)
        {
            const auto& e = elements[i];

            if (e.type == ElementType::VoltageSource)
            {
                if (i < nets.netOfPin.size() && ! nets.netOfPin[i].empty())
                {
                    const int netIdx = nets.netOfPin[i][0];
                    if (netIdx >= 0 && static_cast<size_t> (netIdx) < nets.netNames.size())
                        railNets.insert (nets.netNames[static_cast<size_t> (netIdx)]);
                }
                continue;
            }

            switch (e.type)
            {
                case ElementType::Triode:
                {
                    ++valveOrd;
                    const double vp = pinVoltage (i, 0), vg = pinVoltage (i, 1), vk = pinVoltage (i, 2);
                    DeviceOperatingPoint d;
                    d.elementId = e.id;
                    d.designator = elementTitle (e, "V", valveOrd);
                    d.kind = "TRIODE";
                    d.model = modelName (e);
                    d.terminals = { { "Vp", vp }, { "Vg", vg }, { "Vk", vk } };
                    d.deltas = { { "Vgk", vg - vk }, { "Vpk", vp - vk } };
                    if (vg - vk > 0.2)
                    {
                        d.note = "GRID CONDUCTION";
                        d.warning = true;
                    }
                    else if (vp - vk < 1.0)
                    {
                        d.note = "LOW PLATE";
                        d.warning = true;
                    }
                    out.devices.push_back (std::move (d));
                    break;
                }

                case ElementType::Pentode:
                {
                    ++valveOrd;
                    const double vp = pinVoltage (i, 0), vs = pinVoltage (i, 1),
                                 vg = pinVoltage (i, 2), vk = pinVoltage (i, 3);
                    DeviceOperatingPoint d;
                    d.elementId = e.id;
                    d.designator = elementTitle (e, "V", valveOrd);
                    d.kind = "PENTODE";
                    d.model = modelName (e);
                    d.terminals = { { "Vp", vp }, { "Vs", vs }, { "Vg", vg }, { "Vk", vk } };
                    d.deltas = { { "Vgk", vg - vk }, { "Vpk", vp - vk } };
                    if (vg - vk > 0.2)
                    {
                        d.note = "GRID CONDUCTION";
                        d.warning = true;
                    }
                    out.devices.push_back (std::move (d));
                    break;
                }

                case ElementType::VacuumDiode:
                {
                    ++valveOrd;
                    const double vp = pinVoltage (i, 0), vk = pinVoltage (i, 1);
                    DeviceOperatingPoint d;
                    d.elementId = e.id;
                    d.designator = elementTitle (e, "V", valveOrd);
                    d.kind = "RECTIFIER";
                    d.model = modelName (e);
                    d.terminals = { { "Vp", vp }, { "Vk", vk } };
                    d.deltas = { { "Vpk", vp - vk } };
                    out.devices.push_back (std::move (d));
                    break;
                }

                case ElementType::Transistor:
                {
                    ++transOrd;
                    const double vb = pinVoltage (i, 0), vc = pinVoltage (i, 1), ve = pinVoltage (i, 2);
                    DeviceOperatingPoint d;
                    d.elementId = e.id;
                    d.designator = elementTitle (e, "Q", transOrd);
                    d.kind = "BJT";
                    d.model = modelName (e);
                    d.terminals = { { "Vb", vb }, { "Vc", vc }, { "Ve", ve } };
                    d.deltas = { { "Vbe", vb - ve }, { "Vce", vc - ve } };
                    out.devices.push_back (std::move (d));
                    break;
                }

                case ElementType::Jfet:
                case ElementType::Mosfet:
                {
                    ++transOrd;
                    const double vd = pinVoltage (i, 0), vg = pinVoltage (i, 1), vs = pinVoltage (i, 2);
                    DeviceOperatingPoint d;
                    d.elementId = e.id;
                    d.designator = elementTitle (e, "Q", transOrd);
                    d.kind = e.type == ElementType::Jfet ? "JFET" : "MOSFET";
                    d.model = modelName (e);
                    d.terminals = { { "Vd", vd }, { "Vg", vg }, { "Vs", vs } };
                    d.deltas = { { "Vgs", vg - vs }, { "Vds", vd - vs } };
                    out.devices.push_back (std::move (d));
                    break;
                }

                case ElementType::OpAmp:
                case ElementType::PowerAmp:
                {
                    ++opAmpOrd;
                    const double vp = pinVoltage (i, 0), vm = pinVoltage (i, 1), vo = pinVoltage (i, 2);
                    DeviceOperatingPoint d;
                    d.elementId = e.id;
                    d.designator = elementTitle (e, "U", opAmpOrd);
                    d.kind = e.type == ElementType::OpAmp ? "OP-AMP" : "POWER AMP";
                    d.model = modelName (e);
                    d.terminals = { { "V+", vp }, { "V-", vm }, { "Vout", vo } };
                    d.deltas = { { "Diff", vp - vm } };
                    if (std::abs (vp - vm) > 0.5)
                    {
                        d.note = "SATURATED";
                        d.warning = true;
                    }
                    out.devices.push_back (std::move (d));
                    break;
                }

                case ElementType::Diode:
                {
                    ++diodeOrd;
                    const double va = pinVoltage (i, 0), vk = pinVoltage (i, 1);
                    DeviceOperatingPoint d;
                    d.elementId = e.id;
                    d.designator = elementTitle (e, "D", diodeOrd);
                    d.kind = "DIODE";
                    d.model = modelName (e);
                    d.terminals = { { "Va", va }, { "Vk", vk } };
                    d.deltas = { { "Vf", va - vk } };
                    out.devices.push_back (std::move (d));
                    break;
                }

                case ElementType::Capacitor:
                {
                    if (! e.polarised)
                        break;

                    ++capOrd;
                    const double vp = pinVoltage (i, 0), vm = pinVoltage (i, 1);
                    const double dv = vp - vm;
                    DeviceOperatingPoint d;
                    d.elementId = e.id;
                    d.designator = elementTitle (e, "C", capOrd);
                    d.kind = "ELECTROLYTIC";
                    d.model = formatCapacitance (e.value);
                    d.terminals = { { "V+", vp }, { "V-", vm } };
                    d.deltas = { { "Vcap", dv } };
                    if (dv < -0.05)
                    {
                        d.note = "REVERSED";
                        d.warning = true;
                    }
                    out.devices.push_back (std::move (d));
                    break;
                }

                case ElementType::Ground:
                case ElementType::Input:
                case ElementType::Output:
                case ElementType::Resistor:
                case ElementType::Inductor:
                case ElementType::Potentiometer:
                case ElementType::Switch:
                case ElementType::VoltageSource:
                case ElementType::LfoSource:
                case ElementType::CurrentSource:
                case ElementType::Transformer:
                case ElementType::CenterTapTransformer:
                case ElementType::Text:
                case ElementType::Rectangle:
                case ElementType::Spdt:
                case ElementType::Node:
                case ElementType::Scope:
                case ElementType::Probe:
                    break;
            }
        }

        for (const auto& d : out.devices)
            designators[d.elementId] = d.designator;

        // Collect all non-ground solved nets, rails first, then sorted by magnitude, each
        // named for what is on it.
        std::set<juce::String> seenNets;
        for (size_t netIdx = 0; netIdx < nets.netNames.size(); ++netIdx)
        {
            const auto& name = nets.netNames[netIdx];
            if (name.isEmpty() || name == "gnd" || ! seenNets.insert (name).second)
                continue;

            NodeOperatingPoint node;
            node.name = name;
            node.volts = circuit.getNodeVoltage (name);
            node.isRail = railNets.count (name) > 0;

            juce::StringArray terminals, values, supplies;

            for (size_t i = 0; i < elements.size() && i < nets.netOfPin.size(); ++i)
            {
                const auto& e = elements[i];
                const int pins = juce::jmin (e.getPinCount(), static_cast<int> (nets.netOfPin[i].size()));

                for (int pin = 0; pin < pins; ++pin)
                {
                    const int on = nets.netOfPin[i][static_cast<size_t> (pin)];
                    if (on < 0 || static_cast<size_t> (on) >= nets.netNames.size()
                        || nets.netNames[static_cast<size_t> (on)] != name)
                        continue;

                    if (std::find (node.elementIds.begin(), node.elementIds.end(), e.id) == node.elementIds.end())
                        node.elementIds.push_back (e.id);

                    if (e.type == ElementType::VoltageSource && pin == 0)
                        supplies.addIfNotAlreadyThere ((e.value >= 0.0 ? "+" : "-") + formatQuantity (std::abs (e.value), "V"));
                    else if (const auto designator = designators.find (e.id); designator != designators.end() && pinName (e.type, pin).isNotEmpty())
                        terminals.add (designator->second + " " + pinName (e.type, pin));
                    else if (e.type == ElementType::Capacitor && e.polarised)
                        terminals.add (designators.count (e.id) > 0 ? designators[e.id] + (pin == 0 ? " +" : " -") : formatPartValue (e.value, "F"));
                    else if (e.hasNumericValue())
                        values.add (formatPartValue (e.value, getElementInfo (e.type).unit));
                }
            }

            // The wires: grown out from the net's pins, a wire joining when a point already on
            // the net lies on it or one of its ends lies on a wire already taken, as the net
            // extraction joins them. Two wires that only cross do not join.
            {
                std::vector<juce::Point<int>> points;
                for (size_t i = 0; i < elements.size() && i < nets.netOfPin.size(); ++i)
                    for (int pin = 0; pin < juce::jmin (elements[i].getPinCount(), static_cast<int> (nets.netOfPin[i].size())); ++pin)
                        if (const int on = nets.netOfPin[i][static_cast<size_t> (pin)];
                            on >= 0 && static_cast<size_t> (on) < nets.netNames.size()
                            && nets.netNames[static_cast<size_t> (on)] == name)
                            points.push_back (elements[i].getPinPosition (pin));

                const auto& wires = schematic.getWires();
                std::vector<bool> taken (wires.size(), false);

                for (bool grew = true; grew;)
                {
                    grew = false;

                    for (size_t w = 0; w < wires.size(); ++w)
                    {
                        if (taken[w])
                            continue;

                        const auto& wire = wires[w];
                        bool joins = std::any_of (points.begin(), points.end(), [&wire] (auto p) { return wire.contains (p); });

                        // An end of this one partway along a wire already taken.
                        for (size_t t = 0; ! joins && t < wires.size(); ++t)
                            joins = taken[t] && (wires[t].contains (wire.a) || wires[t].contains (wire.b));

                        if (joins)
                        {
                            taken[w] = true;
                            node.wireIds.push_back (wire.id);
                            points.push_back (wire.a);
                            points.push_back (wire.b);
                            grew = true;
                        }
                    }
                }
            }

            const auto list = [] (const juce::StringArray& items)
            {
                constexpr int shown = 3;
                auto text = items.joinIntoString (", ", 0, shown);
                if (items.size() > shown)
                    text << " +" << juce::String (items.size() - shown);
                return text;
            };

            node.description = name == "in"            ? juce::String ("Input")
                             : name == "out"           ? juce::String ("Output")
                             : ! isEngineName (name)   ? name
                             : ! supplies.isEmpty()    ? list (supplies)
                             : ! terminals.isEmpty()   ? list (terminals)
                             : ! values.isEmpty()      ? list (values)
                                                       : name;

            out.nodes.push_back (std::move (node));
        }

        std::stable_sort (out.nodes.begin(), out.nodes.end(),
                          [] (const NodeOperatingPoint& a, const NodeOperatingPoint& b)
                          {
                              if (a.isRail != b.isRail)
                                  return a.isRail;
                              return std::abs (a.volts) > std::abs (b.volts);
                          });

        // Every part with pins, for the inspector: its pins' nets and what follows from them.
        {
            std::map<juce::String, juce::String> describe;
            for (const auto& node : out.nodes)
                describe[node.name] = node.description;

            const auto netOf = [&] (size_t i, int pin) -> juce::String
            {
                if (i >= nets.netOfPin.size() || pin < 0 || static_cast<size_t> (pin) >= nets.netOfPin[i].size())
                    return {};
                const int on = nets.netOfPin[i][static_cast<size_t> (pin)];
                return on >= 0 && static_cast<size_t> (on) < nets.netNames.size() ? nets.netNames[static_cast<size_t> (on)] : juce::String();
            };

            // A diode's, a transistor's, a FET's or a valve's currents, off the device itself: its
            // model at the bias point, in pin order, whatever each pin is wired to.
            std::map<int, Circuit::TerminalCurrents> deviceCurrents;
            for (const auto& part : built.deviceParts)
            {
                const auto read = [&]() -> Circuit::TerminalCurrents
                {
                    const auto t = part.type;
                    if (t == ElementType::Diode)       return circuit.getDiodeCurrents (part.device);
                    if (t == ElementType::Transistor)  return circuit.getTransistorCurrents (part.device);
                    if (t == ElementType::Jfet)        return circuit.getJfetCurrents (part.device);
                    if (t == ElementType::Mosfet)      return circuit.getMosfetCurrents (part.device);
                    if (t == ElementType::VacuumDiode) return circuit.getVacuumDiodeCurrents (part.device);
                    if (t == ElementType::Triode)      return circuit.getTriodeCurrents (part.device);
                    if (t == ElementType::Pentode)     return circuit.getPentodeCurrents (part.device);
                    return {};
                };

                if (const auto currents = read(); currents.count > 0)
                    deviceCurrents[part.elementId] = currents;
            }

            // Anything else's -- an op-amp's output, assembled from parts rather than one
            // device -- by Kirchhoff's law at its net: what every other pin there puts in.
            // Known only when every other pin's current is.
            const auto currentInto = [&] (size_t self, int selfPin) -> std::optional<double>
            {
                const auto net = netOf (self, selfPin);
                if (net.isEmpty() || net == "gnd")
                    return std::nullopt;

                double into = 0.0;

                for (size_t i = 0; i < elements.size(); ++i)
                {
                    const auto& e = elements[i];

                    for (int pin = 0; pin < e.getPinCount(); ++pin)
                    {
                        if ((i == self && pin == selfPin) || netOf (i, pin) != net)
                            continue;

                        if (i == self)
                            return std::nullopt; // two of its own pins on one net

                        if (e.type == ElementType::Resistor)
                        {
                            if (! (e.value > 0.0))
                                return std::nullopt;
                            // From pin 0 to pin 1 through the resistor.
                            const double amps = (pinVoltage (i, 0) - pinVoltage (i, 1)) / e.value;
                            into += pin == 0 ? -amps : amps;
                        }
                        else if (e.type != ElementType::Capacitor && e.type != ElementType::Probe && e.type != ElementType::Scope
                                 && e.type != ElementType::Node && e.type != ElementType::Output)
                        {
                            // Anything else may carry a current nothing here knows: a source, an
                            // inductor, another device.
                            return std::nullopt;
                        }
                    }
                }

                return into;
            };

            // Each device pin's current: its name, and whether it is read flowing out (a
            // cathode, an emitter, a source, an output), so a working part reads positive.
            struct PinCurrent { int pin; const char* key; bool out; };
            const auto pinCurrents = [] (ElementType type) -> std::vector<PinCurrent>
            {
                if (type == ElementType::Triode)      return { { 0, "Ia", false }, { 1, "Ig", false }, { 2, "Ik", true } };
                if (type == ElementType::Pentode)     return { { 0, "Ia", false }, { 1, "Ig2", false }, { 2, "Ig1", false }, { 3, "Ik", true } };
                if (type == ElementType::VacuumDiode) return { { 0, "Ia", false }, { 1, "Ik", true } };
                if (type == ElementType::Transistor)  return { { 1, "Ic", false }, { 0, "Ib", false }, { 2, "Ie", true } };
                if (type == ElementType::Jfet || type == ElementType::Mosfet)
                    return { { 0, "Id", false }, { 1, "Ig", false }, { 2, "Is", true } };
                if (type == ElementType::Diode)       return { { 0, "If", false } };
                if (type == ElementType::OpAmp || type == ElementType::PowerAmp)
                    return { { 2, "Iout", true } };
                return {};
            };

            const auto genericPinName = [] (const Element& e, int pin) -> juce::String
            {
                if (const auto named = pinName (e.type, pin); named.isNotEmpty())
                    return named;

                if ((e.type == ElementType::Capacitor && e.polarised) || e.type == ElementType::VoltageSource
                    || e.type == ElementType::LfoSource || e.type == ElementType::CurrentSource)
                    return pin == 0 ? "+" : "-";

                if (e.type == ElementType::Potentiometer)
                    return pin == 1 ? juce::String ("wiper") : juce::String (pin + 1);

                return juce::String (pin + 1);
            };

            for (size_t i = 0; i < elements.size(); ++i)
            {
                const auto& e = elements[i];
                if (e.getPinCount() == 0)
                    continue;

                const auto& info = getElementInfo (e.type);

                PartOperatingPoint part;
                part.elementId = e.id;
                part.type = e.type;

                if (const auto designator = designators.find (e.id); designator != designators.end())
                    part.title = designator->second;
                else
                    part.title = e.label.trim().isNotEmpty() ? e.label.trim() : juce::String (info.name);

                juce::StringArray detail;
                if (const auto model = modelName (e); model.isNotEmpty())
                    detail.add (model);
                if (e.hasNumericValue())
                    detail.add (formatPartValue (e.value, info.unit));
                part.detail = detail.joinIntoString (", ");

                for (int pin = 0; pin < e.getPinCount(); ++pin)
                {
                    const auto net = netOf (i, pin);
                    const auto described = describe.find (net);
                    part.pins.push_back ({ genericPinName (e, pin),
                                           net == "gnd" ? juce::String ("Ground")
                                           : described != describe.end() ? described->second
                                                                         : juce::String ("Not connected"),
                                           net, pinVoltage (i, pin) });
                }

                if (e.type == ElementType::Resistor && e.value > 0.0)
                {
                    const double across = pinVoltage (i, 0) - pinVoltage (i, 1);
                    part.readings = { { "Across", across, "V" },
                                      { "Current", across / e.value, "A" },
                                      { "Power", across * across / e.value, "W" } };
                }
                else if (e.type == ElementType::Capacitor || e.type == ElementType::Potentiometer)
                {
                    part.readings = { { "Across", pinVoltage (i, 0) - pinVoltage (i, e.type == ElementType::Potentiometer ? 2 : 1), "V" } };
                }
                else
                {
                    std::map<juce::String, double> amps;

                    const auto fromDevice = deviceCurrents.find (e.id);

                    for (const auto& c : pinCurrents (e.type))
                    {
                        std::optional<double> into;
                        if (fromDevice != deviceCurrents.end())
                        {
                            if (c.pin < fromDevice->second.count)
                                into = fromDevice->second.into[static_cast<size_t> (c.pin)];
                        }
                        else
                        {
                            into = currentInto (i, c.pin);
                        }

                        if (into)
                        {
                            amps[c.key] = c.out ? -*into : *into;
                            part.readings.push_back ({ c.key, amps[c.key], "A" });
                        }
                    }

                    // What it dissipates, where the current that does it is known.
                    const auto across = [&] (int a, int b) { return pinVoltage (i, a) - pinVoltage (i, b); };
                    const auto power = [&] (const char* key, double volts, const char* current)
                    {
                        if (const auto found = amps.find (current); found != amps.end())
                            part.readings.push_back ({ key, volts * found->second, "W" });
                    };

                    if (e.type == ElementType::Triode)           power ("Pa", across (0, 2), "Ia");
                    else if (e.type == ElementType::Pentode)     { power ("Pa", across (0, 3), "Ia"); power ("Pg2", across (1, 3), "Ig2"); }
                    else if (e.type == ElementType::VacuumDiode) power ("Pa", across (0, 1), "Ia");
                    else if (e.type == ElementType::Transistor)  power ("Pc", across (1, 2), "Ic");
                    else if (e.type == ElementType::Jfet || e.type == ElementType::Mosfet)
                        power ("Pd", across (0, 2), "Id");
                    else if (e.type == ElementType::Diode)       power ("P", across (0, 1), "If");
                }

                out.parts.push_back (std::move (part));
            }
        }

        return out;
    }

    const PartOperatingPoint* OperatingPointResult::findPart (int elementId) const noexcept
    {
        for (const auto& p : parts)
            if (p.elementId == elementId)
                return &p;
        return nullptr;
    }

    const DeviceOperatingPoint* OperatingPointResult::findDevice (int elementId) const noexcept
    {
        for (const auto& d : devices)
            if (d.elementId == elementId)
                return &d;
        return nullptr;
    }

    int OperatingPointResult::nodeWithWire (int wireId) const noexcept
    {
        for (size_t i = 0; i < nodes.size(); ++i)
            if (std::find (nodes[i].wireIds.begin(), nodes[i].wireIds.end(), wireId) != nodes[i].wireIds.end())
                return static_cast<int> (i);
        return -1;
    }

    int OperatingPointResult::nodeNamed (const juce::String& name) const noexcept
    {
        for (size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].name == name)
                return static_cast<int> (i);
        return -1;
    }

    bool OperatingPointResult::sameBiasAs (const OperatingPointResult& other) const noexcept
    {
        // Equal to a part in a billion: the same circuit solved twice agrees far closer, and a
        // knob that does move a level moves it far more.
        const auto same = [] (double a, double b)
        {
            return std::abs (a - b) <= 1.0e-9 * std::max (1.0, std::max (std::abs (a), std::abs (b)));
        };

        if (error != other.error || converged != other.converged || nodes.size() != other.nodes.size()
            || parts.size() != other.parts.size())
            return false;

        for (size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].name != other.nodes[i].name || ! same (nodes[i].volts, other.nodes[i].volts))
                return false;

        for (size_t i = 0; i < parts.size(); ++i)
        {
            const auto& a = parts[i];
            const auto& b = other.parts[i];
            if (a.elementId != b.elementId || a.readings.size() != b.readings.size())
                return false;

            for (size_t r = 0; r < a.readings.size(); ++r)
                if (! same (a.readings[r].value, b.readings[r].value))
                    return false;
        }

        return true;
    }

    juce::String formatQuantity (double value, const juce::String& unit)
    {
        if (! CircuitComponents::Finite::isFinite (value))
            return "NaN";

        const double magnitude = std::abs (value);
        if (magnitude < 1.0e-12)
            return "0 " + unit;

        struct Prefix { double scale; const char* name; };
        static const Prefix prefixes[] = {
            { 1.0e9, "G" }, { 1.0e6, "M" }, { 1.0e3, "k" },
            { 1.0, "" }, { 1.0e-3, "m" }, { 1.0e-6, "u" }, { 1.0e-9, "n" }, { 1.0e-12, "p" }
        };

        for (const auto& prefix : prefixes)
        {
            // The smallest takes whatever is left.
            if (magnitude >= prefix.scale * 0.9995 || &prefix == &prefixes[std::size (prefixes) - 1])
            {
                const double scaled = value / prefix.scale;
                const double size = std::abs (scaled);
                const int decimals = size >= 99.95 ? 0 : size >= 9.995 ? 1 : 2;
                // String (x, 0) would write every digit there is.
                const auto number = decimals == 0 && size < 1.0e15
                                        ? juce::String (static_cast<juce::int64> (std::llround (scaled)))
                                        : juce::String (scaled, decimals);
                return number + " " + prefix.name + unit;
            }
        }

        return juce::String (value) + " " + unit;
    }
} // namespace Bench
