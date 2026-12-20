#pragma once

#include "../Schematic/Schematic.h"
#include "CaptionObstacles.h"
#include "SchematicSymbols.h"

#include <functional>
#include <optional>
#include <vector>

namespace Celine
{
    //==========================================================================
    /** The sheet you draw on. Edits a Schematic and reports changes; knows nothing about
        audio.

        Tools: Select (S) clicks and drags parts, Wire (W) drags out wires (a diagonal
        becomes an L), Delete (X) removes what is clicked. A bare letter arms a part for
        placing (R, C, L, T, D, G, I, O, B for box); Cmd-R rotates and Cmd-F flips the part
        being placed or the selection. F frames the drawing.

        Dragging on empty sheet draws a selection box: left to right selects what is fully
        inside, right to left anything it touches. Shift adds to the selection.

        Always: Delete removes the selection, the wheel zooms about the cursor, a right or
        middle drag pans, a right click brings the floating actions (onActionsRequested), and
        a middle click picks up a copy of the part under it.

        A group box is selected by its edge, so the parts inside stay clickable; selected,
        its bottom-right corner resizes it. */
    class SchematicCanvas : public juce::Component
    {
       public:
        explicit SchematicCanvas(SchematicModel::Schematic& schematic);

        //======================================================================
        /** What a click does. */
        enum class Tool
        {
            Select,
            Wire,
            Delete,
            Place, // drops `pendingType` wherever you click
        };

        void setTool(Tool tool);
        Tool getTool() const noexcept { return tool; }

        /** Arms the Place tool with a part type, at its defaults. Nothing, for a probe or a
            scope once the sheet has SchematicModel::maxTraceParts of them. */
        void setPendingType(SchematicModel::ElementType type);

        /** Whether one more of a type may go on the sheet: anything but a probe or a scope
            past the trace limit. Placing, copying and duplicating all ask. */
        bool hasRoomFor(SchematicModel::ElementType type) const;

        /** Arms the Place tool with a copy of an existing part (value, model, label, settings):
            what a middle click that does not move does. */
        void cloneElement(int elementId);

        /** Fires on any tool change, including the automatic return to Select. */
        std::function<void()> onToolChanged;

        /** Where the selection is drawn, in the canvas's pixels: its parts' symbols and its
            wires. Empty with nothing selected. */
        juce::Rectangle<float> getSelectionArea() const;

        /** The mouse, as CAD tools use it. A drag with the right or the middle button moves
            the sheet; on a trackpad, two fingers do. (Space is left to the host, whose
            transport it usually drives.) A right click that does not move -- less than
            dragThreshold -- selects what is under it, unless it is already in the selection,
            and asks for the floating actions there (onActionsRequested) when the selection
            holds something they act on: a part that turns. Wires, boxes and notes are
            selected, but have no actions to offer; on empty sheet the selection is cleared. While
            placing or wiring, a right click puts the tool down instead. A middle click that
            does not move picks up a copy of the part under it to place (cloneElement), as
            "one more of that one". */
        std::function<void(juce::Point<int>)> onActionsRequested;

        /** Whether the selection holds a part the floating actions turn: anything with pins.
            Wires, group boxes and text notes cannot be rotated or flipped. */
        bool selectionHasActions() const;

        /** How far a right press may move and still be a click rather than a pan. */
        static constexpr float dragThreshold = 4.0f;

        /** Rotates a quarter turn: the part being placed, or else the selection. The angle
            sticks across placements. */
        void rotate();
        void deleteSelection();

        /** Duplicates the selected parts and wires, offset down-right, and selects the copies. */
        void duplicateSelection();

        /** Mirrors left-right about the part's own axis: the part being placed, or else the
            selection. */
        void flip();

        /** Mirrors top-bottom about the part's own axis (a mirror plus a half turn). */
        void flipVertical();

        /** True while a mouse drag is in progress. */
        bool isMidGesture() const noexcept;

        /** Fires when a mouse gesture ends, whether or not it changed anything. */
        std::function<void()> onGestureEnd;

        /** Keyboard undo/redo, forwarded to the editor. */
        std::function<void()> onUndoRequested, onRedoRequested;

        /** The type the Place tool is armed with. */
        SchematicModel::ElementType getPendingType() const noexcept { return pendingType; }

        //======================================================================
        /** Fires when the drawing changed in a way that affects the circuit. */
        std::function<void()> onSchematicChanged;

        /** Fires when the selection changed. */
        std::function<void()> onSelectionChanged;

        /** The part the inspector edits: the first selected, or null. */
        SchematicModel::Element* getSelectedElement() noexcept;

        /** Selected part ids, in the order selected. */
        const std::vector<int>& getSelection() const noexcept { return selectedIds; }

