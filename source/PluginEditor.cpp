#include "PluginEditor.h"

// Unconditional: JucePlugin_Build_Standalone is also defined for the test runner, and
// getInstance() returns null outside a standalone anyway.
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#include "Schematic/ExampleSchematics.h"
#include "interchange/KiCadSchematic.h"
#include "ProductInfo.h"

#include <CelineUI/EmbeddedAssets.h>
#include "ui/Lean.h"

namespace
{
    /** A single ellipsis character, not three full stops. */
    const juce::String ellipsis = juce::String::fromUTF8 ("\xe2\x80\xa6");
}


//==============================================================================
PluginEditor::PluginEditor (PluginProcessor& p)
    : AudioProcessorEditor (&p), processorRef (p), canvas (p.getSchematic()), controlStrip (p), playPage (p), testPage (p), renderPage (p)
{
    setLookAndFeel (&lookAndFeel);

    // Not opaque: the tooltip's rounded corners aren't painted, and an opaque component
    // must fill every pixel.
    tooltips.setOpaque (false);

    root.onPaint = [this] (juce::Graphics& g) { paintContent (g); };
    addAndMakeVisible (root);

    // One palette and one UI scale per process: a change reaches every window.
    Celine::Theme::palette().addChangeListener (this);
    Celine::UiScale::settings().addChangeListener (this);

    // Pick up a theme another instance may have saved.
    Celine::Theme::palette().refreshFromDisk();

    // And models another instance may have added to the library.
    SchematicModel::ModelLibrary::instance().refreshFromDisk();

    // Standalone only: JUCE's Options menu and Audio/MIDI dialog use the default look and
    // feel, which in a DAW is the host's.
    if (processorRef.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
        juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    buildToolbar();
    buildPanels();
    buildBottomBand();

    // PLAY and RENDER cover the page while in front; BENCH slides beside the sheet's pane (see showWorkflow).
    root.addChildComponent (playPage);
    root.addChildComponent (testPage);
    root.addChildComponent (renderPage);

    // The operating point's row under the pointer, pointed out on BENCH's sheet.
    testPage.onHighlight = [this] (const Bench::OnSheet& on) { canvas.setHighlighted (on.elementIds, on.wireIds); };

    // On the operating point's tab, a click on the sheet picks, and what is picked is read in
    // the bench's inspector.
    canvas.onPicked = [this] (int elementId, int wireId) { testPage.pickOnSheet (elementId, wireId); };
    testPage.onInspectedChanged = [this] { refreshPicking(); };

    // The edge between BENCH/RENDER's sheet and the side panel: dragged, either gets more room.
    root.addChildComponent (benchDivider);
    root.addChildComponent (sidePaneNotice);
    benchDivider.onDrag = [this] (int x) { moveBenchDivider (x); };
    benchDivider.onReset = [this]
    {
        moveBenchDivider (page.getX() + juce::roundToInt (static_cast<float> (page.getWidth()) * defaultBenchSheetShare));
    };

    // A row clicked there is brought into view: the sheet glides to it, as it glides into
    // the pane.
    testPage.onShow = [this] (const Bench::OnSheet& on)
    {
        const auto to = canvas.viewShowing (on.elementIds, on.wireIds);
        if (! to.isValid())
            return;

        glideFrom = canvas.getView();
        glideTo = to;
        viewGlide.setTarget (0.0f, false);
        viewGlide.setTarget (1.0f, isShowing());

        if (! viewGlide.isMoving())
            canvas.setView (glideTo);
    };

    playPage.onControlMoved = [this] (const std::vector<int>& ids, float position)
    { writeControlPositionToSchematic (ids, position); };

    // The cabinet edited on PLAY is the Output terminal's, as the inspector edits it.
    playPage.onCabinetChanged = [this]
    {
        applyCabinetChange();
        inspector.setElement (canvas.getSelectedElement());
    };

    playPage.onOversamplingChanged = [this] (int factor) { applyOversamplingFactor (factor); };

    workflowTabs.onChange = [this] (Celine::Workflow w) { showWorkflow (w); };
    root.addAndMakeVisible (workflowTabs);

    // Turning update checks on or off, from the menu or a question, is reported on the status line.
    updates.onChecksChanged = [safe = juce::Component::SafePointer<PluginEditor> (this)] (bool enabled)
    {
        if (safe == nullptr)
            return;

        safe->setStatus (enabled ? "Update checks on. " + PresetLibrary::getProductName()
                                       + " will look for a newer version once each time it starts."
                                 : juce::String ("Update checks off. Turn them back on from the Settings menu."),
                         false);
    };

    // After the children exist (applyColours reaches into them), before setSize triggers
    // resized().
    applyColours();

    // Show the preset already loaded.
    lastCircuitFile = processorRef.presetFile;
    showPresetFromProcessor();

    // A preset load or session restore replaces the drawing. Bounced to the message
    // thread, since some hosts restore state from another one.
    processorRef.setOnSchematicReplaced ([safe = juce::Component::SafePointer<PluginEditor> (this)]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                safe->schematicChangedExternally();
        });
    });

    // Parameters may have moved (automation) with no editor open; sync the drawing before
    // building the strip.
    processorRef.adoptControlPositions();

    refreshControls();
    updateToolButtons();
    refreshTraces();

    // The baseline: undo stops here.
    history.reset (processorRef.getSchematic().toValueTree());

    // Samples held and file loads before this window opened were never in front of anyone;
    // report only new ones.
    reportedHeldSamples = processorRef.getHeldSampleTotal();
    reportedInputFileLoads = processorRef.getInputFilePlayer().getStatus().loadsFinished;
    updateActionButtons();

    minimumWidth = narrowestWindow();
    const int minWidth = minimumWidth;
    const int minHeight = minimumHeight;

    // Read before configure(): that call fires resized(), which stores the size.
    const auto storedWidth = processorRef.editorWidth.load();
    const auto storedHeight = processorRef.editorHeight.load();

    scaleHost.setLimits ({ minWidth, minHeight, 4000, 3000 });
    scaleHost.configure (*this, root, storedWidth, storedHeight);

    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<PluginEditor> (this)]
    {
        if (safe != nullptr)
            safe->frameDrawing();
    });

    // The page the last window showed.
    showWorkflow (Celine::WorkflowTabs::fromStored (processorRef.workflow));

    // Surface any build failure from a headless state restore before the editor opened.
    if (processorRef.didLastBuildFail())
        applyLoadedDocumentStatus (processorRef.presetFile != juce::File{}
                                       ? processorRef.presetFile.getFileName()
                                       : juce::String());

    // The first-run question is asked from the timer (see offerPresetFolderOnFirstRun).
    startTimerHz (15);
}

void PluginEditor::buildToolbar()
{
    settingsButton = std::make_unique<Celine::IconButton> (
        "Settings", Celine::Assets::drawable ("gear-solid-full.svg"));

    // Undo and Redo live in undoBar directly above the palette (Design only,
    // added in buildPanels() so it sits in front of the canvas).
    {
        struct Spec { Action action; const char* name; bool isUndo; std::function<void()> click; };

        const Spec specs[] = {
            { Action::Undo, "Undo", true,  [this] { undo(); } },
            { Action::Redo, "Redo", false, [this] { redo(); } },
        };

        for (const auto& spec : specs)
        {
            auto& slot = actionButtons[static_cast<size_t> (spec.action)];
            slot = std::make_unique<UndoActionButton> (spec.name, spec.isUndo);
            slot->onClick = spec.click;
            slot->setTooltip (spec.isUndo ? "Undo (Cmd/Ctrl+Z)" : "Redo (Cmd/Ctrl+Shift+Z)");
            undoBar.addAndMakeVisible (*slot);
        }
    }

    {
        struct Spec { std::unique_ptr<Celine::IconButton>* slot; const char* name; const char* file; };

        const Spec specs[] = {
            { &saveButton,       "Save",       "floppy-disk-solid-full.svg" },
            { &loadButton,       "Load",       "file-import-solid-full.svg" },
            { &importButton,     "Import a circuit into this one", "plus-solid-full.svg" },
        };

        for (const auto& spec : specs)
        {
            *spec.slot = std::make_unique<Celine::IconButton> (
                spec.name, Celine::Assets::drawable (spec.file));
            (*spec.slot)->setWantsKeyboardFocus (false);
            root.addAndMakeVisible (**spec.slot);
        }
    }

    // None of these take keyboard focus; the canvas needs it for shortcuts.
    for (auto* button : std::initializer_list<juce::Button*> {
             &presetsButton, settingsButton.get(), &rebuildButton, &audioEngineButton })
    {
        button->setWantsKeyboardFocus (false);
        root.addAndMakeVisible (button);
    }

    saveButton->onClick       = [this] { showSaveMenu(); };
    saveButton->setTooltip ("Save or export");
    loadButton->onClick       = [this] { browseForCircuit (false); };
    importButton->onClick     = [this] { browseForImport(); };
    presetsButton.setTooltip ("Preset selection list");
    presetsButton.onClick     = [this] { showPresetLibrary(); };

    // Made after the field, so it lies over it. Frameless, inside the field's fill.
    presetFolderButton = std::make_unique<Celine::IconButton> (
        "Choose the preset folder", Celine::Assets::drawable ("folder-open-solid-full.svg"));
    presetFolderButton->setDrawsFrame (false);
    presetFolderButton->setWantsKeyboardFocus (false);
    presetFolderButton->setTooltip ("Choose the preset folder");
    presetFolderButton->onClick = [this] { choosePresetFolder(); };
    root.addAndMakeVisible (*presetFolderButton);

    // The library drops down from the field; hidden until asked for (see
    // showPresetLibrary).
    presetLibrary.onDismiss = [this] { closePresetLibrary(); };
    presetLibrary.onNewSheet = [this] { closePresetLibrary(); startNewSheet(); };
    presetLibrary.onFactoryPresetChosen = [this] (int index) { closePresetLibrary(); loadFactoryPreset (index); };
    presetLibrary.onPresetChosen = [this] (const juce::File& file) { closePresetLibrary(); loadPresetFile (file); };

    // The library stays up and re-lists once a folder is chosen (see choosePresetFolder).
    presetLibrary.onChooseFolder = [this] { choosePresetFolder(); };

    presetLibrary.onPreferredHeightChanged = [this] { if (isPresetLibraryShowing()) placePresetLibrary(); };
    libraryDismisser.onClick = [this] { closePresetLibrary(); };

    root.addChildComponent (libraryDismisser);
    root.addChildComponent (presetLibrary);
    settingsButton->onClick   = [this] { showSettingsMenu(); };

    rebuildButton.setTooltip ("Sends the current schematic to the audio engine");
    rebuildButton.onClick = [this] { rebuildCircuit(); };

    audioEngineButton.setToggleState (processorRef.isAudioEngineEnabled(), juce::dontSendNotification);
    audioEngineButton.onClick = [this]
    {
        const bool enabled = audioEngineButton.getToggleState();
        processorRef.setAudioEngineEnabled (enabled);
        refreshRebuildButtonColour();

        if (! enabled)
        {
            setStatus ("Audio engine disabled", false);
        }
        else
        {
            rebuildCircuit();
            if (! processorRef.didLastBuildFail())
                setStatus ("Audio engine enabled", false);
        }
    };

    // The canvas changes tool on its own (placing returns to Select); the toolbar follows.
    canvas.onToolChanged = [this]
    {
        updateToolButtons();

        if (canvas.getTool() != Celine::SchematicCanvas::Tool::Select)
            hideActions();
    };
}

