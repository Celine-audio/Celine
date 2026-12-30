#include "RenderPage.h"

#include "KnobPositions.h"
#include "PluginLookAndFeel.h"

#include <CelineUI/Theme.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>

namespace Celine
{
    namespace
    {
        juce::String formatDuration (double seconds)
        {
            if (! std::isfinite (seconds) || seconds < 0.0)
                return "--";

            const int totalTenths = juce::roundToInt (seconds * 10.0);
            const int mins = totalTenths / 600;
            const double rem = static_cast<double> (totalTenths % 600) / 10.0;

            if (mins > 0)
            {
                const int whole = static_cast<int> (rem);
                const int tenth = juce::roundToInt ((rem - static_cast<double> (whole)) * 10.0);
                return juce::String (mins) + ":" + (whole < 10 ? "0" : "") + juce::String (whole)
                     + "." + juce::String (tenth);
            }

            return juce::String (seconds, 1) + " S";
        }

        juce::String formatRate (double hz)
        {
            if (! std::isfinite (hz) || hz <= 0.0)
                return "--";

            const double khz = hz / 1000.0;
            const bool wholeKhz = std::abs (khz - std::round (khz)) < 0.01;
            return juce::String (khz, wholeKhz ? 0 : 1) + " KHZ";
        }

        juce::String formatPeakDb (float db)
        {
            if (! std::isfinite (db) || db <= -120.0f)
                return "-INF";

            return (db > 0.05f ? "+" : "") + juce::String (db, 1);
        }

        juce::String formatLinearPeakDb (float linear)
        {
            if (! std::isfinite (linear) || linear <= 1.0e-6f)
                return "-INF DBFS";

            const float db = 20.0f * std::log10 (linear);
            return formatPeakDb (db) + " DBFS";
        }

        int oversamplingIndexOf (int factor) noexcept
        {
            const auto& factors = OfflineRender::oversamplingFactors;
            for (size_t i = 0; i < factors.size(); ++i)
                if (factors[i] == factor)
                    return static_cast<int> (i);
            return 2; // 4x default
        }

        int sampleRateIndexOf (double rate) noexcept
        {
            const auto& rates = OfflineRender::sampleRateChoices;
            for (size_t i = 0; i < rates.size(); ++i)
                if (std::abs (rates[i] - rate) < 1.0)
                    return static_cast<int> (i);
            return 0;
        }

        juce::String supportedAudioWildcards()
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            return formats.getWildcardForAllFormats();
        }

