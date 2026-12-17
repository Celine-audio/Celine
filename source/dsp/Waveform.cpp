#include "Waveform.h"
#include "Bench.h"

#include <cmath>
#include <complex>

namespace Bench
{
    namespace
    {
        constexpr double pi = 3.14159265358979323846;

        /** In-place inverse FFT, scaled by 1/N, of a power-of-two length. */
        void inverseFft (std::vector<std::complex<double>>& data)
        {
            const size_t n = data.size();

            for (size_t i = 1, j = 0; i < n; ++i)
            {
                size_t bit = n >> 1;
                for (; (j & bit) != 0; bit >>= 1)
                    j ^= bit;
                j ^= bit;

                if (i < j)
                    std::swap (data[i], data[j]);
            }

            for (size_t length = 2; length <= n; length <<= 1)
            {
                const double angle = 2.0 * pi / static_cast<double> (length);
                const std::complex<double> step (std::cos (angle), std::sin (angle));

                for (size_t i = 0; i < n; i += length)
                {
                    std::complex<double> w (1.0, 0.0);

                    for (size_t k = 0; k < length / 2; ++k)
                    {
                        const auto u = data[i + k];
                        const auto v = data[i + k + length / 2] * w;
                        data[i + k] = u + v;
                        data[i + k + length / 2] = u - v;
                        w *= step;
                    }
                }
            }

            for (auto& x : data)
                x /= static_cast<double> (n);
        }

        /** The sine series' k-th coefficient of each shape, peak not yet one. */
        double coefficient (Shape shape, int k)
        {
            switch (shape)
            {
                case Shape::sine:     return k == 1 ? 1.0 : 0.0;
                case Shape::square:   return k % 2 == 1 ? 4.0 / (pi * k) : 0.0;
                case Shape::triangle: return k % 2 == 1 ? (((k - 1) / 2) % 2 == 0 ? 1.0 : -1.0) * 8.0 / (pi * pi * k * k) : 0.0;
                case Shape::saw:      return (k % 2 == 1 ? 1.0 : -1.0) * 2.0 / (pi * k);
            }

            return 0.0;
        }
    } // namespace

    std::vector<double> bandLimitedPeriod (Shape shape, int length, int harmonics)
    {
        // Built in the frequency domain: each harmonic a pair of bins, then one inverse
        // transform. A sine series sum(b_k sin k phi) puts -i N b_k / 2 at bin k.
        const auto n = static_cast<size_t> (juce::nextPowerOfTwo (juce::jmax (8, length)));
        harmonics = juce::jlimit (1, static_cast<int> (n / 2) - 1, harmonics);

        std::vector<std::complex<double>> spectrum (n);
        for (int k = 1; k <= harmonics; ++k)
        {
            const double b = coefficient (shape, k);
            spectrum[static_cast<size_t> (k)] = { 0.0, -static_cast<double> (n) * b / 2.0 };
            spectrum[n - static_cast<size_t> (k)] = { 0.0, static_cast<double> (n) * b / 2.0 };
        }

        inverseFft (spectrum);

        std::vector<double> period (n);
        double peak = 0.0;
        for (size_t i = 0; i < n; ++i)
        {
            period[i] = spectrum[i].real();
            peak = std::max (peak, std::abs (period[i]));
        }

        // Every shape at the same peak: switching shape keeps the swing.
        if (peak > 0.0)
            for (auto& x : period)
                x /= peak;

        return period;
    }

    WaveformResult playWaveform (const SchematicModel::Schematic& schematic, const std::vector<float>& positions,
                                 double sampleRate, const WaveformSettings& requested, std::function<bool()> shouldStop)
    {
        WaveformResult result;
        sampleRate = juce::jmax (1000.0, sampleRate);
        result.sampleRate = sampleRate;

        auto settings = requested;
        settings.hz = juce::jlimit (1.0, sampleRate * 0.45, settings.hz);
        settings.cycles = juce::jlimit (1, 20, settings.cycles);
        result.settings = settings;

        const auto stopped = [&shouldStop] { return shouldStop && shouldStop(); };

        auto built = SchematicModel::buildCircuits (schematic, sampleRate, 1);

        if (! built.isValid() || built.circuits.empty())
        {
            result.error = built.error.isNotEmpty() ? built.error : juce::String ("The sheet does not build.");
            return result;
        }

        auto& circuit = *built.circuits.front();

        for (size_t i = 0; i < built.controls.size() && i < positions.size(); ++i)
            built.controls[i].apply (circuit, positions[i]);

        // Settled at rest first, and the output's level there taken as its zero.
        const auto settle = static_cast<size_t> (0.25 * sampleRate);
        double rest = 0.0;
        for (size_t i = 0; i < settle; ++i)
        {
            if ((i & 4095) == 0 && stopped())
            {
                result = {};
                result.error = "Stopped.";
                return result;
            }

            const double y = static_cast<double> (circuit.process (0.0f));
            if (i + 256 >= settle)
                rest += y / 256.0;
        }

        // One period, every harmonic under 0.45 of the rate in it.
        constexpr int tableLength = 8192;
        const int harmonics = juce::jmax (1, static_cast<int> (std::floor (sampleRate * 0.45 / settings.hz)));
        const auto table = bandLimitedPeriod (settings.shape, tableLength, harmonics);
        const double amplitude = dbuToPeakVolts (settings.levelDbu);

        const auto valueAt = [&table] (double phase)
        {
            const double at = phase * static_cast<double> (table.size());
            const auto i = static_cast<size_t> (at) % table.size();
            const double frac = at - std::floor (at);
            return table[i] * (1.0 - frac) + table[(i + 1) % table.size()] * frac;
        };

        // Played long enough for the circuit to settle to it (at least half a second and twenty
        // cycles, capped at two seconds for very low frequencies), faded in so the start does
        // not kick it, then the cycles kept, starting where a cycle starts.
        const double period = sampleRate / settings.hz;
        const double maxWarmCycles = std::max (2.0, std::floor (2.0 * settings.hz));
        const double warmCycles = std::ceil (std::min (maxWarmCycles, std::max (0.5 * settings.hz, 20.0)));
        const auto start = static_cast<size_t> (std::llround (warmCycles * period));
        const auto length = static_cast<size_t> (std::llround (settings.cycles * period));
        const auto fade = static_cast<size_t> (0.02 * sampleRate);

        result.input.resize (length);
        result.output.resize (length);

        const int heldBefore = circuit.getNonConvergenceCount();

        for (size_t i = 0; i < start + length; ++i)
        {
            if ((i & 4095) == 0 && stopped())
            {
                result = {};
                result.error = "Stopped.";
                return result;
            }

            const double phase = std::fmod (static_cast<double> (i) / period, 1.0);
            double x = amplitude * valueAt (phase);

            if (i < fade)
                x *= 0.5 - 0.5 * std::cos (pi * static_cast<double> (i) / static_cast<double> (fade));

            const double y = static_cast<double> (circuit.process (static_cast<float> (x)));

            if (i >= start)
            {
                result.input[i - start] = x;
                result.output[i - start] = y - rest;
            }
        }

        result.heldSamples = circuit.getNonConvergenceCount() - heldBefore;
        return result;
    }
} // namespace Bench
