#include "PlayPage.h"

#include "Lean.h"
#include "PluginLookAndFeel.h"
#include <CelineUI/Theme.h>
#include <juce_dsp/juce_dsp.h>

namespace Celine
{
    namespace
    {
        constexpr int column = 104; // INPUT and OUTPUT's boxes
        constexpr int columnGap = 14;
        constexpr int pad = 8;
        constexpr int handleRise = 16;

        juce::Font captionFont() { return Ui::spaced(Ui::medium(8.0f), 1.2f); }

        /** The cabinet's response is read at these frequencies, from 50 Hz to 12 kHz. */
        std::vector<float> responseFrequencies()
        {
            std::vector<float> f(200);
            for (size_t i = 0; i < f.size(); ++i)
                f[i] = 50.0f * std::pow(240.0f, (float) i / (float) (f.size() - 1));
            return f;
        }

        constexpr std::array<float, 9> gridHz { 50, 100, 200, 500, 1000, 2000, 5000, 10000, 12000 };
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

        const auto area = getLocalBounds().toFloat().withTrimmedLeft(38.0f).withTrimmedRight(16.0f)
                                                    .withTrimmedTop(14.0f).withTrimmedBottom(22.0f);
        if (area.getWidth() < 40.0f || area.getHeight() < 30.0f)
            return;

        const auto x = [&](float hz) { return area.getX() + area.getWidth() * std::log(hz / 50.0f) / std::log(240.0f); };
        const auto y = [&](float db) { return area.getY() + area.getHeight() * (6.0f - db) / 24.0f; };
        const auto mono = Ui::mono(6.8f);

        for (const float db : { 6.0f, 0.0f, -6.0f, -12.0f, -18.0f })
        {
            const bool zero = juce::approximatelyEqual(db, 0.0f);
            g.setColour(zero ? Theme::phDim().withAlpha(0.38f) : Theme::phRule());
            g.fillRect(area.getX(), std::round(y(db)), area.getWidth(), 1.0f);
            Ui::text(g, (db > 0 ? "+" : "") + juce::String((int) db),
                     { 2.0f, y(db) - 6.0f, area.getX() - 8.0f, 12.0f },
                     mono, zero ? Theme::phLabel() : Theme::phDim(), juce::Justification::centredRight);
        }

        for (const float hz : gridHz)
        {
            g.setColour(Theme::phRule());
            g.fillRect(std::round(x(hz)), area.getY(), 1.0f, area.getHeight());
            const juce::String label = hz >= 1000.0f ? juce::String((int) (hz / 1000.0f)) + "K"
                                                     : juce::String((int) hz);
            Ui::text(g, label, { x(hz) - 22.0f, area.getBottom() + 4.0f, 44.0f, 14.0f },
                     mono, Theme::phDim(), juce::Justification::centred);
        }

        if (levels.empty())
        {
            Ui::text(g, "NO IMPULSE RESPONSE LOADED", area, Ui::spaced(Ui::medium(7.8f), 1.4f),
                     Theme::phDim(), juce::Justification::centred);
            return;
        }

        juce::Path strokePath;
        juce::Path fillPath;
        for (size_t i = 0; i < levels.size(); ++i)
        {
            const juce::Point<float> p { x(frequencies[i]), y(juce::jlimit(-30.0f, 12.0f, levels[i])) };
            if (i == 0)
            {
                strokePath.startNewSubPath(p);
                fillPath.startNewSubPath(p.x, area.getBottom());
                fillPath.lineTo(p);
            }
            else
            {
                strokePath.lineTo(p);
                fillPath.lineTo(p);
            }
        }
        fillPath.lineTo(x(frequencies.back()), area.getBottom());
        fillPath.closeSubPath();

        g.saveState();
        g.reduceClipRegion(area.toNearestInt());