        /** Selected wires, kept apart from parts. */
        const std::vector<int>& getSelectedWires() const noexcept { return selectedWireIds; }

        void setSelectedWires(std::vector<int> ids);

        /** Where scope traces come from. Null draws empty scopes. */
        ScopeReader scopeReader;

        /** Replaces the selection (parts and wires) with a single notification. */
        void setSelection(std::vector<int> elementIds, std::vector<int> wireIds);

        /** Adds or removes a wire from the selection. */
        void toggleWireInSelection(int wireId);

        /** The part under a pixel position, or -1. Uses the artwork's bounds. */
        int elementAt(juce::Point<float> pixel) const noexcept;

        /** The wire under a pixel position, or -1. Parts take priority. */
        int wireAt(juce::Point<float> pixel) const noexcept;

        /** Grid units to pixels for the current zoom and pan. */
        juce::Point<float> pixelAt(juce::Point<float> gridPoint) const noexcept;

        /** Where a grid point is on screen. */
        juce::Point<float> gridToPixel(juce::Point<int> gridPoint) const noexcept
        {
            return painter.toPixel(gridPoint);
        }

        bool isSelected(int elementId) const noexcept;

        /** Whether a wire is selected. */
        bool isWireSelected(int wireId) const noexcept;

        /** Selects a part by id and scrolls it into view. */
        void selectElement(int elementId);

        /** Re-reads the schematic after an outside change. */
        void refresh();

        /** Frames the whole drawing in the visible area. */
        void zoomToFit();

        /** Where the sheet is looked at from: the size of a grid square in pixels and where
            the grid's origin falls. A view is a plain grid-to-pixel mapping, so two of them
            mixed in proportion (`interpolated`) move every point of the drawing in a
            straight line from where one puts it to where the other does: that is how the
            sheet glides into BENCH's pane and back. */
        struct View
        {
            float gridSize = 0.0f;
            juce::Point<float> origin;

            View interpolated(const View& other, float proportion) const noexcept
            {
                return {gridSize + (other.gridSize - gridSize) * proportion,
                        origin + (other.origin - origin) * proportion};
            }

            bool isValid() const noexcept { return gridSize > 0.0f; }
        };

        View getView() const noexcept { return {painter.gridSize, painter.origin}; }

        /** Looks from `view` (clamped to the zoom's limits); `notify` sends onZoomChanged
            and onViewMoved, as a zoom does. */
        void setView(View view, bool notify = true);

        /** The view that would frame the whole drawing in `area` (the canvas's own pixels),
            as zoomToFit frames it in the visible area; invalid with nothing drawn. */
        View fitView(juce::Rectangle<int> area) const;

        /** View only: the sheet can be looked at -- a drag with any button pans, the wheel
            and a pinch zoom -- but nothing on it can be selected, placed, moved, typed into
            or deleted, and it takes no keys. BENCH shows the circuit this way beside the
            measurement. Selection and the part being placed are kept, only not drawn. */
        void setViewOnly(bool shouldBeViewOnly);
        bool isViewOnly() const noexcept { return viewOnly; }

        /** View only, a left click that does not move (under dragThreshold) picks what is
            under it: a part with pins, else a wire, else nothing (-1 for each). BENCH's
            operating point shows what was picked. Only while this is set; a drag still pans. */
        std::function<void(int elementId, int wireId)> onPicked;

        /** Whether a view-only click picks: the pointer turns to a hand over what it would
            pick. */
        void setPicking(bool shouldPick);
        bool isPicking() const noexcept { return picking; }

        /** What a view-only click at this point picks, as onPicked reports it. */
        std::pair<int, int> pickAt(juce::Point<float> pixel) const;

        /** Parts pointed out from elsewhere -- BENCH's operating point, a row under the
            pointer -- drawn in the selection colour on a soft tile, view only or not. Not a
            selection: nothing acts on them, and they are not saved or undone. */
        void setHighlighted(std::vector<int> elementIds, std::vector<int> wireIds = {});
        const std::vector<int>& getHighlighted() const noexcept { return highlightedIds; }
        const std::vector<int>& getHighlightedWires() const noexcept { return highlightedWireIds; }

        /** A view that brings these parts and wires into the framing area: centred there, at
            the zoom it has unless they need less to fit. Invalid when there is nothing. */
        View viewShowing(const std::vector<int>& elementIds, const std::vector<int>& wireIds) const;

        /** The zoom as 0..1 along a log scale, from the farthest the sheet goes to the
            closest: each equal step of it the same proportion closer. */
        float getZoomProportion() const noexcept;

        /** Zooms to a proportion of that scale, or by a factor, about the middle of the part
            of the sheet the panels leave uncovered. */
        void setZoomProportion(float proportion);
        void zoomBy(float factor);

