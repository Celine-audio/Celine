#include "ControlStrip.h"

#include "PluginLookAndFeel.h"
#include "Lean.h"
#include <CelineUI/Theme.h>

namespace Celine
{
    void HeadingLabel::paint(juce::Graphics& g)
    {
        // LEAN's sheet heading (Ui::Sheet::drawHeading), with Céline's accents: the words in
        // the page's ink rather than the label grey, over a rule in the accent rather than
        // the page's rule, so the band's captions carry the house purple.
        const auto area = getLocalBounds().toFloat();
        Ui::textOnCaps(g, getText(), area.withTrimmedBottom(1.0f), Ui::spaced(Ui::medium(8.0f), 1.2f), Theme::phInk(),
                       wordsJustification);

        g.setColour(Theme::accent().withAlpha(0.55f));
        g.fillRect(juce::Rectangle<float>(area.getX(), area.getBottom() - 1.0f, area.getWidth(), 1.0f));
    }

    void KnobCaption::paint(juce::Graphics& g)
    {
        // White small capitals, centred over the knob, no rule: the design's caption. A name
        // too long for the cell is cut, never squeezed.
        Ui::textOnCaps(g, getText(), getLocalBounds().toFloat(), Ui::spaced(Ui::medium(7.4f), 1.2f), Theme::phInk(),
                       juce::Justification::centred);
    }

    ControlStrip::ControlStrip(PluginProcessor& processor, Style s) : processorRef(processor), style(s)
    {
        // Horizontal scrolling only; never take keyboard focus from the sheet.
        viewport.setViewedComponent(&content, false);
        viewport.setScrollBarsShown(false, true);
        viewport.setWantsKeyboardFocus(false);
        addAndMakeVisible(viewport);
    }

    void ControlStrip::refresh()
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
            content.addAndMakeVisible(widget.label.get());

            if (control.kind == SchematicModel::LiveControl::Kind::Switch && control.positions == 3)
            {
                widget.lever = std::make_unique<LeverSwitch>();
                widget.lever->setTitle(control.name);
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
            else
            {
                widget.slider = std::make_unique<juce::Slider>();
                widget.slider->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);


                // The wheel scrolls the strip instead of turning knobs.
                widget.slider->setScrollWheelEnabled(false);

                content.addAndMakeVisible(widget.slider.get());

                widget.attachment =
                    std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
                        processorRef.apvts, parameterId, *widget.slider);

                // Position as a percentage; the % is optional when typing.
                showValueBelow(*widget.slider, formatPosition, [](const juce::String& text)
                               { return juce::jlimit(0.0, 1.0, text.getDoubleValue() / 100.0); });

                // Fires for drags and host automation alike, so the drawing follows both.
                widget.slider->onValueChange = [this, slider = widget.slider.get(),
                                                ids = widget.elementIds]
                {
                    if (onControlMoved)
                        onControlMoved(ids, static_cast<float>(slider->getValue()));
                };
            }

            widgets.push_back(std::move(widget));
        }

        for (int i = 0; i < count; ++i)
        {
            const bool samePart = i < static_cast<int>(previousIds.size())
                               && previousIds[static_cast<size_t>(i)]
                                      == widgets[static_cast<size_t>(i)].elementIds;

            if (! samePart || switchDisagrees(widgets[static_cast<size_t>(i)]))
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

    void ControlStrip::showValueBelow(juce::Slider& slider, std::function<juce::String(double)> format,
                                      std::function<double(const juce::String&)> parse)
    {
        // A bar (INPUT, OUTPUT): JUCE lays its text box over the whole of it, which is
        // LEAN's value field with its number in it. A knob (a pot): the value under the cap.
        slider.getProperties().set(panelReadoutProperty, true);
        slider.textFromValueFunction = std::move(format);
        slider.valueFromTextFunction = std::move(parse);

        slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, cellWidth,
                               slider.isBar() ? fieldHeight : valueHeight);
        slider.updateText();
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
        // The band's ground, square, as every LEAN panel is. The amp head's panel is its own.
        if (style == Style::band)
        {
            g.setColour(Theme::panel());
            g.fillRect(getLocalBounds());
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
        viewport.setBounds(getLocalBounds().reduced(m.padding));

        // Fixed-width cells, each a name over a knob and its value, or over a field, the
        // cell's width less the gap; the content shrinks by the scrollbar's height when it
        // scrolls.
        const int count = static_cast<int>(widgets.size());
        const int contentWidth = count * m.cell - m.gap;
        const bool scrolling = contentWidth > viewport.getWidth();

        content.setSize(juce::jmax(viewport.getWidth(), contentWidth),
                        scrolling ? viewport.getMaximumVisibleHeight() : viewport.getHeight());

        auto row = content.getLocalBounds();

        for (auto& widget : widgets)
        {
            auto cell = row.removeFromLeft(m.cell).withTrimmedRight(m.gap);

            // Every cell is a knob's height, so all the names share a line; a switch's field
            // sits level with the knob's cap.
            widget.label->setBounds(cell.removeFromTop(m.caption));
            cell.removeFromTop(m.captionGap);
            const auto area = cell.withHeight(juce::jmin(cell.getHeight(), m.knob + m.value));

            if (widget.slider != nullptr)
            {
                widget.slider->setTextBoxStyle(juce::Slider::TextBoxBelow, false, area.getWidth(), m.value);
                widget.slider->setBounds(area);
            }

            const auto field = area.withHeight(m.knob).withSizeKeepingCentre(area.getWidth(), fieldHeight);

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
        // The whole field.
        return getLocalBounds().toFloat();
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
        // LEAN's Segments: three square stops side by side, the one the lever is on in the
        // accent -- or, on the stop that connects nothing, in the field's grey with OFF in
        // it, since nothing is lit there.
        const auto track = trackBounds();

        if (! isEnabled())
            g.beginTransparencyLayer(0.45f);

        for (int k = 0; k < positions; ++k)
        {
            const auto stop = track.withWidth(track.getWidth() / (float) positions)
                                  .withX(track.getX() + track.getWidth() * (float) k / (float) positions)
                                  .reduced(0.5f, 0.0f);
            const bool on = k == position;
            const bool lit = on && position != offPosition;

            Ui::drawField(g, stop, false, false);

            if (lit)
            {
                g.setColour(Theme::accent());
                g.fillRect(stop);
            }

            // The throws lettered from the right, A first, as the drawings letter them; the
            // stop that connects nothing is not a throw.
            int throwsToTheRight = 0;
            for (int j = k + 1; j < positions; ++j)
                if (j != offPosition)
                    ++throwsToTheRight;

            const juce::String word = k == offPosition ? juce::String("OFF")
                                                       : juce::String::charToString((juce::juce_wchar) ('A' + throwsToTheRight));
            Ui::text(g, word, stop, on ? Ui::bold(9.0f) : Ui::medium(9.0f),
                     lit ? juce::Colours::white : on ? Theme::phInk() : Theme::phDim(),
                     juce::Justification::centred);
        }

        if (! isEnabled())
            g.endTransparencyLayer();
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
} // namespace Celine
