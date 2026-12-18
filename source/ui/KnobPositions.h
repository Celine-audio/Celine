#pragma once

#include "../PluginProcessor.h"

#include <vector>

namespace Celine::KnobPositions
{
    /** The sheet's knobs where the strip has them now, in strip order: what a BENCH
        measurement builds the sheet with. */
    inline std::vector<float> read (const PluginProcessor& processor)
    {
        std::vector<float> positions;
        const auto count = processor.getLiveControlCount();
        positions.reserve (count);

        for (size_t i = 0; i < count; ++i)
            if (auto* value = processor.apvts.getRawParameterValue (PluginProcessor::getControlParameterId (static_cast<int> (i))))
                positions.push_back (value->load());

        return positions;
    }

    /** Writes where the strip's knobs are onto the parts they work in `copy`, a copy of the
        drawing as last built (`PluginProcessor::copyBuiltSchematic`), and returns those
        positions in strip order (for movedFrom). A build of the copy then starts each control
        where its part's knob is (`Bench::setControls`), by part rather than by slot, so a knob
        never lands on another part's control. A part on no knob (past the pool) keeps the
        position it was built at, which is the one heard. */
    inline std::vector<float> stampInto (const PluginProcessor& processor, SchematicModel::Schematic& copy)
    {
        auto positions = read (processor);
        const auto controls = processor.getLiveControls();

        for (size_t i = 0; i < controls.size() && i < positions.size(); ++i)
            for (const auto id : controls[i].elementIds)
                if (auto* part = copy.findElement (id))
                    part->setControlPosition (positions[i]);

        return positions;
    }

    /** Whether any knob has moved from `before`, or the sheet has more or fewer of them.
        Live mode asks it fifteen times a second, so it copies nothing. Message thread. */
    inline bool movedFrom (const PluginProcessor& processor, const std::vector<float>& before)
    {
        const auto count = processor.getLiveControlCount();
        size_t seen = 0;

        for (size_t i = 0; i < count; ++i)
        {
            if (auto* value = processor.apvts.getRawParameterValue (PluginProcessor::getControlParameterId (static_cast<int> (i))))
            {
                if (seen >= before.size() || ! juce::exactlyEqual (value->load(), before[seen]))
                    return true;

                ++seen;
            }
        }

        return seen != before.size();
    }
} // namespace Celine::KnobPositions
