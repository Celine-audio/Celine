#pragma once

#include "Lean.h"
#include <CelineUI/Theme.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>
#include <memory>

namespace Celine
{
    //==========================================================================
    /** A LEAN parameter field matching PHONICS, AURA 2 and GALLERY 2 (`Lean::ParameterBox`),
        extended with custom display/parse callbacks so INPUT and OUTPUT can switch between
        dB gain and dBu calibration seamlessly.

        Interaction:
          - Vertical drag (160 px full range); Shift = 1/10th fine step
          - Double-click or Alt-click = reset to default
          - Right-click = inline manual text entry (Return commits, Escape or click-away cancels) */
    class LeanLevelField : public juce::Component,
                           public juce::SettableTooltipClient
    {
    public:
        explicit LeanLevelField (juce::RangedAudioParameter& param);
        ~LeanLevelField() override;

        void setFormatAndParse (std::function<juce::String (double)> formatFn,
                                std::function<double (const juce::String&)> parseFn);

        juce::String formatDisplay (double value) const;
        double parseDisplay (const juce::String& text) const;

        void setDimmed (bool shouldBeDimmed);
        void beginTyping();
        bool isTyping() const noexcept { return typing != nullptr; }

        double getValue() const noexcept { return static_cast<double> (shown); }

        std::function<void (double)> onValueChanged;

        void paint (juce::Graphics&) override;
        void resized() override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;
        void mouseDoubleClick (const juce::MouseEvent&) override;
        void visibilityChanged() override;
        void enablementChanged() override;

    private:
        void endDrag();
        void endTyping (bool commit);
        juce::String shownText() const;

        juce::RangedAudioParameter& parameter;
        std::unique_ptr<juce::ParameterAttachment> attachment;
        std::function<juce::String (double)> formatValue;
        std::function<double (const juce::String&)> parseValue;

        std::unique_ptr<juce::TextEditor> typing;
        std::unique_ptr<Lean::ClickAway> clickAway;

        float shown = 0.0f;
        float exact = 0.0f;
        float lastY = 0.0f;
        bool dragging = false;
        bool dimmed = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LeanLevelField)
    };

    //==========================================================================
    /** A LEAN rotary pot for a circuit's live potentiometer controls, matching the exact
        interaction contract of every other LEAN control:
          - Vertical drag (160 px full range); Shift = 1/10th fine step
          - Double-click or Alt-click = reset to default (50%)
          - Right-click = inline manual entry over the mono readout (0 to 100) */
    class LeanKnob : public juce::Component,
                     public juce::SettableTooltipClient
    {
    public:
        explicit LeanKnob (juce::RangedAudioParameter& param);
        ~LeanKnob() override;

        void setKnobDiameter (int diameter) noexcept { knobDiameter = diameter; repaint(); }
        void setValueAreaHeight (int height) noexcept { valueHeight = height; resized(); }

        void setFormatAndParse (std::function<juce::String (double)> formatFn,
                                std::function<double (const juce::String&)> parseFn);

        juce::String formatDisplay (double value) const;
        double parseDisplay (const juce::String& text) const;

        float getValue() const noexcept { return shown; }
        void beginTyping();

        std::function<void (float)> onValueChanged;

        void paint (juce::Graphics&) override;
        void resized() override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;
        void mouseDoubleClick (const juce::MouseEvent&) override;
        void visibilityChanged() override;
        void enablementChanged() override;
        void lookAndFeelChanged() override;

    private:
        void reloadArtwork();
        juce::Rectangle<float> dialBounds() const noexcept;
        juce::Rectangle<int> readoutBounds() const noexcept;
        void endDrag();
        void endTyping (bool commit);
        juce::String shownText() const;

        juce::RangedAudioParameter& parameter;
        std::unique_ptr<juce::ParameterAttachment> attachment;
        std::function<juce::String (double)> formatValue;
        std::function<double (const juce::String&)> parseValue;

        std::unique_ptr<juce::TextEditor> typing;
        std::unique_ptr<Lean::ClickAway> clickAway;
        std::unique_ptr<juce::Drawable> knobIdle, knobActive;

        int knobDiameter = 40;
        int valueHeight = 18;
        float shown = 0.5f;
        float exact = 0.5f;
        float lastY = 0.0f;
        bool dragging = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LeanKnob)
    };

    //==========================================================================
    /** A crisp LEAN vertical fader (used on PlayPage for INPUT and OUTPUT):
        recessed square track, 0 dB center notch, rectangular machined cap, smooth vertical
        drag (relative, no jarring jumps), Shift fine mode, double-click / Alt-click reset,
        and right-click delegates to manual value entry. */
    class LeanFader : public juce::Component,
                      public juce::SettableTooltipClient
    {
    public:
        explicit LeanFader (juce::RangedAudioParameter& param);
        ~LeanFader() override;

        /** Called on right-click so the owner can open inline typing on the paired readout. */
        std::function<void()> onRequestTyping;

        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;
        void mouseDoubleClick (const juce::MouseEvent&) override;
        void visibilityChanged() override;
        void enablementChanged() override;

    private:
        void endDrag();
        juce::Rectangle<float> trackBounds() const noexcept;

        juce::RangedAudioParameter& parameter;
        std::unique_ptr<juce::ParameterAttachment> attachment;

        float shown = 0.0f;
        float exact = 0.5f;
        float lastY = 0.0f;
        bool dragging = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LeanFader)
    };
} // namespace Celine
