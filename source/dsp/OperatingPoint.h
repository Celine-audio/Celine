#pragma once

#include "Schematic/SchematicBuilder.h"

#include <juce_core/juce_core.h>

#include <vector>

namespace Bench
{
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
        juce::String name;
        double volts = 0.0;
        bool isRail = false;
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

        bool ok() const noexcept { return error.isEmpty(); }
    };

    /** Formats a voltage in engineering units (mV or V) with a sign where useful. */
    juce::String formatVolts (double volts);

    /** Builds `schematic`, applies `positions`, solves its DC operating point, and extracts
        all active device bias points and node voltages. */
    OperatingPointResult analyseOperatingPoint (const SchematicModel::Schematic& schematic,
                                                const std::vector<float>& positions,
                                                double sampleRate);
} // namespace Bench
