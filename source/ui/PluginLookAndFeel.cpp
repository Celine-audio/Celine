#include "PluginLookAndFeel.h"

#include <CelineUI/Lean/Controls.h>
#include <CelineUI/Lean/Style.h>
#include <CelineUI/Theme.h>

using namespace Celine;

PluginLookAndFeel::PluginLookAndFeel()
{
    applyPalette();
}

PluginLookAndFeel::~PluginLookAndFeel() = default;

void PluginLookAndFeel::drawPillSwitch(juce::Graphics& g, juce::Rectangle<float> track,
                                       int positions, int activeStop, int offPosition,
                                       int hoveredStop, bool enabled)
{
    if (positions < 2 || track.getWidth() <= 4.0f || track.getHeight() <= 4.0f)
        return;

    const auto snapped = track.toNearestInt().toFloat();
    const float h = snapped.getHeight();
    const bool lit = activeStop != offPosition;
    const bool hovered = enabled && hoveredStop >= 0;

    if (! enabled)
        g.beginTransparencyLayer(0.45f);

    // Track: crisp square LEAN well matching LeanFader and LeanLevelField.
    if (lit)
    {
        g.setColour(hovered ? Theme::accent().brighter(0.08f) : Theme::accent());
        g.fillRect(snapped);
        g.setColour(Theme::accent().brighter(0.14f));
        g.drawRect(snapped, 1.0f);
    }
    else
    {
        g.setColour(hovered ? Theme::phControl() : Theme::phWell());
        g.fillRect(snapped);
        g.setColour(hovered ? Theme::phDim() : Theme::phRule());
        g.drawRect(snapped, 1.0f);
    }

    const float inset = 3.0f;
    const float thumb = juce::jmax(6.0f, h - 2.0f * inset);
    const float travel = juce::jmax(0.0f, snapped.getWidth() - thumb - 2.0f * inset);
    const auto stopCenterX = [&](int k)
    {
        return std::round(snapped.getX() + inset + thumb * 0.5f
                          + travel * static_cast<float>(k) / static_cast<float>(positions - 1));
    };

    // Crisp square detent ticks at unoccupied stops (enlarge slightly on hover).
    for (int k = 0; k < positions; ++k)
    {
        if (k == activeStop)
            continue;

        const bool stopHovered = enabled && k == hoveredStop;
        const float tick = stopHovered ? 4.0f : 3.0f;
        const auto tickColour = lit
                                    ? juce::Colours::white.withAlpha(stopHovered ? 0.85f : 0.45f)
                                    : Theme::phDim().withAlpha(stopHovered ? 0.90f : 0.55f);
        g.setColour(tickColour);
        g.fillRect(juce::Rectangle<float>(tick, tick).withCentre({ stopCenterX(k), snapped.getCentreY() }));
    }

    // Crisp square machined sliding thumb at the active stop.
    const auto thumbRect = juce::Rectangle<float>(thumb, thumb)
                               .withCentre({ stopCenterX(activeStop), snapped.getCentreY() })
                               .toNearestInt()
                               .toFloat();
    if (lit)
    {
        g.setColour(juce::Colours::white);
        g.fillRect(thumbRect);
    }
    else
    {
        g.setColour(hovered ? Theme::phInk() : Theme::phDim().brighter(0.32f));
        g.fillRect(thumbRect);
    }

    if (! enabled)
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

    auto bounds = button.getLocalBounds().toFloat();
    const bool labelled = button.getButtonText().isNotEmpty();
    const bool on = button.getToggleState();
    const bool hovered = button.isEnabled() && (shouldDrawButtonAsHighlighted || shouldDrawButtonAsDown);

    constexpr float pillH = 20.0f;
    constexpr float pillW = 44.0f;

    juce::Rectangle<float> pillArea;
    if (labelled)
    {
        auto right = bounds.removeFromRight(juce::jmin(bounds.getWidth(), pillW));
        Lean::text(g, Lean::upper(button.getButtonText()), bounds.withTrimmedRight(8.0f),
                   Lean::medium(8.5f), Theme::phLabel());
        pillArea = right.withSizeKeepingCentre(juce::jmin(right.getWidth(), pillW),
                                               juce::jmin(right.getHeight(), pillH));
    }
    else
    {
        pillArea = bounds.withSizeKeepingCentre(juce::jmin(bounds.getWidth(), pillW),
                                                juce::jmin(bounds.getHeight(), pillH));
    }

    drawPillSwitch(g, pillArea, 2, on ? 1 : 0, 0, hovered ? (on ? 0 : 1) : -1, button.isEnabled());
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
