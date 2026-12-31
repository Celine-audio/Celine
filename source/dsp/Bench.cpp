#include "Bench.h"
#include "BenchFft.h"

#include <CelineEngine/Components/Finite.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>

namespace Bench
{
    namespace
    {
        using Detail::Complex;
        using Detail::fft;
        using Detail::pi;

        size_t nextPowerOfTwo(size_t n)
        {
            size_t p = 1;
            while (p < n)
                p <<= 1;
            return p;
        }

        /** A half-Hann fade over `length` samples at either end of `x`. */
        void fadeEnds(std::vector<double>& x, size_t fadeIn, size_t fadeOut)
        {
            fadeIn = std::min(fadeIn, x.size() / 2);
            fadeOut = std::min(fadeOut, x.size() / 2);

            for (size_t i = 0; i < fadeIn; ++i)
                x[i] *= 0.5 - 0.5 * std::cos(pi * (double) i / (double) fadeIn);

            for (size_t i = 0; i < fadeOut; ++i)
                x[x.size() - 1 - i] *= 0.5 - 0.5 * std::cos(pi * (double) i / (double) fadeOut);
        }

        /** The spectrum of one order's impulse response: `h` (time zero at index 0, negative
            times wrapped to the end) read from `start` samples before its arrival `at` for
            `length` samples, faded at both ends, put back with its arrival at zero, and
            transformed at `size` points. */
        std::vector<Complex> orderSpectrum(const std::vector<double>& h, long long at, size_t pre, size_t length,
                                           size_t size)
        {
            const auto n = (long long) h.size();
            std::vector<double> piece(pre + length);

            for (size_t i = 0; i < piece.size(); ++i)
            {
                auto index = (at - (long long) pre + (long long) i) % n;
                if (index < 0)
                    index += n;
                piece[i] = h[(size_t) index];
            }

            fadeEnds(piece, pre, length / 8);

            std::vector<Complex> spectrum(size);
            for (size_t i = 0; i < piece.size(); ++i)
            {
                // The samples before the arrival go at the end: they are negative times.
                const auto t = (long long) i - (long long) pre;
                spectrum[(size_t) ((t % (long long) size + (long long) size) % (long long) size)] += piece[i];
            }

            fft(spectrum, false);
            return spectrum;
        }

        /** The spectrum at `hz`, interpolated between bins. */
        Complex readAt(const std::vector<Complex>& spectrum, double hz, double sampleRate)
        {
            const double bin = hz / sampleRate * (double) spectrum.size();
            const auto lower = (size_t) std::floor(bin);
            const double frac = bin - (double) lower;

            if (lower + 1 >= spectrum.size() / 2)
                return { CircuitComponents::Finite::quietNaN, 0.0 };

            return spectrum[lower] * (1.0 - frac) + spectrum[lower + 1] * frac;
        }
    } // namespace

    juce::String formatDb(double db)
    {
        if (! CircuitComponents::Finite::isFinite(db))
            return "--";

        const auto tenths = juce::roundToInt(db * 10.0);
        return (tenths > 0 ? "+" : "") + juce::String(tenths / 10.0, 1) + " DB";
    }

    juce::String formatDegrees(double degrees)
    {
        if (! CircuitComponents::Finite::isFinite(degrees))
            return "--";

        return juce::String(juce::roundToInt(degrees)) + juce::String::fromUTF8("\xc2\xb0");
    }

    double dbuToPeakVolts(double dbu) noexcept
    {
        // 0 dBu is 0.7746 V rms.
        return std::sqrt(0.6) * std::sqrt(2.0) * std::pow(10.0, dbu / 20.0);
    }

    namespace
    {
        /** A curve on the result's log grid read at `hz`, interpolated; NaN outside the grid. */
        double curveAt(const std::vector<double>& frequencies, const std::vector<double>& curve, double hz)
        {
            if (! CircuitComponents::Finite::isFinite(hz)
                || frequencies.size() < 2 || curve.size() != frequencies.size()
                || hz < frequencies.front() || hz > frequencies.back())
                return CircuitComponents::Finite::quietNaN;

            const double position = std::log(hz / frequencies.front()) / std::log(frequencies.back() / frequencies.front())
                                  * (double) (frequencies.size() - 1);
            const auto i = std::min((size_t) position, frequencies.size() - 2);
            const double frac = position - (double) i;
            if (frac <= 0.0)
                return curve[i];
            if (frac >= 1.0)
                return curve[i + 1];
            return curve[i] * (1.0 - frac) + curve[i + 1] * frac;
        }
    } // namespace