void PluginEditor::buildPanels()
{
    // The sheet first, so the floating panels are in front. The console starts hidden.
    root.addAndMakeVisible (canvas);
    root.addAndMakeVisible (undoBar);
    root.addChildComponent (traceWindow);
    root.addChildComponent (traceButton);
    root.addChildComponent (console);

    traceWindow.reader = [this] (int elementId, Celine::ScopeReading& out) { return readScopeTrace (elementId, out); };
    traceWindow.onWindowChanged = [this] (Celine::TraceWindow::Kind kind, double seconds)
    {
        // One time base for every part of the kind; saved with the sheet, live without a
        // rebuild.
        const auto type = kind == Celine::TraceWindow::Kind::probes ? SchematicModel::ElementType::Probe
                                                                     : SchematicModel::ElementType::Scope;
        for (auto& element : processorRef.getSchematic().getElements())
            if (element.type == type)
                element.scopeSeconds = seconds;

        processorRef.refreshScopeTiming();
        inspector.repaintReadouts();
        markPresetModified();
    };

    // AC and trigger per kind, remembered while the plugin is open.
    for (const auto k : { Celine::TraceWindow::Kind::probes, Celine::TraceWindow::Kind::scopes })
    {
        const auto i = static_cast<size_t> (k);
        traceWindow.setOptions (k, { processorRef.tracesAcCoupled[i], processorRef.tracesTriggered[i] });
    }

    traceWindow.onOptionsChanged = [this] (Celine::TraceWindow::Kind k, Celine::TraceWindow::Options o)
    {
        processorRef.tracesAcCoupled[static_cast<size_t> (k)] = o.acCoupled;
        processorRef.tracesTriggered[static_cast<size_t> (k)] = o.triggered;
    };

    // Folding and unfolding, remembered while the plugin is open.
    tracesOpen.setTarget (processorRef.tracesCollapsed ? 0.0f : 1.0f, false);
    traceWindow.onHideRequested = [this]
    {
        processorRef.tracesCollapsed = true;
        tracesOpen.setTarget (0.0f, isShowing());
        layOutFloatingPanels();
    };
    traceButton.onClick = [this]
    {
        processorRef.tracesCollapsed = false;
        tracesOpen.setTarget (1.0f, isShowing());
        layOutFloatingPanels();
    };
    root.addAndMakeVisible (inspector);
    root.addAndMakeVisible (palette);
    root.addAndMakeVisible (zoomStrip);
    root.addChildComponent (actionBar);

    // The floating actions: each acts on the selection, as the toolbar's did. Delete takes
    // the selection with it, which puts the bar away (onSelectionChanged).
    actionBar.onRotate = [this] { canvas.rotate(); };
    actionBar.onMirror = [this] { canvas.flip(); };
    actionBar.onFlip = [this] { canvas.flipVertical(); };
    actionBar.onDuplicate = [this] { canvas.duplicateSelection(); };
    actionBar.onDelete = [this] { canvas.deleteSelection(); hideActions(); };
    canvas.onActionsRequested = [this] (juce::Point<int> at) { showActions (at); };

    // Anything clicked that is not the bar puts it away; the right click that opens it
    // again where it lands is left to do so.
    actionDismisser.onMouseDown = [this] (const juce::MouseEvent& e)
    {
        releaseLibraryField (e.eventComponent);

        if (! actionBar.isVisible() || e.eventComponent == &actionBar || actionBar.isParentOf (e.eventComponent))
            return;

        if (e.eventComponent == &canvas && e.mods.isPopupMenu())
            return;

        hideActions();
    };
    addMouseListener (&actionDismisser, true);

    // The zoom card drives the sheet, and follows it when the wheel or a fit zooms.
    zoomStrip.onZoomChosen = [this] (float proportion) { canvas.setZoomProportion (proportion); };
    zoomStrip.onStep = [this] (bool closer) { canvas.zoomBy (closer ? 1.25f : 0.8f); };
    canvas.onZoomChanged = [this] { zoomStrip.showZoom (canvas.getZoomProportion()); };

    // The parts moved from under the floating actions: a pan or a zoom puts them away.
    canvas.onViewMoved = [this] { hideActions(); };

    // Both size themselves to their contents.
    inspector.onPreferredSizeChanged = [this]
    {
        // Its own content changed size: animate to it (see layOutFloatingPanels).
        inspectorResizing = true;
        layOutFloatingPanels();
        inspectorResizing = false;
    };
    inspector.setShortcutsShown (inspectorShortcutsShown());
    console.onPreferredSizeChanged = [this] { layOutFloatingPanels(); };

    // Clicking a message selects the part it names.
    console.onMessageClicked = [this] (int elementId)
    {
        canvas.selectElement (elementId);
        inspector.setElement (canvas.getSelectedElement());
    };

    palette.onTypeChosen = [this] (SchematicModel::ElementType type) { canvas.setPendingType (type); };
    palette.onWireChosen = [this] { canvas.setTool (Celine::SchematicCanvas::Tool::Wire); };

    // Restore the fold state; folding changes the width, so re-lay out.
    palette.setCollapsed (processorRef.paletteCollapsed);
    palette.onCollapsedChanged = [this]
    {
        processorRef.paletteCollapsed = palette.isCollapsed();
        layOutFloatingPanels();
    };

    // Each frame of the fold.
    palette.onSizeChanging = [this] { layOutFloatingPanels(); };

    // The model library: opened from the palette, over the sheet's right-hand side.
    palette.onLibraryChosen = [this] { setLibraryOpen (! isLibraryOpen()); };
    libraryPanel.onClose = [this] { setLibraryOpen (false); };
    libraryPanel.onModelChanged = [this] (const juce::String& id) { libraryModelChanged (id); };
    libraryPanel.getOpenSheetModelIds = [this] { return processorRef.getOpenSheetUserModelIds(); };
    libraryPanel.getOpenSheetModelSlots = [this] { return processorRef.getOpenSheetUserModelSlots(); };
    libraryPanel.onPreferredWidthChanged = [this] { placeLibrary(); };
    libraryPanel.onSheetModelAdded = [this] (SchematicModel::ElementType type, int sheetSlot, const juce::String& newModelId)
    {
        const int newSlot = SchematicModel::ModelLibrary::instance().findLibrarySlot (type, newModelId);
        if (newSlot < 0)
            return;

        if (processorRef.relinkUserModelSlot (type, sheetSlot, newSlot))
        {
            const int newIndex = SchematicModel::getFactoryModelCount (type) + newSlot;
            recordUndoState();
            markPending();
            canvas.repaint();
            inspector.setElement (canvas.getSelectedElement());
            setStatus ("Added " + SchematicModel::getModelName (type, newIndex) + " to your library.", false);
        }
    };
    root.addChildComponent (libraryPanel);

    // Escape on the sheet closes the library first.
    canvas.onEscape = [this]
    {
        if (! isLibraryOpen())
            return false;

        setLibraryOpen (false);
        return true;
    };

    canvas.onSchematicChanged = [this]
    {
        recordUndoState();
        markPending();
        inspector.setElement (canvas.getSelectedElement());
        if (isLibraryOpen())
            libraryPanel.refresh();
    };

    // The end of a drag: the next one starts a fresh undo step.
    canvas.onGestureEnd = [this] { gestureRecorded = false; };

    canvas.onUndoRequested = [this] { undo(); };
    canvas.onRedoRequested = [this] { redo(); };

    canvas.onSelectionChanged = [this]
    {
        if (canvas.getSelection().empty() && canvas.getSelectedWires().empty())
            hideActions();

        inspector.setElement (canvas.getSelectedElement());
        updateActionButtons();
    };

    inspector.setSchematic (&processorRef.getSchematic());

    inspector.currentReader = [this] (float& current, float& power, float& peak)
    { return processorRef.readInspectedCurrent (current, power, peak); };

    inspector.onInspectedElementChanged = [this] (int elementId)
    { processorRef.setInspectedElement (elementId); };

    inspector.onEdited = [this]
    {
        recordUndoState();
        markPending();
        canvas.repaint();
        if (isLibraryOpen())
            libraryPanel.refresh();
    };

    // Pot position and switch throw are live: update the strip instead of lighting
    // Rebuild.
    inspector.onControlEdited = [this]
    {
        if (const auto* element = canvas.getSelectedElement())
        {
            controlStrip.pushPositionFor (element->id);
            playPage.pushPositionFor (element->id);
        }

        markPresetModified();
        canvas.repaint();
    };

    inspector.onCabChanged = [this] { applyCabinetChange(); };
    inspector.onCabFileRequested = [this] { browseForCabinetFile(); };

    inspector.filePlayer = &processorRef.getInputFilePlayer();
    inspector.onInputFileRequested = [this] { browseForInputFile(); };
    reportedInputFileLoads = processorRef.getInputFilePlayer().getStatus().loadsFinished;
}

void PluginEditor::buildBottomBand()
{
    // First, so the knobs and captions are in front of their bars.
    root.addAndMakeVisible (inputBar);
    root.addAndMakeVisible (channelsBar);
    root.addAndMakeVisible (outputBar);
    root.addAndMakeVisible (oversamplingBar);

    // Tooltips are set with the readouts (see applyLevelReadouts).
    if (auto* inputParam = processorRef.apvts.getParameter ("input"))
    {
        inputField = std::make_unique<Celine::LeanLevelField> (*inputParam);
        root.addAndMakeVisible (*inputField);
    }

    if (auto* outputParam = processorRef.apvts.getParameter ("output"))
    {
        outputField = std::make_unique<Celine::LeanLevelField> (*outputParam);
        root.addAndMakeVisible (*outputField);
    }

    bypassButton = std::make_unique<Celine::PowerButton> (
        "Bypass", Celine::Assets::drawable ("power-off-solid-full.svg"));
    bypassButton->setWantsKeyboardFocus (false);
    root.addAndMakeVisible (*bypassButton);

    channelModeBox.setTooltip ("Channel selector. Stereo is twice as computationally heavy");
    channelModeBox.addItemList ({ "Stereo", "Mono L", "Mono R", "Mono L+R" }, 1);
    channelModeBox.setWantsKeyboardFocus (false);

    root.addAndMakeVisible (channelModeBox);

    Celine::ControlStrip::populateOversamplingBox (oversamplingBox);
    oversamplingBox.onChange = [this]
    {
        applyOversamplingFactor (Celine::ControlStrip::oversamplingFactorForId (oversamplingBox.getSelectedId()));
    };
    root.addAndMakeVisible (oversamplingBox);

    root.addAndMakeVisible (controlStrip);

    // A different number of controls changes the bar's width.
    controlStrip.onContentChanged = [this] { resized(); };

    // The strip owns widgets and parameters; the editor updates the drawing.
    controlStrip.onControlMoved = [this] (const std::vector<int>& ids, float position)
    { writeControlPositionToSchematic (ids, position); };

    for (auto* label : { &inputLabel, &outputLabel, &channelModeLabel, &oversamplingLabel })
        root.addAndMakeVisible (label);

    // Set dB or dBu formatting on both Design and Play level fields.
    applyLevelReadouts();
    syncOversamplingControls();
    bypassAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        processorRef.apvts, "bypass", *bypassButton);
    channelModeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        processorRef.apvts, "channels", channelModeBox);
}

