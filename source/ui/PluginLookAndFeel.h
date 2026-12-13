#pragma once

#include <CelineUI/Lean/LookAndFeel.h>

/**
    Céline's look for everything JUCE draws for it: LEAN's (CelineUI/Lean/LookAndFeel.h),
    plus the few things only Céline draws through JUCE's own widgets.

    INPUT and OUTPUT and the circuit's pots stay `juce::Slider`s, and the switches
    `juce::ToggleButton`s -- their parameter attachments, typed values and the dBu readouts
    are all JUCE's. INPUT and OUTPUT are drawn as LEAN draws a `ParameterBox`, a square field
    filled from the left to its value; the switches as a `Toggle`, a field whose rule lights
    when it is on. The circuit's pots stay knobs (`knob.svg`, turned by the value), which LEAN
    has none of: only their colours are LEAN's.

    The kit reaches this class by name for the windows it opens (Windows.h includes this
    header), so it includes LEAN's own headers rather than the plugin's Lean.h, which would
    include Windows.h back.
*/

/** Marks a Slider whose value is written in mono, centred, in the page's ink: over its
    field for INPUT and OUTPUT, under the knob for a pot. */
inline constexpr const char* panelReadoutProperty = "celinePanelReadout";

/** Marks an inspector field or dropdown; dropdown text is left-aligned. */
inline constexpr const char* inspectorFieldProperty = "celineInspectorField";

/** Marks the window's one main action (Rebuild): filled in the accent by its owner, its
    word set in bold. */
inline constexpr const char* primaryButtonProperty = "celinePrimaryButton";

/** Marks a vertical fader (Play's INPUT and OUTPUT): a thin track, filled in the accent
    from the bottom up to a pill-shaped thumb. */
inline constexpr const char* faderProperty = "celineFader";

class PluginLookAndFeel : public Celine::Lean::LeanLookAndFeel
{
public:
    PluginLookAndFeel();
    ~PluginLookAndFeel() override;

    /** LEAN's colours, then the knob artwork re-read and tinted in the value grey. */
    void applyPalette() override;

    /** A pot: the knob's cap, turned by the value. */
    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider&) override;

    /** A bar slider (`LinearBar`, `LinearBarVertical`) is a LEAN value field, filled to
        its value in the accent; any other is the house slider. */
    void drawLinearSlider(juce::Graphics&, int x, int y, int width, int height,
                          float sliderPos, float minSliderPos, float maxSliderPos,
                          juce::Slider::SliderStyle, juce::Slider&) override;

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

    juce::Label* createSliderTextBox(juce::Slider&) override;

    /** The main action's word in bold; every other button's is LEAN's. */
    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;

    /** A dropdown's choice at the size of the value fields beside it (CHANNELS sits under
        OUTPUT's field), not LEAN's larger one for a box on its own. */
    juce::Font getComboBoxFont(juce::ComboBox&) override;

    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;

private:
    /** The knob's cap. Re-read from the binary on every theme change, because tinting
        writes into the drawable. */
    std::unique_ptr<juce::Drawable> knob;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginLookAndFeel)
};
