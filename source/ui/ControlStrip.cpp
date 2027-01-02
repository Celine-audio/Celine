#include "ControlStrip.h"

#include "PluginLookAndFeel.h"
#include "Lean.h"
#include <CelineUI/Theme.h>

namespace Celine
{
    namespace
    {
        /** Draws an uppercase control caption that gracefully steps down in size and tracking
            for long circuit labels, and cleanly ellipsises instead of slicing glyphs mid-letter. */
        void drawFittedCaption(juce::Graphics& g, const juce::String& rawText, juce::Rectangle<float> area,
                               float baseSize, float baseTracking, juce::Colour colour,
                               juce::Justification justification)
        {
            const auto text = rawText.toUpperCase();
            auto font = Ui::spaced(Ui::medium(baseSize), baseTracking);

            if (juce::GlyphArrangement::getStringWidth(font, text) > area.getWidth())
                font = Ui::spaced(Ui::medium(baseSize - 0.7f), baseTracking * 0.45f);

            if (juce::GlyphArrangement::getStringWidth(font, text) > area.getWidth())
                font = Ui::spaced(Ui::medium(baseSize - 1.2f), 0.15f);

            g.setColour(colour);
            g.setFont(font);
            g.drawText(text, area.toNearestInt(), justification, true);
        }
    }

    void HeadingLabel::paint(juce::Graphics& g)
    {
        // Exact LEAN sheet heading: spaced small capitals in the label grey over a 1px hairline rule.
        const auto area = getLocalBounds().toFloat();
        drawFittedCaption(g, getText(), area.withTrimmedBottom(3.0f), 7.8f, 1.1f, Theme::phLabel(),
                          wordsJustification);

        g.setColour(Theme::phRule());
        g.fillRect(juce::Rectangle<float>(area.getX(), area.getBottom() - 1.0f, area.getWidth(), 1.0f));
    }

    void KnobCaption::paint(juce::Graphics& g)
    {
        // Small capitals in label grey, centred over the knob, matching LEAN's control labels.
        drawFittedCaption(g, getText(), getLocalBounds().toFloat(), 7.4f, 1.0f, Theme::phLabel(),
                          juce::Justification::centred);
    }

    ControlStrip::ControlStrip(PluginProcessor& processor, Style s) : style(s), processorRef(processor)
    {
        // Horizontal scrolling only; never take keyboard focus from the sheet.
        viewport.setViewedComponent(&content, false);
        viewport.setScrollBarsShown(false, true);
        viewport.setScrollBarThickness(scrollBarThickness);
        viewport.setWantsKeyboardFocus(false);
        addAndMakeVisible(viewport);
    }