PluginEditor::~PluginEditor()
{
    stopTimer();
    testPage.stop();
    renderPage.stop();
    processorRef.setOnSchematicReplaced (nullptr);
    removeMouseListener (&actionDismisser);

    // Dismiss any open popup menu before our lookAndFeel and callbacks go away.
    juce::PopupMenu::dismissAllActiveMenus();

    Celine::UiScale::settings().removeChangeListener (this);
    Celine::Theme::palette().removeChangeListener (this);

    // The preset question still up goes with the window: it is a desktop window of its own,
    // so nothing else would close it. The modal manager sees the deletion and does not
    // delete it again. (The update questions go with `updates`.)
    if (openPrompt != nullptr)
        delete openPrompt.getComponent();

    // Before the children go, so none holds a dangling LookAndFeel.
    setLookAndFeel (nullptr);

    // Only if we set it.
    if (&juce::LookAndFeel::getDefaultLookAndFeel() == &lookAndFeel)
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

//==============================================================================
void PluginEditor::resetEditorAfterSheetChange (bool rebuild)
{
    gestureRecorded = false;
    hideActions();
    refreshTraces();
    canvas.refresh();
    frameDrawing();
    inspector.setElement (nullptr);
    history.reset (processorRef.getSchematic().toValueTree());
    updateActionButtons();

    if (rebuild)
        rebuildCircuit (true);
    else
        refreshControls();

    // What the bench measured is another sheet's; the cabinet may be another file.
    refreshPlayName();
    playPage.refreshCabinet();
    testPage.sheetChanged();
    renderPage.sheetChanged (true);
    libraryPanel.dismissPrompt();
    if (isLibraryOpen())
        libraryPanel.refresh();
}

void PluginEditor::applyLoadedDocumentStatus (const juce::String& fileName)
{
    const auto outcome = processorRef.getLastBuildOutcome();
    const auto loadedHeadline = fileName.isNotEmpty()
                                    ? "Loaded " + fileName
                                    : juce::String ("Loaded.");

    pendingRebuild = false;

    if (outcome.failed)
    {
        lastBuildError = outcome.error.isNotEmpty() ? outcome.error : juce::String ("Build failed");
        const auto failHeadline = fileName.isNotEmpty()
                                      ? "Loaded " + fileName + ": build failed"
                                      : juce::String ("Build failed");
        console.setMessages (failHeadline, true, outcome.diagnostics);
        applyConsoleWorkflowVisibility();
        refreshRebuildButtonColour();
        playPage.repaint();
        return;
    }

    lastBuildError.clear();
    refreshRebuildButtonColour();

    if (! outcome.diagnostics.empty())
    {
        bool hasProblems = false;
        for (const auto& d : outcome.diagnostics)
            if (d.isError() || d.severity == SchematicModel::Diagnostic::Severity::Warning)
            {
                hasProblems = true;
                break;
            }

        console.setMessages (loadedHeadline, hasProblems, outcome.diagnostics);
        applyConsoleWorkflowVisibility();
        return;
    }

    setStatus (loadedHeadline, false);
}

void PluginEditor::schematicChangedExternally()
{
    // Mirror whatever preset metadata the processor now holds (set by loadPresetFile()
    // or setStateInformation(), or cleared by a bare restoreDocument()).
    lastCircuitFile = processorRef.presetFile;
    showPresetFromProcessor();

    resetEditorAfterSheetChange (false);

    syncOversamplingControls();
    applyLoadedDocumentStatus (processorRef.presetFile != juce::File{}
                                   ? processorRef.presetFile.getFileName()
                                   : juce::String());

    // Every load route passes through here, so this fires once per document.
    if (processorRef.wasDocumentFromNewerBuild())
    {
        if (auto* previous = openPrompt.getComponent())
            delete previous;

        openPrompt = Ui::showPrompt (
            this, PresetLibrary::getProductName(), "Made in a newer version",
            juce::String::fromUTF8 ("This schematic was made in a newer version of C\xc3\xa9line. Some elements or"
                                    " models might not be available and might not work properly."),
            { "I understand" });
    }
}

void PluginEditor::updateToolButtons()
{
    using Tool = Celine::SchematicCanvas::Tool;

    const auto tool = canvas.getTool();

    // Both placing and wiring are shown by the palette; the canvas is the authority.
    const auto armed = canvas.getPendingType();
    palette.setActive (tool == Tool::Place ? &armed : nullptr, tool == Tool::Wire);
}

void PluginEditor::setLoadedPreset (const juce::File& file)
{
    // File{} means no file behind the sheet (an example, a cleared sheet, a host session).
    lastCircuitFile = file;

    processorRef.presetFile = file;
    processorRef.presetName = file != juce::File{} ? file.getFileNameWithoutExtension()
                                                   : juce::String();
    processorRef.presetIsFactory = false;
    processorRef.presetModified = false;

    showPresetFromProcessor();
}

void PluginEditor::setLoadedFactoryPreset (const juce::String& name)
{
    // Clear processorRef.presetFile so host state/restore never keeps a previous user preset path.
    // lastCircuitFile is kept for Save-As initial directory convenience.
    processorRef.presetFile = juce::File{};
    processorRef.presetName = name;
    processorRef.presetIsFactory = true;
    processorRef.presetModified = false;

    showPresetFromProcessor();
}

void PluginEditor::markPresetModified()
{
    processorRef.presetModified = true;
    presetsButton.setModified (true);
}

void PluginEditor::showPresetFromProcessor()
{
    presetsButton.setPresetName (processorRef.presetName, processorRef.presetIsFactory);
    presetsButton.setModified (processorRef.presetModified);
}

void PluginEditor::recordUndoState()
{
    // Called after the edit; the history holds the state just reached (see
    // SchematicHistory).
    auto now = processorRef.getSchematic().toValueTree();

    // A drag is one undo step: notifications until the gesture ends are collapsed.
    if (canvas.isMidGesture())
    {
        if (gestureRecorded)
        {
            history.amend (std::move (now));
            updateActionButtons();
            return;
        }

        gestureRecorded = true;
    }

    history.record (std::move (now));
    updateActionButtons();
}

namespace
{
    // Drops stale MODELS snapshots from an undo/redo step when the open sheet currently
    // uses the live library copy of that (type, id) exclusively — so editing a library
    // model and pressing Undo never reverts parts to a bogus sheet-only copy.
    juce::ValueTree resolveHistoryStateAgainstLibrary (const juce::ValueTree& state,
                                                       const SchematicModel::Schematic& currentSheet)
    {
        auto copy = state.createCopy();
        auto models = copy.getChildWithName ("MODELS");
        if (! models.isValid())
            return copy;

        std::vector<std::pair<SchematicModel::ElementType, juce::String>> liveLibraryIds;
        std::vector<std::pair<SchematicModel::ElementType, juce::String>> sheetSnapshotIds;
        const auto& library = SchematicModel::ModelLibrary::instance();

        for (const auto& element : currentSheet.getElements())
        {
            if (! SchematicModel::isUserModelIndex (element.type, element.modelIndex)
                || element.unresolvedModelId.isNotEmpty())
                continue;

            const int slot = element.modelIndex - SchematicModel::getFactoryModelCount (element.type);
            const std::pair<SchematicModel::ElementType, juce::String> key {
                element.type, SchematicModel::getModelId (element.type, element.modelIndex)
            };

            if (library.getOrigin (element.type, slot) == SchematicModel::ModelLibrary::Origin::library)
                liveLibraryIds.push_back (key);
            else
                sheetSnapshotIds.push_back (key);
        }

        auto shouldResolveLive = [&] (SchematicModel::ElementType type, const juce::String& id)
        {
            const std::pair key { type, id };
            return std::find (liveLibraryIds.begin(), liveLibraryIds.end(), key) != liveLibraryIds.end()
                && std::find (sheetSnapshotIds.begin(), sheetSnapshotIds.end(), key) == sheetSnapshotIds.end();
        };

        for (int i = models.getNumChildren() - 1; i >= 0; --i)
        {
            const auto child = models.getChild (i);
            const auto type = static_cast<SchematicModel::ElementType> (static_cast<int> (child.getProperty ("type", -1)));
            const auto id = child.getProperty ("id").toString();
            if (shouldResolveLive (type, id))
                models.removeChild (i, nullptr);
        }

        for (auto child : copy)
        {
            if (! child.hasType ("ELEMENT") || ! child.hasProperty ("modelHash"))
                continue;
            const auto type = static_cast<SchematicModel::ElementType> (static_cast<int> (child.getProperty ("type", -1)));
            const auto id = child.getProperty ("modelId").toString();
            if (shouldResolveLive (type, id))
                child.removeProperty ("modelHash", nullptr);
        }

        return copy;
    }
} // namespace

void PluginEditor::applyHistoryState (const juce::ValueTree& state, const juce::String& label)
{
    if (! state.isValid())
        return;

    gestureRecorded = false;
    hideActions();
    const auto resolved = resolveHistoryStateAgainstLibrary (state, processorRef.getSchematic());
    processorRef.getSchematic().restoreFromValueTree (resolved);

    // History restores the drawing, not the knobs: re-seed positions from parameters.
    processorRef.adoptControlPositions();

    // Undo/redo is an edit: it lights Rebuild rather than rebuilding. The cabinet is outside
    // the matrix, so refresh it immediately to match the restored Output terminal.
    const auto cabProblem = processorRef.refreshCabinet();
    playPage.refreshCabinet();
    renderPage.sheetChanged();
    canvas.refresh();
    inspector.setElement (canvas.getSelectedElement());
    if (isLibraryOpen())
        libraryPanel.refresh();
    markPending();
    updateActionButtons();
    setStatus (cabProblem.isNotEmpty() ? cabProblem : label, false);
}

void PluginEditor::undo()
{
    applyHistoryState (history.undo(), "Undo");
}

void PluginEditor::redo()
{
    applyHistoryState (history.redo(), "Redo");
}

void PluginEditor::updateActionButtons()
{
    actionButton (Action::Undo).setEnabled (history.canUndo());
    actionButton (Action::Redo).setEnabled (history.canRedo());
    undoBar.repaint();
}

void PluginEditor::markPending()
{
    // Any edit can add, remove or rename a probe.
    refreshTraces();

    // The sheet no longer matches its file. Separate from pendingRebuild, which is about
    // what is heard.
    markPresetModified();

    if (pendingRebuild)
        return;

    pendingRebuild = true;
    refreshRebuildButtonColour();
    setStatus ("Circuit changed. Press \"Rebuild\" to load it.", false);
    repaint();
}

void PluginEditor::applyConsoleWorkflowVisibility()
{
    // The console belongs to DESIGN and stays hidden on BENCH, RENDER, and PLAY: problems
    // reported off DESIGN wait to appear when returning to DESIGN.
    if (workflow != Celine::Workflow::design && console.isVisible())
    {
        consoleWasShowing = console.hasProblems();
        console.setVisible (false);
    }
}

void PluginEditor::applyBuildResult (const SchematicModel::BuildResult& result,
                                     const juce::String& successOverride,
                                     bool forceAdoptFromSchematic)
{
    if (! result.isValid())
    {
        // The previous circuit keeps running; the reason is the first diagnostic.
        lastBuildError = result.error;
        console.setMessages ("Build failed", true, result.diagnostics);
        applyConsoleWorkflowVisibility();
        refreshRebuildButtonColour();
        playPage.repaint();
        return;
    }

    lastBuildError.clear();
    pendingRebuild = false;
    refreshRebuildButtonColour();
    syncOversamplingControls();

    refreshControls (forceAdoptFromSchematic);

    if (successOverride.isNotEmpty())
    {
        console.setHeadline (successOverride, false);
    }
    else
    {
        const auto parts = juce::String (processorRef.getSchematic().getElements().size());
        const auto issues = static_cast<int> (result.diagnostics.size());

        console.setMessages ("Built " + parts + " parts"
                                 + (issues > 0 ? ", " + juce::String (issues)
                                                     + (issues == 1 ? " note" : " notes")
                                               : ""),
                             false, result.diagnostics);
    }

    applyConsoleWorkflowVisibility();
    renderPage.sheetChanged();
    playPage.repaint();
    repaint();
}

void PluginEditor::rebuildCircuit (bool forceAdoptFromSchematic)
{
    applyBuildResult (processorRef.rebuild(), {}, forceAdoptFromSchematic);
}

//==============================================================================
void PluginEditor::writeControlPositionToSchematic (const std::vector<int>& elementIds, float position)
{
    bool moved = false;

    // Every part on the shaft.
    for (const auto elementId : elementIds)
    {
        auto* element = processorRef.getSchematic().findElement (elementId);

        if (element == nullptr)
            continue;

        const auto before = element->getControlPosition();
        element->setControlPosition (position);
        moved = moved || ! juce::approximatelyEqual (element->getControlPosition(), before);
    }

    if (! moved)
        return;

    // Switches draw their state, so redraw the sheet.
    canvas.repaint();

    // Update the inspector in place if it is showing one of these parts, without
    // rebuilding its layout on every drag tick.
    if (auto* selected = canvas.getSelectedElement(); selected != nullptr
        && std::find (elementIds.begin(), elementIds.end(), selected->id) != elementIds.end())
        inspector.refreshControlPosition();
}

void PluginEditor::reportHeldSamples()
{
    // A sample the circuit cannot settle is held: the one before it is repeated (see
    // Circuit::process). A few are inaudible; a run of them is a part of the circuit's
    // travel the solver cannot follow, and can click or stick. Nothing else says so, so the
    // console does -- at most once a second, saying how many since the last report, and
    // as a warning, which keeps it up until something else replaces it.
    const auto total = processorRef.getHeldSampleTotal();

    if (total <= reportedHeldSamples)
        return;

    const auto now = juce::Time::getMillisecondCounter();

    if (lastHeldReportMs != 0 && now - lastHeldReportMs < 1000)
        return;

    const auto fresh = total - reportedHeldSamples;
    reportedHeldSamples = total;
    lastHeldReportMs = now;

    console.setWarningHeadline (
        "The circuit could not be solved on " + juce::String (fresh)
        + (fresh == 1 ? " sample" : " samples")
        + ", they were repeated to protect the audio thread. This is an engine limitation or a schematic issue. Please report it.");
    applyConsoleWorkflowVisibility();
}

void PluginEditor::timerCallback()
{
    // Backstop for parentHierarchyChanged, in case the window wasn't there yet.
    adoptNativeTitleBar();

    reportHeldSamples();

    // A build the editor did not make (the host restoring its state, the oversampling
    // changed) may have failed, or succeeded after one that did.
    refreshRebuildButtonColour();

    // First-run questions and update notices, only with the window on screen, one dialog
    // at a time (checking both our own prompt and UpdatePrompts).
    if (isShowing() && openPrompt == nullptr && ! updates.isPromptOpen())
    {
        if (! presetFolderChecked)
        {
            presetFolderChecked = true;
            offerPresetFolderOnFirstRun();
        }
        else if (workflow == Celine::Workflow::bench && ! benchDisclaimerChecked)
        {
            benchDisclaimerChecked = true;
            showBenchDisclaimerOnFirstOpen();
        }
        else
        {
            updates.poll();
        }
    }

    // Switch buttons have no attachment; keep them in step with the parameter.
    controlStrip.syncToggles();
    playPage.syncToggles();
    if (syncedOversamplingFactor != processorRef.oversamplingFactor)
        syncOversamplingControls();
    refreshPlayName();

    // Free the circuit the last Rebuild faded out (the audio thread can't).
    processorRef.releaseFadedCircuits();

    // Live traces are the trace window's now, which repaints itself; the sheet has none.
    // Always: readouts are cheap and current is live without a scope.
    inspector.repaintReadouts();
    reportInputFileLoads();
}

//==============================================================================
void PluginEditor::setStatus (const juce::String& message, bool isError)
{
    // Everything the plugin has to say goes to the console.
    console.setHeadline (message, isError);
    applyConsoleWorkflowVisibility();
}

bool PluginEditor::readScopeTrace (int elementId, Celine::ScopeReading& out) const
{
    const auto* trace = processorRef.getScopeTrace (elementId);

    if (trace == nullptr)
        return false;

    // Copied, not pointed at, so the renderer sees consistent columns. The index is read
    // first with acquire ordering.
    out.writeColumn = trace->writeColumn.load (std::memory_order_acquire);
    out.count = juce::jlimit (2, Celine::ScopeReading::columns, trace->columnCount.load (std::memory_order_relaxed));
    out.writeColumn %= out.count;
    out.filled = juce::jlimit (0, out.count, trace->filled.load (std::memory_order_relaxed));

    for (int c = 0; c < out.count; ++c)
    {
        out.minimum[c] = trace->minimum[c].load (std::memory_order_relaxed);
        out.maximum[c] = trace->maximum[c].load (std::memory_order_relaxed);
    }

    out.dcAverage = trace->dcAverage.load (std::memory_order_relaxed);
    out.peakToPeak = trace->peakToPeak.load (std::memory_order_relaxed);
    out.live = trace->live.load (std::memory_order_relaxed);

    // Axes come from the drawing, so they update without a rebuild.
    out.windowSeconds = static_cast<float> (PluginProcessor::scopeWindowSeconds);

    if (const auto* element = processorRef.getSchematic().findElement (elementId))
    {
        out.autoScale = element->scopeAutoScale;
        out.rangeMin = static_cast<float> (element->scopeMin);
        out.rangeMax = static_cast<float> (element->scopeMax);
        out.windowSeconds = static_cast<float> (element->scopeSeconds);
    }

    return true;
}

void PluginEditor::browseForImport()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Import a circuit into this one",
        lastCircuitFile != juce::File{}
            ? lastCircuitFile
            : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
        juce::String ("*") + PluginProcessor::circuitFileExtension);

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
                              [safe = juce::Component::SafePointer<PluginEditor> (this)] (const juce::FileChooser& chooser)
    {
        if (safe == nullptr)
            return;

        const auto file = chooser.getResult();

        if (file != juce::File{})
            safe->importSchematicFile (file);
    });
}

bool PluginEditor::importSchematicFile (const juce::File& file)
{
    const auto xml = juce::XmlDocument::parse (file);

    // Refused like every other route in (see loadPresetFile); a foreign file leaves the
    // sheet alone.
    const auto document = xml != nullptr ? juce::ValueTree::fromXml (*xml) : juce::ValueTree{};
    const auto drawing = document.getChildWithName ("SCHEMATIC");

    if (! document.hasType (PluginProcessor::documentType) || ! drawing.isValid())
    {
        setStatus (file.getFileName() + " isn't a circuit file.", true);
        return false;
    }

    SchematicModel::Schematic incoming;
    incoming.restoreFromValueTree (drawing);
    const auto importWarnings = incoming.takeLoadWarnings();
    const auto importNotes = incoming.takeLoadNotes();

    if (incoming.isEmpty())
    {
        setStatus (importWarnings.isEmpty()
                       ? file.getFileName() + " has nothing drawn in it."
                       : file.getFileName() + " could not be imported: " + importWarnings.joinIntoString (" "),
                   ! importWarnings.isEmpty());
        return false;
    }

    auto& sheet = processorRef.getSchematic();

    // Counted before merging, so the warning describes what the import brought.
    const int inputsBefore = sheet.countElementsOfType (SchematicModel::ElementType::Input);
    const int outputsBefore = sheet.countElementsOfType (SchematicModel::ElementType::Output);

    // Placed to the right of the existing drawing.
    constexpr int gapInSquares = 4;

    const auto existing = sheet.getContentBounds();
    const auto arriving = incoming.getContentBounds();

    const auto delta = existing.isEmpty()
                         ? juce::Point<int> {}
                         : juce::Point<int> { existing.getRight() + gapInSquares - arriving.getX(),
                                              existing.getY() - arriving.getY() };

    const auto merged = sheet.merge (incoming, delta);

    // Selected as one block, ready to drag.
    canvas.refresh();
    canvas.setSelection (merged.elementIds, merged.wireIds);
    inspector.setElement (canvas.getSelectedElement());
    updateActionButtons();

    recordUndoState();
    markPending();
    markPresetModified();

    juce::String message;
    message << "Imported " << merged.elementIds.size()
            << (merged.elementIds.size() == 1 ? " part" : " parts");

    if (! merged.wireIds.empty())
        message << " and " << merged.wireIds.size()
                << (merged.wireIds.size() == 1 ? " wire" : " wires");

    message << " from " << file.getFileName() << ".";

    // A terminal names its net, so a second Input merges with the first. Grounds are meant
    // to merge, hence a warning rather than a refusal.
    juce::StringArray duplicated;

    if (inputsBefore > 0
        && sheet.countElementsOfType (SchematicModel::ElementType::Input) > inputsBefore)
        duplicated.add ("Input");

    if (outputsBefore > 0
        && sheet.countElementsOfType (SchematicModel::ElementType::Output) > outputsBefore)
        duplicated.add ("Output");

    if (! duplicated.isEmpty())
        message << "  It brought its own " << duplicated.joinIntoString (" and ")
                << " terminal" << (duplicated.size() == 1 ? "" : "s")
                << ", which name" << (duplicated.size() == 1 ? "s" : "")
                << " the same net as the one already here -- so the two circuits are wired in"
                   " parallel, not in series. Delete whichever you don't want, then wire the"
                   " two together.";

    if (! importWarnings.isEmpty())
        message << "  " << importWarnings.joinIntoString (" ");

    if (! importNotes.isEmpty())
        message << "  " << importNotes.joinIntoString (" ");

    setStatus (message, ! importWarnings.isEmpty());
    return true;
}

