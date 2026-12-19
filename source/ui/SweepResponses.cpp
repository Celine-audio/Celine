#include "SweepResponses.h"

#include "PluginLookAndFeel.h"
#include <CelineUI/Theme.h>

#include <cmath>

namespace Celine
{
    namespace
    {
        constexpr int rowHeight = 36;

        /** Room at the row's right for a phase, "-360°" at its widest. */
        constexpr float phaseColumnWidth = 40.0f;
    }

    //==========================================================================
    /** One row: the latest run (`index` none), or a saved response. Its colour (a click
        shows or hides its curves), its name (a saved one's renamed by a double-click), how it
        was measured, its level and phase at the cursor, and a cross that clears or removes it. */
    class ResponsesPanel::Row : public juce::Component
    {
       public:
        static constexpr size_t latest = std::numeric_limits<size_t>::max();

        Row (ResponsesPanel& p, size_t i) : panel (p), index (i)
        {
            setWantsKeyboardFocus (false);
            setRepaintsOnMouseActivity (true);

            name.setText (isLatest() ? juce::String ("Latest run") : saved().name, juce::dontSendNotification);
            name.setEditable (false, ! isLatest(), false);
            name.setFont (Ui::medium (7.8f));

            // A name, not a number: the face the latest run's is set in, though it can be typed into.
            name.getProperties().set (keepFontProperty, true);
            applyColours();
            syncShown();
            name.setBorderSize ({ 0, 0, 0, 0 });
            name.setMinimumHorizontalScale (1.0f);
            name.setInterceptsMouseClicks (! isLatest(), ! isLatest());
            // The text box being typed into too: the pointer can leave the row from inside it,
            // and the row's own exit, long past, would leave its highlight standing.
            name.addMouseListener (this, true);
            name.onEditorShow = [this]
            {
                clickAway = std::make_unique<Ui::ClickAway> (name, [this] { name.hideEditor (false); });
            };
            name.onEditorHide = [this]
            {
                clickAway.reset();
                // The edit is done: the highlight follows the pointer again at once.
                repaint();
            };
            name.onTextChange = [this]
            {
                // Only a saved row is editable, but a row can outlive its response by a
                // moment (the list is rebuilt asynchronously after a removal).
                if (isLatest() || index >= panel.responses.size())
                    return;

                auto text = name.getText().trim();
                if (text.isEmpty())
                {
                    name.setText (saved().name, juce::dontSendNotification);
                    return;
                }

                saved().name = text;
                if (panel.onChanged != nullptr)
                    panel.onChanged();
            };
            addAndMakeVisible (name);
        }

        ~Row() override
        {
            clickAway.reset();
            name.removeMouseListener (this);
        }

        bool isLatest() const noexcept { return index == latest; }

        /** Whether this is saved response `i`'s row. */
        bool isRowFor (size_t i) const noexcept { return index == i; }

        void applyColours()
        {
            name.setColour (juce::Label::textColourId, Theme::phInk());
            name.setColour (juce::Label::textWhenEditingColourId, Theme::phInk());
            name.setColour (juce::Label::backgroundWhenEditingColourId, Theme::phWell());
            name.setColour (juce::Label::outlineWhenEditingColourId, Theme::accent());
        }

        void lookAndFeelChanged() override { applyColours(); }

        void syncShown() { name.setAlpha (shown() ? 1.0f : 0.45f); }

        Bench::SavedResponse& saved() const { return panel.responses[index]; }

        const Bench::Result* result() const { return isLatest() ? panel.live.get() : saved().result.get(); }
        bool shown() const { return isLatest() ? panel.liveShown : saved().shown; }
        juce::Colour colour() const { return isLatest() ? Theme::accent() : Theme::traceColour (saved().colour); }

        juce::Rectangle<int> swatchArea() const { return getLocalBounds().removeFromLeft (22); }
        juce::Rectangle<int> removeArea() const { return getLocalBounds().removeFromRight (20); }
        juce::Rectangle<int> editArea() const { return getLocalBounds().withTrimmedRight (20).removeFromRight (18); }

