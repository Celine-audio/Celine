#include "UiScale.h"

#include "ProductInfo.h"
#include <CelineEngine/Components/Finite.h>

#include <cmath>

namespace Celine::UiScale
{
    namespace
    {
        constexpr int fileVersion = 1;
        constexpr auto versionKey = "celineUiScale";
        constexpr auto scaleKey = "scale";

        juce::File& storedFileOverride()
        {
            static juce::File file;
            return file;
        }
    }

    float clamp (float scale) noexcept
    {
        if (! CircuitComponents::Finite::isFinite (scale))
            return defaultScale;

        return juce::jlimit (minScale, maxScale, scale);
    }

    juce::String formatPercent (float scale)
    {
        return juce::String (juce::roundToInt (clamp (scale) * 100.0f)) + "%";
    }

    //==========================================================================
    Settings::Settings()
    {
        restore();
    }

    Settings::~Settings() = default;

    void Settings::set (float newScale)
    {
        const auto clamped = clamp (newScale);

        if (std::abs (clamped - scale) < 0.001f)
            return;

        scale = clamped;
        if (saveTo (storedFile()))
            lastSeenOnDisk = storedFile().getLastModificationTime();
        sendChangeMessage();
    }

    void Settings::reset()
    {
        set (defaultScale);
    }

    void Settings::refreshFromDisk()
    {
        const auto file = storedFile();
        const auto stamp = file.getLastModificationTime();

        if (stamp == lastSeenOnDisk)
            return;

        lastSeenOnDisk = stamp;

        if (! file.existsAsFile())
            return;

        const auto before = scale;
        loadFrom (file);

        if (std::abs (scale - before) >= 0.001f)
            sendChangeMessage();
    }

    juce::PopupMenu Settings::createMenu() const
    {
        juce::PopupMenu menu;

        for (const auto preset : presets)
        {
            juce::PopupMenu::Item item (formatPercent (preset));
            item.isTicked = std::abs (scale - preset) < 0.01f;
            item.setAction ([preset] { settings().set (preset); });
            menu.addItem (item);
        }

        return menu;
    }

    void Settings::addToMenu (juce::PopupMenu& menu, const juce::String& title) const
    {
        menu.addSubMenu (title, createMenu());
    }

    juce::File Settings::storedFile()
    {
        if (const auto& override_ = storedFileOverride(); override_ != juce::File{})
            return override_;

        juce::PropertiesFile::Options options;
        options.applicationName = "uiScale";
        options.filenameSuffix = ".json";
        options.folderName = juce::String (juce::CharPointer_UTF8 (ProductInfo::companyName));
        options.osxLibrarySubFolder = "Application Support";

        return options.getDefaultFile();
    }

    void Settings::useFileForTesting (const juce::File& file)
    {
        storedFileOverride() = file;
    }

    void Settings::restore()
    {
        const auto file = storedFile();

        if (file.existsAsFile())
            loadFrom (file);

        lastSeenOnDisk = file.getLastModificationTime();
    }

    void Settings::loadFrom (const juce::File& file)
    {
        juce::var parsed;

        if (juce::JSON::parse (file.loadFileAsString(), parsed).failed())
            return;

        const auto* root = parsed.getDynamicObject();

        if (root == nullptr || ! root->hasProperty (scaleKey))
            return;

        const auto prop = root->getProperty (scaleKey);

        if (prop.isDouble() || prop.isInt() || prop.isInt64())
            scale = clamp (static_cast<float> (static_cast<double> (prop)));
    }

    bool Settings::saveTo (const juce::File& file) const
    {
        if (! file.getParentDirectory().createDirectory())
            return false;

        auto* root = new juce::DynamicObject();
        root->setProperty (versionKey, fileVersion);
        root->setProperty (scaleKey, static_cast<double> (scale));

        return file.replaceWithText (juce::JSON::toString (juce::var (root), false, 4));
    }

    Settings& settings()
    {
        static Settings instance;
        return instance;
    }

    //==========================================================================
    void Host::applyResizeLimits (juce::AudioProcessorEditor& editor, float scale) const
    {
        const int minW = juce::jmax (1, juce::roundToInt (static_cast<float> (limits.minWidth) * scale));
        const int minH = juce::jmax (1, juce::roundToInt (static_cast<float> (limits.minHeight) * scale));
        const int maxW = juce::jmax (minW, juce::roundToInt (static_cast<float> (limits.maxWidth) * scale));
        const int maxH = juce::jmax (minH, juce::roundToInt (static_cast<float> (limits.maxHeight) * scale));

        editor.setResizeLimits (minW, minH, maxW, maxH);

        if (auto* constrainer = editor.getConstrainer())
            constrainer->setFixedAspectRatio (0.0);
    }

