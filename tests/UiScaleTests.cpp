#include "helpers/test_helpers.h"

#include <PluginEditor.h>
#include <CelineUI/Theme.h>
#include "ui/UiScale.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

TEST_CASE ("UiScale clamps, formats, and persists scale settings", "[uiscale]")
{
    using namespace Celine::UiScale;

    const auto tempFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("celine_uiscale_test_" + juce::Uuid().toString() + ".json");

    struct Guard
    {
        juce::File file;
        juce::File previous = Settings::storedFile(); // the suite's own, never the real one
        ~Guard()
        {
            settings().reset();
            Settings::useFileForTesting (previous);
            file.deleteFile();
        }
    } guard { tempFile };

    Settings::useFileForTesting (tempFile);
    settings().reset();

    REQUIRE (clamp (0.10f) == Catch::Approx (minScale));
    REQUIRE (clamp (5.00f) == Catch::Approx (maxScale));
    REQUIRE (clamp (1.25f) == Catch::Approx (1.25f));
    REQUIRE (formatPercent (0.50f) == "50%");
    REQUIRE (formatPercent (1.00f) == "100%");
    REQUIRE (formatPercent (1.75f) == "175%");
    REQUIRE (formatPercent (2.00f) == "200%");

    settings().set (1.50f);
    REQUIRE (settings().get() == Catch::Approx (1.50f));
    REQUIRE (tempFile.existsAsFile());

    // A fresh Settings instance reads back the persisted scale.
    Settings reloaded;
    REQUIRE (reloaded.get() == Catch::Approx (1.50f));

    // Menu has all 7 presets from 50% to 200%.
    const auto menu = settings().createMenu();
    REQUIRE (menu.getNumItems() == static_cast<int> (presets.size()));
}

TEST_CASE ("Editor scales cleanly and resizes freely with consistent header height", "[uiscale]")
{
    using namespace Celine::UiScale;

    const auto tempFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("celine_uiscale_editor_test_" + juce::Uuid().toString() + ".json");

    struct Guard
    {
        juce::File file;
        juce::File previous = Settings::storedFile(); // the suite's own, never the real one
        ~Guard()
        {
            settings().reset();
            Settings::useFileForTesting (previous);
            file.deleteFile();
        }
    } guard { tempFile };

    Settings::useFileForTesting (tempFile);
    settings().reset();

    // Every plugin shares the exact same logical toolbar height (45 px), so at any
    // scale multiplier the header height (45 * scale) is identical across the suite.
    REQUIRE (Celine::Theme::toolbarHeight == 45);

    PluginProcessor plugin;
    auto* editor = plugin.createEditorAndMakeActive();
    REQUIRE (editor != nullptr);

    struct Closer
    {
        PluginProcessor& p;
        juce::AudioProcessorEditor* e;
        ~Closer() { p.editorBeingDeleted (e); delete e; }
    } closer { plugin, editor };

    // Editor itself must stay at identity transform (transform lives on ScaledContent).
    CHECK (editor->getTransform().isIdentity());

    // Free resizing: no fixed aspect ratio.
    REQUIRE (editor->isResizable());
    if (auto* constrainer = editor->getConstrainer())
        CHECK (constrainer->getFixedAspectRatio() == 0.0);

    auto& content = contentOf (*editor);
    REQUIRE (&content != editor);

    const int baseWidth = editor->getWidth();
    const int baseHeight = editor->getHeight();
    REQUIRE (baseWidth > 0);
    REQUIRE (baseHeight > 0);

    // Scaling down to 50% halves the editor's physical bounds and scales ScaledContent by 0.5.
    settings().set (0.50f);
    settings().sendSynchronousChangeMessage();

    CHECK (editor->getTransform().isIdentity());
    CHECK (std::abs (editor->getWidth() - juce::roundToInt (static_cast<float> (baseWidth) * 0.5f)) <= 2);
    CHECK (std::abs (editor->getHeight() - juce::roundToInt (static_cast<float> (baseHeight) * 0.5f)) <= 2);
    CHECK (content.getTransform().mat00 == Catch::Approx (0.50f).margin (0.01f));

    // Scaling back to 100% restores the original logical size without drift.
    settings().set (1.00f);
    settings().sendSynchronousChangeMessage();

    CHECK (std::abs (editor->getWidth() - baseWidth) <= 2);
    CHECK (std::abs (editor->getHeight() - baseHeight) <= 2);
    CHECK (content.getTransform().mat00 == Catch::Approx (1.00f).margin (0.01f));
}