    double Result::levelAt(int order, double hz) const
    {
        if (order < 1 || order > (int) levelDb.size())
            return CircuitComponents::Finite::quietNaN;

        return curveAt(frequencies, levelDb[(size_t) order - 1], hz);
    }

    double Result::phaseAt(double hz) const
    {
        return curveAt(frequencies, phaseDegrees, hz);
    }

    juce::String formatControlSummary(const SchematicModel::BuildResult& built,
                                      const SchematicModel::Schematic& schematic,
                                      const std::vector<float>& positions)
    {
        if (built.controls.empty())
            return {};

        // Split each control name into uppercase letters and an optional trailing number
        // (e.g. "Knob 1" -> {"KNOB", "1"}, "Volume" -> {"VOLUME", ""}).
        struct ParsedName
        {
            juce::String letters;
            juce::String suffix;
        };

        std::vector<ParsedName> parsed;
        parsed.reserve(built.controls.size());

        for (const auto& control : built.controls)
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

            parsed.push_back({std::move(letters), std::move(suffix)});
        }

        // Start every label at 1 letter (+ trailing number if present) and lengthen only
        // colliding labels until they separate (capped at 4 letters).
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

        juce::StringArray tokens;
        for (size_t i = 0; i < built.controls.size(); ++i)
        {
            const auto& control = built.controls[i];
            float pos = 0.5f;
            if (i < positions.size())
                pos = positions[i];
            else if (const auto* part = schematic.findElement(control.primaryElementId()))
                pos = part->getControlPosition();

            const auto tag = parsed[i].letters.substring(0, prefixLen[i]) + parsed[i].suffix;

            if (control.kind == SchematicModel::LiveControl::Kind::Switch)
            {
                const int stops = juce::jmax(2, control.positions);
                const int stop = SchematicModel::Element::positionForValue(pos, stops);
                const auto state = stops == 2 ? (stop == 1 ? juce::String("ON") : juce::String("OFF"))
                                              : juce::String(stop + 1);
                tokens.add(tag + ":" + state);
            }
            else
            {
                const int tenths = juce::roundToInt(juce::jlimit(0.0f, 1.0f, pos) * 100.0f);
                const int whole = tenths / 10;
                const int frac = tenths % 10;
                const auto valueText = frac == 0 ? juce::String(whole)
                                                 : juce::String(whole) + "." + juce::String(frac);
                const bool needsSeparator = parsed[i].suffix.isNotEmpty();
                tokens.add(tag + (needsSeparator ? ":" : "") + valueText);
            }
        }

