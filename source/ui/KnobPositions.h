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