        /** The scale the window draws everything at (Theme::uiScale). The sheet divides its
            zoom by it, so a circuit is drawn the same size whatever the window's controls are
            scaled to: only the interface grows, never the drawing. */
        void setUiScale(float scale);

        /** The zoom changed, by the wheel, a pinch, a fit, or either of the above. */
        std::function<void()> onZoomChanged;

        /** The sheet moved under the pointer: a pan by any means, or a zoom. */
        std::function<void()> onViewMoved;

        /** Escape was pressed: true if the owner used it (to close something over the sheet),
            before the canvas puts its tool down and clears the selection. */
        std::function<bool()> onEscape;

        /** A trackpad's scroll, in JUCE's units, to pixels: macOS precise deltas arrive
            scaled by 0.5 / 256 (NSViewComponentPeer), so a two-finger pan that moves the
            sheet by this many pixels per unit moves it exactly with the fingers. */
        static constexpr float trackpadPixelsPerUnit = 512.0f;

        /** The space the floating panels cover on each side, so framing avoids them. */
        void setFramingInsets(juce::BorderSize<int> insets) { framingInsets = insets; }
        juce::BorderSize<int> getFramingInsets() const noexcept { return framingInsets; }

        //======================================================================
        void paint(juce::Graphics&) override;
        void resized() override;

        void mouseDown(const juce::MouseEvent&) override;
        void mouseDoubleClick(const juce::MouseEvent&) override;
        void mouseDrag(const juce::MouseEvent&) override;
        void mouseUp(const juce::MouseEvent&) override;
        void mouseMove(const juce::MouseEvent&) override;
        void mouseExit(const juce::MouseEvent&) override;
        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
        void mouseMagnify(const juce::MouseEvent&, float scaleFactor) override;
        bool keyPressed(const juce::KeyPress&) override;

        /** Ruler sizes in pixels: the top one stacks numbers above its ticks, the left one
            puts them beside. */
        static constexpr int topRulerThickness = 33;
        static constexpr int leftRulerThickness = 29;

       private:
        float uiScale = 1.0f;

        /** The zoom's limits, in the canvas's own pixels per grid square. */
        float minGrid() const noexcept;
        float maxGrid() const noexcept;

        /** See setFramingInsets. */
        juce::BorderSize<int> framingInsets;

        /** The canvas minus the floating panels, or the whole canvas if too little is left. */
        juce::Rectangle<int> getFramingArea() const;

        //======================================================================
        /** One ruler. A separate opaque component, so moving the cursor marker repaints only
            the ruler, not the drawing. Ignores the mouse. */
        class Ruler : public juce::Component
        {
           public:
            Ruler(const SchematicCanvas& o, bool horizontal);
            void paint(juce::Graphics&) override;

            /** Cursor line position in this ruler's pixels, or negative when the mouse is away. */
            float cursor = -1.0f;

           private:
            const SchematicCanvas& owner;
            const bool isHorizontal;
        };

        Ruler topRuler{*this, true};
        Ruler leftRuler{*this, false};

        //======================================================================
        /** Opens a text editor over a part to type its value on the sheet. */
        void beginInlineEdit(SchematicModel::Element& element);
        void commitInlineEdit();
        void closeInlineEdit();

        /** Created when needed, destroyed when done. */
        std::unique_ptr<juce::TextEditor> inlineEditor;

        /** The part being edited, so a change underneath it can be detected. */
        int inlineEditId = -1;

        /** Draws each scope's trace over its symbol. */

        /** Moves the ruler markers and repaints only the rulers. */
        void updateRulerCursor(juce::Point<float> position);
        void notifyChanged();

        /** Selects one part, or none with -1. */
        void setSelection(int elementId);

        /** Replaces the selection. */
        void setSelection(std::vector<int> ids);

        /** Adds or removes a part (shift-click). */
        void toggleInSelection(int elementId);

        /** Selects what the drawn box caught. */
        void applyBoxSelection(bool additive);

        /** The box being dragged, in pixels. */
        juce::Rectangle<float> getSelectionBox() const noexcept;

        /** True when dragging leftwards: select anything touched. */
        bool isCrossingBox() const noexcept { return boxCurrent.x < boxAnchor.x; }

        /** Wire line width at the current zoom. */
        float wireThickness() const noexcept
        {
            return juce::jmax(1.0f, painter.gridSize * 0.13f);
        }

        void paintGrid(juce::Graphics& g) const;

        /** Boxes, then wires and junctions, then parts. */
        void paintDrawing(juce::Graphics& g) const;

        /** Selection highlights and handles. */
        void paintSelection(juce::Graphics& g) const;

