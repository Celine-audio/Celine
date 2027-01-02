#pragma once

#include "PluginProcessor.h"
#include "ui/Icons.h"
#include "PresetLibrary.h"
#include "Schematic/SchematicHistory.h"
#include "ui/PluginLookAndFeel.h"
#include "ui/ControlStrip.h"
#include "ui/LeanControls.h"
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
#include "ui/RenderPage.h"
#include "ui/PaneDivider.h"
#include "ui/ModelLibraryPanel.h"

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

    void parentHierarchyChanged() override;

    /** The processor replaced the schematic (preset load or session restore). */
    void schematicChangedExternally();

    /** Loads a .celsch through the processor. Every preset load goes through here.
        Returns false if the file was rejected or if the loaded schematic failed to build
        (in the latter case the sheet is still opened so the user can inspect and fix it,
        and the console displays the build failure diagnostics). */
    bool loadPresetFile (const juce::File& file);

    /** Where a circuit chosen in the save dialog is written: the name with ".celsch" added
        when it does not end in it already, added rather than put in place of another, since a
        dot in a name ("Plexi 1.2") is no extension. Only that file is ever written, so the
        preset menu, which lists ".celsch" alone, always finds it. */
    static juce::File circuitFileFor (const juce::File& chosen);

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

    /** A click on `clicked` ends typing in a library field, unless it is on the field. Public
        for the tests, which cannot click a window. */
    void releaseLibraryField (juce::Component* clicked);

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

    /** Frames the whole drawing where it is shown: between DESIGN's panels, or in BENCH's
        pane (DESIGN's framing then kept for the way back). */
    void frameDrawing();

    /** The floating actions, by this point on the canvas; and away. */
    void showActions (juce::Point<int> atOnCanvas);
    void hideActions();
    void placeActions();

    /** Tells the trace window which probes and scopes the sheet has. */
    void refreshTraces();

    /** The trace window and its button, where the band's layout has put the strip, opened
        as far as tracesOpen has got. */
    void placeTraces();

    /** Shows DESIGN, BENCH, RENDER or PLAY: the sheet and its panels, the sheet in a pane beside
        the bench, or a full-page workflow (RENDER / PLAY). DESIGN and BENCH slide into each other
        (benchOpen); RENDER and PLAY cover the page at once. */
    void showWorkflow (Celine::Workflow);

    /** The sheet, DESIGN's panels and BENCH, as far as benchOpen has got. DESIGN <-> BENCH
        slides smoothly from the right edge while the drawing glides into the left pane. */
    void placeSheetAndBench();

    /** Compact build-warning console shown at the top of BENCH's schematic pane when the
        schematic has unbuilt edits or the last build failed. */
    void placeSidePaneNotice();
    void refreshSidePaneNotice();

    /** Lets a click on the sheet pick while BENCH's operating point is shown. */
    void refreshPicking();

    /** Opens or closes the model library, sliding in from the window's right-hand edge as
        the bench does. DESIGN's only: another page closes it at once. */
    void setLibraryOpen (bool open);
    bool isLibraryOpen() const noexcept { return libraryOpen.target() > 0.5f; }

    /** The library panel, as far as libraryOpen has got. */
    void placeLibrary();

    /** Where the open library sits: from the palette's right, flush with the window's
        right-hand edge, no wider than its table needs, and above the knob strip. */
    juce::Rectangle<int> libraryArea() const;

    /** A library model was added, edited, taken out or kept: the sheet draws its name and,
        when a part uses it, waits for a rebuild. */
    void libraryModelChanged (const juce::String& modelId);

    /** The knob strip where layOutBand put it, on DESIGN and BENCH alike. */
    void placeStrip();

    /** BENCH's two halves of the page: the pane down the left where the drawing is framed,
        and the bench flush beside it, stopping just above the knob strip when there is one
        so the sheet runs on under the strip. */
    juce::Rectangle<int> benchSheetArea() const;
    juce::Rectangle<int> benchPageArea() const;

    /** Where the drawing is framed on BENCH, as insets of the whole sheet: in the pane, clear
        of the rulers and the bench, and of the strip where a wide one reaches over the pane. */
    juce::BorderSize<int> benchFraming() const;

    /** The circuit's controls changed: both strips, the band's and the amp head's. */
    void refreshControls (bool forceAdoptFromSchematic = false);

    /** What the amp head's plate says: the preset's name and what it is. */
    void refreshPlayName();

    void rebuildCircuit (bool forceAdoptFromSchematic = false);
    void applyBuildResult (const SchematicModel::BuildResult& result,
                           const juce::String& successOverride = {},
                           bool forceAdoptFromSchematic = false);
    void applyLoadedDocumentStatus (const juce::String& fileName);
    void applyConsoleWorkflowVisibility();
    void markPending();
    /** A strip control moved: update the parts it works, and redraw. */
    void writeControlPositionToSchematic (const std::vector<int>& elementIds, float position);
    void showSettingsMenu();

    /** The floppy disk's menu: Save, or export to KiCad. */
    void showSaveMenu();

    /** Sets what the INPUT and OUTPUT knobs display: gain in dB, or the equivalent dBu
        level when the dBu setting is on (see PluginProcessor::inputGainToDbu). */
    void applyLevelReadouts();

    /** Applies a new oversampling factor, rebuilds the circuit, and syncs all selectors. */
    void applyOversamplingFactor (int factor);

    /** Syncs Design/Bench and Play oversampling selectors to the processor's current factor. */
    void syncOversamplingControls();

    /** The smallest window size. resized() won't store a size below it. 1180 x 796 fits
        all four workflow tabs cleanly beside the preset field and actions, plus the full
        palette, its Library row and zoom card without scrolling (a palette row more needs
        35 px more, Theme::paletteRowHeight); the width may grow, see narrowestWindow(). */
    int minimumWidth = 0;
    static constexpr int smallestWidth = 1180;
    static constexpr int minimumHeight = 796;

    /** The zoom card's gap under the palette. */
    static constexpr int zoomGap = 8;

    /** BENCH/RENDER's sheet pane: the processor's share of the page (this to start with, and
        on a double-click of the divider), never narrower than the first (leaving room for the
        top build-status console to display full error messages) nor so wide that the side
        panel has less than the second. */
    static constexpr float defaultBenchSheetShare = 0.36f;
    static constexpr int benchSheetMinimum = 440, benchPageMinimum = 600;

    /** Gives the sheet pane this x, as the divider is dragged: kept within the limits, and
        the view left as it is, so a wider pane shows more of the circuit. */
    void moveBenchDivider (int x);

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

    /** Writes the circuit to `file` and reports how it went. */
    void writeCircuit (const juce::File& file);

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
    void applyHistoryState (const juce::ValueTree& state, const juce::String& label);
    void undo();
    void redo();
    void updateActionButtons();

    /** Resets view, selection, history, and side pages after the schematic is replaced. */
    void resetEditorAfterSheetChange (bool rebuild);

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

    /** Warns that Bench is a SPICE simulation, not physical hardware proof, until the user
        chooses "Never show again". */
    void showBenchDisclaimerOnFirstOpen();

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
    Celine::RebuildButton rebuildButton;

    /** Toggles the real-time audio engine on/off (design-only mode). */
    Celine::AudioEngineButton audioEngineButton;

    /** Save and Load. */
    std::unique_ptr<Celine::IconButton> saveButton, loadButton;

    /** Adds another sheet to this one. */
    std::unique_ptr<Celine::IconButton> importButton;

    /** The preset folder icon at the right end of the preset field. Always clickable. */
    std::unique_ptr<Celine::IconButton> presetFolderButton;

    /** The undo/redo bar sitting directly above the palette in DESIGN mode. */
    class UndoBar : public juce::Component
    {
    public:
        static constexpr int height = 28;

        void paint (juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour (Celine::Theme::phTile());
            g.fillRect (b);
            g.setColour (Celine::Theme::phRule());
            g.drawRect (b, 1.0f);
            g.fillRect (b.getCentreX() - 0.5f, b.getY() + 6.0f, 1.0f, b.getHeight() - 12.0f);
        }
    };

    /** Clean LEAN Undo / Redo button inside UndoBar: spaced uppercase typography when
        the palette is unfolded, the undo and redo icons when folded. */
    class UndoActionButton : public Celine::IconButton
    {
    public:
        UndoActionButton (const juce::String& name, bool isUndoAction)
            : Celine::IconButton (name, std::unique_ptr<juce::Drawable>()), isUndo (isUndoAction)
        {
            setDrawsFrame (false);
            setWantsKeyboardFocus (false);
        }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto b = getLocalBounds().toFloat();
            const bool usable = isEnabled();

            if (usable && (down || highlighted))
            {
                g.setColour (down ? Celine::Theme::phFill() : Celine::Theme::phTrack());
                g.fillRect (b);
            }

            const auto ink = usable ? Celine::Theme::phInk() : Celine::Theme::phDim().withAlpha (0.45f);
            if (b.getWidth() >= 56.0f)
            {
                const auto font = Ui::spaced (Ui::medium (7.8f), 1.3f);
                Ui::text (g, isUndo ? "UNDO" : "REDO", b, font, ink, juce::Justification::centred);
                return;
            }

            // Folded palette (~22 px per half): the undo and redo icons.
            Celine::Icons::draw (g, isUndo ? "undo.svg" : "redo.svg", b, 12.0f, ink);
        }

    private:
        bool isUndo = true;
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


    /** The INPUT and OUTPUT bars at the ends of the bottom band, framed with LEAN's 1px rule.
        The ControlStrip sits between them. */
    class BandBar : public juce::Component
    {
       public:
        void paint (juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour (Celine::Theme::panel());
            g.fillRect (b);
            g.setColour (Celine::Theme::phRule());
            g.drawRect (b, 1.0f);
        }
    };

    BandBar inputBar, channelsBar, outputBar, oversamplingBar;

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

    /** Keeps every icon's tinted copy while the window is open, so none is read again on
        every paint (Icons.h). */
    Celine::Icons::Keeper icons;
    Celine::ElementInspector inspector;

    /** The last build's messages. */
    Celine::MessageConsole console;

    //==========================================================================
    /** The circuit's controls (see ControlStrip). */
    Celine::ControlStrip controlStrip;

    /** DESIGN | BENCH | RENDER | PLAY beside the masthead, and the pages besides the sheet.
        RENDER and PLAY cover the page while in front; BENCH shares it with the sheet's pane. */
    Celine::WorkflowTabs workflowTabs;
    Celine::PlayPage playPage;
    Celine::TestPage testPage;
    Celine::RenderPage renderPage;

    /** The edge between BENCH's sheet and the side panel, dragged to give either more room. */
    Celine::PaneDivider benchDivider;

    /** Top-of-pane console card on BENCH warning when the circuit has unbuilt changes or
        the last build failed. */
    class SidePaneBuildNotice : public juce::Component
    {
       public:
        SidePaneBuildNotice();

        bool setState (bool failed, bool pending, const juce::String& detail);
        void applyColours();
        bool hasNotice() const noexcept { return failed || pending; }
        bool isError() const noexcept { return failed; }
        const juce::String& getHeadline() const noexcept { return headline; }
        int getPreferredHeight (int width) const;

        void paint (juce::Graphics&) override;

        static constexpr int height = 46;

       private:
        bool failed = false;
        bool pending = false;
        juce::String headline, detail;
        std::unique_ptr<juce::Drawable> promptIcon;
    };

    SidePaneBuildNotice sidePaneNotice;
    juce::String lastBuildError;

    /** The model library, opened from the palette's Library entry (see setLibraryOpen). */
    Celine::ModelLibraryPanel libraryPanel;
    Celine::Workflow workflow = Celine::Workflow::design;

    /** Whether the console was up when DESIGN was left, to put it back. */
    bool consoleWasShowing = false;

    /** The probes' and scopes' live traces, and the button they fold to; both only while
        the sheet has one. `traceHome` is where the window sits open. */
    Celine::TraceWindow traceWindow;
    Celine::TraceWindowButton traceButton;
    juce::Rectangle<int> traceHome;

    // What moves, and how far it has got (see Motion.h): the inspector's height, which
    // follows what it shows, the trace window opening, and the floating actions.
    Celine::Motion::Tween inspectorHeight { -1.0f }, tracesOpen { 1.0f }, actionsOpen;

    /** 0 on DESIGN, 1 on BENCH: how far BENCH's side panel has slid in. */
    Celine::Motion::Tween benchOpen;

    static constexpr bool isFullPageWorkflow (Celine::Workflow w) noexcept
    {
        return w == Celine::Workflow::play || w == Celine::Workflow::render;
    }

    /** 0 closed, 1 open: how far the model library has slid in. */
    Celine::Motion::Tween libraryOpen;

    /** The two ends of that move as the sheet is looked at: DESIGN's view as it was left,
        and the drawing framed in BENCH's pane (or as panned there). In between, the view is
        the one mixed with the other, so the drawing glides into the pane. */
    Celine::SchematicCanvas::View designView, benchView;

    /** Where the knob strip goes, as layOutBand works it out: the same on DESIGN and BENCH. */
    juce::Rectangle<int> stripOnDesign;

    /** The sheet gliding to an operating point row that was clicked, from one view to the
        other. */
    Celine::Motion::Tween viewGlide;
    Celine::SchematicCanvas::View glideFrom, glideTo;

    /** The pane size benchView was framed for, to frame again when the window resizes. */
    juce::Point<int> benchFramedFor;

    /** What the palette, inspector and traces cover on DESIGN, which zoomToFit frames
        between; given to the canvas only on DESIGN. */
    juce::BorderSize<int> designFraming;

    /** Set while the inspector's own content changes its size, so that resizes and not
        the window's do. */
    bool inspectorResizing = false;

    /** Where the palette and inspector sit when showing, wherever they are sliding: the
        band lines up with these, not with a panel on its way out. */
    juce::Rectangle<int> paletteHome, inspectorHome;

    // ==========================================================================
    // The plugin's own controls.
    std::unique_ptr<Celine::LeanLevelField> inputField, outputField;
    /** Input and output gain at the ends of the band. */
    Celine::HeadingLabel inputLabel { {}, "INPUT" }, outputLabel { {}, "OUTPUT" };
    std::unique_ptr<Celine::PowerButton> bypassButton;
    juce::ComboBox channelModeBox, oversamplingBox;
    Celine::HeadingLabel channelModeLabel { {}, "CHANNELS" }, oversamplingLabel { {}, "OVERSAMPLING" };
    int syncedOversamplingFactor = 1;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> channelModeAttachment;

    bool pendingRebuild = false;

    /** Whether this window has considered the first-run preset question yet. */
    bool presetFolderChecked = false;
    bool benchDisclaimerChecked = false;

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
