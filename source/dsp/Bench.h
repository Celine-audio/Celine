#pragma once

#include "Schematic/SchematicBuilder.h"

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

/** The TEST page's measurements: an exponential sine sweep played through a fresh build of the
    sheet, offline, at the rate it runs live.

    One method serves both tabs. The sweep is synchronised (Novak et al., "Synchronized
    swept-sine", JAES 2015): its phase lines up with itself after being sped up by any whole
    number, so a circuit's n-th harmonic of the sweep is the sweep itself, arriving L ln n
    seconds early. Deconvolving the output by the sweep therefore gives the linear impulse
    response at time zero and each harmonic's response before it, one after the other, apart.
    Windowed out and transformed, they are:

    - order 1, the linear response, magnitude and phase (SWEEP);
    - order n, the n-th harmonic response: for a sine of frequency f at the measured level,
      the n-th harmonic's amplitude at the output against the input's amplitude, |Hn(n f)|
      (HAMMERSTEIN; a Hammerstein model is one filter per order, identified from exactly
      these).

    A nonlinear circuit's answers hold at the level they were measured at: that is why the
    level is a setting and is shown with the result.

    Nothing here touches the running plugin: the sheet is built again, with the knobs where
    the strip has them, and the audio thread never sees it. */
namespace Bench
{
    struct Settings
    {
        /** The sweep's level, in dBu: a full-scale sine is -0.79 dBu (one volt peak), the
            plugin's own calibration. */
        double levelDbu = -10.0;

        /** The sweep's span, in Hz. */
        double fromHz = 20.0, toHz = 20000.0;

        /** The sweep's length, in seconds. Longer is quieter (more energy per frequency) and
            separates the harmonics further. */
        double seconds = 2.0;

        /** Harmonic orders to separate, 1 for the linear response alone. */
        int orders = 1;
    };

    struct Result
    {
        /** Empty on success; otherwise why there is no result (the sheet does not build, the
            run was stopped). */
        juce::String error;

        /** The rate the circuit was run at. */
        double sampleRate = 0.0;

        /** The settings it was run with. */
        Settings settings;

        /** The frequencies the curves are read at: log-spaced across the sweep's span. For
            order n, the fundamental's frequency: the curve says what the n-th harmonic of a
            sine at that frequency is. */
        std::vector<double> frequencies;

        /** Per order (index 0 is order 1): the level in dB against the input, one per
            frequency. NaN where the harmonic would be past the sweep's top. */
        std::vector<std::vector<double>> levelDb;

        /** The linear response's phase in degrees, unwrapped (it runs on through 180 rather
            than jumping) and moved by whole turns so its middle lies within half a turn of
            zero: an inverting stage reads 180 or -180, flat, a filter's phase runs on smoothly
            past either. */
        std::vector<double> phaseDegrees;

        /** Samples the circuit held while measuring (Newton did not settle): a reading with any
            is suspect. */
        int heldSamples = 0;

        /** Compact summary of the control positions this run was measured with, e.g. "V5 T2 D7.3". */
        juce::String controlSummary;

        bool ok() const noexcept { return error.isEmpty() && ! frequencies.empty(); }

        /** Order n's level in dB at frequency f, interpolated on the log grid; NaN outside it. */
        double levelAt(int order, double hz) const;

        /** The linear response's phase in degrees at frequency f, unwrapped as it is drawn and
            interpolated on the log grid; NaN outside it. */
        double phaseAt(double hz) const;
    };

    /** A sweep's response kept to compare others with: SWEEP's RESPONSES. Kept on the
        processor while the plugin lives, through a change of sheet, not in the document or the
        session. */
    struct SavedResponse
    {
        juce::String name;
        std::shared_ptr<const Result> result;

        /** Its hue, 1 to 8 (Theme::traceColour). */
        int colour = 1;
        bool shown = true;
    };

    /** Peak volts of a sine at `dbu`. */
    double dbuToPeakVolts(double dbu) noexcept;

    /** A level to a tenth of a dB, signed: "+29.9 DB"; "--" when there is none. */
    juce::String formatDb(double db);

    /** A phase to the whole degree: "-178°"; "--" when there is none. */
    juce::String formatDegrees(double degrees);

    /** Formats the circuit's live controls and their positions into a compact label such as
        "V5 T2 D7.3", for naming saved sweep responses. Empty when the sheet has no controls. */
    juce::String formatControlSummary(const SchematicModel::BuildResult& built,
                                      const SchematicModel::Schematic& schematic,
                                      const std::vector<float>& positions);

    /** Sets each control of `built` to `positions[i]`, in the build's own order, or, past the
        end of `positions`, to where the control's first part stands on `schematic`. BENCH
        passes none and writes the strip's knobs onto its copy's parts instead
        (`KnobPositions::stampInto`), so each knob reaches its own part whatever order a build
        gives the controls. */
    void setControls(const SchematicModel::BuildResult& built, Circuit& circuit,
                     const SchematicModel::Schematic& schematic, const std::vector<float>& positions);

    /** Builds `schematic` at `sampleRate`, sets its controls (`setControls`), and
        measures it. `progress`, when given, is set from 0 to 1; `shouldStop` is polled and a
        run it stops returns an error. Any thread: allocates, builds and solves. */
    Result measure(const SchematicModel::Schematic& schematic, const std::vector<float>& positions,
                   double sampleRate, const Settings& settings,
                   std::atomic<float>* progress = nullptr, std::function<bool()> shouldStop = {});
} // namespace Bench