        /** The wire being drawn, the selection box, and the part about to be placed. */
        void paintInFlight(juce::Graphics& g) const;

        /** Cmd shortcuts: undo, redo, duplicate, rotate, flip. */
        bool commandKeyPressed(const juce::KeyPress& key);

        /** Places the armed part. */
        void placePendingElement(juce::Point<int> grid);

        /** Select tool mouse-down: handles, then parts, then wires, then the selection box. */
        void beginSelectGesture(const juce::MouseEvent& event, juce::Point<int> grid);

        /** Starts a corner or wire-end drag if the click is on one. */
        bool grabResizeHandle(const juce::MouseEvent& event, juce::Point<int> grid);

        /** Starts a move drag. */
        void beginDrag(juce::Point<int> grid);

        bool deleteAt(juce::Point<float> pixel);

        /** Whether the point is on the selected group box's resize corner. */
        bool isNearResizeHandle(const SchematicModel::Element& element,
                                juce::Point<int> grid) const noexcept;

        /** The wire showing end handles (a lone selected wire), or -1. Shared by painting and
            hit testing. */
        int wireWithHandles() const noexcept;

        /** Half-diagonal of a wire-end handle, in pixels. Shared by painting and hit testing. */
        float wireHandleReach() const noexcept;

        /** Which end of `wire` a pixel is on: 0 for a, 1 for b, -1 for neither. */
        int wireHandleAt(const SchematicModel::Wire& wire, juce::Point<float> pixel) const noexcept;

        /** Merges collinear wires the last gesture left touching, keeping `preferredId`, and
            drops selected ids that no longer exist. */
        void mergeWiresAfterEdit(int preferredId);

        /** Moves a group box's bottom-right corner to a grid point. */
        void resizeTo(SchematicModel::Element& element, juce::Point<int> grid);

        juce::Point<int> gridAt(juce::Point<float> pixel) const noexcept { return painter.toGrid(pixel); }

        SchematicModel::Schematic& schematic;
        SymbolPainter painter;

        /** Parts, wires and captions placed so far, rebuilt each paint for caption
            placement. */
        mutable CaptionObstacles captionObstacles;

        /** Cached wire junctions, invalidated automatically when Schematic::getWireRevision() advances. */
        mutable std::vector<juce::Point<int>> cachedJunctions;
        mutable uint64_t cachedJunctionsRevision = 0;

        /** Reusable per-paint scratch for element bounds, avoiding repeated lookups per frame. */
        mutable std::vector<juce::Rectangle<float>> cachedElementBounds;

        /** Probes and scopes on the sheet, together. */
        int countTraceParts() const;

        Tool tool = Tool::Select;
        bool viewOnly = false;
        bool picking = false;
        bool pickPressed = false;
        std::vector<int> highlightedIds, highlightedWireIds;

        /** The colour a part is drawn in: pointed out, selected (not on a view-only sheet), or
            plain. */
        juce::Colour partColour(int elementId) const;

        /** A right or middle press not yet a pan: it becomes one past dragThreshold, else it
            is a click -- the actions for a right one, a copy of the part for a middle one. */
        enum class PendingClick
        {
            none,
            right,
            middle
        };

        PendingClick pendingClick = PendingClick::none;
        juce::Point<float> pressAt;
        void rightClicked(juce::Point<float> at);
        void middleClicked(juce::Point<float> at);

        /** Zooms by a factor about a point, which stays where it is under the pointer. */
        void zoomAbout(juce::Point<float> pivot, float factor);

        /** The part being cloned by the Place tool, if any. */
        std::optional<SchematicModel::Element> pendingClone;

        SchematicModel::ElementType pendingType = SchematicModel::ElementType::Resistor;
        int pendingOrientation = 0;
        bool pendingMirrored = false;

        /** Selected part ids, oldest first. */
        std::vector<int> selectedIds;
        std::vector<int> selectedWireIds;

        // Drag state.
        bool draggingElement = false;
        bool resizingElement = false;

        /** Which end of the selected wire is being dragged, or -1. */
        int resizingWireEnd = -1;

        /** Last grid position of the drag, to move all selected parts by the delta. */
        juce::Point<int> dragLastGrid;

        /** Set once a drag moves something; a click without a drag narrows the selection to
            the clicked part. */
        bool dragMovedSomething = false;

        bool boxSelecting = false;
        juce::Point<float> boxAnchor, boxCurrent;
        bool draggingWire = false;
        juce::Point<int> wireStart;
        juce::Point<int> wireEnd;
        bool panning = false;
        juce::Point<float> panOrigin;

        juce::Point<int> hoverGrid;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SchematicCanvas)
    };
} // namespace Celine
