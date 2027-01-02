#include "PlayPage.h"

#include "Lean.h"
#include "PluginLookAndFeel.h"
#include <CelineEngine/Components/Finite.h>
#include <CelineUI/EmbeddedAssets.h>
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

        constexpr float plotMinHz = 20.0f;
        constexpr float plotMaxHz = 20000.0f;
        constexpr float plotTopDb = 3.0f;
        constexpr float plotFloorDb = -39.0f;
        constexpr int responsePointCount = 280;
        constexpr double smoothingOctaves = 1.0 / 12.0;

        juce::Font captionFont() { return Ui::spaced(Ui::medium(8.0f), 1.2f); }

        /** The cabinet's response is read at these frequencies, from 20 Hz to 20 kHz. */
        std::vector<float> responseFrequencies()
        {
            std::vector<float> f(responsePointCount);
            const float ratio = plotMaxHz / plotMinHz;
            for (size_t i = 0; i < f.size(); ++i)
                f[i] = plotMinHz * std::pow(ratio, static_cast<float>(i) / static_cast<float>(f.size() - 1));
            return f;
        }

        constexpr std::array<float, 10> gridHz { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 };

        juce::String formatFrequency(float hz)
        {
            if (hz >= 1000.0f)
                return juce::String(hz / 1000.0f, hz >= 10000.0f ? 1 : 2) + " kHz";

            return juce::String(juce::roundToInt(hz)) + " Hz";
        }

        /** Exact fractional-bin power average over [bLo, bHi] with each DFT bin k spanning
            [k - 0.5, k + 0.5), so narrow low-frequency bands never erase bin energy while
            wide high-frequency bands stay O(1) via prefix sums. */
        double averageBandPower(const std::vector<double>& power, const std::vector<double>& prefix,
                                double bLo, double bHi) noexcept
        {
            const int bins = static_cast<int>(power.size());
            if (bins <= 0)
                return 0.0;

            const double uLo = juce::jlimit(0.0, static_cast<double>(bins), bLo + 0.5);
            const double uHi = juce::jlimit(uLo, static_cast<double>(bins), bHi + 0.5);
            const double span = uHi - uLo;

            const int iLo = juce::jlimit(0, bins - 1, static_cast<int>(std::floor(uLo)));
            const int iHi = juce::jlimit(iLo, bins - 1, static_cast<int>(std::floor(uHi)));

            if (iLo == iHi || span <= 1.0e-12)
                return power[static_cast<size_t>(iLo)];

            const double leftPart = (static_cast<double>(iLo + 1) - uLo) * power[static_cast<size_t>(iLo)];
            const double rightPart = (uHi - static_cast<double>(iHi)) * power[static_cast<size_t>(iHi)];
            const double middle = iHi > iLo + 1
                                      ? (prefix[static_cast<size_t>(iHi)] - prefix[static_cast<size_t>(iLo + 1)])
                                      : 0.0;
            return (leftPart + middle + rightPart) / span;
        }
    } // namespace

    //==========================================================================
    PlayPage::CabinetAnalysis PlayPage::analyseImpulseResponse(const float* samples, int numSamples, double sampleRate)
    {
        CabinetAnalysis result;
        const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        result.sampleRate = rate;
        result.durationMs = numSamples > 0 ? static_cast<double>(numSamples) / rate * 1000.0 : 0.0;

        if (samples == nullptr || numSamples <= 0)
        {
            result.silent = true;
            return result;
        }

        constexpr int order = 15;
        constexpr int size = 1 << order;
        const int length = juce::jmin(numSamples, size);

        // Scan finite samples only and normalise before the FFT so extreme IEEE-float values
        // (e.g. FLT_MAX) never overflow into Inf/NaN inside the FFT or power spectrum.
        double peak = 0.0;
        for (int i = 0; i < length; ++i)
            if (CircuitComponents::Finite::isFinite(samples[i]))
                peak = juce::jmax(peak, std::abs(static_cast<double>(samples[i])));

        if (! CircuitComponents::Finite::isFinite(peak) || peak <= 1.0e-12)
        {
            result.silent = true;
            return result;
        }

        const double invPeak = 1.0 / peak;
        std::vector<float> data(static_cast<size_t>(2 * size), 0.0f);
        for (int i = 0; i < length; ++i)
            if (CircuitComponents::Finite::isFinite(samples[i]))
                data[static_cast<size_t>(i)] = static_cast<float>(static_cast<double>(samples[i]) * invPeak);

        juce::dsp::FFT(order).performFrequencyOnlyForwardTransform(data.data(), true);

        constexpr int bins = size / 2 + 1;
        std::vector<double> power(static_cast<size_t>(bins), 0.0);
        std::vector<double> prefix(static_cast<size_t>(bins + 1), 0.0);

        for (int k = 0; k < bins; ++k)
        {
            const double mag = CircuitComponents::Finite::isFinite(data[static_cast<size_t>(k)])
                                   ? static_cast<double>(data[static_cast<size_t>(k)])
                                   : 0.0;
            power[static_cast<size_t>(k)] = mag * mag;
            prefix[static_cast<size_t>(k + 1)] = prefix[static_cast<size_t>(k)] + power[static_cast<size_t>(k)];
        }

        const double binHz = rate / static_cast<double>(size);
        const double halfBand = std::pow(2.0, 0.5 * smoothingOctaves);

        result.frequencies = responseFrequencies();
        result.levelsDb.resize(result.frequencies.size());

        float loudest = -1000.0f;
        float peakHz = result.frequencies.front();

        for (size_t i = 0; i < result.frequencies.size(); ++i)
        {
            const double hz = static_cast<double>(result.frequencies[i]);
            const double avgPower = averageBandPower(power, prefix, hz / halfBand / binHz, hz * halfBand / binHz);
            const double safePower = CircuitComponents::Finite::isFinite(avgPower) ? juce::jmax(1.0e-24, avgPower) : 1.0e-24;
            const float db = static_cast<float>(10.0 * std::log10(safePower));
            result.levelsDb[i] = db;

            if (db > loudest)
            {
                loudest = db;
                peakHz = result.frequencies[i];
            }
        }

        // If the entire 20 Hz - 20 kHz band sits at the noise floor (e.g. a pure DC-only IR
        // with energy strictly in bin 0), report it as silent rather than normalising -240 dB
        // up to a misleading flat 0 dB line.
        if (! CircuitComponents::Finite::isFinite(loudest) || loudest <= -180.0f)
        {
            result.frequencies.clear();
            result.levelsDb.clear();
            result.silent = true;
            return result;
        }

        for (auto& db : result.levelsDb)
            db = CircuitComponents::Finite::isFinite(db) ? (db - loudest) : -240.0f;

        result.peakHz = peakHz;
        return result;
    }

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

    juce::Rectangle<float> PlayPage::ResponsePlot::plotArea() const noexcept
    {
        return getLocalBounds().toFloat().withTrimmedLeft(42.0f).withTrimmedRight(16.0f)
                                         .withTrimmedTop(12.0f).withTrimmedBottom(22.0f);
    }

    void PlayPage::ResponsePlot::mouseMove(const juce::MouseEvent& event)
    {
        if (analysis.levelsDb.empty())
            return;

        const auto area = plotArea();
        if (! area.contains(event.position))
        {
            if (hoveredIndex != -1)
            {
                hoveredIndex = -1;
                repaint();
            }
            return;
        }

        const float proportion = juce::jlimit(0.0f, 1.0f, (event.position.x - area.getX()) / area.getWidth());
        const int idx = juce::jlimit(0, static_cast<int>(analysis.levelsDb.size()) - 1,
                                     juce::roundToInt(proportion * static_cast<float>(analysis.levelsDb.size() - 1)));
        if (idx != hoveredIndex)
        {
            hoveredIndex = idx;
            repaint();
        }
    }

    void PlayPage::ResponsePlot::mouseExit(const juce::MouseEvent&)
    {
        if (hoveredIndex != -1)
        {
            hoveredIndex = -1;
            repaint();
        }
    }

    void PlayPage::ResponsePlot::paint(juce::Graphics& g)
    {
        g.setColour(Theme::phWindow());
        g.fillRect(getLocalBounds());

        const auto area = plotArea();
        if (area.getWidth() < 40.0f || area.getHeight() < 30.0f)
            return;

        const float logSpan = std::log(plotMaxHz / plotMinHz);
        const auto x = [&](float hz) { return area.getX() + area.getWidth() * std::log(hz / plotMinHz) / logSpan; };
        const auto y = [&](float db) { return area.getY() + area.getHeight() * (plotTopDb - db) / (plotTopDb - plotFloorDb); };
        const auto mono = Ui::mono(6.8f);

        for (const float db : { 0.0f, -6.0f, -12.0f, -18.0f, -24.0f, -30.0f, -36.0f })
        {
            const bool zero = juce::approximatelyEqual(db, 0.0f);
            g.setColour(zero ? Theme::phDim().withAlpha(0.42f) : Theme::phRule());
            g.fillRect(area.getX(), std::round(y(db)), area.getWidth(), 1.0f);
            const juce::String label = zero ? juce::String("0 dB") : juce::String(static_cast<int>(db));
            Ui::text(g, label, { 2.0f, y(db) - 6.0f, area.getX() - 8.0f, 12.0f },
                     mono, zero ? Theme::phLabel() : Theme::phDim(), juce::Justification::centredRight);
        }

        for (const float hz : gridHz)
        {
            const float gx = std::round(x(hz));
            g.setColour(Theme::phRule());
            g.fillRect(gx, area.getY(), 1.0f, area.getHeight());
            const juce::String label = hz >= 1000.0f ? juce::String(static_cast<int>(hz / 1000.0f)) + "K"
                                                     : juce::String(static_cast<int>(hz));
            const float lx = juce::jlimit(area.getX() - 8.0f, area.getRight() - 32.0f, gx - 20.0f);
            Ui::text(g, label, { lx, area.getBottom() + 4.0f, 40.0f, 14.0f },
                     mono, Theme::phDim(), juce::Justification::centred);
        }

        g.setColour(Theme::phRule());
        g.drawRect(area, 1.0f);

        if (errorMessage.isNotEmpty())
        {
            const auto box = area.reduced(16.0f, 0.0f);
            Ui::text(g, "IMPULSE RESPONSE ERROR", box.withTrimmedBottom(20.0f),
                     Ui::spaced(Ui::heavy(8.0f), 1.4f), Theme::danger(), juce::Justification::centred);
            Ui::text(g, errorMessage, box.withTrimmedTop(20.0f),
                     Ui::mono(7.4f), Theme::phLabel(), juce::Justification::centred);
            return;
        }

        if (analysis.levelsDb.empty())
        {
            const juce::String msg = hasFile && analysis.silent ? "EMPTY IMPULSE RESPONSE" : "NO IMPULSE RESPONSE LOADED";
            Ui::text(g, msg, area, Ui::spaced(Ui::medium(7.8f), 1.4f), Theme::phDim(), juce::Justification::centred);
            return;
        }

        juce::Path strokePath;
        juce::Path fillPath;
        for (size_t i = 0; i < analysis.levelsDb.size(); ++i)
        {
            const float level = CircuitComponents::Finite::isFinite(analysis.levelsDb[i])
                                    ? analysis.levelsDb[i]
                                    : (plotFloorDb - 4.0f);
            const float clamped = juce::jlimit(plotFloorDb - 4.0f, plotTopDb + 2.0f, level);
            const juce::Point<float> p { x(analysis.frequencies[i]), y(clamped) };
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
        fillPath.lineTo(x(analysis.frequencies.back()), area.getBottom());
        fillPath.closeSubPath();

        g.saveState();
        g.reduceClipRegion(area.toNearestInt());

        const auto curveColour = bypassed ? Theme::phDim().withAlpha(0.55f) : Theme::accent();
        g.setGradientFill(juce::ColourGradient(curveColour.withAlpha(bypassed ? 0.08f : 0.24f), 0.0f, area.getY(),
                                               curveColour.withAlpha(0.01f), 0.0f, area.getBottom(), false));
        g.fillPath(fillPath);

        g.setColour(curveColour);
        g.strokePath(strokePath, juce::PathStrokeType(bypassed ? 1.5f : 2.0f, juce::PathStrokeType::curved));

        // Interactive hover cursor showing frequency and peak-relative magnitude.
        if (juce::isPositiveAndBelow(hoveredIndex, static_cast<int>(analysis.levelsDb.size())))
        {
            const float hz = analysis.frequencies[static_cast<size_t>(hoveredIndex)];
            const float db = analysis.levelsDb[static_cast<size_t>(hoveredIndex)];
            const float cx = x(hz);
            const float cy = juce::jlimit(area.getY(), area.getBottom(), y(db));

            g.setColour(Theme::phDim().withAlpha(0.45f));
            g.fillRect(std::round(cx), area.getY(), 1.0f, area.getHeight());

            g.setColour(curveColour.withAlpha(0.28f));
            g.fillEllipse(cx - 7.0f, cy - 7.0f, 14.0f, 14.0f);
            g.setColour(curveColour);
            g.fillEllipse(cx - 3.5f, cy - 3.5f, 7.0f, 7.0f);

            const juce::String dbText = db >= -0.05f ? juce::String("0.0 dB") : juce::String(db, 1) + " dB";
            const juce::String readout = formatFrequency(hz) + "   " + dbText;
            const auto pillFont = Ui::mono(7.2f);
            const float pillW = std::ceil(juce::GlyphArrangement::getStringWidth(pillFont, readout)) + 16.0f;
            const float pillH = 20.0f;
            const bool cursorOnRight = cx > area.getX() + area.getWidth() * 0.62f;
            const float pillX = cursorOnRight ? (area.getX() + 8.0f) : (area.getRight() - pillW - 8.0f);
            const juce::Rectangle<float> pill(pillX, area.getY() + 6.0f, pillW, pillH);

            g.setColour(Theme::panel().withAlpha(0.92f));
            g.fillRect(pill);
            g.setColour(Theme::phRule());
            g.drawRect(pill, 1.0f);
            Ui::text(g, readout, pill, pillFont, Theme::phInk(), juce::Justification::centred);
        }
        else if (bypassed)
        {
            Ui::text(g, "CABINET BYPASSED", area.withTrimmedRight(8.0f).withTrimmedTop(5.0f).withHeight(14.0f),
                     Ui::spaced(Ui::medium(7.0f), 1.2f), Theme::phDim(), juce::Justification::centredRight);
        }
        else
        {
            juce::String info;
            info << "PEAK " << formatFrequency(analysis.peakHz).toUpperCase()
                 << juce::String::fromUTF8("  \xc2\xb7  ")
                 << juce::String(analysis.sampleRate / 1000.0, std::fmod(analysis.sampleRate, 1000.0) < 1.0 ? 0 : 1) << " KHZ"
                 << juce::String::fromUTF8("  \xc2\xb7  ")
                 << juce::String(analysis.durationMs, analysis.durationMs >= 100.0 ? 0 : 1) << " MS";
            Ui::text(g, info, area.withTrimmedRight(8.0f).withTrimmedTop(5.0f).withHeight(14.0f),
                     Ui::spaced(Ui::medium(6.8f), 1.0f), Theme::phDim(), juce::Justification::centredRight);
        }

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
        channelsBox.setTooltip("Channel selector. Stereo is twice as computationally heavy");
        addAndMakeVisible(channelsBox);
        channelsAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processorRef.apvts,
                                                                                                       "channels", channelsBox);

        ControlStrip::populateOversamplingBox(oversamplingBox);
        oversamplingBox.onChange = [this]
        {
            if (onOversamplingChanged)
                onOversamplingChanged(ControlStrip::oversamplingFactorForId(oversamplingBox.getSelectedId()));
        };
        addAndMakeVisible(oversamplingBox);

        standby.setWantsKeyboardFocus(false);
        standby.setTooltip("Standby bypasses the amp, as the power button does");
        standby.onStateChange = [this]
        {
            lastStandbyState = standby.getToggleState();
            repaint(lamp.expanded(8));
        };
        addAndMakeVisible(standby);
        standbyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processorRef.apvts,
                                                                                                    "bypass", standby);
        lastStandbyState = standby.getToggleState();

        for (auto* heading : { &inputHeading, &outputHeading, &channelsHeading, &oversamplingHeading, &standbyHeading, &powerHeading })
            addAndMakeVisible(heading);

        // The cabinet: the Output terminal's own switch and file.
        cabinetOn.getProperties().set(pillSwitchProperty, true);
        cabinetOn.setWantsKeyboardFocus(false);
        cabinetOn.setTooltip("The speaker cabinet: the impulse response the sheet's Output terminal names");
        cabinetOn.onClick = [this]
        {
            if (auto* output = outputTerminal())
            {
                output->cabEnabled = cabinetOn.getToggleState();
                if (onCabinetChanged)
                {
                    onCabinetChanged();
                    return;
                }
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

        syncOversampling();
        refreshControls();
        refreshCabinet();
    }

    PlayPage::~PlayPage() = default;

    void PlayPage::syncOversampling()
    {
        oversamplingBox.setSelectedId(ControlStrip::oversamplingIdForFactor(processorRef.oversamplingFactor),
                                      juce::dontSendNotification);
        repaint(foot);
    }

    void PlayPage::syncToggles()
    {
        strip.syncToggles();

        const bool nowStandby = standby.getToggleState();
        if (nowStandby != lastStandbyState)
        {
            lastStandbyState = nowStandby;
            standby.repaint();
            repaint(lamp.expanded(8));
        }
    }

    void PlayPage::refreshControls(bool forceAdoptFromSchematic)
    {
        strip.refresh(forceAdoptFromSchematic);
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

    void PlayPage::refreshNoticeIcon()
    {
        noticeIcon = Assets::drawable("terminal-solid-full.svg");
        if (noticeIcon != nullptr)
            Assets::tint(*noticeIcon, buildFailed ? Theme::error() : Theme::warning());
    }

    void PlayPage::setBuildNotice(bool failed, bool pending, const juce::String& detail)
    {
        if (buildFailed == failed && buildPending == pending && buildNoticeDetail == detail)
            return;

        const bool visibilityChanged = (buildFailed || buildPending) != (failed || pending);
        buildFailed = failed;
        buildPending = pending;
        buildNoticeDetail = detail;

        if (buildFailed || buildPending)
            refreshNoticeIcon();
        else
            noticeIcon.reset();

        if (visibilityChanged || buildFailed || buildPending)
            resized();
        repaint();
    }

    juce::String PlayPage::oversamplingFooterText(int factor)
    {
        return factor <= 1 ? juce::String("NO OVERSAMPLING")
                           : juce::String(factor) + "x OVERSAMPLING";
    }

    void PlayPage::lookAndFeelChanged()
    {
        if (buildFailed || buildPending)
            refreshNoticeIcon();
        repaint();
    }

    void PlayPage::drawBuildNoticeCard(juce::Graphics& g, juce::Rectangle<int> area) const
    {
        if ((! buildFailed && ! buildPending) || area.isEmpty())
            return;

        const auto statusCol = buildFailed ? Theme::error() : Theme::warning();
        const juce::String headline = buildFailed ? "Circuit last failed to build"
                                                  : "Circuit was modified since last build";
        const juce::String detail = buildNoticeDetail.isNotEmpty()
                                        ? buildNoticeDetail
                                        : (buildFailed ? "Still using the previous build. Fix the circuit and click Rebuild."
                                                       : "Click Rebuild to apply changes here.");

        const auto card = area.toFloat();
        const float radius = Theme::consoleCornerRadius;

        g.setColour(Theme::panel());
        g.fillRoundedRectangle(card, radius);
        g.setColour(statusCol.withAlpha(0.55f));
        g.drawRoundedRectangle(card.reduced(0.5f), radius, 1.0f);
        g.setColour(statusCol);
        g.fillRect(card.getX() + 1.0f, card.getY() + 1.0f, 2.0f, card.getHeight() - 2.0f);

        if (noticeIcon != nullptr)
        {
            noticeIcon->drawWithin(g, juce::Rectangle<float>(card.getX() + 12.0f, card.getY() + 14.0f, 14.0f, 14.0f),
                                   juce::RectanglePlacement::centred, 1.0f);
        }

        auto textBox = area.withTrimmedLeft(34).withTrimmedRight(12).reduced(0, 7);
        g.setFont(Ui::bold(8.4f));
        g.setColour(statusCol);
        g.drawText(headline, textBox.removeFromTop(17), juce::Justification::centredLeft, true);

        textBox.removeFromTop(2);
        juce::AttributedString wrapped;
        wrapped.append(detail, Ui::medium(7.4f), Theme::phInk().withAlpha(0.76f));
        juce::TextLayout layout;
        layout.createLayout(wrapped, static_cast<float>(juce::jmax(1, textBox.getWidth())));
        layout.draw(g, textBox.toFloat());
    }

    void PlayPage::applyLevelReadouts(bool inDbu)
    {
        ControlStrip::configureLevelReadout(inputReadout.get(), true, inDbu);
        ControlStrip::configureLevelReadout(outputReadout.get(), false, inDbu);

        if (inputFader != nullptr)
            inputFader->setTooltip(ControlStrip::levelTooltip(true, inDbu));
        if (outputFader != nullptr)
            outputFader->setTooltip(ControlStrip::levelTooltip(false, inDbu));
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

    void PlayPage::refreshCabinet(const juce::String& errorMessage)
    {
        const auto* output = outputTerminal();
        const auto file = cabinetFile();

        cabinetOn.setEnabled(output != nullptr);
        cabinetOn.setToggleState(output != nullptr && output->cabEnabled, juce::dontSendNotification);
        response.bypassed = output == nullptr || ! output->cabEnabled;
        response.errorMessage = errorMessage;

        irName.setButtonText(file.existsAsFile() ? file.getFileNameWithoutExtension()
                             : output == nullptr  ? juce::String("No Output terminal on the sheet")
                             : file != juce::File{} ? file.getFileName() + " (missing)"
                                                    : juce::String("No impulse response"));

        for (auto* button : { &previousIr, &nextIr, &irName, &loadIr })
            button->setEnabled(output != nullptr);

        // The response: the file's magnitude, smoothed to a twelfth of an octave, 0 dB its
        // peak across 20 Hz to 20 kHz. Deferred while PlayPage is hidden so preset loads and
        // undo/redo on DESIGN do not block the UI thread reading WAVs until PLAY is opened.
        cabinetPlotDirty = true;
        if (isVisible())
            analyseCabinetPlotIfNeeded();

        response.repaint();
        repaint();
    }

    void PlayPage::visibilityChanged()
    {
        if (isVisible() && cabinetPlotDirty)
            analyseCabinetPlotIfNeeded();
    }

    void PlayPage::analyseCabinetPlotIfNeeded()
    {
        cabinetPlotDirty = false;
        const auto file = cabinetFile();
        const bool exists = file.existsAsFile();
        const auto stamp = exists ? file.getLastModificationTime() : juce::Time{};
        const auto size = exists ? file.getSize() : -1;
        const auto revision = processorRef.getCabinetRevision();

        if (file != analysedCabinetFile || stamp != analysedCabinetStamp || size != analysedCabinetSize
            || revision != analysedCabinetRevision || response.errorMessage.isNotEmpty())
        {
            analysedCabinetFile = response.errorMessage.isEmpty() ? file : juce::File{};
            analysedCabinetStamp = stamp;
            analysedCabinetSize = size;
            analysedCabinetRevision = revision;
            response.analysis = {};
            response.hasFile = exists;
            response.hoveredIndex = -1;

            if (exists && response.errorMessage.isEmpty())
            {
                juce::AudioFormatManager formats;
                formats.registerBasicFormats();

                if (std::unique_ptr<juce::AudioFormatReader> reader { formats.createReaderFor(file) })
                {
                    constexpr int maxSamples = 1 << 15;
                    const int length = static_cast<int>(juce::jmin<juce::int64>(reader->lengthInSamples, maxSamples));

                    juce::AudioBuffer<float> buffer(1, juce::jmax(1, length));
                    buffer.clear();
                    if (length > 0 && reader->read(&buffer, 0, length, 0, true, true))
                        response.analysis = analyseImpulseResponse(buffer.getReadPointer(0), length, reader->sampleRate);
                    else
                        response.analysis.silent = true;
                }
            }
        }

        response.repaint();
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
        const int next = index < 0
                             ? (direction >= 0 ? 0 : files.size() - 1)
                             : (index + direction + files.size()) % files.size();

        output->cabFile = files[next].getFullPathName();
        output->cabEnabled = true;

        if (onCabinetChanged)
            onCabinetChanged();
        else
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
                {
                    safe->onCabinetChanged();
                    return;
                }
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

        buildNoticeArea = {};
        if (buildFailed || buildPending)
        {
            const juce::String detail = buildNoticeDetail.isNotEmpty()
                                            ? buildNoticeDetail
                                            : (buildFailed ? "Still using the previous build. Fix the circuit and click Rebuild."
                                                           : "Click Rebuild to apply changes here.");
            const float textW = static_cast<float>(juce::jmax(120, outer.getWidth() - 46));
            juce::AttributedString wrapped;
            wrapped.append(detail, Ui::medium(7.4f));
            juce::TextLayout layout;
            layout.createLayout(wrapped, textW);

            const int detailH = juce::jmax(15, juce::roundToInt(std::ceil(layout.getHeight())));
            const int noticeH = juce::jlimit(46, 92, 7 + 17 + 2 + detailH + 7);
            buildNoticeArea = outer.removeFromTop(noticeH);
            outer.removeFromTop(10);
        }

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
        outputColumn = { outer.getRight() - column, headTop, column, headH - 10 - channelsHeight };
        oversamplingColumn = { outer.getRight() - column, outputColumn.getBottom() + 10, column, channelsHeight };

        faderBox(inputColumn, inputFader.get(), inputReadout.get(), inputHeading);
        faderBox(outputColumn, outputFader.get(), outputReadout.get(), outputHeading);

        const auto comboBox = [](juce::Rectangle<int> box, juce::ComboBox& combo, HeadingLabel& heading)
        {
            auto content = box.reduced(pad);
            heading.setBounds(content.removeFromTop(ControlStrip::labelHeight));
            content.removeFromTop(ControlStrip::labelGap);
            combo.setBounds(content.removeFromTop(ControlStrip::fieldHeight));
        };

        comboBox(channelsColumn, channelsBox, channelsHeading);
        comboBox(oversamplingColumn, oversamplingBox, oversamplingHeading);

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

        drawBuildNoticeCard(g, buildNoticeArea);

        // INPUT, CHANNELS, OUTPUT and OVERSAMPLING boxes, framed with LEAN's 1px rule.
        for (const auto& box : { inputColumn, channelsColumn, outputColumn, oversamplingColumn })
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

            // POWER: lit while the amp plays. Bulb sits 5 px inside `lamp` so its 5 px glow
            // halo stays completely inside `lamp` and repaints cleanly without leaving residue.
            const bool playing = ! standby.getToggleState();
            const auto bulb = juce::Rectangle<float>(14.0f, 14.0f).withPosition(
                static_cast<float>(lamp.getX()) + 5.0f, static_cast<float>(lamp.getCentreY()) - 7.0f);

            if (playing)
            {
                g.setColour(Theme::accent().withAlpha(0.24f));
                g.fillEllipse(bulb.expanded(5.0f));
                g.setColour(Theme::accent().withAlpha(0.45f));
                g.fillEllipse(bulb.expanded(2.0f));
                g.setColour(Theme::accent());
                g.fillEllipse(bulb);
                g.setColour(juce::Colours::white.withAlpha(0.50f));
                g.fillEllipse(bulb.getX() + 3.0f, bulb.getY() + 2.5f, 3.5f, 3.5f);
            }
            else
            {
                g.setColour(Theme::phWindow());
                g.fillEllipse(bulb);
                g.setColour(Theme::phRule());
                g.drawEllipse(bulb.reduced(0.6f), 1.2f);
            }

            Ui::text(g, playing ? "ON" : "OFF", lamp.toFloat().withTrimmedLeft(28.0f), Ui::mono(7.2f),
                     playing ? Theme::phInk() : Theme::phDim());

            // The panel's foot: the sheet it is, and how it runs.
            g.setColour(Theme::phRule());
            g.fillRect(foot.getX(), foot.getY(), foot.getWidth(), 1);
            const auto file = processorRef.presetFile;
            const auto footLabel = file != juce::File{} ? file.getFileName()
                                 : sheetName.isNotEmpty() ? sheetName.toLowerCase() + ".celsch"
                                                          : juce::String("unsaved sheet");
            Ui::text(g, footLabel, foot.toFloat().reduced(16.0f, 0.0f), Ui::mono(7.2f), Theme::phDim());

            Ui::text(g, oversamplingFooterText(processorRef.oversamplingFactor),
                     foot.toFloat().reduced(16.0f, 0.0f), captionFont(), Theme::phDim(),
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