        void resized() override
        {
            // The name on the first line, leaving room for the edit pencil (saved rows) and cross.
            auto r = getLocalBounds().withTrimmedLeft (22).withTrimmedRight (isLatest() ? 22 : 40);
            name.setBounds (r.withTrimmedTop (4).withHeight (15));
        }

        void paint (juce::Graphics& g) override
        {
            const auto hue = colour();
            const bool over = isMouseOverOrDragging (true);

            if (over)
            {
                g.setColour (Theme::phWell().withAlpha (0.6f));
                g.fillRect (getLocalBounds());
            }

            g.setColour (Theme::phRule());
            g.fillRect (0, getHeight() - 1, getWidth(), 1);

            // Its colour as a short line of the curve, hollow when hidden.
            const auto swatch = juce::Rectangle<float> (14.0f, 10.0f).withCentre (swatchArea().toFloat().getCentre().withY (12.0f));
            if (shown())
            {
                g.setColour (hue);
                g.fillRoundedRectangle (swatch, 2.0f);
            }
            else
            {
                g.setColour (hue.withAlpha (0.7f));
                g.drawRoundedRectangle (swatch.reduced (0.5f), 2.0f, 1.2f);
            }

            const auto* r = result();
            const auto text = getLocalBounds().withTrimmedLeft (22).withTrimmedRight (20).toFloat();
            const auto detail = text.withTrimmedTop (20.0f).withHeight (12.0f);
            if (r != nullptr && panel.describe != nullptr)
                Ui::text (g, panel.describe (*r), detail, Ui::mono (6.8f), Theme::phDim());

            // Its level and phase where the cursor is, or at 1 kHz, the phase in a column of its
            // own at the right so the two line up from row to row.
            if (r != nullptr)
            {
                const double hz = panel.cursorHz > 0.0 ? panel.cursorHz : 1000.0;
                const auto reading = detail.withTrimmedRight (2.0f);
                const auto font = Ui::mono (7.2f);
                const auto colour = shown() ? hue : Theme::phDim();
                Ui::text (g, Bench::formatDegrees (r->phaseAt (hz)), reading, font, colour, juce::Justification::centredRight);
                Ui::text (g, Bench::formatDb (r->levelAt (1, hz)), reading.withTrimmedRight (phaseColumnWidth), font, colour,
                          juce::Justification::centredRight);
            }

            // The pencil icon on saved rows, to rename the response.
            if (! isLatest())
            {
                const auto pen = editArea().toFloat().withSizeKeepingCentre (9.0f, 9.0f).withY (7.5f);
                const bool overEdit = over && editArea().contains (getMouseXYRelative());
                g.setColour (overEdit ? Theme::phInk() : Theme::phDim());

                const float x0 = pen.getX(), y0 = pen.getY(), x1 = pen.getRight(), y1 = pen.getBottom();
                juce::Path pencil;
                pencil.startNewSubPath (x0, y1);
                pencil.lineTo (x0 + 2.8f, y1 - 0.5f);
                pencil.lineTo (x1, y0 + 2.3f);
                pencil.lineTo (x1 - 2.3f, y0);
                pencil.lineTo (x0 + 0.5f, y1 - 2.8f);
                pencil.closeSubPath();
                g.strokePath (pencil, juce::PathStrokeType (1.1f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
                g.drawLine (x1 - 3.6f, y0 + 1.3f, x1 - 1.3f, y0 + 3.6f, 1.0f);
            }

            // The cross, bright under the pointer.
            const auto cross = removeArea().toFloat().withSizeKeepingCentre (8.0f, 8.0f).withY (8.0f);
            const bool overCross = over && removeArea().contains (getMouseXYRelative());
            g.setColour (overCross ? Theme::danger() : Theme::phDim());
            g.drawLine ({ cross.getTopLeft(), cross.getBottomRight() }, 1.3f);
            g.drawLine ({ cross.getTopRight(), cross.getBottomLeft() }, 1.3f);
        }

        void mouseMove (const juce::MouseEvent&) override { repaint(); }
        void mouseExit (const juce::MouseEvent&) override { repaint(); }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (e.eventComponent != this || e.mouseWasDraggedSinceMouseDown())
                return;

            if (! isLatest() && editArea().contains (e.getPosition()))
            {
                name.showEditor();
                return;
            }

            if (removeArea().contains (e.getPosition()))
            {
                // Removing rebuilds the rows, this one with them: nothing after this line. What
                // goes is named by the run it holds, not by its place in the list: a double
                // click queues two of these before the rows are rebuilt, and by place the second
                // took whichever response had moved up into this one's.
                juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<ResponsesPanel> (&panel),
                                                  latestRow = isLatest(),
                                                  run = isLatest() ? panel.live : saved().result]
                {
                    if (safe == nullptr || run == nullptr)
                        return;

                    if (latestRow)
                    {
                        if (safe->live == run)
                            safe->clearLive();
                    }
                    else
                    {
                        safe->removeRun (run);
                    }
                });
                return;
            }