        const auto curveColour = bypassed ? Theme::phDim().withAlpha(0.55f) : Theme::accent();
        g.setGradientFill(juce::ColourGradient(curveColour.withAlpha(bypassed ? 0.08f : 0.20f), 0.0f, area.getY(),
                                               curveColour.withAlpha(0.01f), 0.0f, area.getBottom(), false));
        g.fillPath(fillPath);

        g.setColour(curveColour);
        g.strokePath(strokePath, juce::PathStrokeType(bypassed ? 1.5f : 2.0f, juce::PathStrokeType::curved));
        g.restoreState();

        if (bypassed)
        {
            Ui::text(g, "CABINET BYPASSED", area.withTrimmedRight(8.0f).withTrimmedTop(4.0f).withHeight(14.0f),
                     Ui::spaced(Ui::medium(7.0f), 1.2f), Theme::phDim(), juce::Justification::centredRight);
        }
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

        if (auto* inputParam = processorRef.apvts.getParameter("input"))
        {
            inputFader = std::make_unique<LeanFader>(*inputParam);
            inputReadout = std::make_unique<LeanLevelField>(*inputParam);
            inputFader->onRequestTyping = [this] { if (inputReadout != nullptr) inputReadout->beginTyping(); };
            addAndMakeVisible(*inputFader);
            addAndMakeVisible(*inputReadout);
        }

        if (auto* outputParam = processorRef.apvts.getParameter("output"))
        {
            outputFader = std::make_unique<LeanFader>(*outputParam);
            outputReadout = std::make_unique<LeanLevelField>(*outputParam);
            outputFader->onRequestTyping = [this] { if (outputReadout != nullptr) outputReadout->beginTyping(); };
            addAndMakeVisible(*outputFader);
            addAndMakeVisible(*outputReadout);
        }

        applyLevelReadouts(false);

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

        for (auto* heading : { &inputHeading, &outputHeading, &channelsHeading, &standbyHeading, &powerHeading })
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
        if (sheetName == name && sheetKind == kind)
            return;

        sheetName = name;
        sheetKind = kind;
        repaint();
    }

