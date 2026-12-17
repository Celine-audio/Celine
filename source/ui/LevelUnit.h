#pragma once

#include "../PluginProcessor.h"
#include "Lean.h"

#include <cmath>
#include <functional>

namespace Celine::LevelUnit
{
    /** What BENCH's levels read in, chosen from one dropdown for the whole bench: dBu, the
        studio's; dB of full scale, the plugin's own (0 dBFS is a full-scale sine, one volt
        peak in the circuit, -0.79 dBu); or that sine's peak in volts, what the circuit itself
        sees. Each names the same level at the circuit's input, which is always held in dBu.
        Kept on the processor (`benchLevelUnit`), in neither the state nor the document. */
    enum class Unit
    {
        dbu = 0,
        dbfs = 1,
        volts = 2
    };

    inline Unit fromStored (int stored) noexcept
    {
        return stored == 1 ? Unit::dbfs : stored == 2 ? Unit::volts : Unit::dbu;
    }

    /** A level in dBu as it reads in `unit`, and back. Volts are a sine's peak, so 0 dBFS
        is 1 V and -10 dBu about 0.346 V. */
    inline double shown (double dbu, Unit unit) noexcept
    {
        const double dbfs = dbu - PluginProcessor::fullScaleSineDbu();
        return unit == Unit::dbu ? dbu : unit == Unit::dbfs ? dbfs : std::pow (10.0, dbfs / 20.0);
    }

    inline double fromShown (double value, Unit unit) noexcept
    {
        if (unit == Unit::volts)
            return 20.0 * std::log10 (std::max (value, 1.0e-6)) + PluginProcessor::fullScaleSineDbu();

        return unit == Unit::dbu ? value : value + PluginProcessor::fullScaleSineDbu();
    }

    /** Written after a number, in the page's capitals. */
    inline juce::String suffix (Unit unit)
    {
        return unit == Unit::dbu ? "DBU" : unit == Unit::dbfs ? "DBFS" : "V";
    }

    /** Volts read to the millivolt; decibels to a tenth. */
    inline int decimals (Unit unit) noexcept { return unit == Unit::volts ? 3 : 1; }

    /** "-10.0 DBU", "-9.2 DBFS", "0.346 V". */
    inline juce::String format (double dbu, Unit unit)
    {
        return juce::String (shown (dbu, unit), decimals (unit)) + " " + suffix (unit);
    }

    /** The dropdown's own words for each. */
    inline juce::String name (Unit unit)
    {
        return unit == Unit::dbu ? "dBu" : unit == Unit::dbfs ? "dBFS" : "V peak";
    }

    /** What each means, for the dropdown's tooltip and the level boxes'. */
    inline juce::String meaning (Unit unit)
    {
        return unit == Unit::dbu    ? "in dBu, where 0 dBu is 0.775 V rms and a full-scale sine is -0.79 dBu"
             : unit == Unit::dbfs   ? "in dB of full scale, where 0 dBFS is a full-scale sine, 1 V peak"
                                    : "as a sine's peak in volts at the circuit's input, where 1 V is full scale";
    }

    /** The level box's range, the same span of level in every unit: -40 to +10 dBu, starting
        at -10 dBu. */
    inline void setRangeOf (Ui::NumberBox& box, Unit unit)
    {
        const auto at = [unit] (double dbu) { return static_cast<float> (shown (dbu, unit)); };
        box.setRange (at (-40.0), at (10.0), at (-10.0), decimals (unit), suffix (unit));
    }

    /** Opens the dropdown's menu under it, the current unit ticked. In the dropdown's look
        and feel: a menu has no parent to inherit one from, and without it a host shows JUCE's
        default menu. */
    inline void showMenu (juce::Component& target, Unit current, std::function<void (Unit)> chosen)
    {
        juce::PopupMenu menu;
        for (const auto unit : { Unit::dbu, Unit::dbfs, Unit::volts })
            menu.addItem (name (unit), true, unit == current, [chosen, unit] { chosen (unit); });

        menu.setLookAndFeel (&target.getLookAndFeel());
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&target));
    }
} // namespace Celine::LevelUnit