        bool isSupportedAudioExtension (const juce::File& file)
        {
            const auto ext = file.getFileExtension().toLowerCase();
            return ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac"
                || ext == ".ogg" || ext == ".mp3" || ext == ".m4a" || ext == ".caf";
        }
    } // namespace

    //==========================================================================
    struct RenderPage::InspectWorker : juce::Thread
    {
        InspectWorker (RenderPage& p, uint64_t gen, juce::File f)
            : juce::Thread ("Celine render inspect"), page (&p), generation (gen), file (std::move (f))
        {
        }

        void run() override
        {
            auto info = std::make_shared<const OfflineRender::SourceInfo> (
                OfflineRender::inspectAudioFile (file, [this] { return threadShouldExit(); }));

            if (threadShouldExit())
                return;

            juce::MessageManager::callAsync ([safe = page, parsed = std::move (info), gen = generation]
            {
                if (safe != nullptr)
                    safe->inspectFinished (parsed, gen);
            });
        }

        juce::Component::SafePointer<RenderPage> page;
        uint64_t generation;
        juce::File file;
    };

    //==========================================================================
    struct RenderPage::RenderWorker : juce::Thread
    {
        RenderWorker (RenderPage& p,
                      uint64_t gen,
                      uint32_t buildCount,
                      std::unique_ptr<SchematicModel::Schematic> sheet,
                      juce::File inFile,
                      juce::File outFile,
                      OfflineRender::Settings set)
            : juce::Thread ("Celine offline render"),
              page (&p),
              progress (&p.renderProgress),
              live (&p.liveOverview),
              generation (gen),
              builtCount (buildCount),
              schematic (std::move (sheet)),
              inputFile (std::move (inFile)),
              outputFile (std::move (outFile)),
              settings (set)
        {
        }

        void run() override
        {
            auto raw = OfflineRender::render (*schematic, {}, inputFile, outputFile, settings,
                                              progress, [this] { return threadShouldExit(); }, live);
            raw.builtCount = builtCount;

            auto result = std::make_shared<const OfflineRender::Result> (std::move (raw));

            juce::MessageManager::callAsync ([safe = page, rendered = std::move (result), gen = generation]
            {
                if (safe != nullptr)
                    safe->renderFinished (rendered, gen);
            });
        }

        juce::Component::SafePointer<RenderPage> page;
        std::atomic<float>* progress;
        OfflineRender::LiveOverview* live;
        uint64_t generation;
        uint32_t builtCount;
        std::unique_ptr<SchematicModel::Schematic> schematic;
        juce::File inputFile, outputFile;
        OfflineRender::Settings settings;
    };

    //==========================================================================
    RenderPage::RenderPage (PluginProcessor& p) : processorRef (p)
    {
        setWantsKeyboardFocus (false);
        setOpaque (true);

        // Top-bar primary RENDER / CANCEL button matching TestPage's RUN button.
        renderButton.getProperties().set (primaryButtonProperty, true);
        renderButton.setColour (juce::TextButton::buttonColourId, Theme::accent());
        renderButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        renderButton.setWantsKeyboardFocus (false);
        renderButton.onClick = [this]
        {
            if (isRendering())
                cancelRender();
            else
                browseAndRender();
        };
        addAndMakeVisible (renderButton);

        revealButton.setWantsKeyboardFocus (false);
        revealButton.setTooltip ("Show the rendered audio file in Finder / Explorer");
        revealButton.onClick = [this]
        {
            const auto& last = processorRef.renderState.lastResult;
            if (last != nullptr && last->ok() && last->outputFile.existsAsFile())
                last->outputFile.revealToUser();
        };
        addChildComponent (revealButton);

        // Source load button + centered drop-zone CTA button.
        loadButton.setWantsKeyboardFocus (false);
        loadButton.setTooltip ("Choose an audio file to render through the current circuit");
        loadButton.onClick = [this] { browseForInputFile(); };
        addAndMakeVisible (loadButton);

        dropChooseButton.setWantsKeyboardFocus (false);
        dropChooseButton.setTooltip ("Choose an audio file (WAV, AIFF, FLAC, OGG, MP3)");
        dropChooseButton.onClick = [this] { browseForInputFile(); };
        addChildComponent (dropChooseButton);

        // Format selector (sorted alphabetically; item ids stay enum index + 1).
        formatBox.setWantsKeyboardFocus (false);
        formatBox.getProperties().set (inspectorFieldProperty, true);
        formatBox.setTooltip ("Output audio file format and bit depth");
        {
            const auto& formats = OfflineRender::allFormats();
            std::vector<size_t> order (formats.size());
            for (size_t i = 0; i < order.size(); ++i)
                order[i] = i;

            std::sort (order.begin(), order.end(), [&formats] (size_t a, size_t b)
            {
                return juce::String (formats[a].label).compareNatural (formats[b].label) < 0;
            });

            for (const size_t i : order)
                formatBox.addItem (formats[i].label, static_cast<int> (i) + 1);
        }
        formatBox.onChange = [this]
        {
            const int id = formatBox.getSelectedId();
            if (id >= 1 && id <= OfflineRender::numOutputFormats)
            {
                processorRef.renderState.settings.format = static_cast<OfflineRender::OutputFormat> (id - 1);
                refreshStatus();
                repaint();
            }
        };
        addAndMakeVisible (formatBox);

        // Sample rate selector.
        sampleRateBox.setWantsKeyboardFocus (false);
        sampleRateBox.getProperties().set (inspectorFieldProperty, true);
        sampleRateBox.setTooltip ("Output sample rate (Match input avoids resampling)");
        sampleRateBox.addItem ("Match input", 1);
        sampleRateBox.addItem ("44.1 kHz", 2);
        sampleRateBox.addItem ("48 kHz", 3);
        sampleRateBox.addItem ("88.2 kHz", 4);
        sampleRateBox.addItem ("96 kHz", 5);
        sampleRateBox.addItem ("192 kHz", 6);
        sampleRateBox.onChange = [this]
        {
            const int idx = sampleRateBox.getSelectedId() - 1;
            if (idx >= 0 && idx < static_cast<int> (OfflineRender::sampleRateChoices.size()))
            {
                processorRef.renderState.settings.targetSampleRate = OfflineRender::sampleRateChoices[static_cast<size_t> (idx)];
                refreshStatus();
                repaint();
            }
        };
        addAndMakeVisible (sampleRateBox);

        // Oversampling segments: 1X | 2X | 4X | 8X | 16X
        oversamplingSegments.setOptions ({ "1X", "2X", "4X", "8X", "16X" });
        oversamplingSegments.setOptionTooltips ({
            "1x (no oversampling, fastest)",
            "2x oversampling",
            "4x oversampling (balanced quality and speed)",
            "8x oversampling (high accuracy)",
            "16x oversampling (maximum antialiasing)"
        });
        oversamplingSegments.setStyle (true, 7.6f);
        oversamplingSegments.onSelect = [this] (int index)
        {
            if (index >= 0 && index < static_cast<int> (OfflineRender::oversamplingFactors.size()))
            {
                processorRef.renderState.settings.oversamplingFactor = OfflineRender::oversamplingFactors[static_cast<size_t> (index)];
                oversamplingSegments.setSelected (index);
                refreshStatus();
                repaint();
            }
        };
        addAndMakeVisible (oversamplingSegments);

        // Channel layout segments: L | R | L+R | STEREO
        channelSegments.setOptions ({ "L", "R", "L+R", "STEREO" });
        channelSegments.setOptionTooltips ({
            "Process the left input channel and render a mono file",
            "Process the right input channel and render a mono file",
            "Sum left and right to mono, process, and render a mono file",
            "Process left and right independently and render a stereo file"
        });
        channelSegments.setStyle (true, 7.4f);
        channelSegments.onSelect = [this] (int index)
        {
            if (index >= 0 && index < OfflineRender::numChannelLayouts)
            {
                processorRef.renderState.settings.channelLayout = static_cast<OfflineRender::ChannelLayout> (index);
                channelSegments.setSelected (index);
                refreshStatus();
                repaint();
            }
        };
        addAndMakeVisible (channelSegments);

        // Tail duration box (0.0 s / off by default).
        tailBox.setRange (0.0f, 5.0f, 0.0f, 1, "S");
        tailBox.setTooltip ("Extra silence processed after the input ends (0.0 s = off)");
        tailBox.onChange = [this] (float v)
        {
            processorRef.renderState.settings.tailSeconds = static_cast<double> (v);
            repaint();
        };
        addAndMakeVisible (tailBox);

        // Gains toggle.
        gainsToggle.setGlyph ("ON");
        gainsToggle.setClickingTogglesState (true);
        gainsToggle.setWantsKeyboardFocus (false);
        gainsToggle.setTooltip ("Apply the plugin's current INPUT and OUTPUT gain settings during offline rendering");
        gainsToggle.onClick = [this]
        {
            const bool on = gainsToggle.getToggleState();
            processorRef.renderState.settings.applyGains = on;
            gainsToggle.setGlyph (on ? "ON" : "OFF");
            repaint();
        };
        addAndMakeVisible (gainsToggle);

        // Cabinet IR toggle.
        cabinetToggle.setGlyph ("ON");
        cabinetToggle.setClickingTogglesState (true);
        cabinetToggle.setWantsKeyboardFocus (false);
        cabinetToggle.onClick = [this]
        {
            const bool on = cabinetToggle.getToggleState();
            processorRef.renderState.settings.includeCabinet = on;
            cabinetToggle.setGlyph (on ? "ON" : "OFF");
            repaint();
        };
        addAndMakeVisible (cabinetToggle);

        syncControlsFromState();
        refreshCabinetToggle();
        refreshActionStates();
        refreshStatus();
    }

    void RenderPage::lookAndFeelChanged()
    {
        refreshActionStates();
        repaint();
    }

    RenderPage::~RenderPage()
    {
        stop();
    }

    //==========================================================================
    void RenderPage::stop()
    {
        stopTimer();
        fileChooser.reset();

        if (inspectWorker != nullptr)
        {
            inspectWorker->stopThread (4000);
            inspectWorker.reset();
        }

        if (renderWorker != nullptr)
        {
            renderWorker->stopThread (4000);
            renderWorker.reset();
        }
    }

    void RenderPage::sheetChanged()
    {
        refreshCabinetToggle();
        refreshStatus();
        repaint();
    }

    void RenderPage::triggerLaunchAnimation()
    {
        launchTween.setTarget (0.0f, false);
        launchTween.setTarget (1.0f, isShowing());
        if (launchTween.isMoving() && ! isTimerRunning())
            startTimerHz (60);
        repaint();
    }

    void RenderPage::visibilityChanged()
    {
        if (! isVisible())
        {
            if (! isRendering() && ! isLoadingFile())
                stopTimer();
        }
        else
        {
            refreshCabinetToggle();
            refreshActionStates();
            refreshStatus();

            if (isRendering() || isLoadingFile() || launchTween.isMoving()
                || inputRevealTween.isMoving() || outputRevealTween.isMoving() || dropHoverTween.isMoving())
                startTimerHz (60);
        }
    }

    //==========================================================================
    void RenderPage::syncControlsFromState()
    {
        const auto& s = processorRef.renderState.settings;
        formatBox.setSelectedId (static_cast<int> (s.format) + 1, juce::dontSendNotification);
        sampleRateBox.setSelectedId (sampleRateIndexOf (s.targetSampleRate) + 1, juce::dontSendNotification);
        oversamplingSegments.setSelected (oversamplingIndexOf (s.oversamplingFactor));
        channelSegments.setSelected (static_cast<int> (s.channelLayout));
        tailBox.setValue (static_cast<float> (s.tailSeconds));

        gainsToggle.setToggleState (s.applyGains, juce::dontSendNotification);
        gainsToggle.setGlyph (s.applyGains ? "ON" : "OFF");

        cabinetToggle.setToggleState (s.includeCabinet, juce::dontSendNotification);
        cabinetToggle.setGlyph (s.includeCabinet ? "ON" : "OFF");
    }

    bool RenderPage::hasActiveCabinet (juce::String* filenameOut) const
    {
        for (const auto& element : processorRef.getSchematic().getElements())
        {
            if (element.type == SchematicModel::ElementType::Output)
            {
                if (element.cabEnabled && element.cabFile.isNotEmpty())
                {
                    if (filenameOut != nullptr)
                        *filenameOut = juce::File (element.cabFile).getFileName();
                    return true;
                }
                break;
            }
        }
        return false;
    }

    void RenderPage::refreshCabinetToggle()
    {
        cabinetFileName.clear();
        cabinetAvailable = hasActiveCabinet (&cabinetFileName);
        cabinetToggle.setDimmed (! cabinetAvailable);
        cabinetToggle.setEnabled (! isRendering() && cabinetAvailable);
        if (! cabinetAvailable)
        {
            cabinetToggle.setToggleState (false, juce::dontSendNotification);
            cabinetToggle.setGlyph ("NONE");
        }
        else
        {
            const bool on = processorRef.renderState.settings.includeCabinet;
            cabinetToggle.setToggleState (on, juce::dontSendNotification);
            cabinetToggle.setGlyph (on ? "ON" : "OFF");
        }
        cabinetToggle.setTooltip (cabinetAvailable
                                      ? ("Convolve the rendered output with cabinet IR: " + cabinetFileName)
                                      : "No cabinet IR is currently enabled on the Output terminal");
    }

    void RenderPage::refreshActionStates()
    {
        const bool rendering = isRendering();
        const bool loading = isLoadingFile();
        const auto& source = processorRef.renderState.source;
        const bool hasSource = source != nullptr && source->ok();
        const auto& last = processorRef.renderState.lastResult;
        const bool hasOutputFile = ! rendering && last != nullptr && last->ok() && last->outputFile.existsAsFile();

        renderButton.setButtonText (rendering ? "CANCEL" : "RENDER");
        renderButton.setColour (juce::TextButton::buttonColourId,
                                rendering ? Theme::danger() : Theme::accent());
        renderButton.setEnabled (rendering || (hasSource && ! loading));
        renderButton.setTooltip (rendering   ? "Cancel the active offline render"
                                 : hasSource ? "Choose destination and render audio through the current circuit"
                                             : "Load an audio file first to enable rendering");

        loadButton.setButtonText (hasSource ? "CHANGE FILE" : "LOAD AUDIO FILE");
        loadButton.setEnabled (! rendering);

        dropChooseButton.setVisible (! hasSource && ! loading);
        revealButton.setVisible (hasOutputFile);

        const bool editable = ! rendering;
        formatBox.setEnabled (editable);
        sampleRateBox.setEnabled (editable);
        oversamplingSegments.setLocked (! editable);
        channelSegments.setLocked (! editable);
        tailBox.setEnabled (editable);
        gainsToggle.setEnabled (editable);
        cabinetToggle.setEnabled (editable && cabinetAvailable);
    }

    void RenderPage::refreshStatus()
    {
        statusTone = StatusTone::normal;

        if (isRendering())
        {
            const int pct = juce::roundToInt (renderProgress.load (std::memory_order_relaxed) * 100.0f);
            const double elapsed = (juce::Time::getMillisecondCounterHiRes() - renderStartMs) / 1000.0;
            status = "RENDERING " + juce::String (pct) + "%  |  " + juce::String (elapsed, 1) + " S";
            return;
        }

        if (isLoadingFile())
        {
            status = "LOADING AUDIO FILE...";
            return;
        }

        const auto& source = processorRef.renderState.source;
        if (source != nullptr && ! source->ok() && source->error.isNotEmpty())
        {
            status = source->error.toUpperCase();
            statusTone = StatusTone::danger;
            return;
        }

        const auto& last = processorRef.renderState.lastResult;
        if (last != nullptr)
        {
            if (last->error.isNotEmpty())
            {
                status = last->error.toUpperCase();
                statusTone = StatusTone::danger;
                return;
            }

            if (last->cancelled)
            {
                status = "RENDER CANCELLED";
                return;
            }

            if (last->ok())
            {
                juce::StringArray parts;
                parts.add ("SAVED " + last->outputFile.getFileName().toUpperCase());
                if (last->elapsedSeconds > 0.001)
                {
                    const double rt = last->durationSeconds / last->elapsedSeconds;
                    parts.add (juce::String (rt, 1) + "X RT");
                }
                parts.add ("PEAK " + formatPeakDb (last->peakDb) + " DBFS");
                if (last->peakOverZero)
                {
                    parts.add (last->clipped ? "CLIPPED" : "OVER 0 DBFS");
                    statusTone = StatusTone::danger;
                }
                else if (last->heldSamples > 0)
                {
                    parts.add (juce::String (last->heldSamples) + " HELD");
                    statusTone = StatusTone::warning;
                }
                else if (last->cabinetWarning.isNotEmpty())
                {
                    parts.add ("NO CABINET");
                    statusTone = StatusTone::warning;
                }
                status = parts.joinIntoString ("  |  ");
                return;
            }
        }

        if (source != nullptr && source->ok())
        {
            status = source->file.getFileName().toUpperCase() + "  |  " + outputSpecSummary();
            return;
        }

        status.clear();
    }

    juce::String RenderPage::channelRoutingSummary() const
    {
        const auto& source = processorRef.renderState.source;
        const bool monoIn = source != nullptr && source->ok() && source->numChannels == 1;

        switch (processorRef.renderState.settings.channelLayout)
        {
            case OfflineRender::ChannelLayout::left:
                return "1 CH MONO  <-  INPUT L";

            case OfflineRender::ChannelLayout::right:
                return monoIn ? "1 CH MONO  <-  INPUT CH 1 (MONO)" : "1 CH MONO  <-  INPUT R";

            case OfflineRender::ChannelLayout::monoSum:
                return monoIn ? "1 CH MONO  <-  INPUT CH 1" : "1 CH MONO  <-  (L + R) / 2";

            case OfflineRender::ChannelLayout::stereo:
                return monoIn ? "2 CH STEREO  <-  DUPLICATED MONO" : "2 CH STEREO  <-  INPUT L & R";
        }
        return {};
    }

    juce::String RenderPage::outputSpecSummary() const
    {
        const auto& s = processorRef.renderState.settings;
        const auto& spec = OfflineRender::formatSpec (s.format);
        const auto& source = processorRef.renderState.source;
        const double rate = s.targetSampleRate > 0.0
                                ? s.targetSampleRate
                                : (source != nullptr && source->ok() ? source->sampleRate : 0.0);

        juce::StringArray parts;
        parts.add (spec.shortLabel);
        if (rate > 0.0)
            parts.add (formatRate (rate));
        parts.add (juce::String (s.oversamplingFactor) + "X OS");
        parts.add (s.channelLayout == OfflineRender::ChannelLayout::stereo ? "STEREO" : "MONO");
        return parts.joinIntoString ("  |  ");
    }

    //==========================================================================
    void RenderPage::browseForInputFile()
    {
        if (isRendering())
            return;

        const auto startDir = processorRef.renderState.source != nullptr
                                  && processorRef.renderState.source->file.existsAsFile()
                                  ? processorRef.renderState.source->file.getParentDirectory()
                                  : juce::File::getSpecialLocation (juce::File::userMusicDirectory);

        fileChooser = std::make_unique<juce::FileChooser> (
            "Choose an audio file to render", startDir, supportedAudioWildcards());

        const juce::Component::SafePointer<RenderPage> safe (this);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe] (const juce::FileChooser& chooser)
                                  {
                                      if (safe == nullptr)
                                          return;

                                      const auto chosen = chooser.getResult();
                                      safe->fileChooser.reset();

                                      if (chosen.existsAsFile())
                                          safe->loadAudioFile (chosen);
                                  });
    }

    void RenderPage::loadAudioFile (const juce::File& file)
    {
        if (isRendering())
            return;

        if (inspectWorker != nullptr)
        {
            inspectWorker->stopThread (2000);
            inspectWorker.reset();
        }

        const uint64_t gen = ++inspectGeneration;
        inspectWorker = std::make_unique<InspectWorker> (*this, gen, file);
        inspectWorker->startThread();

        refreshActionStates();
        refreshStatus();
        startTimerHz (60);
        repaint();
    }

    void RenderPage::inspectFinished (std::shared_ptr<const OfflineRender::SourceInfo> info, uint64_t generation)
    {
        if (generation != inspectGeneration)
            return;

        if (inspectWorker != nullptr)
        {
            inspectWorker->stopThread (1000);
            inspectWorker.reset();
        }

        processorRef.renderState.source = std::move (info);

        // A new source supersedes any previous render display.
        processorRef.renderState.lastResult.reset();
        cachedLiveOverview = {};

        if (processorRef.renderState.source != nullptr && processorRef.renderState.source->ok())
        {
            inputRevealTween.setTarget (0.0f, false);
            inputRevealTween.setTarget (1.0f, isShowing());
            if (inputRevealTween.isMoving())
                startTimerHz (60);
        }

        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    //==========================================================================
    void RenderPage::browseAndRender()
    {
        const auto& source = processorRef.renderState.source;
        if (isRendering() || isLoadingFile() || source == nullptr || ! source->ok())
            return;

        const auto& s = processorRef.renderState.settings;
        const auto& spec = OfflineRender::formatSpec (s.format);
        const auto suggested = OfflineRender::suggestOutputFile (
            source->file, processorRef.renderState.outputDirectory, processorRef.presetName, s.format);

        fileChooser = std::make_unique<juce::FileChooser> (
            "Save rendered audio", suggested, "*" + juce::String (spec.extension));

        const juce::Component::SafePointer<RenderPage> safe (this);
        fileChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                      | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [safe, ext = juce::String (spec.extension)] (const juce::FileChooser& chooser)
                                  {
                                      if (safe == nullptr)
                                          return;

                                      auto chosen = chooser.getResult();
                                      safe->fileChooser.reset();

                                      if (chosen == juce::File{})
                                          return;

                                      if (! chosen.getFileName().endsWithIgnoreCase (ext))
                                          chosen = chosen.withFileExtension (ext);

                                      safe->processorRef.renderState.outputDirectory = chosen.getParentDirectory();
                                      safe->startRenderToFile (chosen);
                                  });
    }

    void RenderPage::startRenderToFile (const juce::File& outputFile)
    {
        const auto& source = processorRef.renderState.source;
        if (source == nullptr || ! source->ok() || outputFile == juce::File{})
            return;

        if (renderWorker != nullptr)
        {
            renderWorker->stopThread (4000);
            renderWorker.reset();
        }

        // Snapshot the circuit as last built (what is heard), with live strip knobs stamped in.
        auto built = processorRef.copyBuiltSchematic();
        auto copy = std::make_unique<SchematicModel::Schematic>();
        if (built.drawing.isValid())
            copy->restoreFromValueTree (built.drawing);
        else
            copy->restoreFromValueTree (processorRef.getSchematic().toValueTree());

        KnobPositions::stampInto (processorRef, *copy);

        // Snapshot live plugin input/output gains into settings.
        auto settings = processorRef.renderState.settings;
        if (auto* inParam = processorRef.apvts.getRawParameterValue ("input"))
            settings.inputGainDb = static_cast<double> (inParam->load (std::memory_order_relaxed));
        if (auto* outParam = processorRef.apvts.getRawParameterValue ("output"))
            settings.outputGainDb = static_cast<double> (outParam->load (std::memory_order_relaxed));

        renderProgress.store (0.0f, std::memory_order_relaxed);
        displayProgress = 0.0f;
        renderStartMs = juce::Time::getMillisecondCounterHiRes();
        cachedLiveOverview = {};
        liveOverview.reset (OfflineRender::outputChannelsFor (settings.channelLayout),
                            OfflineRender::WaveformOverview::maxColumns);

        const uint64_t gen = ++renderGeneration;
        renderWorker = std::make_unique<RenderWorker> (
            *this, gen, built.build, std::move (copy), source->file, outputFile, settings);
        renderWorker->startThread();

        refreshActionStates();
        refreshStatus();
        startTimerHz (60);
        repaint();
    }

    void RenderPage::cancelRender()
    {
        if (renderWorker != nullptr)
            renderWorker->signalThreadShouldExit();
    }

    void RenderPage::renderFinished (std::shared_ptr<const OfflineRender::Result> result, uint64_t generation)
    {
        if (generation != renderGeneration)
            return;

        if (renderWorker != nullptr)
        {
            renderWorker->stopThread (2000);
            renderWorker.reset();
        }

        processorRef.renderState.lastResult = std::move (result);
        displayProgress = 1.0f;

        if (processorRef.renderState.lastResult != nullptr && processorRef.renderState.lastResult->ok())
        {
            outputRevealTween.setTarget (0.0f, false);
            outputRevealTween.setTarget (1.0f, isShowing());
            if (outputRevealTween.isMoving())
                startTimerHz (60);
        }

        refreshActionStates();
        refreshStatus();
        resized();
        repaint();
    }

    //==========================================================================
    void RenderPage::timerCallback()
    {
        bool keepTicking = false;

        if (launchTween.tick())
            keepTicking = true;
        if (inputRevealTween.tick())
            keepTicking = true;
        if (outputRevealTween.tick())
            keepTicking = true;
        if (dropHoverTween.tick())
            keepTicking = true;

        if (isRendering())
        {
            const float target = renderProgress.load (std::memory_order_relaxed);
            displayProgress += (target - displayProgress) * 0.25f;
            if (std::abs (target - displayProgress) < 0.002f)
                displayProgress = target;

            cachedLiveOverview = liveOverview.copy();
            refreshStatus();
            keepTicking = true;
        }
        else if (isLoadingFile())
        {
            keepTicking = true;
        }

        repaint();

        if (! keepTicking)
            stopTimer();
    }

    //==========================================================================
    bool RenderPage::isInterestedInFileDrag (const juce::StringArray& files)
    {
        if (isRendering() || files.isEmpty())
            return false;

        for (const auto& path : files)
            if (isSupportedAudioExtension (juce::File (path)))
                return true;

        return false;
    }

    void RenderPage::fileDragEnter (const juce::StringArray&, int, int)
    {
        draggingFiles = true;
        dropHoverTween.setTarget (1.0f, isShowing());
        if (dropHoverTween.isMoving())
            startTimerHz (60);
        repaint();
    }

    void RenderPage::fileDragExit (const juce::StringArray&)
    {
        draggingFiles = false;
        dropHoverTween.setTarget (0.0f, isShowing());
        if (dropHoverTween.isMoving())
            startTimerHz (60);
        repaint();
    }

    void RenderPage::filesDropped (const juce::StringArray& files, int, int)
    {
        draggingFiles = false;
        dropHoverTween.setTarget (0.0f, isShowing());

        for (const auto& path : files)
        {
            const juce::File f (path);
            if (f.existsAsFile() && isSupportedAudioExtension (f))
            {
                loadAudioFile (f);
                return;
            }
        }
        repaint();
    }

    //==========================================================================
    void RenderPage::resized()
    {
        auto area = getLocalBounds().reduced (Ui::Space::outer);
        if (area.getWidth() < 160 || area.getHeight() < 160)
            return;

        // Top sub-bar matching TestPage's exact 36 px bar and 92x28 primary button.
        topBar = area.removeFromTop (36);
        titleArea = topBar.withWidth (juce::jmin (148, topBar.getWidth() / 3));
        renderButton.setBounds (topBar.getRight() - 92, topBar.getY() + 3, 92, 28);
        statusArea = juce::Rectangle<int> (titleArea.getRight() + 12, topBar.getY(),
                                           juce::jmax (0, renderButton.getX() - 12 - (titleArea.getRight() + 12)), 34);

        area.removeFromTop (Ui::Space::gutter);

        // Left settings rail (exact Theme::benchRailWidth as Bench's Sweep/Hammerstein rail).
        leftRail = area.removeFromLeft (Theme::benchRailWidth);
        area.removeFromLeft (Ui::Space::gutter);

        // Right column: 4-cell Swiss KPI strip over the waveform well.
        kpiBar = area.removeFromTop (52);
        area.removeFromTop (Ui::Space::gutter);
        mainWell = area;

        // Lay out left settings rail.
        auto rail = leftRail.reduced (Ui::Space::inner);

        sourceHeader = rail.removeFromTop (Ui::Space::sectionHeader);
        rail.removeFromTop (6);
        loadButton.setBounds (rail.removeFromTop (26));
        rail.removeFromTop (6);
        fileMetaArea = rail.removeFromTop (32);
        rail.removeFromTop (10);

        outputHeader = rail.removeFromTop (Ui::Space::sectionHeader);
        rail.removeFromTop (6);

        formatRow = rail.removeFromTop (Ui::Space::row);
        formatBox.setBounds (formatRow.withTrimmedLeft (66));
        rail.removeFromTop (4);

        rateRow = rail.removeFromTop (Ui::Space::row);
        sampleRateBox.setBounds (rateRow.withTrimmedLeft (66));
        rail.removeFromTop (8);

        osLabelRow = rail.removeFromTop (14);
        rail.removeFromTop (3);
        osRow = rail.removeFromTop (24);
        oversamplingSegments.setBounds (osRow);
        rail.removeFromTop (8);

        channelLabelRow = rail.removeFromTop (14);
        rail.removeFromTop (3);
        channelRow = rail.removeFromTop (24);
        channelSegments.setBounds (channelRow);
        rail.removeFromTop (4);
        channelNoteRow = rail.removeFromTop (14);
        rail.removeFromTop (10);

        signalHeader = rail.removeFromTop (Ui::Space::sectionHeader);
        rail.removeFromTop (6);

        tailRow = rail.removeFromTop (Ui::Space::row);
        tailBox.setBounds (tailRow.withTrimmedLeft (rail.getWidth() - 96));
        rail.removeFromTop (4);

        gainsRow = rail.removeFromTop (Ui::Space::row);
        gainsToggle.setBounds (gainsRow.withTrimmedLeft (rail.getWidth() - 56));
        rail.removeFromTop (2);
        gainsNoteRow = rail.removeFromTop (13);
        rail.removeFromTop (4);

        cabinetRow = rail.removeFromTop (Ui::Space::row);
        cabinetToggle.setBounds (cabinetRow.withTrimmedLeft (rail.getWidth() - 56));

        // Main well: empty drop-zone CTA OR split Input / Output waveform panes.
        auto wellInner = mainWell.reduced (1);
        const int halfH = wellInner.getHeight() / 2;

        auto topHalf = wellInner.removeFromTop (halfH);
        inputHeader = topHalf.removeFromTop (24);
        inputPlotArea = topHalf;

        wellInner.removeFromTop (1);
        outputHeaderBar = wellInner.removeFromTop (24);
        outputPlotArea = wellInner;

        revealButton.setBounds (outputHeaderBar.getRight() - 68, outputHeaderBar.getY() + 2, 62, 20);

        const int ctaW = juce::jmin (168, juce::jmax (120, mainWell.getWidth() - 64));
        dropChooseButton.setBounds (mainWell.getCentreX() - ctaW / 2, mainWell.getCentreY() + 8, ctaW, 28);
    }

    //==========================================================================
    void RenderPage::paintOverChildren (juce::Graphics& g)
    {
        // Same perimeter rules as TestPage: top, bottom, and sheet-facing left edge.
        g.setColour (Theme::phRule());
        g.fillRect (0, 0, getWidth(), 1);
        g.fillRect (0, getHeight() - 1, getWidth(), 1);
        g.fillRect (0, 0, 1, getHeight());

        // Crisp drag-and-drop highlight overlay when hovering audio files over the page.
        const float dropAmt = dropHoverTween.get();
        if (dropAmt > 0.01f && ! mainWell.isEmpty())
        {
            g.setColour (Theme::accent().withAlpha (0.08f * dropAmt));
            g.fillRect (mainWell);
            g.setColour (Theme::accent().withAlpha (0.85f * dropAmt));
            g.drawRect (mainWell, 2);
        }
    }

    void RenderPage::drawKpiBar (juce::Graphics& g, juce::Rectangle<int> area) const
    {
        g.setColour (Theme::phTile());
        g.fillRect (area);
        g.setColour (Theme::phRule());
        g.drawRect (area, 1);

        struct KpiCell
        {
            juce::String label;
            std::vector<juce::String> values;
            juce::Colour colour;
        };

        const auto& source = processorRef.renderState.source;
        const bool hasSource = source != nullptr && source->ok();
        const auto& last = processorRef.renderState.lastResult;
        const auto& s = processorRef.renderState.settings;
        const auto& spec = OfflineRender::formatSpec (s.format);

        const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");

        std::vector<juce::String> sourceVals { "--" };
        if (isLoadingFile())
        {
            sourceVals = { "LOADING..." };
        }
        else if (hasSource)
        {
            const auto chLong = source->numChannels == 1 ? juce::String ("MONO") : juce::String ("STEREO");
            const auto chShort = source->numChannels == 1 ? juce::String ("1CH") : juce::String ("2CH");
            const auto rateShort = juce::String (source->sampleRate / 1000.0,
                                                 std::abs (source->sampleRate / 1000.0 - std::round (source->sampleRate / 1000.0)) < 0.01 ? 0 : 1)
                                 + "K";
            sourceVals = {
                chLong + dot + formatRate (source->sampleRate) + dot + formatDuration (source->durationSeconds),
                rateShort + dot + chShort + dot + formatDuration (source->durationSeconds),
                rateShort + dot + chShort
            };
        }

        const bool outStereo = s.channelLayout == OfflineRender::ChannelLayout::stereo;
        const std::vector<juce::String> outVals {
            juce::String (spec.shortLabel) + dot + juce::String (s.oversamplingFactor) + "X" + dot + (outStereo ? "STEREO" : "MONO"),
            juce::String (spec.shortLabel) + dot + juce::String (s.oversamplingFactor) + "X" + dot + (outStereo ? "ST" : "M"),
            juce::String (spec.shortLabel) + dot + juce::String (s.oversamplingFactor) + "X"
        };

        std::vector<juce::String> levelVals { "--" };
        juce::Colour levelCol = Theme::phDim();
        if (isRendering() && ! cachedLiveOverview.empty())
        {
            const float peakDb = cachedLiveOverview.peakLinear > 1.0e-6f
                                     ? 20.0f * std::log10 (cachedLiveOverview.peakLinear)
                                     : -144.0f;
            const bool liveOverZero = cachedLiveOverview.peakLinear > 1.0f
                                   || (! spec.floatingPoint && cachedLiveOverview.peakLinear >= 1.0f);
            levelVals = { formatPeakDb (peakDb) + " DBFS", formatPeakDb (peakDb) + " DB" };
            levelCol = liveOverZero ? Theme::danger() : Theme::phInk();
        }
        else if (last != nullptr && last->ok())
        {
            levelVals = {
                formatPeakDb (last->peakDb) + " / " + formatPeakDb (last->rmsDb) + " DBFS",
                formatPeakDb (last->peakDb) + " / " + formatPeakDb (last->rmsDb) + " DB",
                formatPeakDb (last->peakDb) + " DBFS"
            };
            levelCol = last->peakOverZero ? Theme::danger() : Theme::phInk();
        }

        std::vector<juce::String> stateVals { hasSource ? "READY" : "NO FILE" };
        juce::Colour stateCol = hasSource ? Theme::accent() : Theme::phDim();

        if (isRendering())
        {
            stateVals = { juce::String (juce::roundToInt (displayProgress * 100.0f)) + "%" };
            stateCol = Theme::accent();
        }
        else if (last != nullptr)
        {
            if (last->error.isNotEmpty())
            {
                stateVals = { "FAILED" };
                stateCol = Theme::error();
            }
            else if (last->cancelled)
            {
                stateVals = { "CANCELLED" };
                stateCol = Theme::phDim();
            }
            else if (last->ok())
            {
                if (last->elapsedSeconds > 0.001)
                {
                    const double rt = last->durationSeconds / last->elapsedSeconds;
                    stateVals = {
                        juce::String (rt, 1) + "X RT" + dot + juce::String (last->elapsedSeconds, 1) + "S",
                        juce::String (rt, 1) + "X RT"
                    };
                }
                else
                {
                    stateVals = { "DONE" };
                }
                stateCol = last->peakOverZero ? Theme::danger()
                         : last->heldSamples > 0 ? Theme::warning()
                                                 : Theme::accent();
            }
        }

        const std::array<KpiCell, 4> kpis {{
            { "SOURCE",     std::move (sourceVals), hasSource ? Theme::phInk() : Theme::phDim() },
            { "OUTPUT",     outVals,                Theme::phInk() },
            { "PEAK / RMS", std::move (levelVals),  levelCol },
            { "STATUS",     std::move (stateVals),  stateCol }
        }};

        const auto inner = area.reduced (1).toFloat();
        const float cellW = inner.getWidth() / static_cast<float> (kpis.size());
        const auto keyFont = Ui::spaced (Ui::medium (6.6f), 1.1f);
        const auto valFont = Ui::mono (8.2f);

        for (size_t i = 0; i < kpis.size(); ++i)
        {
            const juce::Rectangle<float> cell (inner.getX() + static_cast<float> (i) * cellW,
                                               inner.getY(), cellW, inner.getHeight());
            if (i > 0)
            {
                g.setColour (Theme::phRule());
                g.fillRect (std::round (cell.getX()), cell.getY() + 9.0f, 1.0f, cell.getHeight() - 18.0f);
            }

            const auto padded = cell.reduced (10.0f, 6.0f);
            Ui::text (g, kpis[i].label, padded.withHeight (14.0f), keyFont, Theme::phDim());

            juce::String chosen = kpis[i].values.back();
            for (const auto& candidate : kpis[i].values)
            {
                if (juce::GlyphArrangement::getStringWidth (valFont, candidate) <= padded.getWidth())
                {
                    chosen = candidate;
                    break;
                }
            }

            g.setColour (kpis[i].colour);
            g.setFont (valFont);
            g.drawText (chosen, padded.withTrimmedTop (16.0f).toNearestInt(),
                        juce::Justification::centredLeft, true);
        }
    }

    void RenderPage::drawEmptyDropZone (juce::Graphics& g, juce::Rectangle<int> area) const
    {
        const auto frame = area.reduced (28).toFloat();
        const float hover = dropHoverTween.get();

        // Subtle dashed inner drop frame.
        juce::Path border;
        border.addRectangle (frame);
        const float dashes[] = { 5.0f, 5.0f };
        juce::PathStrokeType (1.0f).createDashedStroke (border, border, dashes, 2);
        g.setColour (Theme::phRule().interpolatedWith (Theme::accent(), hover));
        g.strokePath (border, juce::PathStrokeType (1.0f));

        const float cy = area.toFloat().getCentreY();
        const auto heading = juce::Rectangle<float> (frame.getX() + 16.0f, cy - 26.0f, frame.getWidth() - 32.0f, 22.0f);

        if (isLoadingFile())
        {
            Ui::text (g, "ANALYSING AUDIO FILE...", heading,
                      Ui::spaced (Ui::heavy (8.2f), 1.6f), Theme::accent(), juce::Justification::centred);
            return;
        }

        Ui::text (g, draggingFiles ? "DROP AUDIO FILE TO LOAD" : "LOAD OR DROP AN AUDIO FILE",
                  heading, Ui::spaced (Ui::heavy (8.2f), 1.6f),
                  draggingFiles ? Theme::accent() : Theme::phInk(), juce::Justification::centred);
    }

    void RenderPage::drawWaveformPane (juce::Graphics& g,
                                       juce::Rectangle<int> area,
                                       const OfflineRender::WaveformOverview& overview,
                                       juce::Colour colour,
                                       bool isInput,
                                       float revealProgress,
                                       float sweepProgress) const
    {
        const auto bounds = area.toFloat().reduced (12.0f, 10.0f);
        if (bounds.getWidth() < 20.0f || bounds.getHeight() < 20.0f)
            return;

        const bool stereo = overview.channels >= 2 && ! overview.ch1.empty();
        const int laneCount = stereo ? 2 : 1;
        const float laneGap = stereo ? 8.0f : 0.0f;
        const float laneH = (bounds.getHeight() - laneGap) / static_cast<float> (laneCount);
        const float labelW = stereo ? 18.0f : 0.0f;
        const float waveX = bounds.getX() + labelW;
        const float waveW = juce::jmax (1.0f, bounds.getWidth() - labelW);

        // Determine per-channel visual emphasis for the input pane based on ChannelLayout.
        const auto layout = processorRef.renderState.settings.channelLayout;
        const auto laneAlpha = [&] (int lane) -> float
        {
            if (! isInput || ! stereo)
                return 1.0f;

            if (layout == OfflineRender::ChannelLayout::left)
                return lane == 0 ? 1.0f : 0.22f;
            if (layout == OfflineRender::ChannelLayout::right)
                return lane == 1 ? 1.0f : 0.22f;
            return 1.0f;
        };

        const float scalePeak = juce::jmax (1.0f, overview.peakLinear);

        for (int lane = 0; lane < laneCount; ++lane)
        {
            const juce::Rectangle<float> laneRect (waveX, bounds.getY() + static_cast<float> (lane) * (laneH + laneGap),
                                                   waveW, laneH);
            const float midY = laneRect.getCentreY();
            const float halfH = (laneRect.getHeight() * 0.45f) * juce::jlimit (0.0f, 1.0f, revealProgress);
            const float alpha = laneAlpha (lane);

            // Subtle channel tag (L / R) in left margin for stereo tracks.
            if (stereo)
            {
                const juce::Rectangle<float> tagRect (bounds.getX(), laneRect.getY(), labelW - 4.0f, laneRect.getHeight());
                Ui::text (g, lane == 0 ? "L" : "R", tagRect, Ui::mono (7.2f),
                          Theme::phDim().withMultipliedAlpha (alpha), juce::Justification::centredLeft);
            }

            // Subtle 0 dBFS reference rails & centre hairline.
            g.setColour (Theme::phRule().withAlpha (0.35f * alpha));
            g.fillRect (laneRect.getX(), laneRect.getY(), laneRect.getWidth(), 1.0f);
            g.fillRect (laneRect.getX(), laneRect.getBottom() - 1.0f, laneRect.getWidth(), 1.0f);
            g.setColour (Theme::phRule().withAlpha (0.65f * alpha));
            g.fillRect (laneRect.getX(), std::round (midY), laneRect.getWidth(), 1.0f);

            const auto& cols = lane == 0 ? overview.ch0 : overview.ch1;
            const int totalCols = overview.columns;
            const int drawnCols = juce::jmin (overview.filledColumns, static_cast<int> (cols.size()));
            if (totalCols <= 0 || drawnCols <= 0)
                continue;

            const float colW = waveW / static_cast<float> (totalCols);
            const float barW = juce::jmax (1.0f, std::ceil (colW));

            // Filled envelope columns (highlight > 0 dBFS output columns in red).
            const bool checkOverZero = ! isInput;
            const auto& outSpec = OfflineRender::formatSpec (processorRef.renderState.settings.format);
            const auto normalCol = colour.withAlpha ((isInput ? 0.78f : 0.88f) * alpha);
            const auto hotCol = Theme::danger().withAlpha (0.95f * alpha);

            for (int c = 0; c < drawnCols; ++c)
            {
                const float rawLo = cols[static_cast<size_t> (c)][0];
                const float rawHi = cols[static_cast<size_t> (c)][1];
                const float colPeak = juce::jmax (std::abs (rawLo), std::abs (rawHi));
                const bool over = checkOverZero && (colPeak > 1.0f || (! outSpec.floatingPoint && colPeak >= 1.0f));

                const float lo = juce::jlimit (-1.0f, 1.0f, rawLo / scalePeak);
                const float hi = juce::jlimit (-1.0f, 1.0f, rawHi / scalePeak);
                const float yTop = midY - hi * halfH;
                const float yBot = midY - lo * halfH;
                const float h = juce::jmax (1.2f, yBot - yTop);
                const float x = waveX + static_cast<float> (c) * colW;
                g.setColour (over ? hotCol : normalCol);
                g.fillRect (x, yTop, barW, h);
            }
        }

        // Animated sweeping progress cursor while actively rendering.
        if (sweepProgress >= 0.0f && sweepProgress <= 1.0f)
        {
            const float cursorX = waveX + waveW * sweepProgress;
            const float trailW = juce::jmin (48.0f, cursorX - waveX);
            if (trailW > 1.0f)
            {
                juce::ColourGradient grad (Theme::accent().withAlpha (0.0f), cursorX - trailW, bounds.getY(),
                                           Theme::accent().withAlpha (0.20f), cursorX, bounds.getY(), false);
                g.setGradientFill (grad);
                g.fillRect (cursorX - trailW, bounds.getY(), trailW, bounds.getHeight());
            }

            g.setColour (Theme::accent());
            g.fillRect (std::round (cursorX), bounds.getY(), 1.5f, bounds.getHeight());
        }
    }

    void RenderPage::paint (juce::Graphics& g)
    {
        g.fillAll (Theme::phPage());

        const float launch = launchTween.get();

        // 1. Top sub-bar matching TestPage's SubNav aesthetic.
        g.setColour (Theme::phRule());
        g.fillRect (topBar.getX(), topBar.getBottom() - 1, topBar.getWidth(), 1);

        {
            const auto titleFont = Ui::spaced (Ui::bold (8.4f), 1.4f);
            const juce::String title = "OFFLINE RENDER";
            const float textW = juce::GlyphArrangement::getStringWidth (titleFont, title);
            const float tabW = std::ceil (textW + 24.0f);
            const auto tabRect = juce::Rectangle<float> (static_cast<float> (titleArea.getX()),
                                                         static_cast<float> (topBar.getY() + 2),
                                                         tabW, 34.0f);

            g.setColour (Theme::phTile().withAlpha (0.55f));
            g.fillRect (tabRect.withTrimmedBottom (2.0f));
            g.setColour (Theme::accent());
            g.fillRect (tabRect.getX(), tabRect.getBottom() - 2.0f, tabRect.getWidth() * launch, 2.0f);

            Ui::text (g, title, tabRect.withTrimmedBottom (1.0f), titleFont, Theme::phInk(),
                      juce::Justification::centred);
        }

        // Right-aligned mono status text (same truncation behaviour as TestPage).
        if (status.isNotEmpty() && statusArea.getWidth() > 40)
        {
            const auto font = Ui::mono (7.2f);
            auto shown = status;
            while (juce::GlyphArrangement::getStringWidth (font, shown) > static_cast<float> (statusArea.getWidth())
                   && shown.contains ("  |  "))
                shown = shown.upToLastOccurrenceOf ("  |  ", false, false);

            g.setFont (font);
            g.setColour (statusTone == StatusTone::danger  ? Theme::danger()
                       : statusTone == StatusTone::warning ? Theme::warning()
                                                           : Theme::phDim());
            g.drawText (shown, statusArea, juce::Justification::centredRight, true);
        }

        // 2. Left settings rail card.
        g.setColour (Theme::phTile());
        g.fillRect (leftRail);
        g.setColour (Theme::phRule());
        g.drawRect (leftRail, 1);

        Ui::Sheet::drawHeading (g, sourceHeader.toFloat(), "SOURCE");

        const auto& source = processorRef.renderState.source;
        if (source != nullptr && source->ok())
        {
            auto meta = fileMetaArea.toFloat();
            g.setColour (Theme::phInk());
            g.setFont (Ui::medium (7.8f));
            g.drawText (source->file.getFileName(), meta.removeFromTop (16.0f).toNearestInt(),
                        juce::Justification::centredLeft, true);

            const juce::String specLine = formatRate (source->sampleRate)
                                        + juce::String::fromUTF8 (" \xc2\xb7 ")
                                        + (source->bitsPerSample > 0 ? juce::String (source->bitsPerSample) + "B" : source->formatName.toUpperCase())
                                        + juce::String::fromUTF8 (" \xc2\xb7 ")
                                        + (source->numChannels == 1 ? "MONO" : "STEREO")
                                        + juce::String::fromUTF8 (" \xc2\xb7 ")
                                        + formatDuration (source->durationSeconds);
            Ui::text (g, specLine, meta, Ui::mono (6.8f), Theme::phDim(), juce::Justification::centredLeft);
        }
        else if (source != nullptr && source->error.isNotEmpty())
        {
            Ui::text (g, source->error, fileMetaArea.toFloat(), Ui::medium (7.2f), Theme::warning(),
                      juce::Justification::centredLeft);
        }
        else
        {
            Ui::text (g, "No file loaded. Drop or choose audio.", fileMetaArea.toFloat(),
                      Ui::medium (7.2f), Theme::phDim(), juce::Justification::centredLeft);
        }

        Ui::Sheet::drawHeading (g, outputHeader.toFloat(), "OUTPUT");
        Ui::Sheet::drawLabel (g, formatRow.toFloat().withWidth (62.0f), "FORMAT");
        Ui::Sheet::drawLabel (g, rateRow.toFloat().withWidth (62.0f), "RATE");
        Ui::Sheet::drawLabel (g, osLabelRow.toFloat(), "OVERSAMPLING");
        Ui::Sheet::drawLabel (g, channelLabelRow.toFloat(), "CHANNELS");
        Ui::text (g, channelRoutingSummary(), channelNoteRow.toFloat(), Ui::mono (6.5f),
                  Theme::phDim(), juce::Justification::centredLeft);

        Ui::Sheet::drawHeading (g, signalHeader.toFloat(), "SIGNAL");
        Ui::Sheet::drawLabel (g, tailRow.toFloat().withTrimmedRight (100.0f), "TAIL");
        Ui::Sheet::drawLabel (g, gainsRow.toFloat().withTrimmedRight (60.0f), "PLUGIN GAINS");

        {
            const float inDb = processorRef.apvts.getRawParameterValue ("input") != nullptr
                                   ? processorRef.apvts.getRawParameterValue ("input")->load()
                                   : 0.0f;
            const float outDb = processorRef.apvts.getRawParameterValue ("output") != nullptr
                                    ? processorRef.apvts.getRawParameterValue ("output")->load()
                                    : 0.0f;
            const juce::String gainNote = processorRef.renderState.settings.applyGains
                                              ? ("IN " + formatPeakDb (inDb) + "  OUT " + formatPeakDb (outDb) + " DB")
                                              : "BYPASSED (UNITY 0 DB)";
            Ui::text (g, gainNote, gainsNoteRow.toFloat(), Ui::mono (6.4f),
                      Theme::phDim(), juce::Justification::centredLeft);
        }

        Ui::Sheet::drawLabel (g, cabinetRow.toFloat().withTrimmedRight (60.0f), "CABINET IR");
        if (cabinetAvailable && cabinetFileName.isNotEmpty())
        {
            const auto cabNote = juce::Rectangle<float> (static_cast<float> (cabinetRow.getX()),
                                                         static_cast<float> (cabinetRow.getBottom() + 2),
                                                         static_cast<float> (cabinetRow.getWidth()), 13.0f);
            Ui::text (g, cabinetFileName.toUpperCase(), cabNote, Ui::mono (6.4f),
                      Theme::phDim(), juce::Justification::centredLeft);
        }

        // 3. KPI strip and waveform well (subtle accent launch shimmer along the top edge).
        drawKpiBar (g, kpiBar);
        if (launch < 1.0f)
        {
            g.setColour (Theme::accent().withAlpha (0.75f * (1.0f - launch)));
            g.fillRect (static_cast<float> (kpiBar.getX()), static_cast<float> (kpiBar.getY()),
                        static_cast<float> (kpiBar.getWidth()) * launch, 2.0f);
        }

        const auto wellRect = mainWell;
        g.setColour (Theme::phWell());
        g.fillRect (wellRect);
        g.setColour (Theme::phRule());
        g.drawRect (wellRect, 1);

        const bool hasSource = source != nullptr && source->ok();
        if (! hasSource)
        {
            drawEmptyDropZone (g, wellRect.reduced (1));
            return;
        }

        const auto drawSubHeader = [&] (juce::Rectangle<int> h, const juce::String& left,
                                        const juce::String& right, int rightPad, juce::Colour rightCol)
        {
            g.setColour (Theme::phTile());
            g.fillRect (h);
            g.setColour (Theme::phRule());
            g.fillRect (h.getX(), h.getBottom() - 1, h.getWidth(), 1);

            const auto line = h.toFloat().reduced (10.0f, 0.0f);
            Ui::text (g, left, line, Ui::spaced (Ui::heavy (7.4f), 1.4f), Theme::phInk());

            if (right.isNotEmpty())
                Ui::text (g, right, line.withTrimmedRight (static_cast<float> (rightPad)),
                          Ui::mono (7.0f), rightCol, juce::Justification::centredRight);
        };

        // Top half: Input waveform.
        const juce::String inRight = source->file.getFileName().toUpperCase()
                                   + juce::String::fromUTF8 ("  \xc2\xb7  ")
                                   + formatLinearPeakDb (source->overview.peakLinear);
        drawSubHeader (inputHeader, "INPUT WAVEFORM", inRight, 0, Theme::phDim());
        drawWaveformPane (g, inputPlotArea, source->overview,
                          Theme::phInk(), true, inputRevealTween.get() * (0.85f + 0.15f * launch), -1.0f);

        // Divider hairline between Input and Output panes.
        g.setColour (Theme::phRule());
        g.fillRect (wellRect.getX() + 1, outputHeaderBar.getY() - 1, wellRect.getWidth() - 2, 1);

        // Bottom half: Output waveform / progress.
        const auto& last = processorRef.renderState.lastResult;
        const bool stale = ! isRendering() && last != nullptr && last->ok()
                        && last->builtCount != 0 && last->builtCount != processorRef.getBuildCount();

        juce::String outRight;
        juce::Colour outRightCol = Theme::phDim();
        if (isRendering())
        {
            outRight = "RENDERING " + juce::String (juce::roundToInt (displayProgress * 100.0f)) + "%";
            outRightCol = Theme::accent();
        }
        else if (last != nullptr && last->ok())
        {
            outRight = last->outputFile.getFileName().toUpperCase();
            if (stale)
            {
                outRight += juce::String::fromUTF8 ("  \xc2\xb7  PREVIOUS BUILD");
                outRightCol = Theme::warning();
            }
        }
        else if (last != nullptr && last->error.isNotEmpty())
        {
            outRight = "FAILED";
            outRightCol = Theme::error();
        }

        const int revealPad = revealButton.isVisible() ? 74 : 0;
        drawSubHeader (outputHeaderBar, "RENDERED OUTPUT",
                       outRight, revealPad, outRightCol);

        const auto outPlot = outputPlotArea;

        if (isRendering())
        {
            // Animated 2px accent progress rail directly under the Output sub-header.
            const float prog = juce::jlimit (0.0f, 1.0f, displayProgress);
            g.setColour (Theme::phTrack());
            g.fillRect (outPlot.getX(), outPlot.getY(), outPlot.getWidth(), 2);
            g.setColour (Theme::accent());
            g.fillRect (static_cast<float> (outPlot.getX()), static_cast<float> (outPlot.getY()),
                        static_cast<float> (outPlot.getWidth()) * prog, 2.0f);

            drawWaveformPane (g, outPlot.withTrimmedTop (2), cachedLiveOverview,
                              Theme::accent(), false, 1.0f, prog);
        }
        else if (last != nullptr && last->ok())
        {
            drawWaveformPane (g, outPlot, last->outputOverview,
                              Theme::accent(), false, outputRevealTween.get(), -1.0f);

            // Subtle completion accent pulse bar fading out after render finishes.
            const float rev = outputRevealTween.get();
            if (rev < 1.0f)
            {
                g.setColour (Theme::accent().withAlpha (0.85f * (1.0f - rev)));
                g.fillRect (outPlot.getX(), outPlot.getY(), outPlot.getWidth(), 2);
            }

            // Surface non-fatal warnings cleanly inside bottom-right of output pane.
            juce::StringArray notes;
            bool dangerNote = false;
            if (last->peakOverZero)
            {
                notes.add (last->clipped ? "CLIPPED (> 0 DBFS)" : "PEAK OVER 0 DBFS");
                dangerNote = true;
            }
            if (last->heldSamples > 0)
                notes.add (juce::String (last->heldSamples) + " HELD SAMPLES");
            if (last->cabinetWarning.isNotEmpty())
                notes.add (last->cabinetWarning.toUpperCase());

            if (! notes.isEmpty())
            {
                const auto badgeArea = outPlot.reduced (12, 8).removeFromBottom (18);
                Ui::text (g, notes.joinIntoString ("  |  "), badgeArea.toFloat(),
                          Ui::mono (6.8f), dangerNote ? Theme::danger() : Theme::warning(),
                          juce::Justification::centredRight);
            }
        }
        else if (last != nullptr && last->error.isNotEmpty())
        {
            Ui::text (g, last->error, outPlot.reduced (20).toFloat(),
                      Ui::medium (8.0f), Theme::error(), juce::Justification::centred);
        }
        else
        {
            Ui::text (g, "Click RENDER to process through the current circuit.",
                      outPlot.reduced (20).toFloat(), Ui::medium (7.8f), Theme::phDim(),
                      juce::Justification::centred);
        }
    }
} // namespace Celine
