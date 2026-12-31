#pragma once

#include <CelineUI/Lean/LookAndFeel.h>

/**
    Céline's look for everything JUCE draws for it: LEAN's (CelineUI/Lean/LookAndFeel.h),
    plus the few custom JUCE widget styles specific to Céline: pill switches (`pillSwitchProperty`),
    primary accent buttons (`primaryButtonProperty`), and inspector ComboBoxes
    (`inspectorFieldProperty`).

    The kit reaches this class by name for the windows it opens (Windows.h includes this
    header), so it includes LEAN's own headers rather than the plugin's Lean.h, which would
    include Windows.h back.
*/

/** Marks an inspector field or dropdown; dropdown text is left-aligned. */
inline constexpr const char* inspectorFieldProperty = "celineInspectorField";

/** Marks the window's one main action (Rebuild / Render): filled in the accent by its owner,
    its word set in bold. */
inline constexpr const char* primaryButtonProperty = "celinePrimaryButton";

class PluginLookAndFeel : public Celine::Lean::LeanLookAndFeel
{
public:
    PluginLookAndFeel();
    ~PluginLookAndFeel() override;

    /** Shared LEAN pill switch renderer used by both 2-position toggles (`pillSwitchProperty`)
        and 3-position `LeverSwitch` controls. Pure pill + detent dots + sliding thumb, no text. */
    static void drawPillSwitch(juce::Graphics&, juce::Rectangle<float> track,
                               int positions, int activeStop, int offPosition,
                               int hoveredStop, bool enabled);

    /** A switch (`pillSwitchProperty`) is drawn with the shared LEAN pill switch; when
        labelled, its name sits on the left and the pill on the right. */
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&,
                          bool shouldDrawButtonAsHighlighted,
                          bool shouldDrawButtonAsDown) override;

    /** The main action's word in bold; every other button's is LEAN's. */
    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;

    /** A dropdown's choice at the size of the value fields beside it (CHANNELS sits under
        OUTPUT's field), not LEAN's larger one for a box on its own. */
    juce::Font getComboBoxFont(juce::ComboBox&) override;

    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginLookAndFeel)
};
