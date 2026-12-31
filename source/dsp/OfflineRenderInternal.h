#pragma once

#include <juce_core/juce_core.h>

/** Internal filename-sanitisation helpers shared between OfflineRenderNaming.cpp
    and OfflineRenderSpec.cpp. Not part of the public OfflineRender API. */
namespace OfflineRender::Detail
{
    inline constexpr int maxFileStemUtf8Bytes = 200;

    /** Truncates `stem` on whole UTF-8 code points so its encoded length never exceeds
        `maxBytes`, leaving room for dedup suffixes, extensions, and TemporaryFile names
        under the 255-byte filesystem component limit. */
    juce::String truncateStemToMaxBytes(const juce::String& stem, int maxBytes = maxFileStemUtf8Bytes);

    /** Sanitises one human-readable filename component (keeping spaces, hyphens, dots,
        plus signs, and parentheses; mapping ':' to '_' and stripping illegal path chars
        as well as leading/trailing dots). */
    juce::String sanitiseReadablePart(const juce::String& raw);

    /** Sanitises a compact underscore-separated filename stem. */
    juce::String sanitiseFileStem(const juce::String& raw, bool keepDots = false);
} // namespace OfflineRender::Detail
