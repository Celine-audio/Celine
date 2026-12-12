#include "PlayPage.h"

#include "Lean.h"
#include "PluginLookAndFeel.h"
#include <CelineUI/Theme.h>
#include <juce_dsp/juce_dsp.h>

namespace Celine
{
    namespace
    {
        constexpr int column = 100; // INPUT and OUTPUT's boxes
        constexpr int columnGap = 20;
        constexpr int pad = 8;
        constexpr int headHeight = 342;
        constexpr int handleRise = 16;

        juce::Font captionFont() { return Ui::spaced(Ui::medium(8.0f), 1.2f); }

        /** The cabinet's response is read at these frequencies, from 50 Hz to 12 kHz. */
        std::vector<float> responseFrequencies()
        {
            std::vector<float> f(160);
            for (size_t i = 0; i < f.size(); ++i)
                f[i] = 50.0f * std::pow(240.0f, (float) i / (float) (f.size() - 1));
            return f;
        }

        constexpr std::array<float, 7> gridHz { 50, 100, 300, 1000, 3000, 6000, 12000 };
    } // namespace

    //==========================================================================
    void PlayPage::StandbySwitch::paintButton(juce::Graphics& g, bool highlighted, bool down)
    {
        // Toggled on is the plugin bypassed: the amp on standby.
        const bool playing = ! getToggleState();
        const auto bounds = getLocalBounds().toFloat();
        Ui::drawField(g, bounds, highlighted, down, playing ? Theme::accent() : Theme::phRule());
        Ui::text(g, playing ? "PLAY" : "STANDBY", bounds, Ui::medium(8.2f), playing ? Theme::accent() : Theme::phDim(),
                 juce::Justification::centred);
    }

