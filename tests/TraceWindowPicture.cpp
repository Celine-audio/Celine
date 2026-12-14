#include "helpers/test_helpers.h"

#include <PluginEditor.h>
#include <ui/TraceWindow.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

/*
    The probe window and the pill it folds into, drawn from synthetic captures and written to
    the temp folder to look at (celine-traces.png, celine-traces-both.png, celine-traces-off.png),
    since a drawing is judged by eye. Hidden: `./Tests "[.tracepicture]"`.
*/
namespace
{
    /** A capture of a wave: `cycles` periods across the span, about `level` volts, swinging
        `swing` volts peak, with some of the second harmonic when `squash` is set. */
    Celine::ScopeReading waveform (float cycles, float level, float swing, float squash)
    {
        Celine::ScopeReading r;
        r.live = true;
        r.count = Celine::ScopeReading::columns;
        r.filled = r.count;
        r.writeColumn = 0;
        r.windowSeconds = 0.04f;

        for (int c = 0; c < r.count; ++c)
        {
            const float t = static_cast<float> (c) / 1024.0f; // two spans in the ring
            const float phase = 2.0f * std::numbers::pi_v<float> * cycles * t;
            const float v = level + swing * (std::sin (phase) + squash * std::sin (2.0f * phase + 0.6f));
            r.minimum[c] = v - 0.01f * swing;
            r.maximum[c] = v + 0.01f * swing;
        }

        r.dcAverage = level;
        r.peakToPeak = 2.0f * swing;
        return r;
    }

    void save (juce::Component& c, const char* name)
    {
        const auto image = c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f);
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name);
        file.deleteFile();

        if (auto stream = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream()))
            juce::PNGImageFormat().writeImageToStream (image, *stream);

        REQUIRE (file.existsAsFile());
        WARN (file.getFullPathName());
    }
}

TEST_CASE ("The probe window draws", "[.tracepicture]")
{
    using Kind = Celine::TraceWindow::Kind;

    // Three probes: a clean tone, a valve's plate riding on 200 V and a squashed one.
    Celine::TraceWindow window;
    window.reader = [] (int id, Celine::ScopeReading& r)
    {
        switch (id)
        {
            case 1:  r = waveform (4.0f, 0.0f, 1.0f, 0.0f); break;
            case 2:  r = waveform (4.0f, 203.0f, 14.0f, 0.15f); break;
            case 3:  r = waveform (4.0f, 0.4f, 0.55f, 0.35f); break;
            default: r = waveform (8.0f, 0.0f, 0.2f, 0.0f); break;
        }

        return true;
    };

    window.setTraces ({ { 1, "Input" }, { 2, "Plate" }, { 3, "Grid" } }, {});
    window.setOptions (Kind::probes, { true, true });
    window.setSize (Celine::TraceWindow::preferredWidth, window.getPreferredHeight (Celine::TraceWindow::preferredWidth));
    window.refresh();
    save (window, "celine-traces.png");

    // Both kinds: two tabs, and a legend that has to wrap.
    Celine::TraceWindow both;
    both.reader = window.reader;
    std::vector<Celine::TraceWindow::Trace> many;

    for (int i = 1; i <= 8; ++i)
        many.push_back ({ i, "Node " + juce::String (i) });

    both.setTraces (many, { { 20, "Output" } });
    both.setOptions (Kind::probes, { false, true });
    both.setSize (Celine::TraceWindow::preferredWidth, both.getPreferredHeight (Celine::TraceWindow::preferredWidth));
    both.setShown (3, false);
    both.refresh();
    save (both, "celine-traces-both.png");

    // The same window with nothing captured yet, then the pill it folds into.
    Celine::TraceWindow waiting;
    waiting.reader = [] (int, Celine::ScopeReading& r) { r.live = false; return true; };
    waiting.setTraces ({ { 1, "Probe 1" } }, {});
    waiting.setSize (Celine::TraceWindow::preferredWidth, Celine::TraceWindow::preferredHeight);
    waiting.refresh();
    save (waiting, "celine-traces-off.png");

    Celine::TraceWindowButton pill;
    pill.setContents (true, true);
    pill.setSize (pill.getPreferredWidth(), Celine::TraceWindowButton::height);
    save (pill, "celine-traces-pill.png");
}

TEST_CASE ("The probe window draws inside the editor", "[.tracepicture]")
{
    // The whole window with a probe and a scope on the sheet, at the size it opens at and at
    // its smallest: where the window sits among the panels and the knob band.
    runWithinPluginEditor ([] (PluginProcessor& plugin)
    {
        auto* editor = dynamic_cast<PluginEditor*> (plugin.getActiveEditor());
        REQUIRE (editor != nullptr);

        auto& sheet = plugin.getSchematic();
        sheet.addElement (SchematicModel::ElementType::Probe, 0, 0);
        sheet.addElement (SchematicModel::ElementType::Probe, 10, 0);
        sheet.addElement (SchematicModel::ElementType::Scope, 20, 0);
        editor->schematicChangedExternally();

        for (const auto [w, h, name] : { std::tuple { 1400, 900, "celine-editor-probes.png" },
                                         std::tuple { 1024, 768, "celine-editor-probes-small.png" } })
        {
            editor->setSize (w, h);
            save (*editor, name);
        }

        auto* display = [&]
        {
            for (auto* child : editor->getChildren())
                if (auto* d = dynamic_cast<Celine::TraceWindow*> (child))
                    return d;
            return static_cast<Celine::TraceWindow*> (nullptr);
        }();
        REQUIRE (display != nullptr);

        display->onHideRequested();
        editor->setSize (1400, 900);
        save (*editor, "celine-editor-probes-folded.png");
    });
}