            if (swatchArea().contains (e.getPosition()))
            {
                if (isLatest())
                    panel.setLiveShown (! panel.liveShown);
                else
                    panel.setShown (index, ! saved().shown);
            }
        }

        juce::Label name;

       private:
        ResponsesPanel& panel;
        size_t index;
        std::unique_ptr<Ui::ClickAway> clickAway;
    };

    //==========================================================================
    ResponsesPanel::ResponsesPanel (std::vector<Bench::SavedResponse>& list_) : responses (list_)
    {
        setWantsKeyboardFocus (false);

        saveButton.setName ("Save");
        saveButton.setWantsKeyboardFocus (false);
        saveButton.onClick = [this] { save(); };
        addAndMakeVisible (saveButton);

        clearButton.setName ("Clear");
        clearButton.setWantsKeyboardFocus (false);
        clearButton.onClick = [this] { clearLive(); };
        addAndMakeVisible (clearButton);

        viewport.setViewedComponent (&list, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (6);
        viewport.setWantsKeyboardFocus (false);
        addAndMakeVisible (viewport);

        refresh();
    }

    ResponsesPanel::~ResponsesPanel()
    {
        rows.clear();
    }

    void ResponsesPanel::setLive (std::shared_ptr<const Bench::Result> r)
    {
        auto next = (r != nullptr && r->ok()) ? std::move (r) : nullptr;
        if (next == live)
            return;

        // A run just made is one to look at.
        live = std::move (next);
        liveShown = true;
        refresh();
    }

    void ResponsesPanel::setLiveShown (bool shouldBeShown)
    {
        if (liveShown == shouldBeShown)
            return;

        liveShown = shouldBeShown;
        if (! rows.empty() && rows.front()->isLatest())
        {
            rows.front()->syncShown();
            rows.front()->repaint();
        }

        if (onChanged != nullptr)
            onChanged();
    }

    void ResponsesPanel::clearLive()
    {
        if (onClear != nullptr)
            onClear();
    }

    bool ResponsesPanel::save()
    {
        if (live == nullptr || responses.size() >= maximum)
            return false;

        for (const auto& c : responses)
            if (c.result == live)
                return false;

        // The first hue no saved response has.
        int colour = 1;
        for (bool taken = true; taken && colour <= static_cast<int> (maximum);)
        {
            taken = false;
            for (const auto& c : responses)
                if (c.colour == colour)
                    taken = true;
            if (taken)
                ++colour;
        }

        // Named for the preset, numbered past any response of that name already.
        const auto base = suggestName != nullptr ? suggestName() : juce::String ("Response");
        auto name = base;
        for (int n = 2;; ++n)
        {
            bool used = false;
            for (const auto& c : responses)
                used = used || c.name == name;
            if (! used)
                break;
            name = base + " " + juce::String (n);
        }

        responses.push_back ({ name, live, colour, true });
        refresh();

        if (onChanged != nullptr)
            onChanged();

        return true;
    }

    void ResponsesPanel::remove (size_t index)
    {
        if (index >= responses.size())
            return;

        responses.erase (responses.begin() + static_cast<std::ptrdiff_t> (index));
        refresh();

        if (onChanged != nullptr)
            onChanged();
    }

    void ResponsesPanel::removeRun (const std::shared_ptr<const Bench::Result>& run)
    {
        // A run is saved once at most (save() refuses it again), so it names one response.
        for (size_t i = 0; i < responses.size(); ++i)
            if (responses[i].result == run)
                return remove (i);
    }

    void ResponsesPanel::setShown (size_t index, bool shown)
    {
        if (index >= responses.size() || responses[index].shown == shown)
            return;

        responses[index].shown = shown;

        // Only its own row changes.
        for (auto& row : rows)
            if (row->isRowFor (index))
            {
                row->syncShown();
                row->repaint();
            }

        if (onChanged != nullptr)
            onChanged();
    }

    void ResponsesPanel::setCursor (double hz)
    {
        if (juce::exactlyEqual (hz, cursorHz))
            return;

        cursorHz = hz;
        for (auto& row : rows)
            row->repaint();
    }

    void ResponsesPanel::refresh()
    {
        rows.clear();

        // The latest run on top, then what was saved, in the order it was.
        if (live != nullptr)
            rows.push_back (std::make_unique<Row> (*this, Row::latest));
        for (size_t i = 0; i < responses.size(); ++i)
            rows.push_back (std::make_unique<Row> (*this, i));

        for (auto& row : rows)
            list.addAndMakeVisible (*row);

        refreshButtons();
        resized();
        repaint();
    }

    void ResponsesPanel::refreshButtons()
    {
        bool saved = false;
        for (const auto& r : responses)
            saved = saved || (live != nullptr && r.result == live);

        const bool full = responses.size() >= maximum;
        saveButton.setEnabled (live != nullptr && ! saved && ! full);
        saveButton.setTooltip (full ? "Maximum of 8 saved responses reached. Remove one to save another."
                               : saved ? "Already saved. Run a new sweep to compare."
                               : live == nullptr ? "Run a sweep first to save its response."
                                                 : "Save the latest sweep to compare against future runs.");

        clearButton.setEnabled (live != nullptr);
        clearButton.setTooltip (live != nullptr ? "Clear the latest sweep from the plots while keeping saved responses."
                                                : "No sweep to clear.");
    }

    void ResponsesPanel::resized()
    {
        // A section of the rail: its heading, SAVE and CLEAR side by side, then the list.
        auto r = getLocalBounds();
        header = r.removeFromTop (Ui::Space::sectionHeader);
        r.removeFromTop (6);

        auto buttons = r.removeFromTop (26);
        const int half = (buttons.getWidth() - 6) / 2;
        saveButton.setBounds (buttons.removeFromLeft (half));
        clearButton.setBounds (buttons.removeFromRight (half));
        r.removeFromTop (6);

        viewport.setBounds (r);
        emptyArea = r;

        const int width = r.getWidth() - (static_cast<int> (rows.size()) * rowHeight > r.getHeight() ? 8 : 0);
        list.setSize (width, static_cast<int> (rows.size()) * rowHeight);
        for (size_t i = 0; i < rows.size(); ++i)
            rows[i]->setBounds (0, static_cast<int> (i) * rowHeight, width, rowHeight);
    }

    void ResponsesPanel::paint (juce::Graphics& g)
    {
        // On the rail's ground: no frame of its own. The count is of what is saved.
        Ui::Sheet::drawHeading (g, header.toFloat(), "RESPONSES");
        Ui::text (g, juce::String (responses.size()) + " / " + juce::String (maximum) + " SAVED", header.toFloat().withTrimmedBottom (4.0f),
                  Ui::mono (7.0f), Theme::phDim(), juce::Justification::centredRight);

        if (rows.empty())
        {
            g.setFont (Ui::medium (7.6f));
            g.setColour (Theme::phLabel());
            g.drawFittedText ("Run a sweep to see its response here. Save it to compare against future changes.",
                              emptyArea.withHeight (64), juce::Justification::topLeft, 5, 1.0f);
        }
    }
} // namespace Celine
