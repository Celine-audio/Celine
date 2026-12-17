#pragma once

#include "Schematic/SchematicBuilder.h"

#include <atomic>
#include <functional>
#include <vector>

/** BENCH's waveform viewer: a test signal -- sine, square, triangle or saw -- played through a
    fresh build of the sheet, offline, at the rate it runs live, and a few of its cycles read
    once the circuit has settled to it, the input beside the output.

    The signal is band-limited: one period is built from its harmonics up to just under half
    the rate, then read out at the signal's frequency. A naive square or saw jumps between
    samples, and the alias of that jump is a fuzz the circuit never made.

    The output is read against the level it sits at before the signal starts, as the plugin
    reads it: a plate at 200 V shows as a wave about zero, as you would hear it. As in the
    sweep, nothing here touches the running plugin. */
namespace Bench
{
    enum class Shape
    {
        // In the order the buttons show them: smooth to sharp, the square last.
        sine = 0,
        triangle,
        saw,
        square
    };

    struct WaveformSettings
    {
        Shape shape = Shape::sine;

        /** The signal's frequency, in Hz. */
        double hz = 440.0;

        /** Its level, in dBu, as the sweep's: the peak of a sine at that level, and the same
            peak for every shape, so switching shape keeps the swing. */
        double levelDbu = -10.0;

        /** How many cycles to show. */
        int cycles = 3;
    };

    struct WaveformResult
    {
        /** Empty on success; otherwise why there is nothing to show. */
        juce::String error;

        /** The rate the circuit was run at, and the settings it was run with. */
        double sampleRate = 0.0;
        WaveformSettings settings;

        /** The cycles read, one value a sample, in volts: what went in, and what came out. */
        std::vector<double> input, output;

        /** Samples the circuit held (Newton did not settle) while it was played. */
        int heldSamples = 0;

        bool ok() const noexcept { return error.isEmpty() && ! input.empty(); }

        /** The time `input` and `output` span, in seconds. */
        double seconds() const noexcept { return sampleRate > 0.0 ? static_cast<double> (input.size()) / sampleRate : 0.0; }
    };

    /** One period of `shape`, `length` samples (rounded up to a power of two), band-limited
        to `harmonics` and with a peak of one. Every shape starts at zero, rising: the square
        on its rising edge, the saw at the middle of its ramp. */
    std::vector<double> bandLimitedPeriod (Shape shape, int length, int harmonics);

    /** Builds `schematic` at `sampleRate`, sets its controls to `positions` (strip order),
        plays the signal until the circuit has settled to it, and keeps the last cycles.
        `shouldStop` is polled; a run it stops returns an error. Any thread. */
    WaveformResult playWaveform (const SchematicModel::Schematic& schematic, const std::vector<float>& positions,
                                 double sampleRate, const WaveformSettings& settings,
                                 std::function<bool()> shouldStop = {});
} // namespace Bench
