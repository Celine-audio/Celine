#pragma once

#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

namespace Bench::Detail
{
    using Complex = std::complex<double>;

    inline constexpr double pi = std::numbers::pi_v<double>;

    /** In-place radix-2 Cooley-Tukey FFT in double precision (`data.size()` must be a power of 2). */
    inline void fft (std::vector<Complex>& data, bool inverse)
    {
        const size_t n = data.size();
        if (n < 2)
            return;

        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1)
                j ^= bit;
            j ^= bit;

            if (i < j)
                std::swap (data[i], data[j]);
        }

        const double sign = inverse ? 2.0 : -2.0;

        for (size_t length = 2; length <= n; length <<= 1)
        {
            const double angle = sign * pi / static_cast<double> (length);
            const Complex step (std::cos (angle), std::sin (angle));

            for (size_t i = 0; i < n; i += length)
            {
                Complex w (1.0, 0.0);

                for (size_t j = 0; j < length / 2; ++j)
                {
                    const auto u = data[i + j];
                    const auto v = data[i + j + length / 2] * w;
                    data[i + j] = u + v;
                    data[i + j + length / 2] = u - v;
                    w *= step;
                }
            }
        }

        if (inverse)
            for (auto& x : data)
                x /= static_cast<double> (n);
    }
} // namespace Bench::Detail