void PluginEditor::browseForCabinetFile()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Load a cabinet impulse response",
        lastCabinetFile != juce::File{}
            ? lastCabinetFile
            : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
        "*.wav");

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
                              [safe = juce::Component::SafePointer<PluginEditor> (this)] (const juce::FileChooser& chooser)
    {
        if (safe == nullptr)
            return;

        const auto file = chooser.getResult();

        if (file == juce::File{})
            return; // cancelled

        // Looked up again: the dialog is asynchronous and the selection or sheet may have
        // changed.
        auto* selected = safe->canvas.getSelectedElement();

        if (selected == nullptr || selected->type != SchematicModel::ElementType::Output)
            return;

        safe->lastCabinetFile = file;
        selected->cabFile = file.getFullPathName();

        // Choosing a file enables the cabinet.
        selected->cabEnabled = true;

        safe->inspector.setElement (selected);
        safe->applyCabinetChange();
    });
}

void PluginEditor::browseForInputFile()
{
    auto& player = processorRef.getInputFilePlayer();
    const auto current = player.getStatus().file;

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    inputFileChooser = std::make_unique<juce::FileChooser> (
        "Choose an audio file to play through the circuit",
        current != juce::File{} ? current
                                : juce::File::getSpecialLocation (juce::File::userMusicDirectory),
        formats.getWildcardForAllFormats());

    inputFileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
                              [safe = juce::Component::SafePointer<PluginEditor> (this)] (const juce::FileChooser& chooser)
    {
        if (safe == nullptr)
            return;

        const auto file = chooser.getResult();

        if (file == juce::File{})
            return; // cancelled

        // Choosing a file arms file input once it has loaded; it plays when Play is pressed.
        safe->processorRef.getInputFilePlayer().load (file, true);

        safe->setStatus ("Loading " + file.getFileName() + "...", false);
    });
}

void PluginEditor::reportInputFileLoads()
{
    const auto status = processorRef.getInputFilePlayer().getStatus();

    if (status.loadsFinished == reportedInputFileLoads)
        return;

    reportedInputFileLoads = status.loadsFinished;

    if (status.problem.isNotEmpty())
    {
        setStatus (status.problem, true);
        return;
    }

    auto message = "Loaded " + status.file.getFileName() + ": "
                 + juce::String ((double) status.length / juce::jmax (1.0, status.sampleRate), 1) + " s";

    // Report resampling.
    if (! juce::exactlyEqual (status.sourceRate, status.sampleRate))
        message << ", resampled from " << juce::String (status.sourceRate / 1000.0, 1)
                << " to " << juce::String (status.sampleRate / 1000.0, 1) << " kHz";

    if (status.truncated)
        message << ", cut to the first " << juce::String ((int) InputFilePlayer::maximumSeconds) << " s";

    setStatus (message + ".", false);
}

void PluginEditor::applyCabinetChange()
{
    // Undoable (it is in the document) but no rebuild: the cabinet isn't in the matrix.
    recordUndoState();
    markPresetModified();

    const auto problem = processorRef.refreshCabinet();
    playPage.refreshCabinet (problem);
    renderPage.sheetChanged();

    if (problem.isNotEmpty())
    {
        setStatus (problem, true);
        if (workflow != Celine::Workflow::design)
            consoleWasShowing = true;
    }
}

void PluginEditor::browseForCircuit (bool saving)
{
    // One dialog for both; they differ only in title, flags and result handling.
    // When saving with no prior file, pre-fill a filename with the extension so the OS
    // overwrite prompt checks the exact path we will write.
    const auto defaultDir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    const auto initialFile = lastCircuitFile != juce::File{}
                                 ? lastCircuitFile
                                 : (saving ? defaultDir.getChildFile (juce::String ("Untitled") + PluginProcessor::circuitFileExtension)
                                           : defaultDir);

    fileChooser = std::make_unique<juce::FileChooser> (
        saving ? "Save circuit" : "Load circuit",
        initialFile,
        juce::String ("*") + PluginProcessor::circuitFileExtension);

    const auto chooserFlags = juce::FileBrowserComponent::canSelectFiles
                     | (saving ? juce::FileBrowserComponent::saveMode
                                     | juce::FileBrowserComponent::warnAboutOverwriting
                               : juce::FileBrowserComponent::openMode);

    fileChooser->launchAsync (chooserFlags, [safe = juce::Component::SafePointer<PluginEditor> (this), saving] (const juce::FileChooser& chooser)
    {
        if (safe == nullptr)
            return;

        const auto file = chooser.getResult();

        if (file == juce::File{})
            return; // cancelled

        if (! saving)
        {
            safe->loadPresetFile (file);
            return;
        }

        const auto target = circuitFileFor (file);

        // The dialog warned about the name it was given; a name the extension was added to
        // is another file, which it never saw.
        if (target != file && target.existsAsFile())
        {
            if (auto* previous = safe->openPrompt.getComponent())
                delete previous;

            safe->openPrompt = Ui::showPrompt (
                safe.getComponent(), PresetLibrary::getProductName(), "Replace circuit",
                target.getFileName() + " already exists. Replace it with this circuit?",
                { "Replace", "Cancel" },
                [safe, target] (int choice)
                {
                    if (choice == 0 && safe != nullptr)
                        safe->writeCircuit (target);
                });
            return;
        }

        safe->writeCircuit (target);
    });
}

juce::File PluginEditor::circuitFileFor (const juce::File& chosen)
{
    if (chosen.hasFileExtension (PluginProcessor::circuitFileExtension))
        return chosen;

    return chosen.getSiblingFile (chosen.getFileName() + PluginProcessor::circuitFileExtension);
}

void PluginEditor::writeCircuit (const juce::File& file)
{
    const auto xml = processorRef.createDocument().createXml();

    if (xml != nullptr && xml->writeTo (file))
    {
        // Saving makes an edited sheet a preset again.
        setLoadedPreset (file);
        refreshPlayName();
        renderPage.refreshFromCircuit();
        setStatus ("Saved to " + file.getFileName(), false);
    }
    else
    {
        const auto error = "Couldn't write " + file.getFullPathName();
        setStatus (error, true);
        if (workflow != Celine::Workflow::design && isShowing() && openPrompt == nullptr && ! updates.isPromptOpen())
            openPrompt = Ui::showPrompt (this, PresetLibrary::getProductName(), "Save failed", error, { "OK" });
    }
}

bool PluginEditor::loadPresetFile (const juce::File& file)
{
    const auto xml = juce::XmlDocument::parse (file);

    // A foreign file (or an unknown-type-only sheet) leaves the running circuit alone.
    if (xml == nullptr || ! processorRef.restoreDocument (juce::ValueTree::fromXml (*xml)))
    {
        const auto reason = xml != nullptr ? processorRef.getLastRestoreError() : juce::String();
        setStatus (reason.isNotEmpty()
                       ? file.getFileName() + ": " + reason
                       : file.getFileName() + " isn't a circuit file.",
                   true);
        return false;
    }

    // Set after restoreDocument() (which clears preset metadata for bare documents);
    // the queued schematicChangedExternally() mirrors this from the processor.
    setLoadedPreset (file);

    // Surface build failures or load warnings rather than hiding them behind "Loaded".
    applyLoadedDocumentStatus (file.getFileName());
    return ! processorRef.didLastBuildFail();
}

//==============================================================================
void PluginEditor::showPresetLibrary()
{
    // The field toggles the library.
    if (isPresetLibraryShowing())
    {
        closePresetLibrary();
        return;
    }

    // Every opening starts from the whole list: a search left from last time hid New
    // and everything that did not match, which looked like presets gone missing.
    // Cleared here rather than on closing, so every way the library is put away is
    // covered.
    presetLibrary.setSearchText ({});

    // Re-read every time: files may have changed on disk.
    refreshPresetLibrary();

    libraryDismisser.setBounds (root.getLocalBounds());
    libraryDismisser.setVisible (true);
    libraryDismisser.toFront (false);

    placePresetLibrary();
    presetLibrary.setVisible (true);
    presetLibrary.toFront (false);

    // Keep the folder icon on top.
    presetFolderButton->toFront (false);

    // Typing searches straight away.
    presetLibrary.focusSearch();
}

void PluginEditor::closePresetLibrary()
{
    if (! isPresetLibraryShowing())
        return;

    presetLibrary.setVisible (false);
    libraryDismisser.setVisible (false);

    // Give the keyboard back to the sheet.
    if (canvas.isShowing())
        canvas.grabKeyboardFocus();
}

void PluginEditor::placePresetLibrary()
{
    constexpr int edge = 8;

    // Exactly the field's width; long names are cut with an ellipsis.
    const auto field = presetsButton.getBounds();

    presetLibrary.setFieldArea (field.withZeroOrigin());

    const int height = juce::jmin (presetLibrary.getPreferredHeight(), root.getHeight() - field.getY() - edge);

    presetLibrary.setBounds (field.withHeight (height));
    libraryDismisser.setBounds (root.getLocalBounds());
}

void PluginEditor::refreshPresetLibrary()
{
    presetLibrary.setFactoryPresets (SchematicModel::Examples::getNames());
    presetLibrary.setFolder (presets.hasDirectory() ? presets.getDirectory() : juce::File{});

    // Mark the loaded preset.
    presetLibrary.setCurrentPreset (presetsButton.isFactoryPreset() ? juce::File{} : processorRef.presetFile,
                                    presetsButton.isFactoryPreset() ? presetsButton.getPresetName() : juce::String());
}

void PluginEditor::startNewSheet()
{
    processorRef.getSchematic().clear();
    setLoadedPreset ({});
    resetEditorAfterSheetChange (true);
}

void PluginEditor::loadFactoryPreset (int index)
{
    const auto names = SchematicModel::Examples::getNames();

    if (! juce::isPositiveAndBelow (index, names.size()))
        return;

    SchematicModel::Examples::load (processorRef.getSchematic(), index);

    // Update preset metadata before resetting the editor and side pages so RENDER's
    // label placeholders, output filenames, and PLAY's amp-head plate read the new
    // factory preset name immediately.
    setLoadedFactoryPreset (names[index]);
    resetEditorAfterSheetChange (true);
    setStatus ("Loaded " + names[index], false);
}

void PluginEditor::choosePresetFolder()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Choose a folder for " + PresetLibrary::getProductName() + " presets",
        presets.hasDirectory() ? presets.getDirectory() : PresetLibrary::getSuggestedDirectory());

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectDirectories,
        [safe = juce::Component::SafePointer<PluginEditor> (this)] (const juce::FileChooser& chooser)
        {
            if (safe == nullptr)
                return;

            const auto folder = chooser.getResult();

            if (folder == juce::File{} || ! folder.isDirectory())
                return; // cancelled, or the folder went away

            if (! safe->presets.setDirectory (folder))
            {
                safe->setStatus ("Could not save preset folder setting.", true);
                return;
            }

            // If the library is up, list the new folder now.
            if (safe->isPresetLibraryShowing())
            {
                safe->refreshPresetLibrary();
                safe->placePresetLibrary();
            }

            const auto count = safe->presets.getPresets().size();
            safe->setStatus ("Preset folder: " + folder.getFullPathName() + "  --  "
                                 + juce::String (count) + (count == 1 ? " preset" : " presets"),
                             false);
        });
}

void PluginEditor::parentHierarchyChanged()
{
    // Before the window is shown, so the native frame is there from the first paint.
    adoptNativeTitleBar();
}

void PluginEditor::adoptNativeTitleBar()
{
    if (nativeTitleBarChecked)
        return;

    // Only the standalone owns its window; in a DAW it is the host's.
    if (processorRef.wrapperType != juce::AudioProcessor::wrapperType_Standalone)
    {
        nativeTitleBarChecked = true;
        return;
    }

    auto* window = dynamic_cast<juce::DocumentWindow*> (getTopLevelComponent());

    // Not parented yet. Doesn't latch, so the timer can try again.
    if (window == nullptr)
        return;

    nativeTitleBarChecked = true;

    // JUCE's standalone window asks for minimise and close only, and a native frame
    // gets exactly the buttons asked for: on Windows that is no maximise box, so the
    // window could not be maximised by button, title-bar double-click or Win+Up. macOS
    // was unaffected, since any resizable window there gets the green full-screen button.
    // The style is read when the peer is made, so it has to be set before going native,
    // and a window that already is native has to be put back on the desktop to see it.
    constexpr int buttons = juce::DocumentWindow::minimiseButton
                          | juce::DocumentWindow::maximiseButton
                          | juce::DocumentWindow::closeButton;
    const auto stylesBefore = window->getDesktopWindowStyleFlags();
    window->setTitleBarButtonsRequired (buttons, false);
    const bool buttonsChanged = window->getDesktopWindowStyleFlags() != stylesBefore;

    // The window outlives the editor and may already be native.
    if (! window->isUsingNativeTitleBar())
        window->setUsingNativeTitleBar (true);
    else if (buttonsChanged && window->isOnDesktop())
        window->addToDesktop();

    // Native title bars drop JUCE's Options button; the Settings menu opens the audio
    // dialog instead.
}

void PluginEditor::offerPresetFolderOnFirstRun()
{
    if (presets.hasDirectory() || presets.hasBeenOffered())
        return;

    // Only asked with a window on screen: editors are also built by the VST3 manifest
    // helper and the tests, and the answer is remembered.
    jassert (isShowing());

    // Marked when asked: closing the dialog counts as an answer.
    if (! presets.markOffered())
        setStatus ("Could not save preset prompt setting.", true);

    const juce::Component::SafePointer<PluginEditor> safe (this);

    openPrompt = Ui::showPrompt (
        this, PresetLibrary::getProductName() + " presets", "Presets",
        "Choose a folder to keep your circuits in, and they will show up in the Presets menu.\n\n"
        "You can change it later from that menu.",
        { "Choose folder", "Not now" },
        [safe] (int choice)
        {
            if (choice == 0 && safe != nullptr)
                safe->choosePresetFolder();
        });
}

