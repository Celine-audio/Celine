#include "helpers/test_helpers.h"

#include <catch2/catch_test_macros.hpp>

/*
    The whole window, rendered to a picture to look at, at the size it opens at. Written to
    celine-editor.png in the temp folder.
*/
TEST_CASE ("The editor draws", "[ui]")
{
    runWithinPluginEditor ([] (PluginProcessor& plugin)
    {
        auto* editor = plugin.getActiveEditor();
        REQUIRE (editor != nullptr);
        REQUIRE (editor->getWidth() > 0);

        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f);

        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("celine-editor.png");
        file.deleteFile();

        if (auto stream = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream()))
            juce::PNGImageFormat().writeImageToStream (image, *stream);

        REQUIRE (file.existsAsFile());
        WARN (file.getFullPathName());
    });
}

#include <PluginEditor.h>
#include <ui/EditorPanels.h>
#include <Schematic/ExampleSchematics.h>

/*
    DESIGN, the slide to BENCH and BENCH, rendered to look at: the window is put on the
    desktop for under a second so the slide really plays (a window nobody sees changes page
    at once), and a picture is taken every frame of it. Hidden; written to the folder
    BENCH_PICTURES names, else bench-pictures in the temp folder.

        ./Tests "[.benchpictures]"
*/
TEST_CASE ("DESIGN slides into BENCH (pictures)", "[.benchpictures]")
{
    PluginProcessor plugin;
    SchematicModel::Examples::load (plugin.getSchematic(), 1); // the tone control: knobs to turn
    plugin.prepareToPlay (48000.0, 512);
    plugin.rebuild();

    const std::unique_ptr<juce::AudioProcessorEditor> made (plugin.createEditorAndMakeActive());
    auto* editor = dynamic_cast<PluginEditor*> (made.get());
    REQUIRE (editor != nullptr);
    editor->setSize (1280, 820);

    const auto folderName = juce::SystemStats::getEnvironmentVariable ("BENCH_PICTURES", {});
    const auto folder = folderName.isNotEmpty() ? juce::File (folderName)
                                                : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bench-pictures");
    folder.createDirectory();

    const auto save = [&] (const juce::String& name)
    {
        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f);
        const auto file = folder.getChildFile (name + ".png");
        file.deleteFile();

        if (auto stream = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream()))
            juce::PNGImageFormat().writeImageToStream (image, *stream);
    };

    Celine::WorkflowTabs* tabs = nullptr;
    Celine::ElementInspector* inspector = nullptr;
    for (auto* child : Celine::UiScale::contentOf (*editor).getChildren())
    {
        if (auto* t = dynamic_cast<Celine::WorkflowTabs*> (child))
            tabs = t;
        if (auto* i = dynamic_cast<Celine::ElementInspector*> (child))
            inspector = i;
    }
    REQUIRE (tabs != nullptr);
    REQUIRE (inspector != nullptr);

    editor->addToDesktop (juce::ComponentPeer::windowIsTemporary);
    editor->setTopLeftPosition (40, 40);
    editor->setVisible (true);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (700);
    save ("1-design");
    const bool inspectorShown = inspector->isVisible();

    const auto dispatchUntil = [] (double start, double ms)
    {
        while (juce::Time::getMillisecondCounterHiRes() - start < ms)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
    };

    // A picture takes longer than a frame, so each one is its own slide, stopped at a time.
    const auto slideTo = [&] (Celine::Workflow from, Celine::Workflow to, double ms, const juce::String& name)
    {
        tabs->setWorkflow (from, juce::sendNotificationSync);
        dispatchUntil (juce::Time::getMillisecondCounterHiRes(), 400.0);

        tabs->setWorkflow (to, juce::sendNotificationSync);
        dispatchUntil (juce::Time::getMillisecondCounterHiRes(), ms);
        save (name);
    };

    for (int ms : { 70, 110, 150 })
        slideTo (Celine::Workflow::design, Celine::Workflow::bench, ms, "2-to-bench-" + juce::String (ms) + "ms");

    tabs->setWorkflow (Celine::Workflow::bench, juce::sendNotificationSync);
    dispatchUntil (juce::Time::getMillisecondCounterHiRes(), 400.0);
    save ("3-bench");

    slideTo (Celine::Workflow::bench, Celine::Workflow::design, 110, "4-to-design-110ms");

    tabs->setWorkflow (Celine::Workflow::design, juce::sendNotificationSync);
    dispatchUntil (juce::Time::getMillisecondCounterHiRes(), 400.0);
    save ("5-design-again");

    // What DESIGN had up comes back with it, after a real slide too.
    CHECK (inspector->isVisible() == inspectorShown);
    CHECK (juce::exactlyEqual (inspector->getAlpha(), 1.0f));

    editor->removeFromDesktop();
    plugin.editorBeingDeleted (made.get());

    WARN (folder.getFullPathName());
}