    void PlayPage::applyLevelReadouts(bool inDbu)
    {
        const auto number = [](const juce::String& text) { return text.getDoubleValue(); };

        if (inDbu)
        {
            if (inputReadout != nullptr)
                inputReadout->setFormatAndParse(
                    [](double gain) { return ControlStrip::formatDbu(PluginProcessor::inputGainToDbu(gain)); },
                    [number](const juce::String& text) { return number(text) - PluginProcessor::fullScaleSineDbu(); });
            if (outputReadout != nullptr)
                outputReadout->setFormatAndParse(
                    [](double gain) { return ControlStrip::formatDbu(PluginProcessor::outputGainToDbu(gain)); },
                    [number](const juce::String& text) { return PluginProcessor::fullScaleSineDbu() - number(text); });
        }
        else
        {
            if (inputReadout != nullptr)
                inputReadout->setFormatAndParse(ControlStrip::formatDecibels, number);
            if (outputReadout != nullptr)
                outputReadout->setFormatAndParse(ControlStrip::formatDecibels, number);
        }

        const juce::String tip = "Drag vertically, Shift for fine, double-click to reset, right-click to type";
        if (inputFader != nullptr)   inputFader->setTooltip("Input level (" + tip + ")");
        if (inputReadout != nullptr) inputReadout->setTooltip("Input level (" + tip + ")");
        if (outputFader != nullptr)   outputFader->setTooltip("Output level (" + tip + ")");
        if (outputReadout != nullptr) outputReadout->setTooltip("Output level (" + tip + ")");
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
        response.bypassed = output == nullptr || ! output->cabEnabled;

        irName.setButtonText(file.existsAsFile() ? file.getFileNameWithoutExtension()
                             : output == nullptr  ? juce::String("No Output terminal on the sheet")
                             : file != juce::File{} ? file.getFileName() + " (missing)"
                                                    : juce::String("No impulse response"));

        for (auto* button : { &previousIr, &nextIr, &irName, &loadIr })
            button->setEnabled(output != nullptr);

        // The response: the file's magnitude, smoothed to a sixth of an octave, 0 dB its
        // average across the middle of the band. Cached by file + modification time so toggling
        // bypass or revisiting PLAY does not re-read the WAV or re-run the 32k FFT.
        const bool exists = file.existsAsFile();
        const auto stamp = exists ? file.getLastModificationTime() : juce::Time{};

        if (file != analysedCabinetFile || stamp != analysedCabinetStamp)
        {
            analysedCabinetFile = file;
            analysedCabinetStamp = stamp;
            response.levels.clear();
            response.frequencies.clear();

            if (exists)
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
        auto outer = getLocalBounds().reduced(16, 14);
        if (outer.getWidth() > 1320)
            outer = outer.withSizeKeepingCentre(1320, outer.getHeight());

        if (outer.getWidth() < 320 || outer.getHeight() < 320)
            return;

        constexpr int rowGap = 14;
        const int availH = outer.getHeight() - handleRise - rowGap;
        const int headH = juce::jlimit(278, 336, availH * 46 / 100);
        const int headTop = outer.getY() + handleRise;

        // INPUT with CHANNELS under it at the left, OUTPUT at the right: a heading, a crisp
        // LEAN fader, and its editable LEAN readout field below.
        const auto faderBox = [&](juce::Rectangle<int> box, LeanFader* fader, LeanLevelField* readout, HeadingLabel& heading)
        {
            auto content = box.reduced(pad);
            heading.setBounds(content.removeFromTop(ControlStrip::labelHeight));
            content.removeFromTop(8);
            const auto valueArea = content.removeFromBottom(ControlStrip::fieldHeight);
            content.removeFromBottom(8);
            if (fader != nullptr)
                fader->setBounds(content);
            if (readout != nullptr)
                readout->setBounds(valueArea);
        };

        const int channelsHeight = 2 * pad + ControlStrip::labelBand + ControlStrip::fieldHeight;

        inputColumn = { outer.getX(), headTop, column, headH - 10 - channelsHeight };
        channelsColumn = { outer.getX(), inputColumn.getBottom() + 10, column, channelsHeight };
        outputColumn = { outer.getRight() - column, headTop, column, headH };

        faderBox(inputColumn, inputFader.get(), inputReadout.get(), inputHeading);
        faderBox(outputColumn, outputFader.get(), outputReadout.get(), outputHeading);

        {
            auto content = channelsColumn.reduced(pad);
            channelsHeading.setBounds(content.removeFromTop(ControlStrip::labelHeight));
            content.removeFromTop(ControlStrip::labelGap);
            channelsBox.setBounds(content.removeFromTop(ControlStrip::fieldHeight));
        }

        // The amp head between INPUT and OUTPUT, scaled cleanly to headH.
        head = { inputColumn.getRight() + columnGap, headTop,
                 outputColumn.getX() - columnGap - (inputColumn.getRight() + columnGap), headH };

        const int panelH = 172;
        const int grilleTop = 18;
        const int grilleGap = 10;
        const int grilleH = juce::jmax(64, head.getHeight() - grilleTop - grilleGap - panelH - 16);

        grille = head.reduced(20, 0).withTrimmedTop(grilleTop).withHeight(grilleH);
        plate = grille.withSizeKeepingCentre(juce::jmin(400, grille.getWidth() - 40),
                                             juce::jmin(52, grille.getHeight() - 16));
        panel = head.reduced(20, 0).withY(grille.getBottom() + grilleGap).withHeight(panelH);
        foot = panel.withTrimmedTop(panel.getHeight() - 28);
        jack = { panel.getX() + 16, panel.getY() + 40, 30, 30 };

        // STANDBY and POWER at the panel's right.
        {
            const int x = panel.getRight() - 106;
            standbyHeading.setBounds(x, panel.getY() + 16, 90, ControlStrip::labelHeight);
            standby.setBounds(x, panel.getY() + 40, 90, ControlStrip::fieldHeight);
            powerHeading.setBounds(x, panel.getY() + 76, 90, ControlStrip::labelHeight);
            lamp = { x, panel.getY() + 100, 90, ControlStrip::fieldHeight };
        }

        // The circuit's controls, centred in the panel between the jack and STANDBY.
        {
            const int left = jack.getRight() + 20;
            const int right = standbyHeading.getX() - 16;
            const int availW = juce::jmax(0, right - left);
            const int width = juce::jmin(strip.getPreferredWidth(), availW);
            const int height = strip.getPreferredHeight(availW);
            strip.setBounds(left + juce::jmax(0, (availW - width) / 2), panel.getY() + 16,
                            width, height);
        }

        // CABINET IR fills the entire bottom span with a sleek 38px header bar and a
        // full-width, full-height frequency response plot below it.
        cabinet = juce::Rectangle<int>(outer.getX(), head.getBottom() + rowGap, outer.getWidth(),
                                       juce::jmax(180, outer.getBottom() - (head.getBottom() + rowGap)));
        {
            auto inner = cabinet.reduced(1);
            cabinetHeader = inner.removeFromTop(40);

            auto controls = cabinetHeader.reduced(12, 7);
            controls.removeFromLeft(116); // Reserve room for "CABINET IR" title on the left.

            cabinetOn.setBounds(controls.removeFromRight(48));
            controls.removeFromRight(10);
            loadIr.setBounds(controls.removeFromRight(66));
            controls.removeFromRight(8);

            const int navW = juce::jmin(420, juce::jmax(120, controls.getWidth()));
            auto nav = controls.removeFromRight(navW);
            previousIr.setBounds(nav.removeFromLeft(26));
            nextIr.setBounds(nav.removeFromRight(26));
            irName.setBounds(nav.reduced(2, 0));

            inner.removeFromTop(1); // 1px hairline rule painted in paint()
            response.setBounds(inner.reduced(8, 8));
        }
    }

    void PlayPage::paint(juce::Graphics& g)
    {
        g.fillAll(Theme::phPage());

        // INPUT, CHANNELS and OUTPUT's boxes, framed with LEAN's 1px rule.
        for (const auto& box : { inputColumn, channelsColumn, outputColumn })
        {
            g.setColour(Theme::panel());
            g.fillRect(box);
            g.setColour(Theme::phRule());
            g.drawRect(box, 1);
        }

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
            const auto footLabel = file != juce::File{} ? file.getFileName()
                                 : sheetName.isNotEmpty() ? sheetName.toLowerCase() + ".celsch"
                                                          : juce::String("unsaved sheet");
            Ui::text(g, footLabel, foot.toFloat().reduced(16.0f, 0.0f), Ui::mono(7.2f), Theme::phDim());

            juce::String running;
            running << processorRef.oversamplingFactor << juce::String::fromUTF8("\xc3\x97") << " OVERSAMPLED";
            Ui::text(g, running, foot.toFloat().reduced(16.0f, 0.0f), captionFont(), Theme::phDim(),
                     juce::Justification::centredRight);
        }

        // The cabinet's ground, border, header bar, and full-span response plot frame.
        g.setColour(Theme::panel());
        g.fillRect(cabinet);
        g.setColour(Theme::phRule());
        g.drawRect(cabinet, 1);

        g.setColour(Theme::phRule());
        g.fillRect(cabinet.getX() + 1, cabinetHeader.getBottom(), cabinet.getWidth() - 2, 1);

        const auto titleArea = cabinetHeader.reduced(12, 0).withWidth(112).toFloat();
        Ui::text(g, "CABINET IR", titleArea, Ui::spaced(Ui::heavy(8.2f), 2.0f), Theme::phInk(),
                 juce::Justification::centredLeft);

        // The recessed field behind the IR filename button.
        Ui::drawField(g, irName.getBounds().toFloat().expanded(2.0f, 0.0f), false, false);
    }
} // namespace Celine