void PluginEditor::showBenchDisclaimerOnFirstOpen()
{
    if (presets.hasSeenBenchDisclaimer())
        return;

    jassert (isShowing());

    const juce::Component::SafePointer<PluginEditor> safe (this);

    openPrompt = Ui::showPrompt (
        this, PresetLibrary::getProductName() + " bench", "Simulation disclaimer",
        juce::String::fromUTF8 (
            "C\xc3\xa9line is a SPICE simulator, not a physical test bench. Real circuits can behave "
            "differently due to component tolerances, layout parasitics, and model limits.\n\n"
            "Use Bench as a design aid, never as absolute proof. C\xc3\xa9line Audio assumes no liability "
            "for any damage, injury, or loss resulting from circuits built or tested using this software."),
        { "Understood", "Never show again" },
        [safe] (int choice)
        {
            if (choice == 1 && safe != nullptr && ! safe->presets.markBenchDisclaimerShown())
                safe->setStatus ("Could not save bench disclaimer setting.", true);
        });
}

//==============================================================================
juce::StandalonePluginHolder* PluginEditor::standalonePluginHolder()
{
    return juce::StandalonePluginHolder::getInstance();
}

namespace
{
    const juce::String levelsInDbuKey { "levelsInDbu" };
    const juce::String inspectorShortcutsKey { "inspectorShortcuts" };

    // Opened inside PresetLibrary's cross-process transaction lock so concurrent writes
    // from another thread or plugin instance never clobber sibling keys.
    bool readMachineBool (const juce::String& key, bool defaultValue)
    {
        return PresetLibrary::readBoolSetting (PresetLibrary().getSettingsFile(), key, defaultValue);
    }

    void writeMachineBool (const juce::String& key, bool value)
    {
        PresetLibrary::writeBoolSetting (PresetLibrary().getSettingsFile(), key, value);
    }
}

void PluginEditor::showActions (juce::Point<int> atOnCanvas)
{
    // Clear of what is selected, never on it: centred over its drawn outline, a gap above
    // it, or below it when there is no room above; on the sheet either way. The click
    // stands in for the outline if there is none.
    const auto sheet = canvas.getBounds().withTrimmedTop (Celine::SchematicCanvas::topRulerThickness);
    const auto selection = canvas.getSelectionArea();
    const auto around = (selection.isEmpty() ? juce::Rectangle<float> (1.0f, 1.0f).withCentre (atOnCanvas.toFloat()) : selection)
                            .translated ((float) canvas.getX(), (float) canvas.getY())
                            .toNearestInt();

    constexpr int clearance = 16;
    using Bar = Celine::ActionBar;
    const int w = actionBar.getPreferredWidth(), h = Bar::height;
    const int above = around.getY() - clearance - Bar::buttonSize - Bar::shadow;
    const int below = around.getBottom() + clearance - Bar::shadow;
    const int y = above >= sheet.getY() ? above : juce::jmin (below, sheet.getBottom() - h);

    actionsHome = juce::Rectangle<int> (w, h).withPosition (juce::jlimit (sheet.getX(), juce::jmax (sheet.getX(), sheet.getRight() - w),
                                                                          around.getCentreX() - w / 2),
                                                            y);
    actionBar.toFront (false);
    actionsOpen.setTarget (0.0f, false);
    actionsOpen.setTarget (1.0f, isShowing());
    placeActions();
}

void PluginEditor::hideActions()
{
    actionsOpen.setTarget (0.0f, isShowing() && actionBar.isVisible());
    placeActions();
}

void PluginEditor::placeActions()
{
    const float open = actionsOpen.get();
    actionBar.setVisible (open > 0.0f);

    if (open <= 0.0f)
        return;

    actionBar.setBounds (actionsHome);

    // Rises a few pixels into place as it fades in, the shared motion.
    actionBar.setAlpha (open);
    actionBar.setTransform (juce::AffineTransform::translation (0.0f, 6.0f * (1.0f - open)));
}

bool PluginEditor::inspectorShortcutsShown()
{
    return readMachineBool (inspectorShortcutsKey, true);
}

void PluginEditor::setInspectorShortcutsShown (bool shown)
{
    writeMachineBool (inspectorShortcutsKey, shown);
}

bool PluginEditor::levelsShownInDbu()
{
    return readMachineBool (levelsInDbuKey, false);
}

void PluginEditor::setLevelsShownInDbu (bool inDbu)
{
    writeMachineBool (levelsInDbuKey, inDbu);
}

void PluginEditor::applyLevelReadouts()
{
    const bool inDbu = levelsShownInDbu();
    Celine::ControlStrip::configureLevelReadout (inputField.get(), true, inDbu);
    Celine::ControlStrip::configureLevelReadout (outputField.get(), false, inDbu);
    playPage.applyLevelReadouts (inDbu);
}

void PluginEditor::showSaveMenu()
{
    // Save, or the sheet as a KiCad project for a pedal board (source/interchange).
    juce::PopupMenu menu;
    const juce::Component::SafePointer<PluginEditor> safe (this);

    menu.addItem ("Save" + ellipsis, [safe]
    {
        if (safe != nullptr)
            safe->browseForCircuit (true);
    });
    menu.addItem ("Export to KiCad" + ellipsis, [safe]
    {
        if (safe == nullptr)
            return;

        const auto name = juce::File::createLegalFileName (safe->processorRef.presetName.isNotEmpty()
                                                               ? safe->processorRef.presetName
                                                               : juce::String ("Circuit"));
        const auto folder = safe->lastCircuitFile != juce::File{}
                                ? safe->lastCircuitFile.getParentDirectory()
                                : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);

        safe->fileChooser = std::make_unique<juce::FileChooser> ("Export to KiCad", folder.getChildFile (name + ".kicad_pro"), "*.kicad_pro");
        safe->fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                            | juce::FileBrowserComponent::warnAboutOverwriting,
                                        [safe] (const juce::FileChooser& chooser)
        {
            if (safe == nullptr)
                return;

            const auto file = chooser.getResult();

            if (file == juce::File{})
                return;

            const auto chosenName = file.hasFileExtension (".kicad_pro")
                                        ? file.getFileNameWithoutExtension()
                                        : file.getFileName();

            juce::StringArray warnings;
            const auto result = Interchange::writeKiCadProject (safe->processorRef.getSchematic(), file.getParentDirectory(),
                                                                chosenName, warnings);

            const auto message = result.failed()
                                     ? result.getErrorMessage()
                                     : "Exported " + chosenName + ".kicad_pro."
                                           + (warnings.isEmpty() ? juce::String() : " " + warnings.joinIntoString (" "));
            safe->setStatus (message, result.failed());
            if (result.failed() && safe->workflow != Celine::Workflow::design
                && safe->isShowing() && safe->openPrompt == nullptr && ! safe->updates.isPromptOpen())
                safe->openPrompt = Ui::showPrompt (safe.getComponent(), PresetLibrary::getProductName(),
                                                   "Export failed", message, { "OK" });
        });
    });

    // A popup menu has no parent, so set its look and feel explicitly.
    menu.setLookAndFeel (&lookAndFeel);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (saveButton.get()));
}

void PluginEditor::applyOversamplingFactor (int factor)
{
    if (factor == processorRef.oversamplingFactor)
    {
        syncOversamplingControls();
        return;
    }

    const auto result = processorRef.setOversamplingFactor (factor);
    const auto msg = factor == 1  ? juce::String ("Oversampling off.")
                   : factor <= 4  ? juce::String (factor) + "x oversampling. Reduces aliasing but increases CPU usage."
                   : factor == 8  ? juce::String ("8x oversampling. About 7x usage.")
                                  : juce::String ("16x oversampling. About 13x usage, best kept for rendering.");
    applyBuildResult (result, msg);
    syncOversamplingControls();
}

void PluginEditor::syncOversamplingControls()
{
    syncedOversamplingFactor = processorRef.oversamplingFactor;
    oversamplingBox.setSelectedId (Celine::ControlStrip::oversamplingIdForFactor (syncedOversamplingFactor),
                                   juce::dontSendNotification);
    playPage.syncOversampling();
}

void PluginEditor::showSettingsMenu()
{
    // Settings: display, audio device, then the plugin itself.
    juce::PopupMenu menu;
    const juce::Component::SafePointer<PluginEditor> safe (this);

    // --------------------------------------------------------------------------
    // Level display: gain, or dBu calibration levels.
    menu.addSectionHeader ("Levels");

    juce::PopupMenu::Item dbu ("Show input and output in dBu");
    dbu.isTicked = levelsShownInDbu();
    dbu.setAction ([safe, wasOn = dbu.isTicked]
    {
        if (safe == nullptr)
            return;

        setLevelsShownInDbu (! wasOn);
        safe->applyLevelReadouts();

        safe->setStatus (wasOn ? juce::String ("Input and output shown as gain in dB.")
                               : juce::String ("Input and output shown in dBu: the level of a full-scale sine at the circuit. "
                                               "These are the calibration levels for a capture rendered here."),
                         false);
    });
    menu.addItem (dbu);

    // --------------------------------------------------------------------------
    // Whether the inspector shows the shortcut list when nothing is selected.
    menu.addSeparator();
    menu.addSectionHeader ("Inspector");

    juce::PopupMenu::Item shortcuts ("Show inspector when nothing is selected");
    shortcuts.isTicked = inspectorShortcutsShown();
    shortcuts.setAction ([safe, wasOn = shortcuts.isTicked]
    {
        if (safe == nullptr)
            return;

        setInspectorShortcutsShown (! wasOn);
        safe->inspector.setShortcutsShown (! wasOn);

        safe->setStatus (wasOn ? juce::String ("The inspector now appears only while a part is selected.")
                               : juce::String ("The inspector shows the shortcuts when nothing is selected."),
                         false);
    });
    menu.addItem (shortcuts);

    // --------------------------------------------------------------------------
    // Standalone only: open the audio device dialog directly.
    if (standalonePluginHolder() != nullptr)
    {
        menu.addSeparator();
        menu.addSectionHeader ("Audio");

        juce::PopupMenu::Item audio ("Audio / MIDI settings" + ellipsis);
        audio.setAction ([]
        {
            if (auto* h = standalonePluginHolder())
                h->showAudioSettingsDialog();
        });

        menu.addItem (audio);
    }

    // --------------------------------------------------------------------------
    // About, in every build (in a host it is the only route to the licence notice).
    menu.addSeparator();
    menu.addSectionHeader (PresetLibrary::getProductName());

    // Whether to check for updates at launch (CelineUI/UpdatePrompts.h).
    menu.addItem (updates.menuItem());

    Celine::UiScale::settings().addToMenu (menu);

    juce::PopupMenu::Item theme ("Theme" + ellipsis);
    theme.setAction ([safe]
    {
        if (safe != nullptr)
            Ui::showThemeWindow (safe.getComponent());
    });
    menu.addItem (theme);

    juce::PopupMenu::Item about ("About " + PresetLibrary::getProductName() + ellipsis);
    about.setAction ([safe]
    {
        if (safe != nullptr)
            safe->showAboutDialog();
    });
    menu.addItem (about);

    // A popup menu has no parent, so set its look and feel explicitly.
    menu.setLookAndFeel (&lookAndFeel);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (settingsButton.get()));
}

//==============================================================================

void PluginEditor::refreshRebuildButtonColour()
{
    const bool engineOn = processorRef.isAudioEngineEnabled();
    rebuildButton.setPending (pendingRebuild);
    rebuildButton.setFailed (processorRef.didLastBuildFail());
    audioEngineButton.setToggleState (engineOn, juce::dontSendNotification);
    audioEngineButton.setTooltip (engineOn
        ? "Disable the audio engine (design-only mode)"
        : "Enable the audio engine and rebuild the circuit");
    refreshSidePaneNotice();
}

void PluginEditor::applyColours()
{
    // Bypass is red; set here so theme changes reach it.
    if (bypassButton != nullptr)
        bypassButton->setActiveRole (Celine::Theme::Role::danger);

    // Re-read from the binary: Assets::tint is destructive, so re-tinting would tint the
    // previous result. The masthead's mark, in the page's ink, as AURA's is.
    logo = Celine::Assets::drawable ("logo.svg");

    if (logo != nullptr)
        Celine::Assets::tint (*logo, Celine::Theme::phInk());

    // CHANNELS and OVERSAMPLING chevrons in the accent, as the band's captions' rules are.
    channelModeBox.setColour (juce::ComboBox::arrowColourId, Celine::Theme::accent());
    oversamplingBox.setColour (juce::ComboBox::arrowColourId, Celine::Theme::accent());

    sidePaneNotice.applyColours();
    refreshRebuildButtonColour();
}

//==============================================================================
void PluginEditor::animationFrame()
{
    // Every one ticked, whichever moved.
    const bool regrew = inspectorHeight.tick();
    const bool folded = tracesOpen.tick();

    if (actionsOpen.tick())
        placeActions();

    if (regrew || folded)
        layOutFloatingPanels();

    // The sheet sliding into BENCH's pane or back: the layout and the view move
    // together, so the drawing glides rather than being cut off by a narrowing window onto it.
    if (benchOpen.tick())
    {
        placeSheetAndBench();
        placeTraces();
        canvas.setView (designView.interpolated (benchView, benchOpen.get()));

        if (! benchOpen.isMoving() && workflow == Celine::Workflow::design && canvas.isShowing())
            canvas.grabKeyboardFocus();
    }

    // The library sliding in or out.
    if (libraryOpen.tick())
    {
        placeLibrary();

        if (! libraryOpen.isMoving() && ! isLibraryOpen() && workflow == Celine::Workflow::design && canvas.isShowing())
            canvas.grabKeyboardFocus();
    }

    // The sheet gliding to what was clicked in the operating point.
    if (viewGlide.tick() && workflow == Celine::Workflow::bench && ! benchOpen.isMoving())
        canvas.setView (glideFrom.interpolated (glideTo, viewGlide.get()));
}

void PluginEditor::frameDrawing()
{
    // On BENCH the pane is framed, and DESIGN's view is framed too, for the way back.
    if (workflow == Celine::Workflow::bench)
        designView = canvas.fitView (designFraming.subtractedFrom (page.withZeroOrigin()));

    canvas.zoomToFit();

    if (workflow == Celine::Workflow::bench)
        benchView = canvas.getView();
}

