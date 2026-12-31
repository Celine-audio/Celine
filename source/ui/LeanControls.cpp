#include "LeanControls.h"

#include <CelineEngine/Components/Finite.h>
#include <CelineUI/EmbeddedAssets.h>

#include <cmath>

namespace Celine
{
    namespace
    {
        constexpr float dragRangePx = 160.0f;
        constexpr float fineScale = 0.1f;
        constexpr float fieldTextInset = 5.0f;

        std::unique_ptr<juce::TextEditor> makeInlineEditor (const juce::String& title, const juce::String& initial)
        {
            auto editor = std::make_unique<juce::TextEditor> (title);
            editor->setFont (Ui::mono (9.5f));
            editor->setJustification (juce::Justification::centred);
            editor->setIndents (0, 0);
            editor->setBorder ({});
            editor->setColour (juce::TextEditor::backgroundColourId, Theme::phTile());
            editor->setColour (juce::TextEditor::textColourId, Theme::phInk());
            editor->setColour (juce::TextEditor::highlightColourId, Theme::accent().withAlpha (0.4f));
            editor->setColour (juce::TextEditor::highlightedTextColourId, Theme::phInk());
            editor->setColour (juce::TextEditor::outlineColourId, Theme::accent());
            editor->setColour (juce::TextEditor::focusedOutlineColourId, Theme::accent());
            editor->setColour (juce::CaretComponent::caretColourId, Theme::accent());
            editor->setText (initial, false);
            editor->selectAll();
            return editor;
        }

        void clearEditorCallbacks (juce::TextEditor& editor) noexcept
        {
            editor.onReturnKey = nullptr;
            editor.onEscapeKey = nullptr;
            editor.onFocusLost = nullptr;
        }

        /** Detaches an inline TextEditor immediately and defers its destruction to the next
            message loop turn so JUCE's onReturnKey/onFocusLost callback cannot access a freed
            editor on return. Returns the trimmed text that was in the editor. */
        juce::String dismissInlineEditor (juce::Component& parent,
                                          std::unique_ptr<juce::TextEditor>& typing,
                                          std::unique_ptr<Lean::ClickAway>& clickAway)
        {
            const auto text = typing->getText().trim();
            clickAway.reset();
            clearEditorCallbacks (*typing);
            typing->setVisible (false);
            parent.removeChildComponent (typing.get());
            auto doomed = std::shared_ptr<juce::TextEditor> (typing.release());
            juce::MessageManager::callAsync ([doomed] {});
            return text;
        }

        void commitParsedParameter (juce::RangedAudioParameter& parameter,
                                    juce::ParameterAttachment& attachment,
                                    double parsed)
        {
            if (! CircuitComponents::Finite::isFinite (parsed))
                return;

            const auto& range = parameter.getNormalisableRange();
            const float clamped = juce::jlimit (range.start, range.end, static_cast<float> (parsed));
            attachment.setValueAsCompleteGesture (clamped);
        }
    } // namespace

    //==========================================================================
    LeanLevelField::LeanLevelField (juce::RangedAudioParameter& p) : parameter (p)
    {
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        setTitle (p.getName (64));
        setWantsKeyboardFocus (false);
        setMouseClickGrabsKeyboardFocus (false);

        attachment = std::make_unique<juce::ParameterAttachment> (parameter, [this] (float value)
        {
            shown = value;

            if (! dragging)
                exact = parameter.convertTo0to1 (value);

            repaint();

            if (onValueChanged)
                onValueChanged (static_cast<double> (value));
        }, nullptr);

        attachment->sendInitialUpdate();
    }

    LeanLevelField::~LeanLevelField()
    {
        clickAway.reset();
        if (typing != nullptr)
        {
            clearEditorCallbacks (*typing);
            typing.reset();
        }
        endDrag();
    }

    void LeanLevelField::setFormatAndParse (std::function<juce::String (double)> formatFn,
                                            std::function<double (const juce::String&)> parseFn)
    {
        formatValue = std::move (formatFn);
        parseValue = std::move (parseFn);
        repaint();
    }

    void LeanLevelField::setDimmed (bool shouldBeDimmed)
    {
        if (dimmed != shouldBeDimmed)
        {
            dimmed = shouldBeDimmed;
            repaint();
        }
    }

    juce::String LeanLevelField::formatDisplay (double value) const
    {
        if (formatValue)
            return formatValue (value);

        return parameter.getText (parameter.convertTo0to1 (static_cast<float> (value)), 16);
    }

