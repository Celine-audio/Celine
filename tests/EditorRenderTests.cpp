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