    juce::Point<int> Host::targetPhysicalSize (const juce::AudioProcessorEditor& editor,
                                               juce::Point<int> desiredLogical,
                                               float scale) const
    {
        const int clampedLogicalW = juce::jlimit (limits.minWidth, limits.maxWidth, desiredLogical.x);
        const int clampedLogicalH = juce::jlimit (limits.minHeight, limits.maxHeight, desiredLogical.y);

        const int minPhysW = juce::jmax (1, juce::roundToInt (static_cast<float> (limits.minWidth) * scale));
        const int minPhysH = juce::jmax (1, juce::roundToInt (static_cast<float> (limits.minHeight) * scale));
        const int maxPhysW = juce::jmax (minPhysW, juce::roundToInt (static_cast<float> (limits.maxWidth) * scale));
        const int maxPhysH = juce::jmax (minPhysH, juce::roundToInt (static_cast<float> (limits.maxHeight) * scale));

        int physW = juce::jlimit (minPhysW, maxPhysW, juce::roundToInt (static_cast<float> (clampedLogicalW) * scale));
        int physH = juce::jlimit (minPhysH, maxPhysH, juce::roundToInt (static_cast<float> (clampedLogicalH) * scale));

        // Keep newly opened or rescaled windows inside the display's usable area when possible,
        // without violating the minimum physical size.
        const auto& displays = juce::Desktop::getInstance().getDisplays();
        const auto* display = editor.isShowing()
                                  ? displays.getDisplayForRect (editor.getScreenBounds())
                                  : displays.getPrimaryDisplay();

        if (display != nullptr && ! display->userBounds.isEmpty())
        {
            const int maxFitW = juce::roundToInt (static_cast<float> (display->userBounds.getWidth()) * 0.94f);
            const int maxFitH = juce::roundToInt (static_cast<float> (display->userBounds.getHeight()) * 0.92f);

            if (maxFitW >= minPhysW)
                physW = juce::jmin (physW, maxFitW);

            if (maxFitH >= minPhysH)
                physH = juce::jmin (physH, maxFitH);
        }

        return { physW, physH };
    }

    void Host::configure (juce::AudioProcessorEditor& editor,
                          juce::Component& root,
                          int initialLogicalWidth,
                          int initialLogicalHeight)
    {
        settings().refreshFromDisk();
        const float scale = settings().get();

        logicalSize = {
            juce::jlimit (limits.minWidth, limits.maxWidth, initialLogicalWidth),
            juce::jlimit (limits.minHeight, limits.maxHeight, initialLogicalHeight)
        };

        editor.setResizable (true, true);

        // Guard applyResizeLimits only: setResizeLimits constrains a 0x0 editor up to
        // the minimum and fires resized(), which must not overwrite logicalSize or store
        // the minimum before the real initial size is set below.
        {
            const juce::ScopedValueSetter<bool> guard (applyingScale, true);
            applyResizeLimits (editor, scale);
        }

        const auto phys = targetPhysicalSize (editor, logicalSize, scale);
        const bool sameSize = editor.getWidth() == phys.x && editor.getHeight() == phys.y;
        editor.setSize (phys.x, phys.y);

        // If applyResizeLimits already landed on the target size (e.g. default == minimum),
        // setSize is a no-op; run resized() once now that applyingScale is false so the
        // editor lays out and persists its initial logical size.
        if (sameSize)
            editor.resized();
        else
            updateRootBounds (editor, root);
    }

    void Host::applyScale (juce::AudioProcessorEditor& editor, juce::Component& root)
    {
        juce::ignoreUnused (root);
        const float scale = settings().get();

        if (logicalSize.x <= 0 || logicalSize.y <= 0)
            logicalSize = { limits.minWidth, limits.minHeight };

        const juce::ScopedValueSetter<bool> guard (applyingScale, true);
        applyResizeLimits (editor, scale);

        const auto phys = targetPhysicalSize (editor, logicalSize, scale);
        const int beforeW = editor.getWidth();
        const int beforeH = editor.getHeight();
        editor.setSize (phys.x, phys.y);

        // If the host ignored/deferred setSize or the physical size was unchanged, run
        // resized() explicitly so the new scale transform and logical layout are applied.
        if (editor.getWidth() == beforeW && editor.getHeight() == beforeH)
            editor.resized();
    }

    juce::Point<int> Host::updateRootBounds (juce::AudioProcessorEditor& editor, juce::Component& root)
    {
        const int physW = editor.getWidth();
        const int physH = editor.getHeight();

        if (physW <= 0 || physH <= 0)
            return {};

        const float scale = settings().get();
        const int logicalW = juce::jmax (1, juce::roundToInt (static_cast<float> (physW) / scale));
        const int logicalH = juce::jmax (1, juce::roundToInt (static_cast<float> (physH) / scale));

        if (! applyingScale)
            logicalSize = { logicalW, logicalH };

        root.setTransform (juce::AffineTransform::scale (scale));
        root.setBounds (0, 0, logicalW, logicalH);

        return { logicalW, logicalH };
    }
} // namespace Celine::UiScale
