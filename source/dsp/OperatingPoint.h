#pragma once

#include "Schematic/SchematicBuilder.h"

#include <juce_core/juce_core.h>

#include <vector>

namespace Bench
{
    /** What a row of the operating point is about on the drawing: the parts, and for a
        net its wires, so the sheet can point them out. */
    struct OnSheet
    {
        std::vector<int> elementIds;
        std::vector<int> wireIds;

        bool empty() const noexcept { return elementIds.empty() && wireIds.empty(); }
        bool operator== (const OnSheet&) const = default;
    };

    /** One terminal or differential reading on a device (e.g. "Vp = 184.2 V", "Vgk = -1.52 V"). */
    struct BiasReading
    {
        juce::String key;
        double volts = 0.0;
    };

    /** One active or polarised component's DC operating point. */
    struct DeviceOperatingPoint
    {
        int elementId = 0;
        juce::String designator; // e.g. "V1", "Q2", "D1", "C4" or user label
        juce::String kind;       // e.g. "Triode", "Pentode", "BJT", "Electrolytic"
        juce::String model;      // e.g. "12AX7", "6L6GC", "2N3904", "47 uF"
        std::vector<BiasReading> terminals;
        std::vector<BiasReading> deltas;
        juce::String note;       // e.g. "REVERSED", "CUTOFF", "CONDUCTING"
        bool warning = false;
    };

    /** One solved net's DC voltage. */
    struct NodeOperatingPoint
    {
        /** The engine's name for the net: "n3", "in", "out", or a drawn Node's label. */
        juce::String name;

        /** What the net is, in the sheet's words: a Node's label, Input, Output, a supply
            ("+300 V"), the device terminals on it ("V1 plate"), or else the values of
            the parts that meet there ("100k, 22nF"). "n3" says nothing to someone looking at
            the drawing. */
        juce::String description;

        /** The parts with a pin on the net, to point at on the sheet. */
        std::vector<int> elementIds;

        /** The wires the net runs along: every wire joined to one of its pins, end to end or
            an end partway along, as the net extraction joins them. */
        std::vector<int> wireIds;

        double volts = 0.0;
        bool isRail = false;
    };

    /** A quantity with its unit: a current ("Ia", amps), a power ("Pa", watts), a voltage
        across a part. */
    struct Quantity
    {
        juce::String key;
        double value = 0.0;
        juce::String unit; // "A", "W", "V"
    };

    /** One of a part's pins: what it is called, the net it is on in the sheet's words, and
        that net's voltage. */
    struct PinReading
    {
        juce::String pin;  // "plate", "+", "1"
        juce::String net;  // as NodeOperatingPoint::description has it, or "Ground"
        juce::String netName; // the engine's name for it, as NodeOperatingPoint::name
        double volts = 0.0;
    };

    /** Every part with pins, as the inspector shows it when the part is picked on the sheet:
        its pins and whatever follows from them at DC. A resistor's current is Ohm's law; a
        device terminal's is Kirchhoff's at its net, when every other pin there carries a
        current known at DC (resistors, and capacitors, probes and nodes, which carry none),
        and absent otherwise rather than guessed. */
    struct PartOperatingPoint
    {
        int elementId = 0;
        SchematicModel::ElementType type = SchematicModel::ElementType::Resistor;
        juce::String title;  // the designator, the label, or the part's name
        juce::String detail; // its model or value: "12AX7", "100k"
        std::vector<PinReading> pins;
        std::vector<Quantity> readings;
    };

    /** Complete DC operating point snapshot of a schematic, solved offline without touching
        the live audio thread. */
    struct OperatingPointResult
    {
        juce::String error;
        bool converged = false;
        bool factorised = false;
        juce::String solverStrategy;
        int unknownCount = 0;
        int reversedCapacitors = 0;
        double outputDcVolts = 0.0;

        std::vector<DeviceOperatingPoint> devices;
        std::vector<NodeOperatingPoint> nodes;
        std::vector<PartOperatingPoint> parts;

        const PartOperatingPoint* findPart (int elementId) const noexcept;
        const DeviceOperatingPoint* findDevice (int elementId) const noexcept;

        /** The net a wire is part of, as an index into `nodes`; -1 for none (or ground). */
        int nodeWithWire (int wireId) const noexcept;

        /** The net a part's pin is on, as an index into `nodes`; -1 for none (or ground). */
        int nodeNamed (const juce::String& name) const noexcept;

        bool ok() const noexcept { return error.isEmpty(); }

        /** Whether `other` is the same bias: the same nets at the same voltages and every
            part reading the same. A knob that moves no DC level analyses to this. */
        bool sameBiasAs (const OperatingPointResult& other) const noexcept;
    };

    /** Formats a voltage in engineering units (mV or V) with a sign where useful. */
    juce::String formatVolts (double volts);

    /** A quantity in engineering notation, three figures: "1.24 mA", "312 mW", "0 A". */
    juce::String formatQuantity (double value, const juce::String& unit);

    /** Builds `schematic`, sets its controls (`setControls`), solves its DC operating point,
        and extracts all active device bias points and node voltages. */
    OperatingPointResult analyseOperatingPoint (const SchematicModel::Schematic& schematic,
                                                const std::vector<float>& positions,
                                                double sampleRate);
} // namespace Bench