    void PlayPage::ResponsePlot::paint(juce::Graphics& g)
    {
        g.setColour(Theme::phWindow());
        g.fillRect(getLocalBounds());

        const auto area = getLocalBounds().toFloat().withTrimmedLeft(34.0f).withTrimmedRight(10.0f)
                                                    .withTrimmedTop(14.0f).withTrimmedBottom(22.0f);
        const auto x = [&](float hz) { return area.getX() + area.getWidth() * std::log(hz / 50.0f) / std::log(240.0f); };
        const auto y = [&](float db) { return area.getY() + area.getHeight() * (6.0f - db) / 24.0f; };
        const auto mono = Ui::mono(6.8f);

        g.setColour(Theme::phRule());
        for (const float db : { 6.0f, 0.0f, -6.0f, -12.0f, -18.0f })
        {
            g.fillRect(area.getX(), y(db), area.getWidth(), 1.0f);
            Ui::text(g, (db > 0 ? "+" : "") + juce::String((int) db), { 0.0f, y(db) - 6.0f, area.getX() - 6.0f, 12.0f },
                     mono, Theme::phDim(), juce::Justification::centredRight);
        }

        for (const float hz : gridHz)
        {
            g.setColour(Theme::phRule());
            g.fillRect(x(hz), area.getY(), 1.0f, area.getHeight());
            Ui::text(g, hz >= 1000.0f ? juce::String((int) (hz / 1000.0f)) + "K" : juce::String((int) hz),
                     { x(hz) - 20.0f, area.getBottom() + 4.0f, 40.0f, 14.0f }, mono, Theme::phDim(), juce::Justification::centred);
        }

        if (levels.empty())
        {
            Ui::text(g, "No impulse response loaded.", area, Ui::medium(8.0f), Theme::phDim(), juce::Justification::centred);
            return;
        }

        juce::Path path;
        for (size_t i = 0; i < levels.size(); ++i)
        {
            const juce::Point<float> p { x(frequencies[i]), y(juce::jlimit(-30.0f, 12.0f, levels[i])) };
            if (i == 0)
                path.startNewSubPath(p);
            else
                path.lineTo(p);
        }

        g.saveState();
        g.reduceClipRegion(area.toNearestInt());
        g.setColour(Theme::accent());
        g.strokePath(path, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved));
        g.restoreState();
    }

    //==========================================================================
    PlayPage::PlayPage(PluginProcessor& p) : processorRef(p), strip(p, ControlStrip::Style::ampHead)
    {
        setWantsKeyboardFocus(false);

        addAndMakeVisible(strip);
        strip.onControlMoved = [this](const std::vector<int>& ids, float position)
        {
            if (onControlMoved)
                onControlMoved(ids, position);
        };

        for (auto* fader : { &inputFader, &outputFader })
        {
            fader->setSliderStyle(juce::Slider::LinearVertical);
            fader->getProperties().set(faderProperty, true);
            fader->setScrollWheelEnabled(false);
            fader->setWantsKeyboardFocus(false);
            addAndMakeVisible(*fader);
        }

        inputAttachment = std::make_unique<SliderAttachment>(processorRef.apvts, "input", inputFader);
        outputAttachment = std::make_unique<SliderAttachment>(processorRef.apvts, "output", outputFader);

        // The value under each fader, typed into as the band's fields are.
        for (auto* fader : { &inputFader, &outputFader })
        {
            ControlStrip::showValueBelow(*fader, ControlStrip::formatDecibels,
                                         [](const juce::String& text) { return text.getDoubleValue(); });
            fader->setTextBoxStyle(juce::Slider::TextBoxBelow, false, ControlStrip::cellWidth - ControlStrip::cellGap,
                                   ControlStrip::fieldHeight);
        }

        channelsBox.addItemList({ "Stereo", "Mono L", "Mono R", "Mono L+R" }, 1);
        channelsBox.setWantsKeyboardFocus(false);
        channelsBox.setTooltip("Channel selector. Stereo is twice as computationally heavy.");
        addAndMakeVisible(channelsBox);
        channelsAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processorRef.apvts,
                                                                                                       "channels", channelsBox);

        standby.setWantsKeyboardFocus(false);
        standby.setTooltip("Standby bypasses the amp, as the power button does.");
        standby.onStateChange = [this] { repaint(lamp); };
        addAndMakeVisible(standby);
        standbyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processorRef.apvts,
                                                                                                    "bypass", standby);

        for (auto* heading : { &inputHeading, &outputHeading, &channelsHeading, &standbyHeading, &powerHeading,
                               &irHeading, &responseHeading })
            addAndMakeVisible(heading);

        // The cabinet: the Output terminal's own switch and file.
        cabinetOn.getProperties().set(pillSwitchProperty, true);
        cabinetOn.setWantsKeyboardFocus(false);
        cabinetOn.setTooltip("The speaker cabinet: the impulse response the sheet's Output terminal names.");
        cabinetOn.onClick = [this]
        {
            if (auto* output = outputTerminal())
            {
                output->cabEnabled = cabinetOn.getToggleState();
                if (onCabinetChanged)
                    onCabinetChanged();
            }

            refreshCabinet();
        };
        addAndMakeVisible(cabinetOn);

        previousIr.setTooltip("The impulse response before this one in its folder");
        nextIr.setTooltip("The impulse response after this one in its folder");
        irName.setTooltip("Choose an impulse response");
        loadIr.setTooltip("Choose an impulse response");
        previousIr.onClick = [this] { stepCabinet(-1); };
        nextIr.onClick = [this] { stepCabinet(1); };
        irName.onClick = [this] { chooseCabinet(); };
        loadIr.onClick = [this] { chooseCabinet(); };

        for (auto* button : { &previousIr, &nextIr, &irName, &loadIr })
        {
            button->setWantsKeyboardFocus(false);
            addAndMakeVisible(*button);
        }

        addAndMakeVisible(response);

        refreshControls();
        refreshCabinet();
    }

    PlayPage::~PlayPage() = default;

    void PlayPage::refreshControls()
    {
        strip.refresh();
        resized();
        repaint();
    }

    void PlayPage::setSheetName(const juce::String& name, const juce::String& kind)
    {
        sheetName = name;
        sheetKind = kind;
        repaint();
    }

    SchematicModel::Element* PlayPage::outputTerminal() const
    {
        for (auto& element : processorRef.getSchematic().getElements())
            if (element.type == SchematicModel::ElementType::Output)
                return &element;

        return nullptr;
    }

    juce::File PlayPage::cabinetFile() const
    {
        if (const auto* output = outputTerminal(); output != nullptr && juce::File::isAbsolutePath(output->cabFile))
            return juce::File(output->cabFile);

        return {};
    }

    void PlayPage::refreshCabinet()
    {
        const auto* output = outputTerminal();
        const auto file = cabinetFile();

        cabinetOn.setEnabled(output != nullptr);
        cabinetOn.setToggleState(output != nullptr && output->cabEnabled, juce::dontSendNotification);

        irName.setButtonText(file.existsAsFile() ? file.getFileNameWithoutExtension()
                             : output == nullptr  ? juce::String("No Output terminal on the sheet")
                             : file != juce::File{} ? file.getFileName() + " (missing)"
                                                    : juce::String("No impulse response"));

        for (auto* button : { &previousIr, &nextIr, &irName, &loadIr })
            button->setEnabled(output != nullptr);

        // The response: the file's magnitude, smoothed to a sixth of an octave, 0 dB its
        // average across the middle of the band.
        response.levels.clear();
        response.frequencies.clear();

        if (file.existsAsFile())
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();

            if (std::unique_ptr<juce::AudioFormatReader> reader { formats.createReaderFor(file) })
            {
                constexpr int order = 15;
                constexpr int size = 1 << order;
                const int length = (int) juce::jmin<juce::int64>(reader->lengthInSamples, size);

                juce::AudioBuffer<float> buffer(1, size);
                buffer.clear();
                reader->read(&buffer, 0, length, 0, true, false);

                std::vector<float> data(2 * size, 0.0f);
                std::copy(buffer.getReadPointer(0), buffer.getReadPointer(0) + size, data.begin());
                juce::dsp::FFT(order).performFrequencyOnlyForwardTransform(data.data());

                const double rate = reader->sampleRate > 0.0 ? reader->sampleRate : 48000.0;
                const auto binOf = [&](double hz) { return juce::jlimit(1, size / 2 - 1, (int) std::round(hz / rate * size)); };

                response.frequencies = responseFrequencies();
                double reference = 0.0;
                int counted = 0;

                for (const auto hz : response.frequencies)
                {
                    double power = 0.0;
                    const int lo = binOf(hz * std::pow(2.0, -1.0 / 12.0)), hi = binOf(hz * std::pow(2.0, 1.0 / 12.0));
                    for (int b = lo; b <= hi; ++b)
                        power += (double) data[(size_t) b] * data[(size_t) b];

                    const auto db = (float) (10.0 * std::log10(juce::jmax(1.0e-20, power / (hi - lo + 1))));
                    response.levels.push_back(db);

                    if (hz >= 200.0f && hz <= 5000.0f)
                    {
                        reference += db;
                        ++counted;
                    }
                }

                for (auto& level : response.levels)
                    level -= (float) (reference / juce::jmax(1, counted));
            }
        }

        response.repaint();
        repaint();
    }

    void PlayPage::stepCabinet(int direction)
    {
        auto* output = outputTerminal();
        const auto current = cabinetFile();

        if (output == nullptr || ! current.getParentDirectory().isDirectory())
        {
            chooseCabinet();
            return;
        }

        auto files = current.getParentDirectory().findChildFiles(juce::File::findFiles, false, "*.wav");
        if (files.isEmpty())
            return;

        files.sort();
        const int index = files.indexOf(current);
        const int next = (index + direction + files.size()) % files.size();

        output->cabFile = files[next].getFullPathName();
        output->cabEnabled = true;

        if (onCabinetChanged)
            onCabinetChanged();

        refreshCabinet();
    }

    void PlayPage::chooseCabinet()
    {
        if (outputTerminal() == nullptr)
            return;

        const auto current = cabinetFile();
        chooser = std::make_unique<juce::FileChooser>(
            "Load a cabinet impulse response",
            current != juce::File{} ? current : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.wav");

        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safe = juce::Component::SafePointer<PlayPage>(this)](const juce::FileChooser& c)
        {
            if (safe == nullptr || c.getResult() == juce::File{})
                return;

            // Looked up again: the sheet may have changed while the dialog was up.
            if (auto* output = safe->outputTerminal())
            {
                output->cabFile = c.getResult().getFullPathName();
                output->cabEnabled = true;

                if (safe->onCabinetChanged)
                    safe->onCabinetChanged();
            }

            safe->refreshCabinet();
        });
    }

    void PlayPage::resized()
    {
        auto area = getLocalBounds().reduced(45, 0);
        const int top = 37;

        // INPUT with CHANNELS under it at the left, OUTPUT at the right: INPUT and OUTPUT
        // the same box, a heading, a fader and its value.
        const auto faderBox = [&](juce::Rectangle<int> box, juce::Slider& fader, HeadingLabel& heading)
        {
            auto content = box.reduced(pad);
            heading.setBounds(content.removeFromTop(ControlStrip::labelHeight));
            content.removeFromTop(12);
            fader.setBounds(content);
        };

        const int headTop = top + handleRise;
        const int channelsHeight = 2 * pad + ControlStrip::labelBand + ControlStrip::fieldHeight;

        inputColumn = { area.getX(), headTop + 2, column, headHeight - 12 - channelsHeight - 2 };
        channelsColumn = { area.getX(), inputColumn.getBottom() + 12, column, channelsHeight };
        outputColumn = { area.getRight() - column, inputColumn.getY(), column, inputColumn.getHeight() };

        faderBox(inputColumn, inputFader, inputHeading);
        faderBox(outputColumn, outputFader, outputHeading);

        {
            auto content = channelsColumn.reduced(pad);
            channelsHeading.setBounds(content.removeFromTop(ControlStrip::labelHeight));
            content.removeFromTop(ControlStrip::labelGap);
            channelsBox.setBounds(content.removeFromTop(ControlStrip::fieldHeight));
        }

        // The head between them.
        head = { inputColumn.getRight() + columnGap, headTop, outputColumn.getX() - columnGap - inputColumn.getRight() - columnGap,
                 headHeight };
        grille = head.reduced(22, 0).withTrimmedTop(20).withHeight(118);
        plate = grille.withSizeKeepingCentre(juce::jmin(400, grille.getWidth() - 40), 54);
        panel = head.reduced(22, 0).withTrimmedTop(146).withHeight(178);
        foot = panel.withTrimmedTop(panel.getHeight() - 32);
        jack = { panel.getX() + 16, panel.getY() + 42, 30, 30 };

        // STANDBY and POWER at the panel's right.
        {
            const int x = panel.getRight() - 108;
            standbyHeading.setBounds(x, panel.getY() + 18, 92, ControlStrip::labelHeight);
            standby.setBounds(x, panel.getY() + 42, 92, ControlStrip::fieldHeight);
            powerHeading.setBounds(x, panel.getY() + 78, 92, ControlStrip::labelHeight);
            lamp = { x, panel.getY() + 104, 92, ControlStrip::fieldHeight };
        }

        // The circuit's knobs, centred in the panel between the jack and STANDBY.
        {
            const int left = jack.getRight() + 24;
            const int right = standbyHeading.getX() - 16;
            const int width = juce::jmin(strip.getPreferredWidth(), right - left);
            strip.setBounds(left + juce::jmax(0, (right - left - width) / 2), panel.getY() + 18, juce::jmax(0, width),
                            ControlStrip::ampHeadHeight);
        }

        // The cabinet, under the head, to the page's foot.
        cabinet = juce::Rectangle<int>(area.getX(), head.getBottom() + 20, area.getWidth(),
                                       juce::jmax(160, getHeight() - (head.getBottom() + 20) - 20));
        {
            auto content = cabinet.reduced(12);
            auto title = content.removeFromTop(18);
            cabinetOn.setBounds(title.removeFromRight(84).withSizeKeepingCentre(84, 20));
            content.removeFromTop(12);

            auto left = content.removeFromLeft(juce::jmin(650, content.getWidth() * 55 / 100));
            content.removeFromLeft(24);

            irHeading.setBounds(left.removeFromTop(ControlStrip::labelHeight));
            left.removeFromTop(8);
            auto row = left.removeFromTop(28);
            loadIr.setBounds(row.removeFromRight(84));
            row.removeFromRight(8);
            previousIr.setBounds(row.removeFromLeft(28));
            nextIr.setBounds(row.removeFromRight(28));
            irName.setBounds(row.reduced(2, 0));

            responseHeading.setBounds(content.removeFromTop(ControlStrip::labelHeight));
            content.removeFromTop(6);
            response.setBounds(content);
        }
    }

    void PlayPage::paint(juce::Graphics& g)
    {
        g.fillAll(Theme::phPage());

        // INPUT, CHANNELS and OUTPUT's boxes.
        g.setColour(Theme::panel());
        for (const auto& box : { inputColumn, channelsColumn, outputColumn })
            g.fillRect(box);

        // The field each fader's value is written in, under it.
        for (const auto* fader : { &inputFader, &outputFader })
            Ui::drawField(g, fader->getBounds().removeFromBottom(ControlStrip::fieldHeight).toFloat(), false, false);

        // The head: a handle on top, the cabinet with its corners, the grille with the name
        // plate, and the control panel under its accent line.
        {
            const auto handle = juce::Rectangle<int>(head.getCentreX() - 80, head.getY() - 12, 160, 10);
            g.setColour(Theme::phControl());
            g.fillRect(handle);
            g.setColour(Theme::panel());
            for (const int x : { handle.getX() - 12, handle.getRight() - 10 })
                g.fillRect(x, handle.getY() - 4, 22, 16);
            g.setColour(Theme::phRule());
            for (const int x : { handle.getX() - 12, handle.getRight() - 10 })
                g.drawRect(x, handle.getY() - 4, 22, 16, 1);

            g.setColour(Theme::phWindow().brighter(0.05f));
            g.fillRect(head);
            g.setColour(Theme::phRule());
            g.drawRect(head, 1);

            g.setColour(Theme::phControl());
            for (const auto corner : { head.getTopLeft(), head.getTopRight().translated(-16, 0),
                                       head.getBottomLeft().translated(0, -16), head.getBottomRight().translated(-16, -16) })
                g.fillRect(corner.x, corner.y, 16, 16);

            // The grille's cloth: fine horizontal weave.
            for (int y = grille.getY(); y < grille.getBottom(); y += 5)
            {
                g.setColour(Theme::phWindow().brighter(0.02f));
                g.fillRect(grille.getX(), y, grille.getWidth(), 3);
                g.setColour(Theme::phWindow().brighter(0.08f));
                g.fillRect(grille.getX(), y + 3, grille.getWidth(), juce::jmin(2, grille.getBottom() - y - 3));
            }

            g.setColour(Theme::phWindow());
            g.fillRect(plate);
            g.setColour(Theme::accent());
            g.drawRect(plate, 1);

            const auto name = sheetName.isNotEmpty() ? Ui::upper(sheetName.replaceCharacters("-_", "  ")) : juce::String("UNTITLED SHEET");
            auto words = plate.toFloat().reduced(12.0f, 0.0f);
            auto nameFont = Ui::spaced(Ui::heavy(10.5f), 3.0f);
            while (nameFont.getHeight() > 9.0f && juce::GlyphArrangement::getStringWidth(nameFont, name) > words.getWidth())
                nameFont = Ui::spaced(Ui::heavy(nameFont.getHeight() / Ui::typeScale - 0.5f), 2.0f);

            Ui::text(g, name, words.withTrimmedBottom(18.0f).withTrimmedTop(6.0f), nameFont, Theme::phInk(), juce::Justification::centred);
            Ui::text(g, sheetKind, words.withTrimmedTop(30.0f).withTrimmedBottom(8.0f), Ui::spaced(Ui::medium(6.6f), 2.0f),
                     Theme::accent(), juce::Justification::centred);

            g.setColour(Theme::phControl());
            g.fillRect(panel);
            g.setColour(Theme::accent());
            g.fillRect(panel.getX(), panel.getY(), panel.getWidth(), 1);

            // The input jack.
            g.setColour(Theme::phRule().brighter(0.1f));
            g.fillEllipse(jack.toFloat());
            g.setColour(Theme::phWindow());
            g.fillEllipse(jack.toFloat().reduced(3.0f));
            g.setColour(juce::Colours::black);
            g.fillEllipse(jack.toFloat().reduced(8.0f));
            Ui::text(g, "IN", jack.toFloat().withY((float) jack.getBottom() + 6.0f).withHeight(12.0f).expanded(10.0f, 0.0f),
                     captionFont(), Theme::phDim(), juce::Justification::centred);

            // POWER: lit while the amp plays.
            const bool playing = ! standby.getToggleState();
            const auto bulb = juce::Rectangle<float>(14.0f, 14.0f).withPosition((float) lamp.getX(), (float) lamp.getCentreY() - 7.0f);

            if (playing)
            {
                g.setColour(Theme::accent().withAlpha(0.35f));
                g.fillEllipse(bulb.expanded(5.0f));
            }

            g.setColour(playing ? Theme::accent() : Theme::phRule());
            g.fillEllipse(bulb);
            Ui::text(g, playing ? "ON" : "OFF", lamp.toFloat().withTrimmedLeft(24.0f), Ui::mono(7.2f), Theme::phDim());

            // The panel's foot: the sheet it is, and how it runs.
            g.setColour(Theme::phRule());
            g.fillRect(foot.getX(), foot.getY(), foot.getWidth(), 1);
            const auto file = processorRef.presetFile;
            Ui::text(g, file != juce::File{} ? file.getFileName() : juce::String("unsaved sheet"),
                     foot.toFloat().reduced(16.0f, 0.0f), Ui::mono(7.2f), Theme::phDim());

            juce::String running;
            running << processorRef.oversamplingFactor << juce::String::fromUTF8("\xc3\x97") << " OVERSAMPLED";
            Ui::text(g, running, foot.toFloat().reduced(16.0f, 0.0f), captionFont(), Theme::phDim(),
                     juce::Justification::centredRight);
        }

        // The cabinet's ground and title.
        g.setColour(Theme::phTile().darker(0.15f));
        g.fillRect(cabinet);

        auto title = cabinet.reduced(12).removeFromTop(18).toFloat();
        Ui::text(g, "CABINET", title, Ui::spaced(Ui::heavy(8.0f), 2.0f), Theme::phInk());
        Ui::text(g, "IR", title.withTrimmedRight(96.0f), captionFont(), Theme::phDim(), juce::Justification::centredRight);

        // The note under the file: where the cabinet comes from.
        {
            const auto note = juce::Rectangle<float>((float) irHeading.getX(), (float) irName.getBottom() + 14.0f,
                                                     (float) (loadIr.getRight() - irHeading.getX()), 32.0f);
            g.setColour(Theme::phDim());
            g.setFont(Ui::medium(7.4f));
            g.drawFittedText("The sheet's Output terminal feeds the cabinet. A Speaker part on the sheet sets the load the "
                             "amp drives; this is what the microphone hears of it.",
                             note.toNearestInt(), juce::Justification::topLeft, 3);
        }

        // The field the name sits in.
        Ui::drawField(g, irName.getBounds().toFloat().expanded(2.0f, 0.0f), false, false);
    }
} // namespace Celine
