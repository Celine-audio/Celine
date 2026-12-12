#pragma once

#include "PluginProcessor.h"
#include "PresetLibrary.h"
#include "Schematic/SchematicHistory.h"
#include "ui/PluginLookAndFeel.h"
#include "ui/ControlStrip.h"
#include "ui/EditorPanels.h"
#include "ui/SchematicCanvas.h"
#include <CelineUI/Theme.h>
#include "ui/UiScale.h"
#include <CelineUI/UpdatePrompts.h>
#include "ui/Lean.h"
#include "ui/ToolbarWidgets.h"
#include "ui/PresetLibraryPanel.h"
#include "ui/TraceWindow.h"
#include "ui/Motion.h"
#include "ui/ZoomStrip.h"
#include "ui/ActionBar.h"
#include "ui/WorkflowTabs.h"
#include "ui/PlayPage.h"
#include "ui/TestPage.h"

// Forward-declared: only the standalone build has the definition.
namespace juce
{
    class StandalonePluginHolder;
}

//==============================================================================
/** The plugin window: palette, sheet, inspector, console and the circuit's controls.

    Drawing changes are instant; Rebuild turns the drawing into a running circuit, and
    lights up while the sound is behind the drawing. */
class PluginEditor : public juce::AudioProcessorEditor,
                     private juce::Timer,
                     private juce::ChangeListener
{
public:
    explicit PluginEditor (PluginProcessor&);
    ~PluginEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** The host's scale times Theme::uiScale: the window always draws its interface that much
        larger. JUCE keeps this the editor's only transform, which every wrapper sizes by. */
    void setScaleFactor (float newScale) override;
    void parentHierarchyChanged() override;

    /** The processor replaced the schematic (preset load or session restore). */
    void schematicChangedExternally();

    /** Loads a .celsch through the processor. Every preset load goes through here. */
    bool loadPresetFile (const juce::File& file);

    /** Merges a .celsch into the current drawing and selects what was added. On failure
        the drawing is left untouched. */
    bool importSchematicFile (const juce::File& file);

    /** Loads a shipped example by index. */
    void loadFactoryPreset (int index);

    /** Read-only access to the sheet. Changes go through the editor, which keeps undo,
        Rebuild and the modified dot in step. */
    const Celine::SchematicCanvas& getCanvas() const noexcept { return canvas; }

    /** The preset the toolbar shows, or empty. */
    juce::String getLoadedPresetName() const { return presetsButton.getPresetName(); }

    /** Whether that preset is a shipped example. */
    bool isFactoryPresetLoaded() const { return presetsButton.isFactoryPreset(); }

    /** The dBu display setting, stored per machine. */
    static bool levelsShownInDbu();
    static void setLevelsShownInDbu (bool inDbu);

    /** Whether the inspector shows the shortcut list when nothing is selected. Per machine,
        on by default. */
    static bool inspectorShortcutsShown();
    static void setInspectorShortcutsShown (bool shown);

private:
    /** Paints the scaled chrome (header background, logo, wordmark) inside `root`. */
    void paintContent (juce::Graphics&);

    /** The top toolbar; takes its height off `area`. */
    void layOutToolbar (juce::Rectangle<int>& area);

    /** LEAN's masthead, reading "CÉLINE | DESIGNER 2". */
    void paintMasthead (juce::Graphics&);

    /** How far the masthead's mark and name reach from the window's left edge. */
    static int mastheadWidth();

    /** LEAN's page under the toolbar, inset from the window; the sheet fills it. */
    juce::Rectangle<int> page;
    static constexpr int pageInset = 10;

    /** The bottom band, then the sheet, then the floating panels. */
    void layOutPanels (juce::Rectangle<int> area);

    /** Places the palette, inspector and console over the sheet, each sized to its
        contents. Called again whenever one of them changes size. */
    void layOutFloatingPanels();

    /** The bottom band's bars, aligned under the palette and inspector. Runs after
        layOutFloatingPanels. */
    void layOutBand();

    void buildToolbar();
    void buildPanels();
    void buildBottomBand();

    /** One frame of whatever is moving (see Motion.h); runs on the display's refresh. */
    void animationFrame();

    /** The mouse lines of the inspector's shortcut list. */
    void applyMouseHints();

    /** The floating actions, by this point on the canvas; and away. */
    void showActions (juce::Point<int> atOnCanvas);
    void hideActions();
    void placeActions();

    /** Tells the trace window which probes and scopes the sheet has. */
    void refreshTraces();

    /** The trace window and its button, where the band's layout has put the strip, opened
        as far as tracesOpen has got. */
    void placeTraces();

    /** Shows DESIGN, PLAY or TEST: the sheet and its panels, the amp, or the bench. */
    void showWorkflow (Celine::Workflow);

    /** The circuit's controls changed: both strips, the band's and the amp head's. */
    void refreshControls();

    /** What the amp head's plate says: the preset's name and what it is. */
    void refreshPlayName();

    void rebuildCircuit();
    void markPending();
    /** A strip control moved: update the parts it works, and redraw. */
    void writeControlPositionToSchematic (const std::vector<int>& elementIds, float position);
    void showSettingsMenu();

    /** The floppy disk's menu: Save, or export to KiCad. */
    void showSaveMenu();

    /** Sets what the INPUT and OUTPUT knobs display: gain in dB, or the equivalent dBu
        level when the dBu setting is on (see PluginProcessor::inputGainToDbu). */
    void applyLevelReadouts();

    /** The smallest window size. resized() won't store a size below it. 1024 x 768 fits
        the whole palette and the zoom card under it without scrolling (a palette row more
        needs 35 px more, Theme::paletteRowHeight); the width may grow, see narrowestWindow(). */
    int minimumWidth = 0;
    static constexpr int smallestWidth = 1024;
    static constexpr int minimumHeight = 768;

    /** The zoom card's gap under the palette. */
    static constexpr int zoomGap = 8;

    /** The narrowest window that still fits the console between palette and inspector. */
    int narrowestWindow() const;

    void showPresetFromProcessor();

    void showAboutDialog();

    /** The theme changed: re-apply colours here and in every child. */
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    /** Colours handed to children with setColour. Called again on every theme change. */
    void applyColours();

    /** Rebuild's colour: amber while a rebuild is pending, the normal fill otherwise. */
    void refreshRebuildButtonColour();

    /** The standalone window's audio holder, or null in a plugin host. */
    static juce::StandalonePluginHolder* standalonePluginHolder();
    void updateToolButtons();
    /** The Save and Load dialogs. */
    void browseForCircuit (bool saving);

    /** Picks an impulse response for the selected Output terminal. */
    void browseForCabinetFile();

    /** Picks an audio file for the input file player. */
    void browseForInputFile();

    /** Reports the last file load in the console, once. Polled from the timer. */
    void reportInputFileLoads();

    /** Copies one scope's trace out of the processor. */
    bool readScopeTrace (int elementId, Celine::ScopeReading& out) const;

    /** Picks a .celsch to add to the current sheet. */
    void browseForImport();

    /** Reloads the cabinet and reports a failure. Live: no rebuild needed. */
    void applyCabinetChange();
    void setStatus (const juce::String& message, bool isError);
    void timerCallback() override;

    // ==========================================================================
    // Undo (see SchematicHistory).
    void recordUndoState();
    void undo();
    void redo();
    void updateActionButtons();

    SchematicModel::SchematicHistory history;

    /** True once the current gesture's starting state is recorded, so a drag is one undo
        step. */
    bool gestureRecorded = false;

    // ==========================================================================
    // Presets.

    /** Opens or closes the library under the preset field. */
    void showPresetLibrary();
    void closePresetLibrary();
    bool isPresetLibraryShowing() const { return presetLibrary.isVisible(); }

    /** Under the preset field, as tall as its rows or the room available. */
    void placePresetLibrary();

    /** Gives the library the folder, the factory examples and the loaded preset. */
    void refreshPresetLibrary();

    /** Clears the sheet ("New empty sheet"). */
    void startNewSheet();

    void choosePresetFolder();

    /** Standalone only: uses the OS window frame instead of JUCE's. */
    void adoptNativeTitleBar();

    /** Asks for a preset folder the first time the plugin opens on this machine. */
    void offerPresetFolderOnFirstRun();

    PluginProcessor& processorRef;

    /** Declared before the child components so it outlives them. */
    PluginLookAndFeel lookAndFeel;

    // Needed for any tooltip to show.
    juce::TooltipWindow tooltips { this, 600 };

    // Scaled inner container so the editor stays at identity transform while the whole
    // interface scales cleanly from 50% to 200%, keeping the 45 px header identical to
    // AURA, GALLERY, and PHONICS at every scale.
    Celine::UiScale::ScaledContent root;
    Celine::UiScale::Host scaleHost;

    // ==========================================================================
    // Resizing gives all the extra space to the sheet.

    // Toolbar.
    /** The only text button in the toolbar. */
    juce::TextButton rebuildButton { "Rebuild" };

    /** Save and Load. */
    std::unique_ptr<Celine::IconButton> saveButton, loadButton;

    /** Adds another sheet to this one. */
    std::unique_ptr<Celine::IconButton> importButton;

    /** The preset folder icon at the right end of the preset field. Always clickable. */
    std::unique_ptr<Celine::IconButton> presetFolderButton;

    /** The undo/redo card sitting directly above the palette, styled like ZoomStrip. */
    class UndoBar : public juce::Component
    {
    public:
        static constexpr int height = Celine::ZoomStrip::height;

        void paint (juce::Graphics& g) override
        {
            g.setColour (Celine::Theme::panel());
            g.fillRoundedRectangle (getLocalBounds().toFloat(), Celine::Theme::paletteCornerRadius);
        }
    };

    /** Undo / Redo button inside UndoBar: mirrors GlyphButton's hover pill on the light
        panel card, showing icon + word when unfolded and icon alone when folded. */
    class UndoActionButton : public Celine::Vitalo::IconButton
    {
    public:
        UndoActionButton (const juce::String& name, const char* svgName)
            : Celine::Vitalo::IconButton (name, std::unique_ptr<juce::Drawable>()), assetName (svgName), labelText (name)
        {
            setDrawsFrame (false);
            setWantsKeyboardFocus (false);
            setTooltip (name);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
            reloadArtwork();
        }

        void lookAndFeelChanged() override
        {
            reloadArtwork();
            repaint();
        }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto bounds = getLocalBounds().toFloat();
            const bool live = isEnabled();

            if (live && (highlighted || down))
            {
                g.setColour (down ? Celine::Theme::pill().darker (0.08f) : Celine::Theme::pill());
                g.fillRoundedRectangle (bounds, Celine::Theme::paletteEntryCornerRadius + 2.0f);
            }

            const float alpha = ! live ? 0.25f : (highlighted || down) ? 0.95f : 0.72f;
            const bool showLabel = bounds.getWidth() >= 76.0f;
            const auto font = Celine::Fonts::bold (12.0f);
            constexpr float iconSize = 14.0f;
            constexpr float gap = 6.0f;
            const float textW = showLabel ? juce::GlyphArrangement::getStringWidth (font, labelText) : 0.0f;
            const float totalW = iconSize + (showLabel ? gap + textW : 0.0f);
            const float x0 = bounds.getCentreX() - totalW * 0.5f;

            if (artwork != nullptr)
                artwork->drawWithin (g, { x0, bounds.getCentreY() - iconSize * 0.5f, iconSize, iconSize },
                                     juce::RectanglePlacement::centred, alpha);

            if (showLabel)
            {
                g.setColour (Celine::Theme::textOnPanel().withAlpha (alpha));
                g.setFont (font);
                g.drawText (labelText,
                            juce::Rectangle<float> (x0 + iconSize + gap, bounds.getY(), textW + 4.0f, bounds.getHeight()).toNearestInt(),
                            juce::Justification::centredLeft, false);
            }
        }

    private:
        void reloadArtwork()
        {
            artwork = Celine::Assets::drawable (assetName);
            if (artwork != nullptr)
                Celine::Assets::tint (*artwork, Celine::Theme::textOnPanel());
        }

        const char* assetName;
        juce::String labelText;
        std::unique_ptr<juce::Drawable> artwork;
    };

    UndoBar undoBar;

    /** The selection actions, placed inside undoBar above the palette. */
    enum class Action { Undo, Redo, count };
    std::array<std::unique_ptr<Celine::IconButton>,
               static_cast<size_t> (Action::count)> actionButtons;

    Celine::IconButton& actionButton (Action a)
    {
        return *actionButtons[static_cast<size_t> (a)];
    }

    /** The preset field. */
    Celine::PresetButton presetsButton;

    /** The preset library. Kept alive so opened folders stay open. */
    Celine::PresetLibraryPanel presetLibrary;

    /** Covers the window behind the open library; a click on it closes the library. */
    struct LibraryDismisser : juce::Component
    {
        std::function<void()> onClick;
        void mouseDown (const juce::MouseEvent&) override { if (onClick) onClick(); }
    };

    LibraryDismisser libraryDismisser;

    /** Built in the constructor, since it needs the icon artwork. */
    std::unique_ptr<Celine::IconButton> settingsButton;

    /** The house mark, at the masthead's left (Ui::drawMasthead). */
    std::unique_ptr<juce::Drawable> logo;


    /** The INPUT and OUTPUT bars at the ends of the bottom band, square as every LEAN
        panel is. The ControlStrip sits between them. */
    class BandBar : public juce::Component
    {
       public:
        void paint (juce::Graphics& g) override
        {
            g.setColour (Celine::Theme::panel());
            g.fillRect (getLocalBounds());
        }
    };

    BandBar inputBar, channelsBar, outputBar;

    /** Top of the bottom band. */
    int bandTop = 0;

    /** The band's row: its span and bar height. */
    juce::Rectangle<int> bandRow;

    /** Kept alive while a file dialog is open. */
    std::unique_ptr<juce::FileChooser> fileChooser;

    /** The input file's dialog. Separate, because replacing a FileChooser closes its
        dialog. */
    std::unique_ptr<juce::FileChooser> inputFileChooser;

    /** Where the last save or load went; the next dialog opens there. */
    juce::File lastCircuitFile;

    /** Where the last impulse response came from. */
    juce::File lastCabinetFile;

    /** The player's finished-load count last reported, so reopening the window doesn't
        report an old load. */
    int reportedInputFileLoads = 0;

    /** Updates the preset field. Called wherever the loaded preset changes. */
    void setLoadedPreset (const juce::File& file);
    void setLoadedFactoryPreset (const juce::String& name);
    void markPresetModified();

    /** The user's preset folder. */
    PresetLibrary presets;

    // ==========================================================================
    // Main panels. The sheet fills the window; the others float over it.
    Celine::ElementPalette palette;
    Celine::SchematicCanvas canvas;

    /** The sheet's zoom, a card under the palette and as wide as it. */
    Celine::ZoomStrip zoomStrip;

    /** The actions a right click brings up under the CAD controls, where it was clicked;
        and what puts it away when anything else is clicked. */
    Celine::ActionBar actionBar;
    juce::Rectangle<int> actionsHome;

    struct ActionDismisser : juce::MouseListener
    {
        std::function<void (const juce::MouseEvent&)> onMouseDown;
        void mouseDown (const juce::MouseEvent& e) override { if (onMouseDown) onMouseDown (e); }
    };

    ActionDismisser actionDismisser;
    Celine::ElementInspector inspector;

    /** The last build's messages. */
    Celine::MessageConsole console;

    //==========================================================================
    /** The circuit's controls (see ControlStrip). */
    Celine::ControlStrip controlStrip;

    /** DESIGN | PLAY | TEST beside the masthead, and the two pages besides the sheet. Each
        page covers the page area while it is in front. */
    Celine::WorkflowTabs workflowTabs;
    Celine::PlayPage playPage;
    Celine::TestPage testPage;
    Celine::Workflow workflow = Celine::Workflow::design;

    /** Whether the inspector and the console were up when DESIGN was left, to put them back. */
    bool inspectorWasShowing = false, consoleWasShowing = false;

    /** The probes' and scopes' live traces, and the button they fold to; both only while
        the sheet has one. `traceHome` is where the window sits open. */
    Celine::TraceWindow traceWindow;
    Celine::TraceWindowButton traceButton;
    juce::Rectangle<int> traceHome;

    // What moves, and how far it has got (see Motion.h): the inspector's height, which
    // follows what it shows, the trace window opening, and the floating actions.
    Celine::Motion::Tween inspectorHeight { -1.0f }, tracesOpen { 1.0f }, actionsOpen;

    /** Set while the inspector's own content changes its size, so that resizes and not
        the window's do. */
    bool inspectorResizing = false;

    /** Where the palette and inspector sit when showing, wherever they are sliding: the
        band lines up with these, not with a panel on its way out. */
    juce::Rectangle<int> paletteHome, inspectorHome;

    // ==========================================================================
    // The plugin's own controls.
    juce::Slider inputSlider, outputSlider;
    /** Input and output gain at the ends of the band. */
    Celine::HeadingLabel inputLabel { {}, "INPUT" }, outputLabel { {}, "OUTPUT" };
    std::unique_ptr<Celine::PowerButton> bypassButton;
    juce::ComboBox channelModeBox;
    Celine::HeadingLabel channelModeLabel { {}, "CHANNELS" };

    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    std::unique_ptr<SliderAttachment> inputAttachment, outputAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> channelModeAttachment;

    bool pendingRebuild = false;

    /** Whether this window has considered the first-run preset question yet. */
    bool presetFolderChecked = false;

    /** The preset question, while it is up. Null once answered. */
    juce::Component::SafePointer<juce::DocumentWindow> openPrompt;

    /** The update check's questions (CelineUI/UpdatePrompts.h), asked after the preset one. */
    Celine::UpdatePrompts updates { *this, Ui::skin };

    bool nativeTitleBarChecked = false;

    /** Held samples already reported, and when the last report went up. */
    juce::int64 reportedHeldSamples = 0;
    juce::uint32 lastHeldReportMs = 0;
    void reportHeldSamples();

    /** Last member so display-refresh callbacks stop before any child or tween is destroyed. */
    juce::VBlankAttachment frames { this, [this] { animationFrame(); } };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginEditor)
};