#include <ui/TestPage.h>

/*
    Each of BENCH's measurements on the 12AX7 example, rendered to look at: Sweep and
    Hammerstein run, and the Operating point. Hidden; written to the folder BENCH_PICTURES
    names, else bench-pictures in the temp folder.

        ./Tests "[.measurementpictures]"
*/
TEST_CASE ("BENCH's measurements (pictures)", "[.measurementpictures]")
{
    PluginProcessor plugin;
    SchematicModel::Examples::load (plugin.getSchematic(), 2); // the 12AX7 gain stage
    plugin.prepareToPlay (48000.0, 512);
    plugin.rebuild();
    plugin.workflow = static_cast<int> (Celine::Workflow::bench);

    const std::unique_ptr<juce::AudioProcessorEditor> made (plugin.createEditorAndMakeActive());
    auto* editor = dynamic_cast<PluginEditor*> (made.get());
    REQUIRE (editor != nullptr);
    editor->setSize (1280, 820);

    const auto folderName = juce::SystemStats::getEnvironmentVariable ("BENCH_PICTURES", {});
    const auto folder = folderName.isNotEmpty() ? juce::File (folderName)
                                                : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bench-pictures");
    folder.createDirectory();

    const auto save = [&] (const juce::String& name)
    {
        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f);
        const auto file = folder.getChildFile (name + ".png");
        file.deleteFile();

        if (auto stream = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream()))
            juce::PNGImageFormat().writeImageToStream (image, *stream);
    };

    Celine::TestPage* bench = nullptr;
    for (auto* child : Celine::UiScale::contentOf (*editor).getChildren())
        if (auto* b = dynamic_cast<Celine::TestPage*> (child))
            bench = b;
    REQUIRE (bench != nullptr);

    Celine::TabBar* measurements = nullptr;
    juce::TextButton* run = nullptr;
    for (auto* child : bench->getChildren())
    {
        if (auto* t = dynamic_cast<Celine::TabBar*> (child); t != nullptr && ! t->getItems().empty() && t->getItems()[0].label == "SWEEP")
            measurements = t;
        if (auto* b = dynamic_cast<juce::TextButton*> (child); b != nullptr && b->getButtonText() == "RUN")
            run = b;
    }
    REQUIRE (measurements != nullptr);
    REQUIRE (run != nullptr);

    editor->addToDesktop (juce::ComponentPeer::windowIsTemporary);
    editor->setTopLeftPosition (40, 40);
    editor->setVisible (true);

    const auto dispatchFor = [] (double ms)
    {
        const auto start = juce::Time::getMillisecondCounterHiRes();
        while (juce::Time::getMillisecondCounterHiRes() - start < ms)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
    };

    // Run until RUN is enabled again: the measurement is done.
    const auto measure = [&]
    {
        run->triggerClick();
        dispatchFor (200.0);
        for (int i = 0; i < 600 && ! run->isEnabled(); ++i)
            dispatchFor (50.0);
        dispatchFor (300.0);
    };

    dispatchFor (600.0);
    measure();
    save ("6-sweep");

    // Zoomed: the frequency bar to the middle of the sweep, the magnitude's scale to its top.
    {
        std::vector<Celine::RangeBar*> bars;
        for (auto* child : bench->getChildren())
            if (auto* bar = dynamic_cast<Celine::RangeBar*> (child); bar != nullptr && bar->isVisible())
                bars.push_back (bar);

        for (auto* bar : bars)
            if (bar->getWidth() > bar->getHeight())
                bar->setRange (0.3, 0.8);
            else if (bar == *std::min_element (bars.begin(), bars.end(), [] (auto* a, auto* b) { return a->getY() < b->getY(); }))
                bar->setRange (0.8, 1.0);

        dispatchFor (200.0);
        save ("6b-sweep-zoomed");

        for (auto* bar : bars)
            bar->setRange (0.0, 1.0);
    }

    // Responses: the sweep at -10 dBu kept, then measured again 20 dB hotter, where the
    // stage starts to compress, and both drawn together; then CLEAR leaves the kept ones.
    {
        Celine::ResponsesPanel* responses = nullptr;
        Ui::NumberBox* level = nullptr;
        for (auto* child : bench->getChildren())
        {
            if (auto* p = dynamic_cast<Celine::ResponsesPanel*> (child))
                responses = p;
            if (auto* box = dynamic_cast<Ui::NumberBox*> (child); box != nullptr && level == nullptr && box->getTooltip().containsIgnoreCase ("sweep input level"))
                level = box;
        }
        REQUIRE (responses != nullptr);
        REQUIRE (level != nullptr);

        REQUIRE (responses->save());
        level->setValue (10.0f);
        level->onChange (10.0f);
        measure();
        REQUIRE (responses->save());
        level->setValue (-10.0f);
        level->onChange (-10.0f);
        measure();
        save ("6c-sweep-responses");

        responses->setLiveShown (false);
        dispatchFor (50.0);
        save ("6e-sweep-latest-hidden");
        responses->setLiveShown (true);

        for (auto* child : responses->getChildren())
            if (auto* clear = dynamic_cast<juce::Button*> (child); clear != nullptr && child->getName() == "Clear")
                clear->triggerClick();
        dispatchFor (200.0);
        save ("6d-sweep-cleared");

        while (! plugin.savedResponses.empty())
            responses->remove (0);
        measure();
    }

    measurements->setSelected (1, juce::sendNotificationSync);
    measure();
    save ("7-hammerstein");

    measurements->setSelected (3, juce::sendNotificationSync);
    dispatchFor (200.0);
    for (int i = 0; i < 200 && ! run->isEnabled(); ++i)
        dispatchFor (50.0);
    dispatchFor (300.0);
    save ("8-operating-point");

    // A net's row under the pointer: its parts pointed out on the sheet.
    for (auto* child : bench->getChildren())
        if (auto* table = dynamic_cast<Celine::OperatingPointTable*> (child))
            if (auto* viewport = dynamic_cast<juce::Viewport*> (table->getChildComponent (0)); viewport != nullptr && table->getX() > bench->getWidth() / 2)
            {
                auto& rows = *viewport->getViewedComponent();
                const juce::Point<float> at (40.0f, 28.0f * 1.5f); // the second net
                rows.mouseMove (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(),
                                                  0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &rows, &rows, juce::Time::getCurrentTime(), at,
                                                  juce::Time::getCurrentTime(), 0, false));
            }
    dispatchFor (300.0);
    save ("9-operating-point-net-hovered");

    // The same row clicked: its wires light up too, and the sheet glides to it.
    for (auto* child : bench->getChildren())
        if (auto* table = dynamic_cast<Celine::OperatingPointTable*> (child))
            if (auto* viewport = dynamic_cast<juce::Viewport*> (table->getChildComponent (0)); viewport != nullptr && table->getX() > bench->getWidth() / 2)
            {
                auto& rows = *viewport->getViewedComponent();
                const juce::Point<float> at (40.0f, 28.0f * 1.5f);
                const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), at,
                                          juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                          &rows, &rows, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false);
                rows.mouseDown (e);
                rows.mouseExit (e);
            }
    dispatchFor (500.0);
    save ("9b-operating-point-net-clicked");

    // Picked on the sheet: the triode, then the net its plate is on, read in the inspector.
    {
        Celine::SchematicCanvas* canvas = nullptr;
        for (auto* child : Celine::UiScale::contentOf (*editor).getChildren())
            if (auto* c = dynamic_cast<Celine::SchematicCanvas*> (child))
                canvas = c;
        REQUIRE (canvas != nullptr);
        REQUIRE (canvas->onPicked != nullptr);

        int triode = -1;
        for (const auto& element : plugin.getSchematic().getElements())
            if (element.type == SchematicModel::ElementType::Triode)
                triode = element.id;

        canvas->onPicked (triode, -1);
        dispatchFor (300.0);
        save ("9c-operating-point-part-picked");

        // A wire on the plate's net (the first net past the supply).
        const auto analysed = Bench::analyseOperatingPoint (plugin.getSchematic(), {}, 48000.0);
        REQUIRE (analysed.nodes.size() > 1);
        REQUIRE (! analysed.nodes[1].wireIds.empty());
        canvas->onPicked (-1, analysed.nodes[1].wireIds.front());
        dispatchFor (300.0);
        save ("9d-operating-point-net-picked");

        canvas->onPicked (-1, -1);
    }

    // The sweep with its level read in dB of full scale.
    measurements->setSelected (0, juce::sendNotificationSync);
    bench->setLevelUnit (Celine::LevelUnit::Unit::volts);
    dispatchFor (300.0);
    save ("10-sweep-volts");
    bench->setLevelUnit (Celine::LevelUnit::Unit::dbu);

    // WAVEFORM: a sine, then a square, through the stage.
    measurements->setSelected (2, juce::sendNotificationSync);
    Celine::WaveformView* waveform = nullptr;
    for (auto* child : bench->getChildren())
        if (auto* w = dynamic_cast<Celine::WaveformView*> (child))
            waveform = w;
    REQUIRE (waveform != nullptr);

    const auto played = [&]
    {
        dispatchFor (100.0);
        for (int i = 0; i < 400 && (waveform->isRunning() || ! waveform->hasResult()); ++i)
            dispatchFor (25.0);
        dispatchFor (200.0);
    };

    played();
    save ("11-waveform-sine");

    waveform->setShape (Bench::Shape::square);
    dispatchFor (400.0);
    played();
    save ("12-waveform-square");

    // The reading cursor a third of the way along, as the pointer leaves it.
    for (auto* child : waveform->getChildren())
        if (auto* plot = dynamic_cast<Celine::WaveformPlot*> (child))
            plot->setCursor (waveform->getResult()->seconds() / 3.0);
    save ("12b-waveform-cursor");

    // The bench at its narrowest: every tab, with nothing colliding.
    plugin.benchSheetShare = 0.95f;
    editor->setSize (1280, 821);
    dispatchFor (300.0);
    save ("13-narrow-waveform");

    for (const auto& [tab, name] : { std::pair { 0, "13-narrow-sweep" }, std::pair { 1, "13-narrow-hammerstein" },
                                     std::pair { 3, "13-narrow-operating-point" } })
    {
        measurements->setSelected (tab, juce::sendNotificationSync);
        dispatchFor (400.0);
        save (name);
    }

    // And the triode picked there, read in the inspector beside the stacked tables.
    for (auto* child : Celine::UiScale::contentOf (*editor).getChildren())
        if (auto* canvas = dynamic_cast<Celine::SchematicCanvas*> (child))
            for (const auto& element : plugin.getSchematic().getElements())
                if (element.type == SchematicModel::ElementType::Triode)
                    canvas->onPicked (element.id, -1);
    dispatchFor (300.0);
    save ("13-narrow-operating-point-picked");

    editor->removeFromDesktop();
    plugin.editorBeingDeleted (made.get());

    WARN (folder.getFullPathName());
}