void PluginEditor::refreshTraces()
{
    using Kind = Celine::TraceWindow::Kind;
    std::vector<Celine::TraceWindow::Trace> probes, scopes;
    double probeSeconds = PluginProcessor::scopeWindowSeconds, scopeSeconds = PluginProcessor::scopeWindowSeconds;

    for (const auto& element : processorRef.getSchematic().getElements())
    {
        const bool probe = element.type == SchematicModel::ElementType::Probe;
        if (! probe && element.type != SchematicModel::ElementType::Scope)
            continue;

        // Named by label, else by its place among its kind, as the legend lists it. A kind's
        // time base is its first part's (they are all set together).
        auto& list = probe ? probes : scopes;
        if (list.empty())
            (probe ? probeSeconds : scopeSeconds) = element.scopeSeconds;

        list.push_back ({ element.id, element.label.isNotEmpty() ? element.label
                                                                 : juce::String (probe ? "Probe " : "Scope ") + juce::String (list.size() + 1) });
    }

    // A kind has one time base, the one the window shows: its first part's. A part placed
    // later (a new one starts at 40 ms) or a sheet saved with mixed spans takes it, or its
    // ring would be drawn across another span's axis.
    bool spansChanged = false;

    for (auto& element : processorRef.getSchematic().getElements())
        if (element.type == SchematicModel::ElementType::Probe || element.type == SchematicModel::ElementType::Scope)
        {
            const auto seconds = element.type == SchematicModel::ElementType::Probe ? probeSeconds : scopeSeconds;

            if (! juce::exactlyEqual (element.scopeSeconds, seconds))
            {
                element.scopeSeconds = seconds;
                spansChanged = true;
            }
        }

    if (spansChanged)
        processorRef.refreshScopeTiming();

    // At the limit, the palette stops offering more (the canvas refuses them too).
    palette.setTracePartsAvailable (static_cast<int> (probes.size() + scopes.size()) < SchematicModel::maxTraceParts);

    const bool wasEmpty = traceWindow.isEmpty();
    const int heightWas = traceWindow.getPreferredHeight (Celine::TraceWindow::preferredWidth);
    const bool hadProbes = traceWindow.has (Kind::probes), hadScopes = traceWindow.has (Kind::scopes);

    traceWindow.setTraces (std::move (probes), std::move (scopes));
    traceWindow.setWindowSeconds (Kind::probes, probeSeconds);
    traceWindow.setWindowSeconds (Kind::scopes, scopeSeconds);
    traceButton.setContents (traceWindow.has (Kind::probes), traceWindow.has (Kind::scopes));

    // Laid out again when what shows changes, or the legend needs more rows or fewer.
    if (wasEmpty != traceWindow.isEmpty() || hadProbes != traceWindow.has (Kind::probes) || hadScopes != traceWindow.has (Kind::scopes)
        || heightWas != traceWindow.getPreferredHeight (Celine::TraceWindow::preferredWidth))
        layOutFloatingPanels();
}

void PluginEditor::placeTraces()
{
    // DESIGN's, fading with the sheet's other panels as it goes into BENCH's pane.
    const float shown = isFullPageWorkflow (workflow) ? 0.0f : 1.0f - benchOpen.get();

    if (shown <= 0.0f || traceWindow.isEmpty() || traceHome.isEmpty())
    {
        traceWindow.setVisible (false);
        traceButton.setVisible (false);
        return;
    }

    // The button: above the knobs in the band, centred on them; on the sheet with none.
    // Where DESIGN has them, so it holds still while it fades on the way to BENCH.
    const int w = traceButton.getPreferredWidth(), h = Celine::TraceWindowButton::height;
    const int centre = controlStrip.isVisible() && ! stripOnDesign.isEmpty() ? stripOnDesign.getCentreX() : page.getCentreX();
    const juce::Rectangle<int> pill (centre - w / 2, bandTop - h - 8, w, h);
    traceButton.setBounds (pill);

    // The window grows out of the button and shrinks back into it: laid out at its open
    // size, scaled on the way, so nothing inside reflows.
    const float open = tracesOpen.get();
    traceWindow.setBounds (traceHome);

    if (open >= 1.0f)
    {
        traceWindow.setTransform ({});
    }
    else
    {
        const auto home = traceHome.toFloat(), from = pill.toFloat();
        const auto lerp = [open] (float a, float b) { return a + (b - a) * open; };
        const juce::Rectangle<float> now (lerp (from.getX(), home.getX()), lerp (from.getY(), home.getY()),
                                          lerp (from.getWidth(), home.getWidth()), lerp (from.getHeight(), home.getHeight()));

        traceWindow.setTransform (juce::AffineTransform::scale (now.getWidth() / home.getWidth(), now.getHeight() / home.getHeight(),
                                                                home.getX(), home.getY())
                                      .translated (now.getX() - home.getX(), now.getY() - home.getY()));
    }

    traceWindow.setAlpha (open * shown);
    traceWindow.setVisible (open > 0.0f);
    traceButton.setAlpha ((1.0f - open) * shown);
    traceButton.setVisible (open < 1.0f);
}

void PluginEditor::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == &Celine::UiScale::settings())
    {
        scaleHost.applyScale (*this, root);
        return;
    }

    // First: applyColours reads colours back out of it. Re-reads every colour JUCE was
    // told (see PluginLookAndFeel::applyPalette).
    lookAndFeel.applyPalette();

    applyColours();

    // Let every child that cached a colour take it again (lookAndFeelChanged()).
    sendLookAndFeelChange();

    root.repaint();
    repaint();
}

void PluginEditor::showAboutDialog()
{
    // The shared About window; this plugin's content comes from ProductInfo.h.
    Ui::showAboutWindow (this);
}

// ==============================================================================
void PluginEditor::paint (juce::Graphics& g)
{
    g.fillAll (Celine::Theme::phWindow());
}

void PluginEditor::paintContent (juce::Graphics& g)
{
    // LEAN's window: the window grey behind everything, the masthead along the top, and
    // the page a step lighter under it, which the sheet fills.
    g.fillAll (Celine::Theme::phWindow());
    paintMasthead (g);

    g.setColour (Celine::Theme::phPage());
    g.fillRect (page);
}

void PluginEditor::layOutToolbar (juce::Rectangle<int>& area)
{
    constexpr int barH = 30;
    constexpr int gap = 4;
    constexpr int groupGap = 14;
    constexpr int rebuildW = 88;
    constexpr int audioW = 78;

    auto toolbar = area.removeFromTop (Celine::Theme::toolbarHeight);
    const int barY = toolbar.getY() + (toolbar.getHeight() - barH) / 2;

    const bool designing = workflow == Celine::Workflow::design;

    // Rebuild on BENCH and RENDER too: both operate on the circuit as last built, what is
    // heard, so an edit made on DESIGN reaches them with Rebuild, which is lit while one is waiting.
    const bool rebuilding = designing || workflow == Celine::Workflow::bench || workflow == Celine::Workflow::render;

    // Right end: [AUDIO] [REBUILD]   [BYPASS] [SETTINGS]
    settingsButton->setBounds (toolbar.getRight() - 12 - barH, barY, barH, barH);
    bypassButton->setBounds (settingsButton->getX() - gap - barH, barY, barH, barH);

    int rightLimit = bypassButton->getX();
    if (rebuilding)
    {
        rebuildButton.setBounds (rightLimit - 10 - rebuildW, barY, rebuildW, barH);
        rightLimit = rebuildButton.getX();
        audioEngineButton.setBounds (rightLimit - gap - audioW, barY, audioW, barH);
    }
    else
    {
        audioEngineButton.setBounds (rightLimit - 10 - audioW, barY, audioW, barH);
    }
    rightLimit = audioEngineButton.getX();
    audioEngineButton.setVisible (true);
    rebuildButton.setVisible (rebuilding);
    importButton->setVisible (designing);

    // Left end: [CÉLINE | DESIGNER 2]  [DESIGN  PLAY  TEST]
    int leftLimit = mastheadWidth() + groupGap;
    const int tabsW = workflowTabs.getPreferredWidth();
    workflowTabs.setBounds (leftLimit, toolbar.getY(), tabsW, toolbar.getHeight());
    leftLimit += tabsW + groupGap;

    // Centre group: [Save] [Load] [Preset...] ([Import] on DESIGN), centred on the window
    // when there is room and clamped cleanly between the left tabs and right actions.
    const int fixedButtonsW = designing ? (3 * barH + 3 * gap) : (2 * barH + 2 * gap);
    const int avail = juce::jmax (0, rightLimit - groupGap - leftLimit - fixedButtonsW);
    const int fieldW = juce::jmin (340, avail);
    const bool showField = fieldW >= 56;
    const int groupW = 2 * barH + gap + (showField ? gap + fieldW : 0) + (designing ? gap + barH : 0);

    const int lowest = leftLimit;
    const int highest = juce::jmax (lowest, rightLimit - groupGap - groupW);
    int x = juce::jlimit (lowest, highest, toolbar.getCentreX() - groupW / 2);

    saveButton->setBounds (x, barY, barH, barH);
    x += barH + gap;
    loadButton->setBounds (x, barY, barH, barH);
    x += barH + gap;

    presetsButton.setVisible (showField);
    presetsButton.setBounds (x, barY, showField ? fieldW : 0, barH);
    x += (showField ? fieldW + gap : 0);

    if (designing)
        importButton->setBounds (x, barY, barH, barH);

    // The folder icon at the field's right end; the field keeps that space clear.
    {
        constexpr int inset = 3;
        const auto end = presetsButton.getBounds().reduced (inset);
        const int icon = end.getHeight();

        presetFolderButton->setBounds (end.withLeft (end.getRight() - icon));
        presetFolderButton->setVisible (presetsButton.isVisible());
        presetsButton.setTrailingSpace (icon + inset);
        presetLibrary.setFieldTrailingSpace (icon + 2 * inset);
    }
}

namespace
{
    /** What the masthead calls the plugin after the house mark (see PluginHouseOverrides.h). */
    const juce::String mastheadName { juce::String::fromUTF8 (CELINE_PLUGIN_MASTHEAD_TITLE) };

    juce::Font mastheadFont() { return Ui::spaced (Ui::heavy (15.0f), 3.0f); }
}

void PluginEditor::paintMasthead (juce::Graphics& g)
{
    Ui::drawMasthead (g, (float) root.getWidth(), (float) Celine::Theme::toolbarHeight, logo.get());
}

int PluginEditor::mastheadWidth()
{
    // paintMasthead's own measure: 12 in, the 78 px mark and 14 after it, the hairline and
    // 15 after that, then the upper-cased name.
    return 12 + 78 + 14 + 15
         + juce::roundToInt (juce::GlyphArrangement::getStringWidth (mastheadFont(), Ui::upper (mastheadName)));
}

void PluginEditor::layOutPanels (juce::Rectangle<int> area)
{
    using Strip = Celine::ControlStrip;
    constexpr int margin = Celine::Theme::floatingMargin;

    // LEAN's page: 10 px in from the window's edges under the toolbar. The sheet fills
    // it; the band floats over its bottom edge.
    page = area.reduced (pageInset);
    area = page;

    bandRow = area.withTrimmedLeft (Celine::SchematicCanvas::leftRulerThickness)
                  .reduced (margin)
                  .removeFromBottom (Strip::preferredHeight);
    bandTop = bandRow.getY();

    // The panels first: the band's end bars line up under them. Then the sheet itself, on
    // the page or in BENCH's pane.
    layOutFloatingPanels();
    placeSheetAndBench();
    placeLibrary();
}

void PluginEditor::layOutBand()
{
    using Strip = Celine::ControlStrip;
    constexpr int margin = Celine::Theme::floatingMargin;

    // The page, not the canvas: on BENCH the canvas is a pane, and the band stays put.
    const auto area = page;
    auto row = bandRow;

    if (area.isEmpty() || row.isEmpty())
        return;

    // INPUT, CHANNELS and OUTPUT, each in a box of one size: a heading over a field, padded
    // all round, the field as wide as a knob's cell. All three are centred on the knob
    // strip's middle line, so the band reads as one row; INPUT's box lines up with the
    // palette's left edge, CHANNELS beside it, and OUTPUT's with the inspector's right,
    // where they stand whether those are showing or not, so the band never moves.
    constexpr int fieldWidth = Strip::cellWidth - Strip::cellGap;
    constexpr int pad = Strip::padding;
    constexpr int stack = Strip::labelBand + Strip::fieldHeight;
    constexpr int boxWidth = fieldWidth + 2 * pad;
    const int middle = row.getCentreY();

    const auto boxAt = [middle] (int x, int stacks)
    {
        const int height = stacks * stack + (stacks + 1) * pad;
        return juce::Rectangle<int> (x, middle - height / 2, boxWidth, height);
    };

    // A heading over a field, as ControlStrip::layOutCell does; takes the pair off the top.
    const auto placeField = [] (juce::Rectangle<int>& content, juce::Component& field, juce::Label& label)
    {
        field.setBounds (Strip::layOutCell (content.removeFromTop (stack), &label, Strip::fieldHeight));
        content.removeFromTop (pad);
    };

    const auto inputBox = boxAt (paletteHome.getX(), 1);
    inputBar.setBounds (inputBox);
    auto inputContent = inputBox.reduced (pad);
    if (inputField != nullptr)
        placeField (inputContent, *inputField, inputLabel);

    const auto channelsBox = boxAt (inputBox.getRight() + pad, 1);
    channelsBar.setBounds (channelsBox);
    auto channelsContent = channelsBox.reduced (pad);
    placeField (channelsContent, channelModeBox, channelModeLabel);

    const auto oversamplingBounds = boxAt (inspectorHome.getRight() - boxWidth, 1);
    oversamplingBar.setBounds (oversamplingBounds);
    auto oversamplingContent = oversamplingBounds.reduced (pad);
    placeField (oversamplingContent, oversamplingBox, oversamplingLabel);

    const auto outputBox = boxAt (oversamplingBounds.getX() - pad - boxWidth, 1);
    outputBar.setBounds (outputBox);
    auto outputContent = outputBox.reduced (pad);
    if (outputField != nullptr)
        placeField (outputContent, *outputField, outputLabel);

    row.setLeft (channelsBox.getRight());
    row.setRight (outputBox.getX());

    // The circuit's controls: a bar as wide as they are, centred on the window if there
    // is room, else between the ends; it scrolls when full. None if there are no
    // controls.
    const auto between = row.reduced (margin, 0);
    const int width = juce::jmin (controlStrip.getPreferredWidth(), between.getWidth());
    const int centred = area.getCentreX() - width / 2;
    const int x = juce::jlimit (between.getX(), juce::jmax (between.getX(), between.getRight() - width), centred);

    // Anchor the strip's top at row.getY() so the controls never jump upwards when the
    // horizontal scrollbar appears; the extra scrollBarAllowance extends cleanly below.
    // On DESIGN and BENCH alike, and in the same place: the knobs are turned between
    // measurements, and the bench stops above them.
    stripOnDesign = { x, row.getY(), juce::jmax (0, width), controlStrip.getPreferredHeight (between.getWidth()) };
    placeStrip();
}