    double LeanLevelField::parseDisplay (const juce::String& text) const
    {
        return parseValue ? parseValue (text) : text.getDoubleValue();
    }

    juce::String LeanLevelField::shownText() const
    {
        return formatDisplay (static_cast<double> (shown)).toUpperCase();
    }

    void LeanLevelField::paint (juce::Graphics& g)
    {
        const auto bounds = getLocalBounds().toFloat();

        if (! isEnabled())
            g.beginTransparencyLayer (0.45f);

        const bool hovered = isEnabled() && isMouseOver (true);
        Ui::drawField (g, bounds, hovered, dragging, dimmed);

        const auto& range = parameter.getNormalisableRange();
        const float origin = range.start < 0.0f && range.end > 0.0f ? range.convertTo0to1 (0.0f) : 0.0f;
        const float value = parameter.convertTo0to1 (shown);

        const auto inner = bounds.reduced (1.0f);
        const float x0 = inner.getX() + inner.getWidth() * juce::jmin (origin, value);
        const float x1 = inner.getX() + inner.getWidth() * juce::jmax (origin, value);

        const auto fill = Theme::phFill();
        g.setColour (dimmed ? fill.withMultipliedAlpha (0.5f) : Theme::underPointer (fill, hovered, dragging));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x0, inner.getY(), x1, inner.getBottom()));

        if (typing == nullptr)
            Ui::text (g, shownText(), bounds.reduced (fieldTextInset, 0.0f), Ui::mono (9.5f),
                      dimmed ? Theme::phFaint() : Theme::phInk(), juce::Justification::centred);

        if (! isEnabled())
            g.endTransparencyLayer();
    }

    void LeanLevelField::resized()
    {
        if (typing != nullptr)
            typing->setBounds (getLocalBounds());
    }

    void LeanLevelField::mouseDown (const juce::MouseEvent& e)
    {
        if (! isEnabled())
            return;

        if (e.mods.isPopupMenu())
        {
            beginTyping();
            return;
        }

        if (e.mods.isAltDown())
        {
            attachment->setValueAsCompleteGesture (parameter.convertFrom0to1 (parameter.getDefaultValue()));
            return;
        }

        if (e.getNumberOfClicks() > 1)
            return;

        lastY = e.position.y;
        exact = parameter.getValue();
        dragging = true;
        attachment->beginGesture();
        repaint();
    }

    void LeanLevelField::mouseDrag (const juce::MouseEvent& e)
    {
        if (! dragging)
            return;

        const float fine = e.mods.isShiftDown() ? fineScale : 1.0f;
        exact = juce::jlimit (0.0f, 1.0f, exact + (lastY - e.position.y) / dragRangePx * fine);
        lastY = e.position.y;

        attachment->setValueAsPartOfGesture (parameter.convertFrom0to1 (exact));
    }

    void LeanLevelField::mouseUp (const juce::MouseEvent&)
    {
        endDrag();
    }

    void LeanLevelField::mouseExit (const juce::MouseEvent& e)
    {
        if (! e.mods.isAnyMouseButtonDown())
            endDrag();

        repaint();
    }

    void LeanLevelField::mouseDoubleClick (const juce::MouseEvent& e)
    {
        if (! e.mods.isPopupMenu() && isEnabled())
        {
            endDrag();
            attachment->setValueAsCompleteGesture (parameter.convertFrom0to1 (parameter.getDefaultValue()));
        }
    }

    void LeanLevelField::visibilityChanged()
    {
        if (! isVisible())
        {
            endDrag();
            endTyping (false);
        }
    }

    void LeanLevelField::enablementChanged()
    {
        if (! isEnabled())
        {
            endDrag();
            endTyping (false);
        }

        repaint();
    }

    void LeanLevelField::endDrag()
    {
        if (! dragging)
            return;

        dragging = false;
        attachment->endGesture();
        repaint();
    }

    void LeanLevelField::beginTyping()
    {
        if (typing != nullptr || ! isEnabled())
            return;

        endDrag();

        auto initial = shownText().upToFirstOccurrenceOf (" ", false, false);
        typing = makeInlineEditor (getTitle(), initial);

        typing->onReturnKey = [this] { endTyping (true); };
        typing->onEscapeKey = [this] { endTyping (false); };
        typing->onFocusLost = [this] { endTyping (true); };

        addAndMakeVisible (*typing);
        typing->setBounds (getLocalBounds());
        if (isShowing())
            typing->grabKeyboardFocus();

        clickAway = std::make_unique<Lean::ClickAway> (*this, [this] { endTyping (true); });
        repaint();
    }

    void LeanLevelField::endTyping (bool commit)
    {
        if (typing == nullptr)
            return;

        const auto text = dismissInlineEditor (*this, typing, clickAway);
        if (commit && text.isNotEmpty() && text.containsAnyOf ("0123456789"))
            commitParsedParameter (parameter, *attachment, parseValue ? parseValue (text) : text.getDoubleValue());

        repaint();
    }

    //==========================================================================
    LeanKnob::LeanKnob (juce::RangedAudioParameter& p) : parameter (p)
    {
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        setTitle (p.getName (64));
        setWantsKeyboardFocus (false);
        setMouseClickGrabsKeyboardFocus (false);

        attachment = std::make_unique<juce::ParameterAttachment> (parameter, [this] (float value)
        {
            shown = value;

            if (! dragging)
                exact = parameter.convertTo0to1 (value);

            repaint();

            if (onValueChanged)
                onValueChanged (value);
        }, nullptr);

        attachment->sendInitialUpdate();
        reloadArtwork();
    }

    LeanKnob::~LeanKnob()
    {
        clickAway.reset();
        if (typing != nullptr)
        {
            clearEditorCallbacks (*typing);
            typing.reset();
        }
        endDrag();
    }

    void LeanKnob::reloadArtwork()
    {
        knobIdle = Assets::drawable ("knob.svg");
        knobActive = Assets::drawable ("knob.svg");

        if (knobIdle != nullptr)
            Assets::tint (*knobIdle, Theme::phDim());

        if (knobActive != nullptr)
            Assets::tint (*knobActive, Theme::phInk());
    }

    void LeanKnob::lookAndFeelChanged()
    {
        reloadArtwork();
        repaint();
    }

    void LeanKnob::setFormatAndParse (std::function<juce::String (double)> formatFn,
                                      std::function<double (const juce::String&)> parseFn)
    {
        formatValue = std::move (formatFn);
        parseValue = std::move (parseFn);
        repaint();
    }

    juce::String LeanKnob::shownText() const
    {
        if (formatValue)
            return formatValue (static_cast<double> (shown)).toUpperCase();

        return juce::String (juce::roundToInt (shown * 100.0f)) + "%";
    }

    juce::Rectangle<float> LeanKnob::dialBounds() const noexcept
    {
        const auto area = getLocalBounds().withTrimmedBottom (valueHeight).toFloat();
        const float side = juce::jmin (static_cast<float> (knobDiameter),
                                       juce::jmin (area.getWidth(), area.getHeight()));
        return area.withSizeKeepingCentre (side, side);
    }

    juce::Rectangle<int> LeanKnob::readoutBounds() const noexcept
    {
        return getLocalBounds().removeFromBottom (valueHeight);
    }

    void LeanKnob::paint (juce::Graphics& g)
    {
        if (! isEnabled())
            g.beginTransparencyLayer (0.45f);

        const bool hovered = isEnabled() && isMouseOver (true);
        const auto dial = dialBounds();
        const float norm = parameter.convertTo0to1 (shown);

        constexpr float startAngle = juce::MathConstants<float>::pi * 1.25f;
        constexpr float endAngle = juce::MathConstants<float>::pi * 2.75f;
        const float angle = startAngle + norm * (endAngle - startAngle);

        // Signature Céline rotary cap (knob.svg), rotated by the parameter angle.
        auto* art = (dragging || hovered) && knobActive != nullptr ? knobActive.get() : knobIdle.get();

        if (art != nullptr)
        {
            juce::Graphics::ScopedSaveState state (g);
            g.addTransform (juce::AffineTransform::rotation (angle, dial.getCentreX(), dial.getCentreY()));
            art->drawWithin (g, dial, juce::RectanglePlacement::centred, 1.0f);
        }
        else
        {
            const auto cx = dial.getCentreX();
            const auto cy = dial.getCentreY();
            const float r = dial.getWidth() * 0.5f;
            g.setColour (Theme::phControl());
            g.fillEllipse (dial);
            g.setColour (dragging ? Theme::accent() : Theme::phRule());
            g.drawEllipse (dial, 1.0f);
            g.setColour (Theme::phInk());
            g.drawLine (cx, cy, cx + std::sin (angle) * r * 0.8f, cy - std::cos (angle) * r * 0.8f, 2.0f);
        }

        // Mono value readout below the signature cap.
        if (typing == nullptr)
        {
            const auto textCol = dragging ? Theme::accent() : (hovered ? Theme::phInk() : Theme::accent().withAlpha (0.9f));
            Ui::text (g, shownText(), readoutBounds().toFloat(), Ui::mono (8.8f), textCol,
                      juce::Justification::centred);
        }

        if (! isEnabled())
            g.endTransparencyLayer();
    }

    void LeanKnob::resized()
    {
        if (typing != nullptr)
            typing->setBounds (readoutBounds().expanded (2, 2));
    }

    void LeanKnob::mouseDown (const juce::MouseEvent& e)
    {
        if (! isEnabled())
            return;

        if (e.mods.isPopupMenu())
        {
            beginTyping();
            return;
        }

        if (e.mods.isAltDown())
        {
            attachment->setValueAsCompleteGesture (parameter.convertFrom0to1 (parameter.getDefaultValue()));
            return;
        }

        if (e.getNumberOfClicks() > 1)
            return;

        lastY = e.position.y;
        exact = parameter.getValue();
        dragging = true;
        attachment->beginGesture();
        repaint();
    }

    void LeanKnob::mouseDrag (const juce::MouseEvent& e)
    {
        if (! dragging)
            return;

        const float fine = e.mods.isShiftDown() ? fineScale : 1.0f;
        exact = juce::jlimit (0.0f, 1.0f, exact + (lastY - e.position.y) / dragRangePx * fine);
        lastY = e.position.y;

        attachment->setValueAsPartOfGesture (parameter.convertFrom0to1 (exact));
    }

    void LeanKnob::mouseUp (const juce::MouseEvent&)
    {
        endDrag();
    }

    void LeanKnob::mouseExit (const juce::MouseEvent& e)
    {
        if (! e.mods.isAnyMouseButtonDown())
            endDrag();

        repaint();
    }

    void LeanKnob::mouseDoubleClick (const juce::MouseEvent& e)
    {
        if (! e.mods.isPopupMenu() && isEnabled())
        {
            endDrag();
            attachment->setValueAsCompleteGesture (parameter.convertFrom0to1 (parameter.getDefaultValue()));
        }
    }

    void LeanKnob::visibilityChanged()
    {
        if (! isVisible())
        {
            endDrag();
            endTyping (false);
        }
    }

    void LeanKnob::enablementChanged()
    {
        if (! isEnabled())
        {
            endDrag();
            endTyping (false);
        }

        repaint();
    }

    void LeanKnob::endDrag()
    {
        if (! dragging)
            return;

        dragging = false;
        attachment->endGesture();
        repaint();
    }

    void LeanKnob::beginTyping()
    {
        if (typing != nullptr || ! isEnabled())
            return;

        endDrag();

        auto initial = shownText().trimCharactersAtEnd ("% ");
        typing = makeInlineEditor (getTitle(), initial);

        typing->onReturnKey = [this] { endTyping (true); };
        typing->onEscapeKey = [this] { endTyping (false); };
        typing->onFocusLost = [this] { endTyping (true); };

        addAndMakeVisible (*typing);
        typing->setBounds (readoutBounds().expanded (2, 2));
        if (isShowing())
            typing->grabKeyboardFocus();

        clickAway = std::make_unique<Lean::ClickAway> (*this, [this] { endTyping (true); });
        repaint();
    }

    void LeanKnob::endTyping (bool commit)
    {
        if (typing == nullptr)
            return;

        const auto text = dismissInlineEditor (*this, typing, clickAway);
        if (commit && text.isNotEmpty() && text.containsAnyOf ("0123456789"))
            commitParsedParameter (parameter, *attachment, parseValue ? parseValue (text) : (text.getDoubleValue() / 100.0));

        repaint();
    }

    //==========================================================================
    LeanFader::LeanFader (juce::RangedAudioParameter& p) : parameter (p)
    {
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        setTitle (p.getName (64));
        setWantsKeyboardFocus (false);
        setMouseClickGrabsKeyboardFocus (false);

        attachment = std::make_unique<juce::ParameterAttachment> (parameter, [this] (float value)
        {
            shown = value;

            if (! dragging)
                exact = parameter.convertTo0to1 (value);

            repaint();
        }, nullptr);

        attachment->sendInitialUpdate();
    }

    LeanFader::~LeanFader()
    {
        endDrag();
    }

    juce::Rectangle<float> LeanFader::trackBounds() const noexcept
    {
        constexpr float capHalfH = 7.0f;
        const auto b = getLocalBounds().toFloat().reduced (0.0f, capHalfH + 2.0f);
        return juce::Rectangle<float> (b.getCentreX() - 3.0f, b.getY(), 6.0f, juce::jmax (1.0f, b.getHeight()));
    }

    void LeanFader::paint (juce::Graphics& g)
    {
        if (! isEnabled())
            g.beginTransparencyLayer (0.45f);

        const bool hovered = isEnabled() && isMouseOver (true);
        const auto track = trackBounds();
        const auto& range = parameter.getNormalisableRange();
        const float norm = parameter.convertTo0to1 (shown);
        const float zeroNorm = range.start < 0.0f && range.end > 0.0f ? range.convertTo0to1 (0.0f) : 0.0f;

        const float yVal = track.getBottom() - norm * track.getHeight();
        const float yZero = track.getBottom() - zeroNorm * track.getHeight();

        // Recessed square well track.
        g.setColour (Theme::phWell());
        g.fillRect (track);
        g.setColour (Theme::phRule());
        g.drawRect (track, 1.0f);

        // 0 dB unity ticks on both sides of the track.
        g.setColour (Theme::phLabel());
        g.fillRect (track.getX() - 7.0f, yZero - 0.5f, 5.0f, 1.0f);
        g.fillRect (track.getRight() + 2.0f, yZero - 0.5f, 5.0f, 1.0f);

        // Fill from unity (0 dB) to current position.
        const auto inner = track.reduced (1.0f);
        const float top = juce::jmin (yVal, yZero);
        const float bot = juce::jmax (yVal, yZero);
        g.setColour (dragging ? Theme::accent().withAlpha (0.85f) : Theme::phFill());
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (inner.getX(), top, inner.getRight(), bot));

        // Crisp rectangular LEAN fader cap (no rounded pill).
        const auto cap = juce::Rectangle<float> (track.getCentreX() - 13.0f, yVal - 6.0f, 26.0f, 12.0f);
        g.setColour (Theme::underPointer (Theme::phControl(), hovered, dragging));
        g.fillRect (cap);
        g.setColour (dragging ? Theme::accent() : (hovered ? Theme::phFill() : Theme::phRule()));
        g.drawRect (cap, 1.0f);

        // Center index line across the cap.
        g.setColour (dragging ? Theme::accent() : Theme::phInk());
        g.fillRect (cap.getX() + 4.0f, cap.getCentreY() - 0.5f, cap.getWidth() - 8.0f, 1.0f);

        if (! isEnabled())
            g.endTransparencyLayer();
    }

    void LeanFader::mouseDown (const juce::MouseEvent& e)
    {
        if (! isEnabled())
            return;

        if (e.mods.isPopupMenu())
        {
            if (onRequestTyping)
                onRequestTyping();
            return;
        }

        if (e.mods.isAltDown())
        {
            attachment->setValueAsCompleteGesture (parameter.convertFrom0to1 (parameter.getDefaultValue()));
            return;
        }

        if (e.getNumberOfClicks() > 1)
            return;

        // Smooth relative vertical drag (no sudden jump on click).
        lastY = e.position.y;
        exact = parameter.getValue();
        dragging = true;
        attachment->beginGesture();
        repaint();
    }

    void LeanFader::mouseDrag (const juce::MouseEvent& e)
    {
        if (! dragging)
            return;

        const float travel = juce::jmax (120.0f, trackBounds().getHeight());
        const float fine = e.mods.isShiftDown() ? fineScale : 1.0f;
        exact = juce::jlimit (0.0f, 1.0f, exact + (lastY - e.position.y) / travel * fine);
        lastY = e.position.y;

        attachment->setValueAsPartOfGesture (parameter.convertFrom0to1 (exact));
    }

    void LeanFader::mouseUp (const juce::MouseEvent&)
    {
        endDrag();
    }

    void LeanFader::mouseExit (const juce::MouseEvent& e)
    {
        if (! e.mods.isAnyMouseButtonDown())
            endDrag();

        repaint();
    }

    void LeanFader::mouseDoubleClick (const juce::MouseEvent& e)
    {
        if (! e.mods.isPopupMenu() && isEnabled())
        {
            endDrag();
            attachment->setValueAsCompleteGesture (parameter.convertFrom0to1 (parameter.getDefaultValue()));
        }
    }

    void LeanFader::visibilityChanged()
    {
        if (! isVisible())
            endDrag();
    }

    void LeanFader::enablementChanged()
    {
        if (! isEnabled())
            endDrag();

        repaint();
    }

    void LeanFader::endDrag()
    {
        if (! dragging)
            return;

        dragging = false;
        attachment->endGesture();
        repaint();
    }
} // namespace Celine