    void ControlStrip::refresh(bool forceAdoptFromSchematic)
    {
        // Which parts each slot worked before this refresh. A slot that keeps its part keeps
        // its position; one that changes hands takes its new part's position.
        std::vector<std::vector<int>> previousIds;
        previousIds.reserve(widgets.size());

        for (const auto& widget : widgets)
            previousIds.push_back(widget.elementIds);

        widgets.clear();

        const auto controls = processorRef.getLiveControls();
        const auto count = juce::jmin(static_cast<int>(controls.size()),
                                      PluginProcessor::maxLiveControls);

        for (int i = 0; i < count; ++i)
        {
            const auto& control = controls[static_cast<size_t>(i)];
            const auto parameterId = PluginProcessor::getControlParameterId(i);

            Widget widget;
            widget.parameter = processorRef.apvts.getParameter(parameterId);
            widget.elementIds = control.elementIds;

            // Captions are upper case: a name over the knob in the band, a heading over a
            // rule on the amp head.
            if (style == Style::band)
            {
                widget.label = std::make_unique<KnobCaption>(juce::String{}, control.name.toUpperCase());
            }
            else
            {
                auto heading = std::make_unique<HeadingLabel>(juce::String{}, control.name.toUpperCase());
                heading->wordsJustification = juce::Justification::centred;
                widget.label = std::move(heading);
            }
            widget.label->setTooltip(control.name);
            content.addAndMakeVisible(widget.label.get());

            if (control.kind == SchematicModel::LiveControl::Kind::Switch && control.positions == 3)
            {
                widget.lever = std::make_unique<LeverSwitch>();
                widget.lever->setTitle(control.name);
                widget.lever->setTooltip(control.name);
                widget.lever->setWantsKeyboardFocus(false);
                widget.lever->offPosition = control.offPosition;

                auto* parameter = widget.parameter;

                widget.lever->onChange = [this, parameter, ids = widget.elementIds](int stop)
                {
                    const float value = static_cast<float>(stop) / static_cast<float>(LeverSwitch::positions - 1);

                    if (parameter != nullptr)
                    {
                        parameter->beginChangeGesture();
                        parameter->setValueNotifyingHost(value);
                        parameter->endChangeGesture();
                    }

                    if (onControlMoved)
                        onControlMoved(ids, value);
                };

                content.addAndMakeVisible(widget.lever.get());
            }
            else if (control.kind == SchematicModel::LiveControl::Kind::Switch)
            {
                // Switches use a float parameter like the knobs; the widget drives it directly and
                // syncToggles() follows host changes.
                widget.toggle = std::make_unique<juce::ToggleButton>(juce::String{});

                // Accessible name; the caption above shows it visually.
                widget.toggle->setTitle(control.name);
                widget.toggle->setTooltip(control.name);
                widget.toggle->setWantsKeyboardFocus(false);
                widget.toggle->getProperties().set(pillSwitchProperty, true);

                auto* parameter = widget.parameter;
                auto* button = widget.toggle.get();

                widget.toggle->onClick = [this, parameter, button, ids = widget.elementIds]
                {
                    const float position = button->getToggleState() ? 1.0f : 0.0f;

                    if (parameter != nullptr)
                    {
                        parameter->beginChangeGesture();
                        parameter->setValueNotifyingHost(position);
                        parameter->endChangeGesture();
                    }

                    if (onControlMoved)
                        onControlMoved(ids, position);
                };

                content.addAndMakeVisible(widget.toggle.get());
            }
            else if (widget.parameter != nullptr)
            {
                widget.knob = std::make_unique<LeanKnob>(*widget.parameter);
                widget.knob->setTitle(control.name);
                widget.knob->setTooltip(control.name);
                widget.knob->setKnobDiameter(metrics().knob);
                widget.knob->setValueAreaHeight(metrics().value);
                widget.knob->setFormatAndParse(formatPosition, [](const juce::String& text)
                                               { return juce::jlimit(0.0, 1.0, text.getDoubleValue() / 100.0); });

                widget.knob->onValueChanged = [this, ids = widget.elementIds](float value)
                {
                    if (onControlMoved)
                        onControlMoved(ids, value);
                };

                content.addAndMakeVisible(widget.knob.get());
            }

            widgets.push_back(std::move(widget));
        }

        for (int i = 0; i < count; ++i)
        {
            const bool samePart = i < static_cast<int>(previousIds.size())
                               && previousIds[static_cast<size_t>(i)]
                                      == widgets[static_cast<size_t>(i)].elementIds;

            if (forceAdoptFromSchematic || ! samePart || switchDisagrees(widgets[static_cast<size_t>(i)]))
                pushPositionFor(controls[static_cast<size_t>(i)].primaryElementId());
        }

        // Show switch states now rather than on the next timer tick.
        syncToggles(false);

        resized();
        repaint();

        if (onContentChanged != nullptr)
            onContentChanged();
    }

    bool ControlStrip::switchDisagrees(const Widget& widget) const
    {
        // A slot that keeps its part keeps its parameter, which is what the strip and the
        // circuit read. The one edit that changes what that number means without moving
        // the lever is a new Action on an xPyT switch: the inspector keeps the part on the
        // same throw, but 0.5 is throw B of an ON-ON-ON and throw A of an ON-ON. So a
        // switch whose parameter no longer lands on the position its part is drawn at
        // takes the part's position, as a slot that changes hands does. Otherwise the two
        // agree -- every move writes the parameter's position back to the part -- and
        // nothing moves.
        if (widget.parameter == nullptr || widget.elementIds.empty())
            return false;

        const auto* part = processorRef.getSchematic().findElement(widget.elementIds.front());

        if (part == nullptr || part->type != SchematicModel::ElementType::Spdt)
            return false;

        return SchematicModel::Element::positionForValue(widget.parameter->getValue(), part->getSwitchPositions())
            != part->switchPosition;
    }

    void ControlStrip::pushPositionFor(int elementId)
    {
        for (const auto& widget : widgets)
        {
            if (widget.parameter == nullptr
                || std::find(widget.elementIds.begin(), widget.elementIds.end(), elementId)
                       == widget.elementIds.end())
                continue;

            if (const auto* element = processorRef.getSchematic().findElement(elementId))
            {
                const auto position = element->getControlPosition();

                if (! juce::approximatelyEqual(widget.parameter->getValue(), position))
                {
                    widget.parameter->beginChangeGesture();
                    widget.parameter->setValueNotifyingHost(position);
                    widget.parameter->endChangeGesture();
                }
            }

            return;
        }
    }