void PluginEditor::placeStrip()
{
    controlStrip.setBounds (stripOnDesign);
    controlStrip.setVisible (! isFullPageWorkflow (workflow) && ! controlStrip.isEmpty() && stripOnDesign.getWidth() > 0);
}

void PluginEditor::layOutFloatingPanels()
{
    // DESIGN's sheet is the whole page; the panels keep their places while the canvas
    // slides into BENCH's pane.
    const auto sheet = page;

    if (sheet.isEmpty())
        return;

    constexpr int margin = Celine::Theme::floatingMargin;

    // The console always keeps room for one line.
    constexpr int consoleLine = 43;

    // The panels' area: the sheet less its rulers and a margin.
    const auto room = sheet.withTrimmedTop (Celine::SchematicCanvas::topRulerThickness)
                          .withTrimmedLeft (Celine::SchematicCanvas::leftRulerThickness)
                          .reduced (margin)
                          .withBottom (bandTop - margin);

    if (room.getWidth() <= 0 || room.getHeight() <= 0)
    {
        layOutBand();
        return;
    }

    // --------------------------------------------------------------------------
    // The palette down the left and the inspector down the right, both from the top.
    const auto wanted = inspector.getPreferredSize();
    // Undo/Redo bar sits directly above the palette, ZoomStrip directly below it: a
    // single symmetrical stack on the left of the Design sheet.
    const int undoBlock = UndoBar::height + zoomGap;
    const int zoomBlock = Celine::ZoomStrip::height + zoomGap;
    const auto tallPalette = palette.getPreferredSize (room.getHeight() - undoBlock - zoomBlock);
    const int paletteFootprint = juce::jmin (tallPalette.x, room.getWidth() / 2);

    const int columnWidth = juce::jmin (room.getRight() - (room.getX() + paletteFootprint) - margin,
                                        Celine::Theme::inspectorWidth);
    const auto column = room.withTrimmedLeft (room.getWidth() - columnWidth);

    // The console goes between the two; the minimum window width guarantees room. If a
    // host ignores the minimum, the palette stops short and the console goes under it.
    const int betweenWidth = column.getX() - margin - (room.getX() + paletteFootprint + margin);
    const bool consoleBetween = betweenWidth >= Celine::MessageConsole::minimumWidth;

    const auto paletteSize = consoleBetween ? tallPalette
                                            : palette.getPreferredSize (room.getHeight() - margin - consoleLine - undoBlock - zoomBlock);
    // The undo bar, palette, and zoom card centred together in their room.
    const int paletteRoom = consoleBetween ? room.getHeight() : room.getHeight() - margin - consoleLine;
    const int stackHeight = undoBlock + paletteSize.y + zoomBlock;
    const int stackTop = room.getY() + juce::jmax (0, (paletteRoom - stackHeight) / 2);
    paletteHome = { room.getX(), stackTop + undoBlock,
                    juce::jmin (paletteSize.x, room.getWidth() / 2), paletteSize.y };

    // The inspector grows and shrinks to what it shows, from its centre; a change of
    // window size moves it at once. Its fields are laid out for where it is heading, so
    // they never reflow mid-move.
    const int inspectorWidth = juce::jmin (wanted.x, column.getWidth());
    const int inspectorTarget = juce::jmin (wanted.y, column.getHeight());
    inspectorHeight.setTarget (static_cast<float> (inspectorTarget),
                               inspectorResizing && isShowing() && inspectorHeight.get() >= 0.0f);
    inspector.setLayoutHeight (inspectorTarget);

    const int inspectorShown = juce::roundToInt (inspectorHeight.get());
    inspectorHome = { column.getRight() - inspectorWidth, column.getY() + (column.getHeight() - inspectorShown) / 2,
                      inspectorWidth, inspectorShown };

    palette.setBounds (paletteHome);

    const int bodyWidth = juce::jmax (0, palette.getBodyBounds().getWidth());

    // Undo / Redo bar above the palette, matching the palette body's width as it folds.
    undoBar.setBounds (paletteHome.getX(), paletteHome.getY() - undoBlock, bodyWidth, UndoBar::height);
    const auto undoInner = undoBar.getLocalBounds().reduced (1);
    const int halfUndo = undoInner.getWidth() / 2;
    actionButton (Action::Undo).setBounds (undoInner.withWidth (halfUndo));
    actionButton (Action::Redo).setBounds (undoInner.withTrimmedLeft (halfUndo));

    // The zoom card under the palette, as wide as its body, so it narrows as the palette
    // folds.
    zoomStrip.setBounds (paletteHome.getX(), paletteHome.getBottom() + zoomGap,
                         bodyWidth, Celine::ZoomStrip::height);

    // The library runs from the palette's right, so it follows the palette as it folds.
    placeLibrary();

    inspector.setBounds (inspectorHome);

    // --------------------------------------------------------------------------
    // The console at the top, as big as its messages, centred on the sheet if the panels
    // allow, else between them.
    {
        const auto span = consoleBetween ? room.withLeft (paletteHome.getRight() + margin)
                                                .withRight (column.getX() - margin)
                                         : room.withRight (column.getX() - margin)
                                                .withTop (paletteHome.getBottom() + zoomBlock + margin);

        const auto size = console.getPreferredSize (span.getWidth());
        const int width = juce::jmin (size.x, span.getWidth());
        const int height = juce::jmin (size.y, span.getHeight(), juce::jmax (sheet.getHeight() / 3, consoleLine));

        const int centre = sheet.getCentreX();
        const int halfRoom = juce::jmin (centre - span.getX(), span.getRight() - centre);
        const int x = width <= 2 * halfRoom ? centre - width / 2 : span.getCentreX() - width / 2;

        // At the top between the panels, or under the palette in the fallback.
        console.setBounds (x, consoleBetween ? room.getY() : room.getBottom() - height, width, height);
    }

    // --------------------------------------------------------------------------
    // The traces' window: along the bottom of the sheet, above the band, between the
    // panels at either side, as wide as it likes when there is room. Placed, and opened or
    // folded, by placeTraces() once the band is laid out.
    traceHome = {};
    if (! traceWindow.isEmpty())
    {
        const int left = paletteHome.getRight() + margin;
        const int right = column.getX() - margin;
        const int width = juce::jmin (Celine::TraceWindow::preferredWidth, right - left);
        const int height = juce::jmin (traceWindow.getPreferredHeight (width), room.getHeight() / 2);

        // The card is what is centred on the sheet; its tabs hang off its left edge.
        constexpr int tabs = Celine::TraceWindow::tabWidth;
        const int card = width - tabs;
        const int cardLeft = juce::jlimit (left + tabs, juce::jmax (left + tabs, right - card), sheet.getCentreX() - card / 2);

        traceHome = { cardLeft - tabs, room.getBottom() - height, juce::jmax (0, width), height };
    }

    // Where the drawing must stay clear of at the bottom: the open window, the folded
    // button, or the band.
    const int traceTop = traceHome.isEmpty()                 ? bandTop
                       : tracesOpen.target() > 0.5f          ? traceHome.getY() - margin
                                                             : bandTop - Celine::TraceWindowButton::height - 16;

    // --------------------------------------------------------------------------
    // Fit-to-screen frames the drawing in what the palette and inspector leave
    // uncovered (the console is ignored).
    designFraming = { Celine::SchematicCanvas::topRulerThickness,
                      paletteHome.getRight() - sheet.getX(),
                      sheet.getBottom() - traceTop,
                      // The inspector only when it is up: with nothing selected and its
                      // shortcut list off it hides, and the drawing gets its room.
                      inspector.isVisible() ? sheet.getRight() - inspectorHome.getX() : margin };

    if (workflow == Celine::Workflow::design)
        canvas.setFramingInsets (designFraming);

    layOutBand();
    placeTraces();
}

int PluginEditor::narrowestWindow() const
{
    constexpr int margin = Celine::Theme::floatingMargin;

    // The ruler, palette, console at its narrowest and the inspector, with margins.
    const int floating = Celine::SchematicCanvas::leftRulerThickness
                       + margin + palette.getMaximumWidth()
                       + margin + Celine::MessageConsole::minimumWidth
                       + margin + Celine::Theme::inspectorWidth + margin;

    // Never narrower than the floor.
    return juce::jmax (floating, smallestWidth);
}

void PluginEditor::resized()
{
    const auto logical = scaleHost.updateRootBounds (*this, root);

    if (logical.x <= 0 || logical.y <= 0)
        return;

    // Store the logical size for the next window, here since a host may save while the
    // editor is open. Only sizes at or above the minimum: hosts may shrink an editor
    // while closing it.
    if (! scaleHost.isApplyingScale() && logical.x >= minimumWidth && logical.y >= minimumHeight)
    {
        processorRef.editorWidth = logical.x;
        processorRef.editorHeight = logical.y;
    }

    auto area = root.getLocalBounds();
    layOutToolbar (area);
    layOutPanels (area);

    // PLAY and RENDER fill LEAN's page, as the sheet does; BENCH was placed beside the sheet's pane.
    playPage.setBounds (page);
    renderPage.setBounds (page);

    // Kept under the field.
    if (isPresetLibraryShowing())
        placePresetLibrary();
}

//==============================================================================
void PluginEditor::refreshControls (bool forceAdoptFromSchematic)
{
    controlStrip.refresh (forceAdoptFromSchematic);
    playPage.refreshControls (forceAdoptFromSchematic);
}

void PluginEditor::refreshPlayName()
{
    const auto name = processorRef.presetName;
    const auto kind = processorRef.presetIsFactory ? juce::String ("FACTORY PRESET")
                    : name.isNotEmpty()            ? juce::String ("PRESET")
                                                   : juce::String ("UNSAVED SHEET");

    playPage.setSheetName (name, processorRef.presetModified ? kind + juce::String::fromUTF8 (" \xc2\xb7 MODIFIED") : kind);
}

void PluginEditor::showWorkflow (Celine::Workflow w)
{
    using Celine::Workflow;

    const auto was = workflow;
    const bool leavingDesign = was == Workflow::design && w != Workflow::design;
    const bool returning = was != Workflow::design && w == Workflow::design;

    // DESIGN <-> BENCH slides horizontally from the right edge while the sheet glides into
    // its pane; full-page workflows (RENDER and PLAY) swap in over the page at once.
    const bool animate = isShowing() && ! isFullPageWorkflow (was) && ! isFullPageWorkflow (w) && was != w;

    workflow = w;
    processorRef.workflow = static_cast<int> (w);
    workflowTabs.setWorkflow (w, juce::dontSendNotification);

    if (isPresetLibraryShowing())
        closePresetLibrary();

    // The model library is DESIGN's: another page puts it away at once.
    if (w != Workflow::design)
    {
        libraryPanel.dismissPrompt();
        libraryOpen.setTarget (0.0f, false);
        palette.setLibraryOpen (false);
        placeLibrary();
    }

    // What DESIGN had up comes back with it. The console and the floating actions go at
    // once; the inspector and the traces fade with the palette (placeSheetAndBench).
    if (leavingDesign)
    {
        consoleWasShowing = console.isVisible();
        hideActions();
        console.setVisible (false);
    }
    else if (returning)
    {
        inspector.setVisible (inspector.wantsToShow());
        console.setVisible (consoleWasShowing);
    }

    // BENCH shows the sheet read-only and lets clicks pick parts in the operating point.
    canvas.setViewOnly (w == Workflow::bench);

    if (w != Workflow::bench)
        canvas.setHighlighted ({});

    // The two ends of the sheet's move between DESIGN and BENCH.
    const bool atDesign = ! benchOpen.isMoving() && benchOpen.get() <= 0.0f;
    const bool atBench = ! benchOpen.isMoving() && benchOpen.get() >= 1.0f;

    if (w == Workflow::bench && atDesign)
    {
        designView = canvas.getView();

        const auto pane = benchSheetArea();
        benchView = canvas.fitView (benchFraming().subtractedFrom (page.withZeroOrigin()));
        benchFramedFor = { pane.getWidth(), pane.getHeight() };
    }
    else if (w == Workflow::design && atBench && was == Workflow::bench)
    {
        benchView = canvas.getView();
    }

    const float before = benchOpen.get();

    if (isFullPageWorkflow (w))
    {
        benchOpen.setTarget (benchOpen.target(), false);
        if (! juce::exactlyEqual (before, benchOpen.get()))
            canvas.setView (benchOpen.get() > 0.5f ? benchView : designView);
    }
    else
    {
        benchOpen.setTarget (w == Workflow::bench ? 1.0f : 0.0f, animate);
        if (! benchOpen.isMoving() && ! juce::exactlyEqual (before, benchOpen.get()))
            canvas.setView (w == Workflow::bench ? benchView : designView);
    }

    playPage.setVisible (w == Workflow::play);
    renderPage.setVisible (w == Workflow::render);

    if (w == Workflow::play)
    {
        refreshSidePaneNotice();
        refreshPlayName();
        playPage.syncOversampling();
        playPage.refreshCabinet();
        playPage.toFront (false);
    }
    else if (w == Workflow::render)
    {
        refreshSidePaneNotice();
        renderPage.refreshFromCircuit();
        renderPage.toFront (false);
    }
    else if (w == Workflow::bench)
    {
        // In front of DESIGN's panels, which fade under it.
        testPage.toFront (false);
    }

    // The toolbar changes with the page; the sheet, the side pane and the band are placed.
    resized();
    placeTraces();
    refreshPicking();

    if (w == Workflow::design && ! benchOpen.isMoving() && canvas.isShowing())
        canvas.grabKeyboardFocus();

    if (w == Workflow::bench && isShowing() && openPrompt == nullptr && ! updates.isPromptOpen()
        && presetFolderChecked && ! benchDisclaimerChecked)
    {
        benchDisclaimerChecked = true;
        showBenchDisclaimerOnFirstOpen();
    }

    repaint();
}

void PluginEditor::refreshPicking()
{
    canvas.setPicking (workflow == Celine::Workflow::bench && testPage.isPicking());
}

//==============================================================================
void PluginEditor::setLibraryOpen (bool open)
{
    if (open && workflow != Celine::Workflow::design)
        return;

    if (open == isLibraryOpen() && ! libraryOpen.isMoving())
        return;

    if (open)
    {
        // Another instance, or another plugin format, may have saved models since.
        SchematicModel::ModelLibrary::instance().refreshFromDisk();
        hideActions();
        libraryPanel.refresh();
        libraryPanel.toFront (false);
    }

    palette.setLibraryOpen (open);
    libraryOpen.setTarget (open ? 1.0f : 0.0f, isShowing());
    placeLibrary();

    if (! open && ! libraryOpen.isMoving() && canvas.isShowing())
        canvas.grabKeyboardFocus();
}