/*
    PLAY tab rendered on the desktop with a resonant bass-heavy cabinet IR loaded, then
    toggled into STANDBY to verify the LED halo clears cleanly and the IR plot stays readable.

        ./Tests "[.playpictures]"
*/
TEST_CASE ("PLAY tab with cabinet IR and standby toggle (pictures)", "[.playpictures]")
{
    PluginProcessor plugin;
    plugin.prepareToPlay (48000.0, 512);
    plugin.rebuild();

    // Synthesise a bass-heavy resonant cabinet IR (strong low-mid body, deep 1 kHz notch,
    // 2 kHz presence bump, steep rolloff above 5 kHz) and load it onto the Output terminal.
    const auto irFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("celine-test-cab-410.wav");
    irFile.deleteFile();
    {
        constexpr int samples = 2048;
        constexpr double rate = 48000.0;
        juce::AudioBuffer<float> ir (1, samples);
        auto* dst = ir.getWritePointer (0);
        for (int i = 0; i < samples; ++i)
        {
            const double t = static_cast<double> (i) / rate;
            // Strong low-mid resonance (~160 Hz) + 1.8 kHz presence + sharp 950 Hz comb notch
            const double body = 0.25 * std::exp (-t * 160.0) * std::sin (2.0 * juce::MathConstants<double>::pi * 160.0 * t);
            const double mid  = 0.08 * std::exp (-t * 420.0) * std::sin (2.0 * juce::MathConstants<double>::pi * 420.0 * t);
            const double pres = 0.06 * std::exp (-t * 950.0) * std::sin (2.0 * juce::MathConstants<double>::pi * 1850.0 * t);
            const double air  = 0.025 * std::exp (-t * 1800.0) * std::sin (2.0 * juce::MathConstants<double>::pi * 4100.0 * t);
            dst[i] = static_cast<float> (body + mid + pres + air);
        }
        // Delay-subtract to carve a deep realistic speaker notch near 1 kHz.
        for (int i = samples - 1; i >= 24; --i)
            dst[i] -= 0.45f * dst[i - 24];

        juce::WavAudioFormat wav;
        if (std::unique_ptr<juce::OutputStream> stream = irFile.createOutputStream())
        {
            const auto options = juce::AudioFormatWriterOptions()
                                     .withSampleRate (rate)
                                     .withNumChannels (1)
                                     .withBitsPerSample (24);
            if (auto writer = wav.createWriterFor (stream, options))
                writer->writeFromAudioSampleBuffer (ir, 0, samples);
        }
    }

    for (auto& e : plugin.getSchematic().getElements())
        if (e.type == SchematicModel::ElementType::Output)
        {
            e.cabEnabled = true;
            e.cabFile = irFile.getFullPathName();
        }
    plugin.refreshCabinet();

    const std::unique_ptr<juce::AudioProcessorEditor> made (plugin.createEditorAndMakeActive());
    auto* editor = dynamic_cast<PluginEditor*> (made.get());
    REQUIRE (editor != nullptr);
    editor->setSize (1280, 820);

    const auto folderName = juce::SystemStats::getEnvironmentVariable ("PLAY_PICTURES", {});
    const auto folder = folderName.isNotEmpty() ? juce::File (folderName)
                                                : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("play-pictures");
    folder.createDirectory();

    const auto save = [&] (const juce::String& name)
    {
        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f);
        const auto file = folder.getChildFile (name + ".png");
        file.deleteFile();
        if (auto stream = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream()))
            juce::PNGImageFormat().writeImageToStream (image, *stream);
    };

    Celine::WorkflowTabs* tabs = nullptr;
    Celine::PlayPage* play = nullptr;
    for (auto* child : Celine::UiScale::contentOf (*editor).getChildren())
    {
        if (auto* t = dynamic_cast<Celine::WorkflowTabs*> (child)) tabs = t;
        if (auto* p = dynamic_cast<Celine::PlayPage*> (child)) play = p;
    }
    REQUIRE (tabs != nullptr);
    REQUIRE (play != nullptr);

    editor->addToDesktop (juce::ComponentPeer::windowIsTemporary);
    editor->setTopLeftPosition (40, 40);
    editor->setVisible (true);
    tabs->setWorkflow (Celine::Workflow::play, juce::sendNotificationSync);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
    save ("1-play-active-ir");

    for (auto* child : play->getChildren())
        if (auto* b = dynamic_cast<juce::Button*> (child); b != nullptr && b->getName() == "Standby")
            b->setToggleState (true, juce::sendNotificationSync);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
    save ("2-play-standby-on");

    editor->removeFromDesktop();
    plugin.editorBeingDeleted (made.get());
    irFile.deleteFile();
    WARN (folder.getFullPathName());
}