    void ControlStrip::syncToggles(bool notify)
    {
        for (auto& widget : widgets)
        {
            if (widget.lever != nullptr && widget.parameter != nullptr)
            {
                const int target = SchematicModel::LiveControl::Contact::positionFor(
                    widget.parameter->getValue(), LeverSwitch::positions);

                if (widget.lever->getPosition() != target)
                {
                    widget.lever->setPosition(target, juce::dontSendNotification);

                    if (notify && onControlMoved)
                        onControlMoved(widget.elementIds,
                                       static_cast<float>(target) / static_cast<float>(LeverSwitch::positions - 1));
                }

                continue;
            }

            if (widget.toggle == nullptr || widget.parameter == nullptr)
                continue;

            const bool on = SchematicModel::Element::positionForValue(widget.parameter->getValue(), 2) == 1;

            if (widget.toggle->getToggleState() != on)
            {
                widget.toggle->setToggleState(on, juce::dontSendNotification);

                if (notify && onControlMoved)
                    onControlMoved(widget.elementIds, on ? 1.0f : 0.0f);
            }
        }
    }

    juce::String ControlStrip::levelTooltip(bool isInput, bool inDbu)
    {
        if (isInput)
            return inDbu ? "Input level, in dBu at the circuit" : "Input level";
        return inDbu ? "Output level, in dBu at the circuit" : "Output level";
    }

    void ControlStrip::populateOversamplingBox(juce::ComboBox& box)
    {
        box.clear(juce::dontSendNotification);

        int id = 1;
        for (const int factor : PluginProcessor::oversamplingFactors)
            box.addItem(factor == 1 ? "Off" : juce::String(factor) + "x", id++);

        box.setWantsKeyboardFocus(false);
        box.setTooltip("Oversampling factor. Higher values reduce aliasing at the cost of more CPU");
    }

    int ControlStrip::oversamplingIdForFactor(int factor) noexcept
    {
        const auto& factors = PluginProcessor::oversamplingFactors;
        for (size_t i = 0; i < factors.size(); ++i)
            if (factors[i] == factor)
                return static_cast<int>(i) + 1;

        return 1;
    }

    int ControlStrip::oversamplingFactorForId(int itemId) noexcept
    {
        const auto& factors = PluginProcessor::oversamplingFactors;
        const int idx = itemId - 1;
        return juce::isPositiveAndBelow(idx, static_cast<int>(factors.size()))
                   ? factors[static_cast<size_t>(idx)]
                   : 1;
    }

    void ControlStrip::configureLevelReadout(LeanLevelField* field, bool isInput, bool inDbu)
    {
        if (field == nullptr)
            return;

        const auto number = [](const juce::String& text) { return text.getDoubleValue(); };

        if (inDbu)
        {
            if (isInput)
            {
                field->setFormatAndParse(
                    [](double gain) { return formatDbu(PluginProcessor::inputGainToDbu(gain)); },
                    [number](const juce::String& text) { return number(text) - PluginProcessor::fullScaleSineDbu(); });
            }
            else
            {
                field->setFormatAndParse(
                    [](double gain) { return formatDbu(PluginProcessor::outputGainToDbu(gain)); },
                    [number](const juce::String& text) { return PluginProcessor::fullScaleSineDbu() - number(text); });
            }
        }
        else
        {
            field->setFormatAndParse(formatDecibels, number);
        }

        field->setTooltip(levelTooltip(isInput, inDbu));
    }

    juce::String ControlStrip::formatPosition(double position)
    {
        return juce::String(juce::roundToInt(position * 100.0)) + "%";
    }

    juce::String ControlStrip::formatDecibels(double decibels)
    {
        // Round first, so nothing reads "-0.0".
        const auto tenths = juce::roundToInt(decibels * 10.0);
        return (tenths > 0 ? "+" : "") + juce::String(tenths / 10.0, 1) + " dB";
    }

    juce::String ControlStrip::formatDbu(double dbu)
    {
        // Round first, so nothing reads "-0.00".
        const auto hundredths = juce::roundToInt(dbu * 100.0);
        return (hundredths > 0 ? "+" : "") + juce::String(hundredths / 100.0, 2) + " dBu";
    }

