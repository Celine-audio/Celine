#include "PluginLookAndFeel.h"

#include <CelineUI/Lean/Controls.h>
#include <CelineUI/Lean/Style.h>
#include <CelineUI/EmbeddedAssets.h>
#include <CelineUI/Theme.h>

using namespace Celine;

PluginLookAndFeel::PluginLookAndFeel()
{
    applyPalette();
}

PluginLookAndFeel::~PluginLookAndFeel() = default;

void PluginLookAndFeel::applyPalette()
{
    Celine::Lean::LeanLookAndFeel::applyPalette();

    // Re-read from the binary each time: tinting modifies the drawable.
    knob = Assets::drawable("knob.svg");

    if (knob != nullptr)
        Assets::tint(*knob, Theme::phDim());
}

void PluginLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                         float sliderPosProportional, float rotaryStartAngle,
                                         float rotaryEndAngle, juce::Slider& slider)
{
    if (knob == nullptr)
    {
        Celine::Lean::LeanLookAndFeel::drawRotarySlider(g, x, y, width, height, sliderPosProportional,
                                                        rotaryStartAngle, rotaryEndAngle, slider);
        return;
    }

    const auto area = juce::Rectangle<int>(x, y, width, height).toFloat();
    const auto side = juce::jmin(area.getWidth(), area.getHeight());
    const auto face = area.withSizeKeepingCentre(side, side);

    const auto angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);

    juce::Graphics::ScopedSaveState state(g);

    // The pointer is drawn pointing up, so turning the cap shows the value.
    g.addTransform(juce::AffineTransform::rotation(angle, face.getCentreX(), face.getCentreY()));
    knob->drawWithin(g, face, juce::RectanglePlacement::centred, slider.isEnabled() ? 1.0f : 0.45f);
}

//==============================================================================
void PluginLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                                         float sliderPos, float minSliderPos, float maxSliderPos,
                                         juce::Slider::SliderStyle style, juce::Slider& slider)
{
    if (slider.getProperties().contains(faderProperty))
    {
        // Play's fader: a 4 px track, the accent at a little under half from the bottom up to
        // the thumb, and the thumb a pill in the accent.
        const auto bounds = juce::Rectangle<float>((float) x, (float) y, (float) width, (float) height);
        const bool hovered = slider.isEnabled() && slider.isMouseOverOrDragging();
        const float cx = bounds.getCentreX();
        const auto track = juce::Rectangle<float>(cx - 2.0f, bounds.getY(), 4.0f, bounds.getHeight());

        g.setColour(Theme::phControl());
        g.fillRect(track);

        g.setColour(Theme::accent().withAlpha(0.45f));
        g.fillRect(track.withTop(sliderPos));

        g.setColour(Theme::underPointer(Theme::accent(), hovered, slider.isMouseButtonDown()));
        g.fillRoundedRectangle(juce::Rectangle<float>(cx - 8.0f, sliderPos - 7.0f, 16.0f, 14.0f), 7.0f);
        juce::ignoreUnused(minSliderPos, maxSliderPos, style);
        return;
    }

    if (! slider.isBar())
    {
        Celine::Lean::LeanLookAndFeel::drawLinearSlider(g, x, y, width, height, sliderPos,
                                                        minSliderPos, maxSliderPos, style, slider);
        return;
    }

    // LEAN's ParameterBox: a field, filled from the left up to the value -- or from zero
    // where the range runs either side of it. Céline fills it in the accent, at a little
    // under half, where LEAN uses the value grey: the house purple marks what moves. The
    // value itself is the slider's text box, laid over the field by JUCE for a bar.
    const auto bounds = slider.getLocalBounds().toFloat();
    const bool hovered = slider.isEnabled() && slider.isMouseOverOrDragging();
    const bool dragging = slider.isMouseButtonDown();

    if (! slider.isEnabled())
        g.beginTransparencyLayer(0.45f);

    Lean::drawField(g, bounds, hovered, dragging);

    const auto range = slider.getRange();
    const auto proportion = [&slider](double v) { return (float) slider.valueToProportionOfLength(v); };
    const float origin = range.getStart() < 0.0 && range.getEnd() > 0.0 ? proportion(0.0) : 0.0f;
    const float value = proportion(slider.getValue());

    const auto inner = bounds.reduced(1.0f);
    const float x0 = inner.getX() + inner.getWidth() * juce::jmin(origin, value);
    const float x1 = inner.getX() + inner.getWidth() * juce::jmax(origin, value);

    g.setColour(Theme::underPointer(Theme::accent().withAlpha(0.45f), hovered, dragging));
    g.fillRect(juce::Rectangle<float>::leftTopRightBottom(x0, inner.getY(), x1, inner.getBottom()));

    if (! slider.isEnabled())
        g.endTransparencyLayer();
}

void PluginLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                                         bool shouldDrawButtonAsHighlighted,
                                         bool shouldDrawButtonAsDown)
{
    if (! button.getProperties().contains(pillSwitchProperty))
    {
        Celine::Lean::LeanLookAndFeel::drawToggleButton(g, button, shouldDrawButtonAsHighlighted,
                                                        shouldDrawButtonAsDown);
        return;
    }

    // LEAN's Toggle: a cell like the value fields beside it, ON or OFF in it, its rule and
    // its word lit in the accent while on. Labelled, the name sits left in the label grey
    // and the field takes the right-hand end.
    auto bounds = button.getLocalBounds().toFloat();
    const bool labelled = button.getButtonText().isNotEmpty();
    const bool on = button.getToggleState();
    const bool hovered = button.isEnabled() && shouldDrawButtonAsHighlighted;

    if (! button.isEnabled())
        g.beginTransparencyLayer(0.45f);

    auto field = bounds;

    if (labelled)
    {
        field = bounds.removeFromRight(juce::jmin(bounds.getWidth(), 44.0f));
        Lean::text(g, Lean::upper(button.getButtonText()), bounds.withTrimmedRight(8.0f),
                   Lean::medium(8.5f), Theme::phLabel());
    }

    Lean::drawField(g, field, hovered, on);
    Lean::text(g, on ? "ON" : "OFF", field, Lean::medium(9.0f), on ? Theme::accent() : Theme::phDim(),
               juce::Justification::centred);

    if (! button.isEnabled())
        g.endTransparencyLayer();
}

juce::Label* PluginLookAndFeel::createSliderTextBox(juce::Slider& slider)
{
    auto* label = Celine::Lean::LeanLookAndFeel::createSliderTextBox(slider);

    if (slider.getProperties().contains(panelReadoutProperty))
    {
        // Over the field, so nothing behind the words: the field and its fill show through.
        label->setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        label->setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
        // A knob's value is in the accent, under its white name; a field's is white.
        const bool isKnob = slider.isRotary();
        label->setColour(juce::Label::textColourId, isKnob ? Theme::accent() : Theme::phInk());
        label->setColour(juce::Label::textWhenEditingColourId, Theme::phInk());
        label->setColour(juce::Label::backgroundWhenEditingColourId, Theme::phWell());
        label->setColour(juce::Label::outlineWhenEditingColourId, Theme::accent());
        label->setColour(juce::CaretComponent::caretColourId, Theme::phInk());
        label->setColour(juce::TextEditor::highlightColourId, Theme::accent().withAlpha(0.35f));
        label->setColour(juce::TextEditor::highlightedTextColourId, Theme::phInk());
        label->setFont(Lean::mono(9.5f));
        label->setJustificationType(juce::Justification::centred);

        // Centred while editing too.
        label->onEditorShow = [label]
        {
            if (auto* editor = label->getCurrentTextEditor())
                editor->setJustification(juce::Justification::centred);
        };
    }

    return label;
}

juce::Font PluginLookAndFeel::getTextButtonFont(juce::TextButton& button, int buttonHeight)
{
    if (button.getProperties().contains(primaryButtonProperty))
        return Lean::spaced(Lean::bold(9.0f), 1.0f);

    return Celine::Lean::LeanLookAndFeel::getTextButtonFont(button, buttonHeight);
}

juce::Font PluginLookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    if (box.getProperties().contains(inspectorFieldProperty))
        return Celine::Lean::LeanLookAndFeel::getComboBoxFont(box);

    return Lean::medium(10.0f);
}

void PluginLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    if (! box.getProperties().contains(inspectorFieldProperty))
    {
        Celine::Lean::LeanLookAndFeel::positionComboBoxText(box, label);
        return;
    }

    // Left-aligned at the text fields' indent; the chevron keeps the right end.
    label.setBorderSize(juce::BorderSize<int>(0));
    label.setBounds(8, 0, juce::jmax(0, box.getWidth() - 8 - 24), box.getHeight());
    label.setFont(Lean::medium(9.5f));
    label.setJustificationType(juce::Justification::centredLeft);
}
