#include "OperatingPoint.h"

#include <algorithm>
#include <cmath>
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

            const auto& records = getModelRecords (e.type);
            if (! juce::isPositiveAndBelow (e.modelIndex, records.size()))
                return {};

            const auto fields = juce::StringArray::fromTokens (records[e.modelIndex], "|", "");
            return fields.size() > 1 ? fields[1] : fields[0];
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
        if (! std::isfinite (volts))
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

        const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        const auto nets = schematic.extractNets();
        auto built = buildCircuits (schematic, rate, 1);

        if (! built.isValid() || built.circuits.empty())
        {
            out.error = built.error.isNotEmpty() ? built.error : juce::String ("The sheet could not be built.");
            return out;
        }

        auto& circuit = *built.circuits.front();

        for (size_t i = 0; i < built.controls.size() && i < positions.size(); ++i)
            built.controls[i].apply (circuit, positions[i]);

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

        // Collect all non-ground solved nets, rails first, then sorted by magnitude.
        std::set<juce::String> seenNets;
        for (const auto& name : nets.netNames)
        {
            if (name.isEmpty() || name == "gnd" || ! seenNets.insert (name).second)
                continue;

            NodeOperatingPoint node;
            node.name = name;
            node.volts = circuit.getNodeVoltage (name);
            node.isRail = railNets.count (name) > 0;
            out.nodes.push_back (std::move (node));
        }

        std::stable_sort (out.nodes.begin(), out.nodes.end(),
                          [] (const NodeOperatingPoint& a, const NodeOperatingPoint& b)
                          {
                              if (a.isRail != b.isRail)
                                  return a.isRail;
                              return std::abs (a.volts) > std::abs (b.volts);
                          });

        return out;
    }
} // namespace Bench