        return tokens.joinIntoString(" ");
    }

    void setControls(const SchematicModel::BuildResult& built, Circuit& circuit,
                     const SchematicModel::Schematic& schematic, const std::vector<float>& positions)
    {
        for (size_t i = 0; i < built.controls.size(); ++i)
        {
            const auto& control = built.controls[i];

            if (i < positions.size())
                control.apply(circuit, positions[i]);
            else if (const auto* part = schematic.findElement(control.primaryElementId()))
                control.apply(circuit, part->getControlPosition());
        }
    }

    Result measure(const SchematicModel::Schematic& schematic, const std::vector<float>& positions,
                   double sampleRate, const Settings& requested, std::atomic<float>* progress,
                   std::function<bool()> shouldStop)
    {
        Result result;
        sampleRate = CircuitComponents::Finite::isFinite(sampleRate) ? juce::jmax(1000.0, sampleRate) : 48000.0;
        result.sampleRate = sampleRate;

        auto settings = requested;
        if (! CircuitComponents::Finite::isFinite(settings.fromHz)) settings.fromHz = 20.0;
        if (! CircuitComponents::Finite::isFinite(settings.toHz)) settings.toHz = 20000.0;
        if (! CircuitComponents::Finite::isFinite(settings.seconds)) settings.seconds = 2.0;
        if (! CircuitComponents::Finite::isFinite(settings.levelDbu)) settings.levelDbu = -10.0;
        settings.orders = juce::jlimit(1, 8, settings.orders);
        settings.fromHz = juce::jlimit(5.0, sampleRate * 0.225, settings.fromHz);
        settings.toHz = juce::jlimit(settings.fromHz * 2.0, sampleRate * 0.45, settings.toHz);
        settings.seconds = juce::jlimit(0.25, 30.0, settings.seconds);
        result.settings = settings;

        const auto stopped = [&shouldStop] { return shouldStop && shouldStop(); };

        // A build of its own, one channel, the knobs where the strip has them.
        auto built = SchematicModel::buildCircuits(schematic, sampleRate, 1);

        if (! built.isValid() || built.circuits.empty())
        {
            result.error = built.error.isNotEmpty() ? built.error : juce::String("The sheet does not build.");
            return result;
        }

        auto& circuit = *built.circuits.front();

        setControls(built, circuit, schematic, positions);
        result.controlSummary = formatControlSummary(built, schematic, positions);

        // The synchronised sweep: L is chosen so that f1 L is whole, which is what makes every
        // harmonic of the sweep the sweep itself, shifted.
        const double f1 = settings.fromHz, f2 = settings.toHz;
        const double L = std::max(1.0, std::round(f1 * settings.seconds / std::log(f2 / f1))) / f1;
        const double duration = L * std::log(f2 / f1);
        const auto sweepLength = (size_t) std::ceil(duration * sampleRate);
        const double amplitude = dbuToPeakVolts(settings.levelDbu);

        std::vector<double> sweep(sweepLength);
        for (size_t i = 0; i < sweepLength; ++i)
        {
            const double t = (double) i / sampleRate;
            sweep[i] = amplitude * std::sin(2.0 * pi * f1 * L * (std::exp(t / L) - 1.0));
        }

        // A short fade in, a longer one out, so the ends do not click into the measurement.
        fadeEnds(sweep, (size_t) (0.002 * sampleRate), (size_t) (0.01 * sampleRate));

        // Room after the sweep for the circuit to ring out, and for the harmonics, which
        // arrive before time zero, to wrap without landing on the linear response's tail.
        const double longestLead = L * std::log((double) settings.orders + 1.0);
        const auto tail = (size_t) (std::max(0.5, longestLead + 0.25) * sampleRate);
        const size_t size = nextPowerOfTwo(sweepLength + tail);

        // Let the circuit settle at its bias point first: a fresh build sits there already,
        // but a coupling capacitor charging through a megohm is slower than the solve.
        const auto settle = (size_t) (0.5 * sampleRate);
        for (size_t i = 0; i < settle; ++i)
        {
            if ((i & 4095) == 0 && stopped())
            {
                result.error = "Stopped.";
                return result;
            }
            circuit.process(0.0f);
        }

        // Play it through.
        const int heldBefore = circuit.getNonConvergenceCount();
        std::vector<Complex> output(size), input(size);
        constexpr size_t chunk = 4096;

        for (size_t start = 0; start < sweepLength + tail; start += chunk)
        {
            if (stopped())
            {
                result.error = "Stopped.";
                return result;
            }

            const auto end = std::min(start + chunk, sweepLength + tail);

            for (size_t i = start; i < end; ++i)
            {
                const double x = i < sweepLength ? sweep[i] : 0.0;
                input[i] = x;
                output[i] = (double) circuit.process((float) x);
            }

            if (progress != nullptr)
                progress->store(0.8f * (float) end / (float) (sweepLength + tail));
        }

        result.heldSamples = circuit.getNonConvergenceCount() - heldBefore;

        // Free sweep before large FFTs to keep peak RAM down.
        std::vector<double>().swap(sweep);

        // A circuit's DC offset at the output is no part of the response.
        {
            double mean = 0.0;
            for (size_t i = 0; i < sweepLength + tail; ++i)
                mean += output[i].real();
            mean /= (double) (sweepLength + tail);
            for (size_t i = 0; i < sweepLength + tail; ++i)
                output[i] -= mean;
        }

        // Deconvolve in-place in `output`: the output's spectrum over the sweep's, regularised
        // where the sweep has no energy (below f1, above f2).
        if (stopped()) { result.error = "Stopped."; return result; }
        fft(input, false);
        if (stopped()) { result.error = "Stopped."; return result; }
        fft(output, false);
        if (stopped()) { result.error = "Stopped."; return result; }

        double peak = 0.0;
        for (const auto& x : input)
            peak = std::max(peak, std::norm(x));

        const double floor = std::max(peak * 1.0e-8, 1.0e-30);
        for (size_t i = 0; i < size; ++i)
            output[i] = output[i] * std::conj(input[i]) / (std::norm(input[i]) + floor);

        std::vector<Complex>().swap(input);
        fft(output, true);
        if (stopped()) { result.error = "Stopped."; return result; }

        std::vector<double> impulse(size);
        for (size_t i = 0; i < size; ++i)
            impulse[i] = output[i].real();
        std::vector<Complex>().swap(output);

        if (progress != nullptr)
            progress->store(0.9f);

        // Each order's response, windowed from where it arrives to where the next one would.
        const size_t spectrumSize = nextPowerOfTwo((size_t) (sampleRate * 0.5));
        const auto pre = (size_t) (0.001 * sampleRate);
        std::vector<std::vector<Complex>> spectra;

        for (int n = 1; n <= settings.orders; ++n)
        {
            if (stopped()) { result.error = "Stopped."; return result; }
            const double lead = L * std::log((double) n);
            // Order 1 rings on after time zero with nothing behind it until the wrapped
            // harmonics at the far end; each higher order stops short of the next one in.
            const double room = n == 1 ? 0.4
                                       : 0.9 * L * std::log((double) n / (double) (n - 1));
            const auto length = std::min((size_t) (room * sampleRate), spectrumSize - pre);
            const auto at = -(long long) std::llround(lead * sampleRate);
            spectra.push_back(orderSpectrum(impulse, at, pre, length, spectrumSize));
        }

        // Read on a log grid across the sweep.
        constexpr int points = 480;
        result.frequencies.resize(points);
        result.levelDb.assign((size_t) settings.orders, std::vector<double>(points));
        result.phaseDegrees.resize(points);

        for (int i = 0; i < points; ++i)
        {
            const double hz = f1 * std::pow(f2 / f1, (double) i / (double) (points - 1));
            result.frequencies[(size_t) i] = hz;

            for (int n = 1; n <= settings.orders; ++n)
            {
                const double at = hz * n;
                double level = CircuitComponents::Finite::quietNaN;

                if (at <= f2)
                {
                    const auto value = readAt(spectra[(size_t) n - 1], at, sampleRate);
                    if (! CircuitComponents::Finite::isNaN(value.real()))
                        level = 20.0 * std::log10(std::max(std::abs(value), 1.0e-12));
                }

                result.levelDb[(size_t) n - 1][(size_t) i] = level;
            }

            const auto linear = readAt(spectra.front(), hz, sampleRate);
            result.phaseDegrees[(size_t) i] = CircuitComponents::Finite::isNaN(linear.real())
                                                  ? CircuitComponents::Finite::quietNaN
                                                  : std::arg(linear) * 180.0 / pi;
        }

        // Unwrapped, so it runs on through 180 instead of jumping to the other end, then moved
        // by whole turns to sit about zero: a phase near the edge of any fixed range jumped
        // from one end of it to the other.
        {
            auto& phase = result.phaseDegrees;
            double turn = 0.0, previous = CircuitComponents::Finite::quietNaN;

            for (auto& degrees : phase)
            {
                if (! CircuitComponents::Finite::isFinite(degrees))
                    continue;

                if (CircuitComponents::Finite::isFinite(previous))
                {
                    const double raw = degrees + turn;
                    if (raw - previous > 180.0)
                        turn -= 360.0;
                    else if (raw - previous < -180.0)
                        turn += 360.0;
                }

                degrees += turn;
                previous = degrees;
            }

            // The middle of where it runs, brought within half a turn of zero.
            std::vector<double> finite;
            for (const auto degrees : phase)
                if (CircuitComponents::Finite::isFinite(degrees))
                    finite.push_back(degrees);

            if (! finite.empty())
            {
                std::nth_element(finite.begin(), finite.begin() + (long) finite.size() / 2, finite.end());
                const double shift = -360.0 * std::round(finite[finite.size() / 2] / 360.0);

                for (auto& degrees : phase)
                    if (CircuitComponents::Finite::isFinite(degrees))
                        degrees += shift;
            }
        }

        if (progress != nullptr)
            progress->store(1.0f);

        return result;
    }
} // namespace Bench