    void ControlStrip::paint(juce::Graphics& g)
    {
        // The band's ground, framed with LEAN's 1px rule. The amp head's panel is its own.
        if (style == Style::band)
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour(Theme::panel());
            g.fillRect(b);
            g.setColour(Theme::phRule());
            g.drawRect(b, 1.0f);
        }
    }

    void ControlStrip::lookAndFeelChanged()
    {
        repaint();
    }

    juce::Rectangle<int> ControlStrip::layOutCell(juce::Rectangle<int> cell, juce::Label* label,
                                                  int controlHeight)
    {
        // From the top, so every caption's rule and every field in the band share a line.
        const int stack = labelHeight + labelGap + controlHeight;
        auto content = cell.withHeight(juce::jmin(cell.getHeight(), stack));

        if (label != nullptr)
            label->setBounds(content.removeFromTop(labelHeight));

        content.removeFromTop(labelGap);
        return content;
    }

    void ControlStrip::resized()
    {
        const auto& m = metrics();
        const int count = static_cast<int>(widgets.size());
        const int contentWidth = juce::jmax(0, count * m.cell - m.gap);
        const int innerWidth = juce::jmax(0, getWidth() - 2 * m.padding);
        const bool scrolling = contentWidth > innerWidth;

        // Keep the scrollbar cleanly underneath the controls instead of shrinking them.
        const int bottomPad = scrolling ? 2 : m.padding;
        viewport.setBounds(getLocalBounds().reduced(m.padding, 0)
                                           .withTrimmedTop(m.padding)
                                           .withTrimmedBottom(bottomPad));

        const int cellHeight = m.caption + m.captionGap + m.knob + m.value;
        content.setSize(juce::jmax(viewport.getWidth(), contentWidth), cellHeight);

        auto row = content.getLocalBounds();

        for (size_t index = 0; index < widgets.size(); ++index)
        {
            auto& widget = widgets[index];

            // The gap lies between cells. The row is one gap short of a whole number of them, so
            // the last cell has already lost its share: trimming it again left a lone knob half
            // a gap left of the middle of its box.
            auto cell = row.removeFromLeft(m.cell);

            if (index + 1 < widgets.size())
                cell = cell.withTrimmedRight(m.gap);

            // Every cell shares the same caption baseline and fixed control height.
            widget.label->setBounds(cell.removeFromTop(m.caption));
            cell.removeFromTop(m.captionGap);
            const auto area = cell.withHeight(m.knob + m.value);

            if (widget.knob != nullptr)
            {
                widget.knob->setKnobDiameter(m.knob);
                widget.knob->setValueAreaHeight(m.value);
                widget.knob->setBounds(area);
            }

            // Vertically centre switches within the full control area below the caption.
            const auto field = area.withSizeKeepingCentre(area.getWidth(), fieldHeight);

            for (auto* control : { (juce::Component*) widget.toggle.get(),
                                   (juce::Component*) widget.lever.get() })
                if (control != nullptr)
                    control->setBounds(field);
        }
    }

    //==========================================================================
    void LeverSwitch::setPosition(int newPosition, juce::NotificationType notification)
    {
        newPosition = juce::jlimit(0, positions - 1, newPosition);

        if (newPosition == position)
            return;

        position = newPosition;
        repaint();

        if (notification != juce::dontSendNotification && onChange)
            onChange(position);
    }

    juce::Rectangle<float> LeverSwitch::trackBounds() const
    {
        // Same 20px pill height as the 2-way switch, one stop wider (62px).
        const auto bounds = getLocalBounds().toFloat();
        const float h = juce::jmin(bounds.getHeight(), 20.0f);
        return bounds.withSizeKeepingCentre(juce::jmin(bounds.getWidth(), 62.0f), h);
    }

    int LeverSwitch::stopAt(float x) const
    {
        const auto track = trackBounds();
        const float third = track.getWidth() / static_cast<float>(positions);
        if (third <= 0.0f)
            return position;

        return juce::jlimit(0, positions - 1, static_cast<int>((x - track.getX()) / third));
    }

    void LeverSwitch::paint(juce::Graphics& g)
    {
        PluginLookAndFeel::drawPillSwitch(g, trackBounds(), positions, position, offPosition, hoveredStop, isEnabled());
    }

    void LeverSwitch::mouseDown(const juce::MouseEvent& event)
    {
        if (! isEnabled())
            return;

        setPosition(stopAt(event.position.x), juce::sendNotificationSync);
    }

    void LeverSwitch::mouseDrag(const juce::MouseEvent& event)
    {
        if (! isEnabled())
            return;

        setPosition(stopAt(event.position.x), juce::sendNotificationSync);
    }

    void LeverSwitch::mouseMove(const juce::MouseEvent& event)
    {
        const int next = isEnabled() && trackBounds().expanded(4.0f).contains(event.position)
                             ? stopAt(event.position.x)
                             : -1;
        if (next != hoveredStop)
        {
            hoveredStop = next;
            repaint();
        }
    }

    void LeverSwitch::mouseExit(const juce::MouseEvent&)
    {
        if (hoveredStop != -1)
        {
            hoveredStop = -1;
            repaint();
        }
    }

    void LeverSwitch::mouseDoubleClick(const juce::MouseEvent&)
    {
        if (! isEnabled())
            return;

        setPosition(offPosition >= 0 ? offPosition : 1, juce::sendNotificationSync);
    }
} // namespace Celine