void PluginEditor::releaseLibraryField (juce::Component* clicked)
{
    // A click anywhere but in the library's field being typed into ends the typing, as it
    // would anywhere else: the field commits as it loses the keyboard, and the sheet takes it
    // back. The panel's buttons, boxes and rows take no keyboard of their own, so without
    // this the field kept it.
    auto* focused = juce::Component::getCurrentlyFocusedComponent();

    if (focused == nullptr || ! libraryPanel.isParentOf (focused) || clicked == focused
        || (clicked != nullptr && focused->isParentOf (clicked)))
        return;

    // Clicking directly from one library text field into another lets the target field
    // take focus without bouncing through the canvas.
    if (clicked != nullptr && libraryPanel.isParentOf (clicked))
    {
        if (dynamic_cast<juce::TextEditor*> (clicked) != nullptr
            || clicked->findParentComponentOfClass<juce::TextEditor>() != nullptr)
            return;

        // A ComboBox has wantsKeyboardFocus=false, so we still release the text field to
        // commit it; when its popup menu is already open, drop focus quietly so we do not
        // dismiss the popup by focusing the canvas.
        auto* combo = dynamic_cast<juce::ComboBox*> (clicked);
        if (combo == nullptr)
            combo = clicked->findParentComponentOfClass<juce::ComboBox>();

        if (combo != nullptr && combo->isPopupActive())
        {
            focused->giveAwayKeyboardFocus();
            return;
        }
    }

    if (canvas.isShowing())
        canvas.grabKeyboardFocus();
    else
        focused->giveAwayKeyboardFocus();
}

juce::Rectangle<int> PluginEditor::libraryArea() const
{
    constexpr int margin = Celine::Theme::floatingMargin;

    // Flush with the window's right-hand edge, as the bench is; from the palette's right,
    // which stays, its Library entry lit, or less when the table needs less.
    // Stops above the bottom band so INPUT/CHANNELS/OUTPUT/OVERSAMPLING stay clear.
    const int right = page.getRight() + pageInset;
    const int left = juce::jmax (paletteHome.getRight() + margin, right - libraryPanel.getPreferredWidth());
    auto area = page.withLeft (left).withRight (right);
    area.setBottom (bandTop - margin);

    return area;
}

void PluginEditor::placeLibrary()
{
    if (page.isEmpty())
        return;

    const float open = libraryOpen.get();
    const auto area = libraryArea();

    // Laid out where it ends and slid there, so nothing in it reflows on the way.
    libraryPanel.setBounds (area);
    libraryPanel.setVisible (workflow == Celine::Workflow::design && open > 0.0f);
    libraryPanel.setTransform (open >= 1.0f ? juce::AffineTransform()
                                            : juce::AffineTransform::translation (std::round ((1.0f - open) * static_cast<float> (area.getWidth())), 0.0f));
}

void PluginEditor::libraryModelChanged (const juce::String& modelId)
{
    // Names and symbols are read from the library at each paint.
    canvas.repaint();
    inspector.setElement (canvas.getSelectedElement());

    // Values reach the engine at the next build, like any other change to the sheet.
    if (processorRef.getOpenSheetUserModelIds().contains (modelId))
        markPending();
}

juce::Rectangle<int> PluginEditor::benchSheetArea() const
{
    const int share = juce::roundToInt (static_cast<float> (page.getWidth()) * processorRef.benchSheetShare);
    const int widest = juce::jmax (benchSheetMinimum, page.getWidth() - benchPageMinimum - pageInset);

    return page.withWidth (juce::jmin (page.getWidth(), juce::jlimit (benchSheetMinimum, widest, share)));
}

void PluginEditor::moveBenchDivider (int x)
{
    if (page.getWidth() <= 0)
        return;

    processorRef.benchSheetShare = juce::jlimit (0.05f, 0.95f, static_cast<float> (x - page.getX()) / static_cast<float> (page.getWidth()));

    // Kept as the share the limits allow, so a drag back from past one moves at once.
    processorRef.benchSheetShare = static_cast<float> (benchSheetArea().getWidth()) / static_cast<float> (page.getWidth());

    // Not framed again: the view stays, so a wider pane shows more of the circuit and a
    // narrower one less. The window's own resizes still frame it afresh.
    const auto pane = benchSheetArea();
    benchFramedFor = { pane.getWidth(), pane.getHeight() };
    placeSheetAndBench();
}

juce::Rectangle<int> PluginEditor::benchPageArea() const
{
    constexpr int margin = Celine::Theme::floatingMargin;

    // Flush with the pane, since the sheet under it would show through a gap, and with the
    // window's right-hand edge: a panel of the window's, not one more card on the sheet.
    // Stops above the bottom band so both the knob strip and the oversampling selector remain
    // clear and accessible on BENCH even when the sheet has no knobs.
    auto area = page.withTrimmedLeft (benchSheetArea().getWidth()).withRight (page.getRight() + pageInset);
    area.setBottom (bandTop - margin);

    return area;
}

juce::BorderSize<int> PluginEditor::benchFraming() const
{
    constexpr int margin = Celine::Theme::floatingMargin;
    const auto pane = benchSheetArea();

    // The sheet is the whole page, under the bench/render panel too: the drawing is framed in
    // the left pane, clear of its rulers, the top console slot, the side panel, and the knob
    // strip where a wide one reaches over it.
    const bool stripOver = ! controlStrip.isEmpty() && stripOnDesign.getX() < pane.getRight();

    return { Celine::SchematicCanvas::topRulerThickness + margin + SidePaneBuildNotice::height + margin,
             Celine::SchematicCanvas::leftRulerThickness + margin,
             stripOver ? page.getBottom() - bandTop + margin : margin,
             page.getRight() - pane.getRight() + margin };
}

void PluginEditor::placeSheetAndBench()
{
    using Celine::Workflow;

    if (page.isEmpty())
        return;

    const bool fullPage = isFullPageWorkflow (workflow);
    const float bench = benchOpen.get();
    const float design = 1.0f - bench;

    // The sheet: the whole page on DESIGN and BENCH; hidden behind full-page RENDER/PLAY.
    const auto pane = benchSheetArea();
    canvas.setBounds (page);
    canvas.setVisible (! fullPage);

    // DESIGN's panels and the band's level boxes fade with what is left of DESIGN.
    for (auto* c : std::initializer_list<juce::Component*> { &undoBar, &palette, &zoomStrip, &inputBar, &channelsBar, &outputBar,
                                                             inputField.get(), outputField.get(), &channelModeBox, &inputLabel,
                                                             &outputLabel, &channelModeLabel })
    {
        if (c == nullptr)
            continue;

        c->setAlpha (design);
        c->setVisible (! fullPage && design > 0.0f);
    }

    // Oversampling stays visible on both DESIGN and BENCH (hidden on full-page PLAY/RENDER).
    for (auto* c : std::initializer_list<juce::Component*> { &oversamplingBar, &oversamplingBox, &oversamplingLabel })
    {
        c->setAlpha (1.0f);
        c->setVisible (! fullPage);
    }

    // Put away once the sheet is in its pane; on the way back it is already up (showWorkflow
    // put it back), at nothing, and fades in.
    inspector.setAlpha (design);
    if (fullPage || (workflow == Workflow::bench && design <= 0.0f))
        inspector.setVisible (false);

    placeStrip();

    const auto panelArea = benchPageArea();
    testPage.setBounds (panelArea);
    testPage.setVisible (! fullPage && bench > 0.0f);
    testPage.setAlpha (1.0f);
    if (bench >= 1.0f)
    {
        testPage.setTransform ({});
    }
    else
    {
        const float edge = static_cast<float> (panelArea.getRight())
                         + static_cast<float> (panelArea.getX() - panelArea.getRight()) * bench;
        testPage.setTransform (juce::AffineTransform::translation (std::round (edge) - static_cast<float> (panelArea.getX()), 0.0f));
    }

    // The divider on BENCH's left edge, once it has arrived.
    constexpr int dividerWidth = 9;
    benchDivider.setBounds (panelArea.getX() - dividerWidth / 2, panelArea.getY(), dividerWidth, panelArea.getHeight());
    benchDivider.setVisible (workflow == Workflow::bench && ! benchOpen.isMoving() && bench >= 1.0f);
    if (benchDivider.isVisible())
        benchDivider.toFront (false);

    placeSidePaneNotice();

    // At rest on BENCH: framed in the pane, and framed again when the window resizes it.
    if (workflow == Workflow::bench && ! benchOpen.isMoving())
    {
        canvas.setFramingInsets (benchFraming());

        if (benchFramedFor != juce::Point<int> (pane.getWidth(), pane.getHeight()))
        {
            benchFramedFor = { pane.getWidth(), pane.getHeight() };
            canvas.zoomToFit();
            benchView = canvas.getView();
        }
    }
}

//==============================================================================
PluginEditor::SidePaneBuildNotice::SidePaneBuildNotice()
{
    setWantsKeyboardFocus (false);
    setInterceptsMouseClicks (false, false);
    applyColours();
}

bool PluginEditor::SidePaneBuildNotice::setState (bool isFailed, bool isPending, const juce::String& detailText)
{
    juce::String nextHeadline, nextDetail;
    if (isFailed)
    {
        nextHeadline = "Circuit last failed to build";
        nextDetail = detailText.isNotEmpty()
                         ? detailText
                         : juce::String ("Still using the previous build. Fix the circuit and click Rebuild.");
    }
    else if (isPending)
    {
        nextHeadline = "Circuit was modified since last build";
        nextDetail = detailText.isNotEmpty()
                         ? detailText
                         : juce::String ("Click Rebuild to apply changes here.");
    }

    if (failed == isFailed && pending == isPending && headline == nextHeadline && detail == nextDetail)
        return false;

    failed = isFailed;
    pending = isPending;
    headline = std::move (nextHeadline);
    detail = std::move (nextDetail);

    applyColours();
    repaint();
    return true;
}

void PluginEditor::SidePaneBuildNotice::applyColours()
{
    promptIcon = Celine::Assets::drawable ("terminal-solid-full.svg");
    if (promptIcon != nullptr)
        Celine::Assets::tint (*promptIcon, failed ? Celine::Theme::error() : Celine::Theme::warning());
    repaint();
}

int PluginEditor::SidePaneBuildNotice::getPreferredHeight (int width) const
{
    if (! hasNotice())
        return height;

    const float textW = static_cast<float> (juce::jmax (80, width - 44));
    juce::AttributedString wrapped;
    wrapped.append (detail, Ui::medium (7.4f));
    juce::TextLayout layout;
    layout.createLayout (wrapped, textW);

    const int detailH = juce::jmax (15, juce::roundToInt (std::ceil (layout.getHeight())));
    // 7 top pad + 17 headline + 2 gap + detailH + 7 bottom pad
    return juce::jlimit (height, 120, 7 + 17 + 2 + detailH + 7);
}

void PluginEditor::SidePaneBuildNotice::paint (juce::Graphics& g)
{
    if (! hasNotice())
        return;

    const auto bounds = getLocalBounds().toFloat();
    const auto statusCol = failed ? Celine::Theme::error() : Celine::Theme::warning();
    const float radius = Celine::Theme::consoleCornerRadius;

    g.setColour (Celine::Theme::phPage().withMultipliedAlpha (0.90f));
    g.fillRoundedRectangle (bounds, radius);

    g.setColour (statusCol.withAlpha (0.55f));
    g.drawRoundedRectangle (bounds.reduced (0.5f), radius, 1.0f);

    // Crisp left status stripe matching Bench/LEAN warnings.
    g.setColour (statusCol);
    g.fillRect (bounds.getX() + 1.0f, bounds.getY() + 1.0f, 2.0f, bounds.getHeight() - 2.0f);

    if (promptIcon != nullptr)
    {
        promptIcon->drawWithin (g, juce::Rectangle<float> (12.0f, 15.0f, 14.0f, 14.0f),
                                juce::RectanglePlacement::centred, 1.0f);
    }

    auto textArea = getLocalBounds().withTrimmedLeft (34).withTrimmedRight (10).reduced (0, 7);
    g.setFont (Ui::bold (8.4f));
    g.setColour (statusCol);
    g.drawText (headline, textArea.removeFromTop (17), juce::Justification::centredLeft, true);

    textArea.removeFromTop (2);
    juce::AttributedString wrapped;
    wrapped.append (detail, Ui::medium (7.4f), Celine::Theme::phInk().withAlpha (0.76f));
    juce::TextLayout layout;
    layout.createLayout (wrapped, static_cast<float> (juce::jmax (1, textArea.getWidth())));
    layout.draw (g, textArea.toFloat());
}

void PluginEditor::refreshSidePaneNotice()
{
    const bool failed = processorRef.didLastBuildFail();
    const juce::String detail = failed
        ? (lastBuildError.isNotEmpty() ? lastBuildError
                                       : juce::String ("Still using the previous build. Fix the circuit and click Rebuild."))
        : pendingRebuild
            ? juce::String ("Click Rebuild to apply changes here.")
            : juce::String();

    renderPage.setBuildNotice (failed, pendingRebuild, detail);
    playPage.setBuildNotice (failed, pendingRebuild, detail);
    if (sidePaneNotice.setState (failed, pendingRebuild, detail))
        placeSidePaneNotice();
}

void PluginEditor::placeSidePaneNotice()
{
    if (page.isEmpty())
        return;

    const float split = benchOpen.get();
    const bool show = workflow == Celine::Workflow::bench && sidePaneNotice.hasNotice() && split > 0.0f;
    sidePaneNotice.setVisible (show);

    if (! show)
        return;

    // Placed at the top of the left schematic pane (clear of both rulers, matching DESIGN's
    // top-of-sheet console) so the bottom knob strip can grow to any width without colliding.
    const auto pane = benchSheetArea();
    constexpr int margin = Celine::Theme::floatingMargin;

    const int left = pane.getX() + Celine::SchematicCanvas::leftRulerThickness + margin;
    const int right = pane.getRight() - margin;
    const int availW = juce::jmax (0, right - left);
    if (availW < 120)
    {
        sidePaneNotice.setVisible (false);
        return;
    }

    const int w = juce::jmin (480, availW);
    const int noticeH = sidePaneNotice.getPreferredHeight (w);
    const int x = left + (availW - w) / 2;
    const int y = page.getY() + Celine::SchematicCanvas::topRulerThickness + margin;

    sidePaneNotice.setBounds (x, y, w, noticeH);
    sidePaneNotice.setAlpha (split);
    if (! isPresetLibraryShowing())
        sidePaneNotice.toFront (false);
}
