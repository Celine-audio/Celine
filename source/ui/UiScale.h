#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>

namespace Celine::UiScale
{
    /** User-selectable interface scale multipliers, from 50% to 200% in 25% steps. */
    inline constexpr std::array<float, 7> presets { 0.50f, 0.75f, 1.00f, 1.25f, 1.50f, 1.75f, 2.00f };

    inline constexpr float minScale = presets.front();
    inline constexpr float maxScale = presets.back();
    inline constexpr float defaultScale = 1.00f;

    /** Clamps an arbitrary scale factor to the supported range [minScale, maxScale]. */
    float clamp (float scale) noexcept;

    /** Formats a scale factor for menus, e.g. 1.25f -> "125%". */
    juce::String formatPercent (float scale);

    //==========================================================================
    /**
        The interface scale factor in force, persisted per machine.

        A ChangeBroadcaster, like Theme::Palette: every open editor in the process listens
        and resizes itself when the user picks a new scale.
    */
    class Settings : public juce::ChangeBroadcaster
    {
    public:
        Settings();
        ~Settings() override;

        float get() const noexcept { return scale; }

        /** Updates the scale factor, persists it to disk, and notifies listeners. Silent
            when the factor has not moved. */
        void set (float newScale);

        /** Restores 100% scale. */
        void reset();

        /** Picks up a scale saved by another plugin format or process. Called when an
            editor opens rather than polled on a timer. */
        void refreshFromDisk();

        /** Builds the 50%..200% submenu with a tick beside the active scale. */
        juce::PopupMenu createMenu() const;

        /** Adds a "Scale" submenu to `menu`. */
        void addToMenu (juce::PopupMenu& menu, const juce::String& title = "Scale") const;

        /** Where the scale preference is stored on disk. */
        static juce::File storedFile();

        /** Redirects `storedFile()` for unit tests so they never touch user preferences. */
        static void useFileForTesting (const juce::File&);

    private:
        void restore();
        void loadFrom (const juce::File&);
        void saveTo (const juce::File&) const;

        float scale = defaultScale;
        juce::Time lastSeenOnDisk;
    };

    /** Process-wide scale settings singleton. */
    Settings& settings();

    //==========================================================================
    /**
        The scaled inner container owned by the plugin editor.

        Keeping `AudioProcessorEditor` itself at identity transform avoids host and
        StandaloneFilterWindow resize-constraint feedback loops; the scale transform lives
        here instead, and all editor UI sits inside this component in logical coordinates.
    */
    class ScaledContent : public juce::Component
    {
    public:
        std::function<void (juce::Graphics&)> onPaint;
        std::function<void (juce::Graphics&)> onPaintOverChildren;
        std::function<void()> onResized;

        void paint (juce::Graphics& g) override
        {
            if (onPaint)
                onPaint (g);
        }

        void paintOverChildren (juce::Graphics& g) override
        {
            if (onPaintOverChildren)
                onPaintOverChildren (g);
        }

        void resized() override
        {
            if (onResized)
                onResized();
        }
    };

    /** Returns `editor`'s `ScaledContent` child if it has one, or `editor` itself. Useful
        for tests and helpers that inspect the editor's UI children. */
    inline juce::Component& contentOf (juce::Component& editor) noexcept
    {
        for (auto* child : editor.getChildren())
            if (auto* scaled = dynamic_cast<ScaledContent*> (child))
                return *scaled;

        return editor;
    }

    //==========================================================================
    /**
        Drives scaling and free resizing for a plugin editor whose UI lives inside a
        `ScaledContent` child.
    */
    class Host
    {
    public:
        struct Limits
        {
            int minWidth = 0;
            int minHeight = 0;
            int maxWidth = 4000;
            int maxHeight = 3000;
        };

        void setLimits (Limits newLimits) noexcept { limits = newLimits; }
        Limits getLimits() const noexcept { return limits; }

        void configure (juce::AudioProcessorEditor& editor,
                        juce::Component& root,
                        int initialLogicalWidth,
                        int initialLogicalHeight);

        void applyScale (juce::AudioProcessorEditor& editor, juce::Component& root);

        juce::Point<int> updateRootBounds (juce::AudioProcessorEditor& editor, juce::Component& root);

        juce::Point<int> getLogicalSize() const noexcept { return logicalSize; }
        bool isApplyingScale() const noexcept { return applyingScale; }

    private:
        void applyResizeLimits (juce::AudioProcessorEditor& editor, float scale) const;
        juce::Point<int> targetPhysicalSize (const juce::AudioProcessorEditor& editor,
                                             juce::Point<int> desiredLogical,
                                             float scale) const;

        Limits limits;
        juce::Point<int> logicalSize;
        bool applyingScale = false;
    };
} // namespace Celine::UiScale
