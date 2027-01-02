#include "SchematicCanvas.h"
#include "TraceWindow.h"

#include <algorithm>

#include <CelineUI/Fonts.h>
#include <CelineUI/Theme.h>

namespace Celine
{
    using namespace SchematicModel;

    namespace
    {
        /** The part being placed, drawn faintly under the pointer. A function so it follows
            theme changes and isn't read during static initialisation. */
        juce::Colour ghostColour() { return Theme::text().withAlpha (0.4f); }

        constexpr float minGridSize = 4.0f;
        constexpr float maxGridSize = 40.0f;
    } // namespace

    //==========================================================================

    SchematicCanvas::SchematicCanvas(Schematic& s) : schematic(s)
    {
        painter.gridSize = 16.0f;
        painter.origin = {40.0f, 40.0f};

        // What a caption would cover where it is being tried: other captions and parts (bad)
        // and wires (untidy). Captions are placed in drawing order, so later ones move.
        painter.captionClutter = [this](const Element& element, juce::Rectangle<float> box)
        { return captionObstacles.clutterAt(element.id, box); };

        painter.onCaptionPlaced = [this](juce::Rectangle<float> box) { captionObstacles.addCaption(box); };

        setWantsKeyboardFocus(true);

        addAndMakeVisible(topRuler);
        addAndMakeVisible(leftRuler);
    }

    SchematicCanvas::~SchematicCanvas()
    {
        if (inlineEditor != nullptr)
        {
            inlineEditor->onFocusLost = nullptr;
            inlineEditor->onReturnKey = nullptr;
            inlineEditor->onEscapeKey = nullptr;
            removeChildComponent(inlineEditor.get());
            inlineEditor.reset();
        }
    }

    void SchematicCanvas::setTool(Tool newTool)
    {
        closeInlineEdit();
        tool = newTool;
        setMouseCursor(viewOnly                ? juce::MouseCursor::DraggingHandCursor
                       : tool == Tool::Select ? juce::MouseCursor::NormalCursor
                                              : juce::MouseCursor::CrosshairCursor);

        // The sheet takes the keyboard, so shortcuts work without a click on the canvas.
        if (isShowing())
            grabKeyboardFocus();

        repaint();

        if (onToolChanged)
            onToolChanged();
    }

    bool SchematicCanvas::hasRoomFor(ElementType type) const
    {
        return ! isTracePart(type) || countTraceParts() < maxTraceParts;
    }

    int SchematicCanvas::countTraceParts() const
    {
        return static_cast<int>(std::count_if(schematic.getElements().begin(), schematic.getElements().end(),
                                              [](const Element& e) { return isTracePart(e.type); }));
    }

    void SchematicCanvas::setPendingType(ElementType type)
    {
        if (! hasRoomFor(type))
            return;

        // Picking from the palette asks for a fresh part: stop cloning.
        pendingClone.reset();
        pendingType = type;
        setTool(Tool::Place);
    }

    void SchematicCanvas::cloneElement(int elementId)
    {
        const auto* source = schematic.findElement(elementId);

        if (source == nullptr || ! hasRoomFor(source->type))
            return;

        pendingClone = *source;
        pendingType = source->type;

        // The copy faces the way the original does.
        pendingOrientation = source->orientation;
        pendingMirrored = source->mirrored;

        setTool(Tool::Place);
    }

    Element* SchematicCanvas::getSelectedElement() noexcept
    {
        return selectedIds.empty() ? nullptr : schematic.findElement(selectedIds.front());
    }

    bool SchematicCanvas::isSelected(int elementId) const noexcept
    {
        return std::find(selectedIds.begin(), selectedIds.end(), elementId) != selectedIds.end();
    }

    bool SchematicCanvas::isWireSelected(int wireId) const noexcept
    {
        return std::find(selectedWireIds.begin(), selectedWireIds.end(), wireId) != selectedWireIds.end();
    }

    void SchematicCanvas::selectElement(int elementId)
    {
        if (schematic.findElement(elementId) == nullptr)
            return;

        setSelection(elementId);

        // Scroll it into view only if it is off-screen.
        bool moved = false;

        if (const auto* element = schematic.findElement(elementId))
        {
            const auto centre = painter.toPixel({element->x, element->y});
            const auto visible = getFramingArea().toFloat().reduced(24.0f);

            if (! visible.contains(centre))
            {
                closeInlineEdit();
                painter.origin += visible.getCentre() - centre;
                moved = true;
            }
        }

        repaint();

        if (moved && onViewMoved)
            onViewMoved();
    }

    void SchematicCanvas::refresh()
    {
        closeInlineEdit();

        // Drop ids of parts that no longer exist.
        std::vector<int> survivors;

        for (const int id : selectedIds)
            if (schematic.findElement(id) != nullptr)
                survivors.push_back(id);

        std::vector<int> liveWires;

        for (const int id : selectedWireIds)
            if (schematic.findWire(id) != nullptr)
                liveWires.push_back(id);

        if (survivors.size() != selectedIds.size() || liveWires.size() != selectedWireIds.size())
            setSelection(std::move(survivors), std::move(liveWires));

        repaint();
    }

    void SchematicCanvas::notifyChanged()
    {
        repaint();

        if (onSchematicChanged)
            onSchematicChanged();
    }

    void SchematicCanvas::setSelection(int elementId)
    {
        if (elementId < 0)
            setSelection(std::vector<int>{});
        else
            setSelection(std::vector<int>{elementId});
    }

    void SchematicCanvas::setSelection(std::vector<int> ids)
    {
        if (ids == selectedIds)
        {
            // Clicking the already-selected part should still clear any selected wire.
            if (! ids.empty() && ! selectedWireIds.empty())
            {
                selectedWireIds.clear();
                repaint();

                if (onSelectionChanged)
                    onSelectionChanged();
            }
            return;
        }

        selectedIds = std::move(ids);

        // Selecting parts drops the wire selection. Callers wanting both set the wires
        // afterwards.
        if (! selectedIds.empty())
            selectedWireIds.clear();

        repaint();

        if (onSelectionChanged)
            onSelectionChanged();
    }

    void SchematicCanvas::setSelectedWires(std::vector<int> ids)
    {
        if (ids == selectedWireIds)
            return;

        selectedWireIds = std::move(ids);
        repaint();

        if (onSelectionChanged)
            onSelectionChanged();
    }

    void SchematicCanvas::setSelection(std::vector<int> elementIds, std::vector<int> wireIds)
    {
        if (elementIds == selectedIds && wireIds == selectedWireIds)
            return;

        // Assigned directly: the single-list setter would clear the wires.
        selectedIds = std::move(elementIds);
        selectedWireIds = std::move(wireIds);
        repaint();

        if (onSelectionChanged)
            onSelectionChanged();
    }

    juce::Point<float> SchematicCanvas::pixelAt(juce::Point<float> gridPoint) const noexcept
    {
        return painter.toPixel(gridPoint.x, gridPoint.y);
    }

    void SchematicCanvas::beginDrag(juce::Point<int> grid)
    {
        draggingElement = true;
        dragMovedSomething = false;
        dragLastGrid = grid;
    }

    void SchematicCanvas::toggleWireInSelection(int wireId)
    {
        if (wireId < 0)
            return;

        auto next = selectedWireIds;
        const auto it = std::find(next.begin(), next.end(), wireId);

        if (it != next.end())
            next.erase(it);
        else
            next.push_back(wireId);

        setSelectedWires(std::move(next));
    }

    int SchematicCanvas::wireAt(juce::Point<float> pixel) const noexcept
    {
        const auto grid = painter.toGridExact(pixel);

        // Hit distance in pixels: seven, or the line width if fatter.
        const float wireWidth = juce::jmax(1.0f, painter.gridSize * 0.13f);
        const float tolerance = juce::jmax(7.0f, wireWidth) / juce::jmax(1.0f, painter.gridSize);
        float best = tolerance;
        int found = -1;

        for (const auto& wire : schematic.getWires())
        {
            const juce::Line<float> line(wire.a.toFloat(), wire.b.toFloat());
            juce::Point<float> nearest;
            const auto distance = line.getDistanceFromPoint(grid, nearest);

            // <=, so the later wire (drawn on top) wins a tie.
            if (distance <= best)
            {
                best = distance;
                found = wire.id;
            }
        }

        return found;
    }

    void SchematicCanvas::toggleInSelection(int elementId)
    {
        if (elementId < 0)
            return;

        auto next = selectedIds;
        const auto it = std::find(next.begin(), next.end(), elementId);

        if (it != next.end())
            next.erase(it);
        else
            next.push_back(elementId);

        // Preserve any already-selected wires when toggling a part in a mixed selection.
        auto keepWires = selectedWireIds;
        setSelection(std::move(next), std::move(keepWires));
    }

    juce::Rectangle<float> SchematicCanvas::getSelectionBox() const noexcept
    {
        return juce::Rectangle<float>(boxAnchor, boxCurrent);
    }

    void SchematicCanvas::applyBoxSelection(bool additive)
    {
        const auto box = getSelectionBox();

        // In pixels, not grid squares, so rounding doesn't catch parts just outside the box.
        const bool crossing = isCrossingBox();

        std::vector<int> caught = additive ? selectedIds : std::vector<int>{};

        for (const auto& element : schematic.getElements())
        {
            const auto bounds = painter.elementBounds(element);
            const juce::Rectangle<float> pixels(painter.toPixel(bounds.getX(), bounds.getY()),
                                                painter.toPixel(bounds.getRight(), bounds.getBottom()));

            // Left to right encloses, right to left crosses.
            const bool hit = crossing ? box.intersects(pixels) : box.contains(pixels);

            if (hit && std::find(caught.begin(), caught.end(), element.id) == caught.end())
                caught.push_back(element.id);
        }

        std::vector<int> caughtWires = additive ? selectedWireIds : std::vector<int>{};

        for (const auto& wire : schematic.getWires())
        {
            const juce::Line<float> line(painter.toPixel(wire.a), painter.toPixel(wire.b));

            // Same rule as the parts. Crossing tests the line itself: a wire's bounding rectangle
            // has zero width or height, which Rectangle::intersects always rejects.
            const bool hit = crossing
                                 ? box.intersects(line)
                                 : box.contains(juce::Rectangle<float>(line.getStart(), line.getEnd()));

            if (hit && std::find(caughtWires.begin(), caughtWires.end(), wire.id) == caughtWires.end())
                caughtWires.push_back(wire.id);
        }

        setSelection(std::move(caught), std::move(caughtWires));
    }

    //==========================================================================

    SchematicCanvas::View SchematicCanvas::fitView(juce::Rectangle<int> area) const
    {
        if (schematic.isEmpty() || area.getWidth() < 20 || area.getHeight() < 20)
            return {};

        juce::Rectangle<int> bounds;
        bool first = true;

        auto include = [&](juce::Rectangle<int> r)
        {
            bounds = first ? r : bounds.getUnion(r);
            first = false;
        };

        for (const auto& element : schematic.getElements())
            include(painter.elementBounds(element).getSmallestIntegerContainer());

        for (const auto& wire : schematic.getWires())
            include(juce::Rectangle<int>(wire.a, wire.b).expanded(1));

        if (first)
            return {};

        // Margin for captions and terminal labels drawn outside the pin bounds.
        bounds = bounds.expanded(5);

        const auto frame = area.toFloat();
        const float scaleX = frame.getWidth() / static_cast<float>(juce::jmax(1, bounds.getWidth()));
        const float scaleY = frame.getHeight() / static_cast<float>(juce::jmax(1, bounds.getHeight()));

        View view;
        view.gridSize = juce::jlimit(minGrid(), maxGrid(), juce::jmin(scaleX, scaleY));
        view.origin = {frame.getCentreX() - (static_cast<float>(bounds.getCentreX()) * view.gridSize),
                       frame.getCentreY() - (static_cast<float>(bounds.getCentreY()) * view.gridSize)};
        return view;
    }

    void SchematicCanvas::setView(View view, bool notify)
    {
        if (! view.isValid())
            return;

        closeInlineEdit();
        painter.gridSize = juce::jlimit(minGrid(), maxGrid(), view.gridSize);
        painter.origin = view.origin;
        repaint();

        if (! notify)
            return;

        if (onZoomChanged)
            onZoomChanged();
        if (onViewMoved)
            onViewMoved();
    }

    void SchematicCanvas::zoomToFit()
    {
        if (getWidth() < 20 || getHeight() < 20)
            return;

        const auto view = fitView(getFramingArea());

        if (! view.isValid())
            return;

        closeInlineEdit();
        setView(view);
    }

    void SchematicCanvas::abortActiveGestures()
    {
        const bool hadGesture = panning || draggingWire || boxSelecting || draggingElement
                             || resizingElement || resizingWireEnd >= 0 || pendingClick != PendingClick::none;
        closeInlineEdit();
        panning = draggingWire = boxSelecting = false;
        draggingElement = resizingElement = false;
        resizingWireEnd = -1;
        pendingClick = PendingClick::none;
        pickPressed = false;

        if (hadGesture && onGestureEnd)
            onGestureEnd();
    }

    void SchematicCanvas::visibilityChanged()
    {
        if (! isVisible())
            abortActiveGestures();
    }

    void SchematicCanvas::setViewOnly(bool shouldBeViewOnly)
    {
        if (viewOnly == shouldBeViewOnly)
            return;

        viewOnly = shouldBeViewOnly;

        // Whatever was in hand is put down: nothing half-done waits under a sheet nobody
        // can finish it on.
        abortActiveGestures();

        setWantsKeyboardFocus(! viewOnly);
        if (viewOnly && hasKeyboardFocus(true))
            giveAwayKeyboardFocus();

        setMouseCursor(viewOnly                ? juce::MouseCursor::DraggingHandCursor
                       : tool == Tool::Select ? juce::MouseCursor::NormalCursor
                                              : juce::MouseCursor::CrosshairCursor);
        repaint();
    }

    juce::Rectangle<int> SchematicCanvas::getFramingArea() const
    {
        const auto area = framingInsets.subtractedFrom(getLocalBounds());

        // If the panels leave less than this, frame the whole canvas instead.
        constexpr int narrowest = 120;

        if (area.getWidth() < narrowest || area.getHeight() < narrowest)
            return getLocalBounds();

        return area;
    }

    void SchematicCanvas::resized()
    {
        // Full-length strips; the corner belongs to the left one, drawn last.
        topRuler.setBounds(0, 0, getWidth(), topRulerThickness);
        leftRuler.setBounds(0, 0, leftRulerThickness, getHeight());
        leftRuler.toFront(false);

    }

    //==========================================================================

    void SchematicCanvas::paintGrid(juce::Graphics& g) const
    {
        // Grid dots, skipped when zoomed out too far.
        if (painter.gridSize >= 8.0f)
        {
            const auto clip = g.getClipBounds().getIntersection(getLocalBounds());

            if (clip.isEmpty())
                return;

            const auto topLeft = painter.toGrid({static_cast<float>(clip.getX() - 1),
                                                 static_cast<float>(clip.getY() - 1)});
            const auto bottomRight = painter.toGrid({static_cast<float>(clip.getRight() + 1),
                                                     static_cast<float>(clip.getBottom() + 1)});

            const int cols = juce::jmax(0, bottomRight.x - topLeft.x + 1);
            const int rows = juce::jmax(0, bottomRight.y - topLeft.y + 1);

            if (cols == 0 || rows == 0)
                return;

            juce::RectangleList<float> dots;
            dots.ensureStorageAllocated(cols * rows);

            for (int y = topLeft.y; y <= bottomRight.y; ++y)
            {
                const float py = painter.origin.y + static_cast<float>(y) * painter.gridSize;

                for (int x = topLeft.x; x <= bottomRight.x; ++x)
                    dots.addWithoutMerging({painter.origin.x + static_cast<float>(x) * painter.gridSize,
                                            py, 1.0f, 1.0f});
            }

            g.setColour(Theme::grid());
            g.fillRectList(dots);
        }
    }

    void SchematicCanvas::paintDrawing(juce::Graphics& g) const
    {
        const auto clipPixels = g.getClipBounds().toFloat();
        const juce::Rectangle<float> clipGrid(painter.toGridExact(clipPixels.getTopLeft()),
                                              painter.toGridExact(clipPixels.getBottomRight()));
        const auto boxClipGrid = clipGrid.expanded(4.0f);
        const auto elementClipGrid = clipGrid.expanded(14.0f);

        const auto& elements = schematic.getElements();
        const auto& wires = schematic.getWires();

        cachedElementBounds.resize(elements.size());

        for (size_t i = 0; i < elements.size(); ++i)
            cachedElementBounds[i] = painter.elementBounds(elements[i]);

        // Group boxes first, under everything.
        for (size_t i = 0; i < elements.size(); ++i)
        {
            const auto& element = elements[i];
            if (element.type == ElementType::Rectangle && cachedElementBounds[i].intersects(boxClipGrid))
                painter.draw(g, element, partColour(element.id));
        }

        // Parts pointed out from elsewhere sit on a soft tile, under their wires and them.
        for (const int id : highlightedIds)
            if (const auto* element = schematic.findElement(id))
            {
                const auto grid = painter.elementBounds(*element).expanded(0.6f);
                const juce::Rectangle<float> area(painter.toPixel(grid.getX(), grid.getY()),
                                                  painter.toPixel(grid.getRight(), grid.getBottom()));
                g.setColour(Theme::selected().withAlpha(0.16f));
                g.fillRoundedRectangle(area, juce::jmax(2.0f, painter.gridSize * 0.3f));
            }

        // Wires under parts, batched into two paths (unselected, then selected on top).
        const float wireWidth = wireThickness();
        const auto wireClip = clipPixels.expanded(wireWidth * 2.0f);
        const bool anyWireSelected = ! selectedWireIds.empty();

        juce::Path unselectedWires, selectedWires;

        for (const auto& wire : wires)
        {
            const auto pA = painter.toPixel(wire.a);
            const auto pB = painter.toPixel(wire.b);

            if (juce::jmax(pA.x, pB.x) < wireClip.getX() || juce::jmin(pA.x, pB.x) > wireClip.getRight()
                || juce::jmax(pA.y, pB.y) < wireClip.getY() || juce::jmin(pA.y, pB.y) > wireClip.getBottom())
                continue;

            const bool pointedOut = ! highlightedWireIds.empty()
                                 && std::find(highlightedWireIds.begin(), highlightedWireIds.end(), wire.id) != highlightedWireIds.end();
            const bool selected = pointedOut || (! viewOnly && anyWireSelected && isWireSelected(wire.id));
            auto& target = selected ? selectedWires : unselectedWires;
            target.startNewSubPath(pA);
            target.lineTo(pB);
        }

        // Round caps, so corners join in a rounded elbow.
        if (! unselectedWires.isEmpty())
        {
            g.setColour(Theme::wire());
            g.strokePath(unselectedWires, juce::PathStrokeType(wireWidth,
                                                               juce::PathStrokeType::curved,
                                                               juce::PathStrokeType::rounded));
        }

        if (! selectedWires.isEmpty())
        {
            g.setColour(Theme::selected());
            g.strokePath(selectedWires, juce::PathStrokeType(wireWidth * 1.8f,
                                                             juce::PathStrokeType::curved,
                                                             juce::PathStrokeType::rounded));
        }

        // Junction dots where the connection isn't obvious. Always in the wire colour: a dot
        // belongs to the connection, not to one selected wire.
        if (cachedJunctionsRevision != schematic.getWireRevision())
        {
            cachedJunctions = schematic.findJunctions();
            cachedJunctionsRevision = schematic.getWireRevision();
        }

        const float junctionRadius = juce::jmax(2.0f, painter.gridSize * 0.22f);
        const auto junctionClip = clipPixels.expanded(junctionRadius + 1.0f);

        g.setColour(Theme::wire());

        for (const auto& junction : cachedJunctions)
        {
            const auto p = painter.toPixel(junction);
            if (junctionClip.contains(p))
                g.fillEllipse(juce::Rectangle<float>(junctionRadius * 2.0f, junctionRadius * 2.0f).withCentre(p));
        }

        // Everything a caption could land on, sorted by area once for this paint.
        {
            juce::Rectangle<float> extent;
            bool first = true;
            const auto grow = [&](juce::Rectangle<float> r)
            {
                // Never zero-sized: getUnion() drops an empty rectangle.
                r = r.withSize(juce::jmax(r.getWidth(), 0.001f), juce::jmax(r.getHeight(), 0.001f));
                extent = first ? r : extent.getUnion(r);
                first = false;
            };

            for (size_t i = 0; i < elements.size(); ++i)
                if (elements[i].type != ElementType::Rectangle)
                    grow(cachedElementBounds[i]);

            for (const auto& wire : wires)
                grow(juce::Rectangle<float>(wire.a.toFloat(), wire.b.toFloat()));

            captionObstacles.reset(extent);

            for (size_t i = 0; i < elements.size(); ++i)
                if (elements[i].type != ElementType::Rectangle)
                    captionObstacles.addPart(elements[i].id, cachedElementBounds[i]);

            for (const auto& wire : wires)
                captionObstacles.addWire(juce::Line<float>(wire.a.toFloat(), wire.b.toFloat()));
        }

        for (size_t i = 0; i < elements.size(); ++i)
        {
            const auto& element = elements[i];
            if (element.type != ElementType::Rectangle && cachedElementBounds[i].intersects(elementClipGrid))
                painter.draw(g, element, partColour(element.id));
        }

        // Each probe and scope marked in its trace's colour, so the trace window's legend can
        // be matched to the sheet at a glance. Their traces live in that window, not here.
        {
            int probes = 0, scopes = 0;
            const float radius = juce::jmax(2.5f, painter.gridSize * 0.3f);
            const auto dotClip = clipPixels.expanded(radius + 1.0f);

            for (const auto& element : elements)
            {
                if (element.type != ElementType::Probe && element.type != ElementType::Scope)
                    continue;

                const int ordinal = element.type == ElementType::Probe ? probes++ : scopes++;
                const auto centre = painter.toPixel({element.x, element.y});

                if (dotClip.contains(centre))
                {
                    g.setColour(TraceWindow::colourFor(ordinal));
                    g.fillEllipse(juce::Rectangle<float>(2.0f * radius, 2.0f * radius).withCentre(centre));
                }
            }
        }
    }

    void SchematicCanvas::paintSelection(juce::Graphics& g) const
    {
        // Selection halo, one per selected part.
        for (const int id : selectedIds)
        {
            const auto* selected = schematic.findElement(id);

            if (selected == nullptr)
                continue;

            const auto bounds = painter.elementBounds(*selected).getSmallestIntegerContainer();
            const bool isBox = selected->type == ElementType::Rectangle;

            // Outside a group box rather than on its outline.
            const auto grid = painter.gridSize;
            const juce::Rectangle<float> pixels =
                juce::Rectangle<float>(painter.toPixel(bounds.getTopLeft()),
                                       painter.toPixel(bounds.getBottomRight()))
                    .expanded(isBox ? grid * 0.5f : 0.0f);

            g.setColour(Theme::selected().withAlpha(0.35f));
            g.drawRoundedRectangle(pixels, grid * 0.4f, 1.5f);

            // Only on a box selected alone: with several selected, a drag moves them all.
            if (isBox && selectedIds.size() == 1)
            {
                // A bracket following the box's rounded corner (same radius as SchematicSymbols).
                const auto frame = juce::Rectangle<float>(painter.toPixel(bounds.getTopLeft()),
                                                          painter.toPixel(bounds.getBottomRight()));
                const float radius = juce::jmin(grid * 0.7f, frame.getWidth() * 0.2f, frame.getHeight() * 0.2f);
                const float arm = juce::jmin(radius + grid * 0.9f, frame.getWidth() * 0.5f, frame.getHeight() * 0.5f);
                const auto corner = frame.getBottomRight();

                juce::Path bracket;
                bracket.startNewSubPath(corner.x, corner.y - arm);
                bracket.lineTo(corner.x, corner.y - radius);
                bracket.quadraticTo(corner.x, corner.y, corner.x - radius, corner.y);
                bracket.lineTo(corner.x - arm, corner.y);

                g.setColour(Theme::selected());
                g.strokePath(bracket, juce::PathStrokeType(juce::jmax(2.5f, grid * 0.3f),
                                                           juce::PathStrokeType::curved,
                                                           juce::PathStrokeType::rounded));
            }
        }

        // The ends of a wire selected on its own, as diamonds.
        if (const int handleWire = wireWithHandles(); handleWire >= 0)
        {
            if (const auto* wire = schematic.findWire(handleWire))
            {
                const float reach = wireHandleReach();

                g.setColour(Theme::selected());

                for (const auto end : {wire->a, wire->b})
                {
                    const auto centre = painter.toPixel(end);

                    juce::Path diamond;
                    diamond.startNewSubPath(centre.x, centre.y - reach);
                    diamond.lineTo(centre.x + reach, centre.y);
                    diamond.lineTo(centre.x, centre.y + reach);
                    diamond.lineTo(centre.x - reach, centre.y);
                    diamond.closeSubPath();

                    g.fillPath(diamond);
                }
            }
        }
    }

    void SchematicCanvas::paintInFlight(juce::Graphics& g) const
    {
        // The wire being dragged out.
        if (draggingWire)
        {
            g.setColour(Theme::wire().withAlpha(0.7f));

            const juce::Point<int> corner{wireEnd.x, wireStart.y};
            // One path, so the elbow joins like a drawn wire's.
            juce::Path path;
            path.startNewSubPath(painter.toPixel(wireStart));
            path.lineTo(painter.toPixel(corner));
            path.lineTo(painter.toPixel(wireEnd));
            g.strokePath(path, juce::PathStrokeType(wireThickness(), juce::PathStrokeType::curved,
                                                    juce::PathStrokeType::rounded));
        }

        // Drawn last; solid when enclosing, dashed when crossing.
        if (boxSelecting)
        {
            const auto box = getSelectionBox();
            const bool crossing = isCrossingBox();
            const auto colour = crossing ? Theme::boxCrossing() : Theme::boxEnclose();

            g.setColour(colour.withAlpha(0.12f));
            g.fillRect(box);

            g.setColour(colour.withAlpha(0.9f));

            if (crossing)
            {
                const float dashes[] = {5.0f, 4.0f};

                for (const auto& edge : {juce::Line<float>(box.getTopLeft(), box.getTopRight()),
                                         juce::Line<float>(box.getTopRight(), box.getBottomRight()),
                                         juce::Line<float>(box.getBottomRight(), box.getBottomLeft()),
                                         juce::Line<float>(box.getBottomLeft(), box.getTopLeft())})
                    g.drawDashedLine(edge, dashes, 2, 1.0f);
            }
            else
            {
                g.drawRect(box, 1.0f);
            }
        }

        // A ghost of what the Place tool would drop here.
        if (tool == Tool::Place && isMouseOverOrDragging())
        {
            Element ghost;
            if (pendingClone.has_value())
                pendingClone->copyPropertiesTo(ghost);

            ghost.type = pendingType;
            ghost.x = hoverGrid.x;
            ghost.y = hoverGrid.y;
            ghost.orientation = pendingOrientation;
            ghost.mirrored = pendingMirrored;
            painter.drawSymbolOnly(g, ghost, ghostColour());
        }
    }

    void SchematicCanvas::paint(juce::Graphics& g)
    {
        g.fillAll(Theme::background());

        paintGrid(g);
        paintDrawing(g);
        // A view-only sheet shows the circuit, not what was being done to it.
        if (! viewOnly)
        {
            paintSelection(g);
            paintInFlight(g);
        }

        // The rulers are child components, so their cursor markers repaint without the sheet.
    }

    void SchematicCanvas::mouseDoubleClick(const juce::MouseEvent& event)
    {
        if (viewOnly)
            return;

        // Only the Select tool: with the wire tool both clicks already mean something.
        if (tool != Tool::Select)
            return;

        const int hit = elementAt(event.position);

        if (hit < 0)
            return;

        if (auto* element = schematic.findElement(hit))
            beginInlineEdit(*element);
    }

    void SchematicCanvas::beginInlineEdit(Element& element)
    {
        // Only parts with a typed value, and Text notes; list-chosen parts use the inspector.
        const bool isText = element.type == ElementType::Text;

        if (! isText && ! element.hasNumericValue())
            return;

        closeInlineEdit();

        inlineEditId = element.id;
        inlineEditor = std::make_unique<juce::TextEditor>();

        const auto& info = getElementInfo(element.type);
        const auto initialText = isText ? element.label
                                        : (element.type == ElementType::Potentiometer
                                               ? SymbolPainter::formatPotValue(element.value, element.taper)
                                               : SymbolPainter::formatValue(element.value, info.unit));

        inlineEditor->setText(initialText, juce::dontSendNotification);
        inlineEditor->selectAll();
        inlineEditor->setJustification(juce::Justification::centred);
        inlineEditor->setFont(Fonts::light(juce::jlimit(12.0f, 20.0f, painter.gridSize * 0.9f)));
        // No outline; the bright fill separates it from the drawing, styled for the active theme.
        inlineEditor->setColour(juce::TextEditor::backgroundColourId, Theme::surfaceBright());
        inlineEditor->setColour(juce::TextEditor::textColourId, Theme::text());
        inlineEditor->setColour(juce::TextEditor::highlightColourId, Theme::accent().withAlpha(0.35f));
        inlineEditor->setColour(juce::TextEditor::highlightedTextColourId, Theme::text());
        inlineEditor->setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        inlineEditor->setColour(juce::TextEditor::focusedOutlineColourId, Theme::accent());
        inlineEditor->setColour(juce::CaretComponent::caretColourId, Theme::text());

        inlineEditor->onReturnKey = [this] { commitInlineEdit(); };
        inlineEditor->onEscapeKey = [this] { closeInlineEdit(); };

        // Focus loss commits, as in the inspector.
        inlineEditor->onFocusLost = [this] { commitInlineEdit(); };

        const auto centre = painter.toPixel({element.x, element.y});
        const float width = juce::jmax(72.0f, painter.gridSize * 6.0f);
        const float height = juce::jmax(22.0f, painter.gridSize * 1.5f);

        inlineEditor->setBounds(juce::Rectangle<float>(width, height)
                                    .withCentre({centre.x, centre.y + painter.gridSize * 3.0f})
                                    .toNearestInt());

        addAndMakeVisible(*inlineEditor);

        // Only a showing component can take focus.
        if (isShowing())
            inlineEditor->grabKeyboardFocus();
    }

    void SchematicCanvas::commitInlineEdit()
    {
        if (inlineEditor == nullptr)
            return;

        const auto typed = inlineEditor->getText();
        const int id = inlineEditId;

        // Close first: committing rebuilds the inspector, and a still-focused editor would
        // commit again from inside its own commit.
        closeInlineEdit();

        auto* element = schematic.findElement(id);

        if (element == nullptr)
            return;

        if (element->type == ElementType::Text)
        {
            if (element->label == typed)
                return;

            element->label = typed;
            notifyChanged();
            return;
        }

        double parsed = 0.0;

        if (element->type == ElementType::Potentiometer)
        {
            auto taper = element->taper;
            bool taperGiven = false;

            if (! SymbolPainter::parsePotValue(typed, parsed, taper, taperGiven) || parsed <= 0.0)
                return;

            bool changed = false;

            if (! juce::approximatelyEqual(element->value, parsed))
            {
                element->value = parsed;
                changed = true;
            }

            if (taperGiven && taper != element->taper)
            {
                element->taper = taper;
                changed = true;
            }

            if (changed)
                notifyChanged();

            return;
        }

        // Refuse invalid input rather than writing zero, which would break the build.
        if (! SymbolPainter::parseValue(typed, parsed) || parsed <= 0.0)
            return;

        if (juce::approximatelyEqual(element->value, parsed))
            return;

        element->value = parsed;
        notifyChanged();
    }

    void SchematicCanvas::closeInlineEdit()
    {
        if (inlineEditor == nullptr)
            return;

        // Clear the callbacks first and defer destruction out of TextEditor's own
        // onReturnKey / onFocusLost callback stack frame.
        inlineEditor->onFocusLost = nullptr;
        inlineEditor->onReturnKey = nullptr;
        inlineEditor->onEscapeKey = nullptr;
        inlineEditor->setVisible(false);

        removeChildComponent(inlineEditor.get());
        auto doomed = std::shared_ptr<juce::TextEditor>(inlineEditor.release());
        juce::MessageManager::callAsync([doomed] {});
        inlineEditId = -1;

        if (isShowing())
            grabKeyboardFocus();
    }

    SchematicCanvas::Ruler::Ruler(const SchematicCanvas& o, bool horizontal)
        : owner(o), isHorizontal(horizontal)
    {
        // Opaque so repainting never repaints the canvas; ignores the mouse.
        setOpaque(true);
        setInterceptsMouseClicks(false, false);
        setWantsKeyboardFocus(false);
    }

    void SchematicCanvas::Ruler::paint(juce::Graphics& g)
    {
        const auto thickness =
            static_cast<float>(isHorizontal ? topRulerThickness : leftRulerThickness);

        // Numbering starts after the other ruler, which owns the shared corner.
        const auto crossThickness =
            static_cast<float>(isHorizontal ? leftRulerThickness : topRulerThickness);

        const auto& view = owner.painter;

        // Rulers are frame, in the toolbar colour.
        g.fillAll(Theme::headerBackground());

        // Two-pixel edge between frame and sheet.
        g.setColour(Theme::line());

        // The edges run outwards from the sheet's top-left corner, not through the
        // overlapping block.
        if (isHorizontal)
            g.fillRect(0.0f, thickness - 2.0f, static_cast<float>(getWidth()), 2.0f);
        else
            g.fillRect(thickness - 2.0f, crossThickness - 2.0f, 2.0f,
                       static_cast<float>(getHeight()) - crossThickness + 2.0f);

        // One label every `step` squares, chosen so labels never collide.
        int step = 1;

        for (const int candidate : {1, 2, 5, 10, 20, 50, 100})
        {
            step = candidate;

            if (view.gridSize * static_cast<float>(step) >= 44.0f)
                break;
        }

        // The visible area starts after the other ruler; canvas and strip share coordinates.
        const auto first = view.toGrid({0.0f, 0.0f});
        const auto last = view.toGrid({static_cast<float>(owner.getWidth()),
                                          static_cast<float>(owner.getHeight())});

        g.setFont(Fonts::light(11.0f));

        const auto tickColour = Theme::line();
        const auto labelColour = Theme::graphText();

        const int from = isHorizontal ? first.x : first.y;
        const int to = isHorizontal ? last.x : last.y;

        for (int n = (from / step) * step - step; n <= to + step; n += step)
        {
            const auto at = isHorizontal ? view.toPixel(juce::Point<int>(n, 0)).x
                                         : view.toPixel(juce::Point<int>(0, n)).y;

            const auto limit = isHorizontal ? static_cast<float>(getWidth())
                                            : static_cast<float>(getHeight());

            if (at < crossThickness || at > limit)
                continue;

            g.setColour(tickColour);

            if (isHorizontal)
                g.drawLine(at, thickness - 8.0f, at, thickness - 2.0f);
            else
                g.drawLine(thickness - 8.0f, at, thickness - 2.0f, at);

            g.setColour(labelColour);

            if (isHorizontal)
                g.drawText(juce::String(n), juce::Rectangle<float>(at - 20.0f, 3.0f, 40.0f, 13.0f),
                           juce::Justification::centred, false);
            else
                g.drawText(juce::String(n),
                           juce::Rectangle<float>(1.0f, at - 7.0f, thickness - 10.0f, 14.0f),
                           juce::Justification::centredRight, false);
        }

        // Cursor marker at the pointer's actual pixel, not snapped.
        if (cursor >= crossThickness)
        {
            g.setColour(Theme::cursorMark());

            if (isHorizontal)
                g.fillRect(cursor - 1.0f, 0.0f, 2.0f, thickness);
            else
                g.fillRect(0.0f, cursor - 1.0f, thickness, 2.0f);
        }
    }

    void SchematicCanvas::updateRulerCursor(juce::Point<float> position)
    {
        const bool inside = getLocalBounds().toFloat().contains(position);

        // Only the two strips repaint.
        auto move = [](Ruler& ruler, float to)
        {
            if (std::abs(ruler.cursor - to) < 0.5f)
                return;

            ruler.cursor = to;
            ruler.repaint();
        };

        move(topRuler, inside ? position.x : -1.0f);
        move(leftRuler, inside ? position.y : -1.0f);
    }

    //==========================================================================

    int SchematicCanvas::elementAt(juce::Point<float> pixel) const noexcept
    {
        const auto grid = painter.toGridExact(pixel);
        const auto& elements = schematic.getElements();

        // Backwards, so the part on top wins.
        for (auto e = elements.rbegin(); e != elements.rend(); ++e)
        {
            if (e->type == ElementType::Rectangle)
                continue;   // boxes lose to everything

            if (painter.elementBounds(*e).contains(grid))
                return e->id;
        }

        // Group boxes last, by their edge only.
        for (auto e = elements.rbegin(); e != elements.rend(); ++e)
        {
            if (e->type != ElementType::Rectangle)
                continue;

            const auto bounds = e->getRectangleBounds().toFloat();

            if (bounds.expanded(0.6f).contains(grid) && ! bounds.reduced(0.6f).contains(grid))
                return e->id;
        }

        return -1;
    }

    void SchematicCanvas::mouseDown(const juce::MouseEvent& event)
    {
        // Ignore a second mouse button pressed while another gesture is already in flight.
        if (isMidGesture() || panning || boxSelecting)
            return;

        // View only: any button moves the sheet, and nothing else happens -- but a left
        // click that does not move picks, while picking.
        if (viewOnly)
        {
            pickPressed = picking && event.mods.isLeftButtonDown();
            panning = true;
            panOrigin = painter.origin - event.position;
            return;
        }

        // Ignores the tests' offscreen synthetic clicks.
        if (isShowing())
            grabKeyboardFocus();

        const auto grid = gridAt(event.position);

        const auto startPan = [this, &event]
        {
            panning = true;
            panOrigin = painter.origin - event.position;
        };

        // The middle and the right button (or Ctrl-click on a Mac) move the sheet, once they
        // have moved past dragThreshold; until then each may yet be a click (see mouseUp).
        if (event.mods.isMiddleButtonDown() || event.mods.isPopupMenu())
        {
            startPan();
            pendingClick = event.mods.isMiddleButtonDown() ? PendingClick::middle : PendingClick::right;
            pressAt = event.position;
            return;
        }

        switch (tool)
        {
            case Tool::Place:  placePendingElement(grid); return;
            case Tool::Delete: deleteAt(event.position); return;

            case Tool::Wire:
                draggingWire = true;
                wireStart = wireEnd = grid;
                return;

            case Tool::Select: beginSelectGesture(event, grid); return;
        }
    }

    void SchematicCanvas::placePendingElement(juce::Point<int> grid)
    {
        // Armed before the limit was reached (an undo, an import): put the tool down.
        if (! hasRoomFor(pendingType))
        {
            setTool(Tool::Select);
            return;
        }

        const int id = schematic.addElement(pendingType, grid.x, grid.y);
        auto* placed = schematic.findElement(id);

        // A clone brings its value, model, label and settings; a fresh part has the defaults.
        if (pendingClone.has_value())
            pendingClone->copyPropertiesTo(*placed);

        placed->orientation = pendingOrientation;
        placed->mirrored = pendingMirrored;
        setSelection(id);

        // One part per click, then back to selecting.
        setTool(Tool::Select);
        notifyChanged();
    }

    bool SchematicCanvas::grabResizeHandle(const juce::MouseEvent& event, juce::Point<int> grid)
    {
        // Handles win over anything under them, while their owner is the whole selection.
        if (selectedIds.size() == 1)
        {
            if (auto* selected = getSelectedElement();
                selected != nullptr && selected->type == ElementType::Rectangle
                && isNearResizeHandle(*selected, grid))
            {
                resizingElement = true;
                return true;
            }
        }

        if (const int wireId = wireWithHandles(); wireId >= 0)
        {
            if (const auto* wire = schematic.findWire(wireId))
            {
                if (const int end = wireHandleAt(*wire, event.position); end >= 0)
                {
                    resizingWireEnd = end;

                    // Reset here: this gesture skips beginDrag.
                    dragMovedSomething = false;
                    return true;
                }
            }
        }

        return false;
    }

    void SchematicCanvas::beginSelectGesture(const juce::MouseEvent& event, juce::Point<int> grid)
    {
        if (grabResizeHandle(event, grid))
            return;

        const int hit = elementAt(event.position);
        const bool additive = event.mods.isShiftDown();

        if (hit >= 0)
        {
            // Shift-click toggles and starts no drag.
            if (additive)
            {
                toggleInSelection(hit);
                return;
            }

            // Clicking a selected part keeps the selection for a group drag; it narrows on mouse
            // up if nothing moved.
            if (! isSelected(hit))
                setSelection(hit);

            beginDrag(grid);
            return;
        }

        // Wires are tried before the selection box.
        if (const int wire = wireAt(event.position); wire >= 0)
        {
            if (additive)
            {
                toggleWireInSelection(wire);
                return;
            }

            if (! isWireSelected(wire))
                setSelection(std::vector<int>{}, std::vector<int>{wire});   // same rule as the parts

            beginDrag(grid);
            return;
        }

        // Empty sheet: start a selection box. The selection changes on mouse up (see
        // applyBoxSelection).
        boxSelecting = true;
        boxAnchor = boxCurrent = event.position;

        // A plain click: mouse-up skips applyBoxSelection, so clear here.
        if (! additive)
            setSelection({}, {});
    }

    void SchematicCanvas::mouseDrag(const juce::MouseEvent& event)
    {
        // mouseMove doesn't fire while dragging, so update the markers here too.
        updateRulerCursor(event.position);

        const auto grid = gridAt(event.position);

        if (panning)
        {
            // A right press stays a click until it moves far enough to mean a pan.
            if (pendingClick != PendingClick::none)
            {
                if (event.position.getDistanceFrom(pressAt) < dragThreshold)
                    return;

                pendingClick = PendingClick::none;
                closeInlineEdit();
            }

            painter.origin = panOrigin + event.position;
            repaint();

            if (onViewMoved)
                onViewMoved();
            return;
        }

        if (draggingWire)
        {
            wireEnd = grid;
            repaint();
            return;
        }

        if (resizingElement)
        {
            if (auto* element = getSelectedElement())
                resizeTo(*element, grid);

            return;
        }

        if (resizingWireEnd >= 0)
        {
            if (selectedWireIds.size() == 1
                && schematic.resizeWireEnd(selectedWireIds.front(), resizingWireEnd, grid))
            {
                // Merged on mouseUp, not mid-drag.
                dragMovedSomething = true;
                notifyChanged();
                repaint();
            }

            return;
        }

        if (boxSelecting)
        {
            boxCurrent = event.position;
            repaint();
            return;
        }

        if (draggingElement)
        {
            // A delta, so every selected part moves by the same amount.
            const auto delta = grid - dragLastGrid;

            if (delta.isOrigin())
                return;

            dragLastGrid = grid;
            dragMovedSomething = true;

            for (const int id : selectedIds)
            {
                if (auto* element = schematic.findElement(id))
                {
                    element->x += delta.x;
                    element->y += delta.y;
                }
            }

            for (const int id : selectedWireIds)
                schematic.moveWire(id, delta);

            // Moving a part can change its connections.
            notifyChanged();
        }
    }

    void SchematicCanvas::mouseUp(const juce::MouseEvent& event)
    {
        // Ignore releasing a secondary mouse button while another button is still held down
        // (JUCE includes the button being released in `event.mods`).
        const int buttonsDown = (event.mods.isLeftButtonDown() ? 1 : 0)
                              + (event.mods.isRightButtonDown() ? 1 : 0)
                              + (event.mods.isMiddleButtonDown() ? 1 : 0);
        if (buttonsDown > 1)
            return;

        if (viewOnly)
        {
            panning = false;

            if (std::exchange(pickPressed, false) && picking && onPicked
                && static_cast<float>(event.getDistanceFromDragStart()) < dragThreshold)
            {
                const auto [elementId, wireId] = pickAt(event.position);
                onPicked(elementId, wireId);
            }

            return;
        }

        // A right or middle press that never became a pan is a click.
        if (pendingClick != PendingClick::none)
        {
            const auto click = pendingClick;
            pendingClick = PendingClick::none;
            panning = false;

            if (click == PendingClick::right)
                rightClicked(event.position);
            else
                middleClicked(event.position);

            if (onGestureEnd)
                onGestureEnd();

            return;
        }

        if (draggingWire)
        {
            draggingWire = false;

            if (wireStart != wireEnd)
            {
                schematic.addWire(wireStart, wireEnd);

                // A wire drawn on from another's end joins it.
                mergeWiresAfterEdit(-1);
                notifyChanged();
            }
        }

        // After a resize or a whole-wire drag, merge collinear neighbours.
        if (dragMovedSomething
            && (resizingWireEnd >= 0 || (draggingElement && ! selectedWireIds.empty())))
        {
            const int preferred = selectedWireIds.size() == 1 ? selectedWireIds.front() : -1;

            mergeWiresAfterEdit(preferred);
            notifyChanged();
        }

        resizingWireEnd = -1;

        if (boxSelecting)
        {
            boxSelecting = false;

            // A click, not a drag: the selection was already cleared on mouse down.
            if (getSelectionBox().getWidth() >= 2.0f || getSelectionBox().getHeight() >= 2.0f)
                applyBoxSelection(event.mods.isShiftDown());

            repaint();
        }

        // Clicking a group member without dragging narrows to it. Parts and wires count
        // together.
        if (draggingElement && ! dragMovedSomething && ! event.mods.isShiftDown()
            && selectedIds.size() + selectedWireIds.size() > 1)
        {
            if (const int hit = elementAt(event.position); hit >= 0)
                setSelection(hit);   // clears the wires itself
            else if (const int wire = wireAt(event.position); wire >= 0)
                setSelection(std::vector<int>{}, std::vector<int>{wire});
        }

        panning = false;
        draggingElement = false;
        resizingElement = false;

        // Always fired, so undo has a gesture boundary even when nothing changed.
        if (onGestureEnd)
            onGestureEnd();
    }

    bool SchematicCanvas::isMidGesture() const noexcept
    {
        return draggingElement || resizingElement || draggingWire || resizingWireEnd >= 0;
    }

    int SchematicCanvas::wireWithHandles() const noexcept
    {
        if (selectedWireIds.size() != 1 || ! selectedIds.empty())
            return -1;

        return schematic.findWire(selectedWireIds.front()) != nullptr ? selectedWireIds.front() : -1;
    }

    float SchematicCanvas::wireHandleReach() const noexcept
    {
        return juce::jmax(3.0f, painter.gridSize * 0.34f);
    }

    int SchematicCanvas::wireHandleAt(const Wire& wire, juce::Point<float> pixel) const noexcept
    {
        // Manhattan distance in pixels, matching the drawn diamond.
        const float reach = wireHandleReach();

        const auto near = [this, pixel, reach](juce::Point<int> end)
        {
            const auto centre = painter.toPixel(end);
            return std::abs(pixel.x - centre.x) + std::abs(pixel.y - centre.y) <= reach;
        };

        // `a` first, so overlapping grab bands on short wires resolve consistently.
        if (near(wire.a))
            return 0;

        return near(wire.b) ? 1 : -1;
    }

    void SchematicCanvas::mergeWiresAfterEdit(int preferredId)
    {
        if (schematic.mergeCollinearWires(preferredId) == 0)
            return;

        // Drop wires absorbed by a merge.
        std::vector<int> surviving;

        for (const int id : selectedWireIds)
            if (schematic.findWire(id) != nullptr)
                surviving.push_back(id);

        if (surviving.size() != selectedWireIds.size())
            setSelectedWires(std::move(surviving));
    }

    bool SchematicCanvas::isNearResizeHandle(const Element& element, juce::Point<int> grid) const noexcept
    {
        const auto corner = element.getRectangleBounds().getBottomRight();

        // One square either side, like the edge's grab band.
        return std::abs(grid.x - corner.x) <= 1 && std::abs(grid.y - corner.y) <= 1;
    }

    void SchematicCanvas::resizeTo(Element& element, juce::Point<int> grid)
    {
        const auto before = element.getRectangleBounds();
        const int width = juce::jmax(minRectangleSize, grid.x - before.getX());
        const int height = juce::jmax(minRectangleSize, grid.y - before.getY());

        if (width == element.width && height == element.height)
            return;

        element.width = width;
        element.height = height;

        // The position is the centre: move it by half the size change to pin the opposite
        // corner.
        element.x = before.getX() + width / 2;
        element.y = before.getY() + height / 2;

        // Also keeps the inspector's Width and Height updated during the drag.
        notifyChanged();
    }

    void SchematicCanvas::mouseExit(const juce::MouseEvent&)
    {
        // Hide the markers.
        updateRulerCursor({-1.0f, -1.0f});
    }

    void SchematicCanvas::mouseMove(const juce::MouseEvent& event)
    {
        if (viewOnly)
        {
            updateRulerCursor(event.position);

            if (picking)
            {
                const auto [elementId, wireId] = pickAt(event.position);
                setMouseCursor(elementId > 0 || wireId > 0 ? juce::MouseCursor::PointingHandCursor
                                                           : juce::MouseCursor::DraggingHandCursor);
            }

            return;
        }

        const auto grid = gridAt(event.position);

        // The markers are cheap; the ghost repaints only when its snapped position changes.
        updateRulerCursor(event.position);

        if (grid != hoverGrid)
        {
            hoverGrid = grid;

            if (tool == Tool::Place)
                repaint();
        }
    }

    bool SchematicCanvas::selectionHasActions() const
    {
        for (const int id : selectedIds)
            if (const auto* element = schematic.findElement(id); element != nullptr && element->getPinCount() > 0)
                return true;

        return false;
    }

    void SchematicCanvas::middleClicked(juce::Point<float> at)
    {
        // One more of that one: the Place tool armed with a copy of the part under it, value,
        // model, label, turn and all. Nothing on empty sheet.
        if (const int hit = elementAt(at); hit >= 0)
            cloneElement(hit);
    }

    void SchematicCanvas::rightClicked(juce::Point<float> at)
    {
        // Placing or wiring: a right click puts the tool down, as Escape does.
        if (tool != Tool::Select)
        {
            setTool(Tool::Select);
            return;
        }

        // Select what is under it, unless it is already part of the selection, which is
        // what the actions then act on.
        if (const int hit = elementAt(at); hit >= 0)
        {
            if (! isSelected(hit))
                setSelection(hit);
        }
        else if (const int wire = wireAt(at); wire >= 0)
        {
            if (! isWireSelected(wire))
                setSelection(std::vector<int>{}, std::vector<int>{wire});
        }
        else
        {
            // Empty sheet: the selection goes, as a left click there takes it, and nothing
            // comes up. Offering the actions here would act on a part the click was nowhere near.
            setSelection({}, {});
            return;
        }

        // Nothing to offer for a selection of wires, boxes and notes, which do not turn.
        if (selectionHasActions() && onActionsRequested)
            onActionsRequested(at.toInt());
    }

    void SchematicCanvas::setPicking(bool shouldPick)
    {
        picking = shouldPick;
        pickPressed = false;

        if (! picking && viewOnly)
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    }

    std::pair<int, int> SchematicCanvas::pickAt(juce::Point<float> pixel) const
    {
        // A note or a group box has nothing to read.
        if (const int hit = elementAt(pixel); hit > 0)
            if (const auto* element = schematic.findElement(hit); element != nullptr && element->getPinCount() > 0)
                return {hit, -1};

        if (const int wire = wireAt(pixel); wire > 0)
            return {-1, wire};

        return {-1, -1};
    }

    void SchematicCanvas::setHighlighted(std::vector<int> elementIds, std::vector<int> wireIds)
    {
        if (elementIds == highlightedIds && wireIds == highlightedWireIds)
            return;

        highlightedIds = std::move(elementIds);
        highlightedWireIds = std::move(wireIds);
        repaint();
    }

    SchematicCanvas::View SchematicCanvas::viewShowing(const std::vector<int>& elementIds, const std::vector<int>& wireIds) const
    {
        juce::Rectangle<float> bounds;
        bool first = true;

        const auto include = [&](juce::Rectangle<float> r)
        {
            bounds = first ? r : bounds.getUnion(r);
            first = false;
        };

        for (const int id : elementIds)
            if (const auto* element = schematic.findElement(id))
                include(painter.elementBounds(*element));

        for (const int id : wireIds)
            if (const auto* wire = schematic.findWire(id))
                include(juce::Rectangle<float>(wire->a.toFloat(), wire->b.toFloat()));

        const auto frame = getFramingArea().toFloat();

        if (first || frame.getWidth() < 20.0f || frame.getHeight() < 20.0f)
            return {};

        // Room around it for its captions.
        bounds = bounds.expanded(3.0f);

        View view;
        view.gridSize = juce::jlimit(minGrid(), maxGrid(),
                                     juce::jmin(painter.gridSize,
                                                frame.getWidth() / juce::jmax(1.0f, bounds.getWidth()),
                                                frame.getHeight() / juce::jmax(1.0f, bounds.getHeight())));
        view.origin = {frame.getCentreX() - bounds.getCentreX() * view.gridSize,
                       frame.getCentreY() - bounds.getCentreY() * view.gridSize};
        return view;
    }

    juce::Colour SchematicCanvas::partColour(int elementId) const
    {
        if (std::find(highlightedIds.begin(), highlightedIds.end(), elementId) != highlightedIds.end())
            return Theme::selected();

        return ! viewOnly && isSelected(elementId) ? Theme::selected() : Theme::element();
    }

    juce::Rectangle<float> SchematicCanvas::getSelectionArea() const
    {
        juce::Rectangle<float> area;
        const auto add = [&area](juce::Rectangle<float> r) { area = area.isEmpty() ? r : area.getUnion(r); };

        // elementBounds() is in grid units; corners to pixels.
        for (const int id : selectedIds)
            if (const auto* element = schematic.findElement(id))
            {
                const auto grid = painter.elementBounds(*element);
                add(juce::Rectangle<float>(painter.toPixel(grid.getX(), grid.getY()),
                                           painter.toPixel(grid.getRight(), grid.getBottom())));
            }

        for (const int id : selectedWireIds)
            if (const auto* wire = schematic.findWire(id))
                add(juce::Rectangle<float>(painter.toPixel(wire->a), painter.toPixel(wire->b)).expanded(1.0f));

        return area;
    }

    float SchematicCanvas::minGrid() const noexcept { return minGridSize; }
    float SchematicCanvas::maxGrid() const noexcept { return maxGridSize; }

    float SchematicCanvas::getZoomProportion() const noexcept
    {
        return std::log(painter.gridSize / minGrid()) / std::log(maxGrid() / minGrid());
    }

    void SchematicCanvas::setZoomProportion(float proportion)
    {
        zoomBy(minGrid() * std::pow(maxGrid() / minGrid(), juce::jlimit(0.0f, 1.0f, proportion)) / painter.gridSize);
    }

    void SchematicCanvas::zoomBy(float factor)
    {
        // About the middle of what the panels leave uncovered, so the drawing there stays put.
        zoomAbout(getFramingArea().toFloat().getCentre(), factor);
    }

    void SchematicCanvas::zoomAbout(juce::Point<float> pivot, float factor)
    {
        closeInlineEdit();

        // About the unrounded point, so the sheet does not drift under it.
        const auto gridAtPivot = painter.toGridExact(pivot);

        painter.gridSize = juce::jlimit(minGrid(), maxGrid(), painter.gridSize * factor);
        painter.origin = pivot - juce::Point<float>(gridAtPivot.x * painter.gridSize, gridAtPivot.y * painter.gridSize);
        repaint();

        if (onZoomChanged)
            onZoomChanged();
        if (onViewMoved)
            onViewMoved();
    }

    void SchematicCanvas::mouseMagnify(const juce::MouseEvent& event, float scaleFactor)
    {
        // A trackpad's pinch zooms about the fingers.
        if (! panning && scaleFactor > 0.0f)
            zoomAbout(event.position, scaleFactor);
    }

    void SchematicCanvas::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
    {
        // While panning, ignore the wheel.
        if (panning || event.mods.isPopupMenu())
            return;

        // A trackpad (its scroll is smooth): two fingers move the sheet with them, in both
        // directions, and with Shift held they zoom about the pointer. The direction is the
        // system's: natural scrolling moves the sheet with the fingers.
        if (wheel.isSmooth)
        {
            if (event.mods.isShiftDown())
            {
                // macOS may turn a Shift scroll sideways; whichever way it came, the larger.
                const float travel = std::abs(wheel.deltaY) >= std::abs(wheel.deltaX) ? wheel.deltaY : wheel.deltaX;
                if (! juce::exactlyEqual(travel, 0.0f))
                    zoomAbout(event.position, std::pow(2.0f, travel * trackpadPixelsPerUnit / 100.0f)); // 100 px: twice as close
                return;
            }

            if (juce::exactlyEqual(wheel.deltaX, 0.0f) && juce::exactlyEqual(wheel.deltaY, 0.0f))
                return;

            closeInlineEdit();
            painter.origin += juce::Point<float>(wheel.deltaX, wheel.deltaY) * trackpadPixelsPerUnit;
            repaint();

            if (onViewMoved)
                onViewMoved();
            return;
        }

        // A mouse wheel zooms, a notch at a time; sideways tilts and empty tails do nothing.
        if (juce::exactlyEqual(wheel.deltaY, 0.0f))
            return;

        zoomAbout(event.position, wheel.deltaY > 0 ? 1.12f : (1.0f / 1.12f));
    }

    namespace
    {
        /** Whether a key press means `character`, on any keyboard layout. Matches the
            lower-cased typed character, falling back to the key code. With a command modifier
            the key code is used, since X11 and Windows deliver a control code as the
            character. */
        bool keyIs(const juce::KeyPress& key, juce::juce_wchar character)
        {
            const auto byCode = [&]
            {
                const int code = key.getKeyCode();
                return code == static_cast<int>(juce::CharacterFunctions::toUpperCase(character))
                    || code == static_cast<int>(character);
            };

            if (key.getModifiers().isCommandDown())
                return byCode();

            const auto typed = key.getTextCharacter();

            return typed != 0 ? juce::CharacterFunctions::toLowerCase(typed) == character
                              : byCode();
        }
    } // namespace

    bool SchematicCanvas::commandKeyPressed(const juce::KeyPress& key)
    {
        // isCommandDown() is Command on macOS, Control elsewhere.
        if (keyIs(key, 'z'))
        {
            // Shift-Cmd-Z redoes; Ctrl-Y is handled below.
            if (auto& callback = key.getModifiers().isShiftDown() ? onRedoRequested : onUndoRequested)
                callback();

            return true;
        }

        if (keyIs(key, 'y'))
        {
            if (onRedoRequested)
                onRedoRequested();

            return true;
        }

        if (keyIs(key, 'd')) { duplicateSelection(); return true; }
        if (keyIs(key, 'r')) { rotate(); return true; }
        if (keyIs(key, 'f')) { flip(); return true; }

        return false;
    }

    bool SchematicCanvas::keyPressed(const juce::KeyPress& key)
    {
        // View only: no key edits the sheet; they go on to the window.
        if (viewOnly)
            return false;

        if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
        {
            deleteSelection();
            return true;
        }

        // Command + letter acts on the sheet; bare letters name parts.
        if (key.getModifiers().isCommandDown())
            return commandKeyPressed(key);

        if (keyIs(key, 's')) { setTool(Tool::Select); return true; }
        if (keyIs(key, 'w')) { setTool(Tool::Wire); return true; }
        if (keyIs(key, 'x')) { setTool(Tool::Delete); return true; }

        // F frames the drawing; Cmd-F flips.
        if (keyIs(key, 'f')) { zoomToFit(); return true; }

        // Bare letters arm a part, as the palette does. B is the box, D the diode, I and O the
        // terminals.
        struct PartKey { juce::juce_wchar key; ElementType type; };

        for (const auto& part : {PartKey{'r', ElementType::Resistor},
                                 PartKey{'c', ElementType::Capacitor},
                                 PartKey{'l', ElementType::Inductor},
                                 PartKey{'t', ElementType::Transistor},
                                 PartKey{'i', ElementType::Input},
                                 PartKey{'o', ElementType::Output},
                                 PartKey{'g', ElementType::Ground},
                                 PartKey{'d', ElementType::Diode},
                                 PartKey{'b', ElementType::Rectangle}})
        {
            if (keyIs(key, part.key))
            {
                setPendingType(part.type);
                return true;
            }
        }

        if (key == juce::KeyPress::escapeKey)
        {
            // Something over the sheet goes first (the model library).
            if (onEscape && onEscape())
                return true;

            setTool(Tool::Select);
            setSelection({}, {});
            return true;
        }

        return false;
    }

    template <typename Transform>
    void SchematicCanvas::transformTurnableSelection(Transform&& transform)
    {
        if (selectedIds.empty())
            return;

        // Pinless items (group boxes and text notes) never rotate or mirror.
        bool changed = false;
        for (const int id : selectedIds)
            if (auto* element = schematic.findElement(id); element != nullptr && element->getPinCount() > 0)
            {
                transform(*element);
                changed = true;
            }

        if (changed)
            notifyChanged();
    }

    void SchematicCanvas::rotate()
    {
        // While placing, act on the part being placed.
        if (tool == Tool::Place)
        {
            pendingOrientation = (pendingOrientation + 1) & 3;
            repaint();
            return;
        }

        // Each part turns about its own centre, so it stays on its wires' grid positions.
        transformTurnableSelection([](Element& e) { e.orientation = (e.orientation + 1) & 3; });
    }

    void SchematicCanvas::flip()
    {
        if (tool == Tool::Place)
        {
            pendingMirrored = ! pendingMirrored;
            repaint();
            return;
        }

        // Mirroring moves the pins, so it can change connections.
        transformTurnableSelection([](Element& e) { e.mirrored = ! e.mirrored; });
    }

    void SchematicCanvas::flipVertical()
    {
        // A vertical mirror is a mirror plus a half turn, keeping the state to the two saved
        // fields.
        if (tool == Tool::Place)
        {
            pendingMirrored = ! pendingMirrored;
            pendingOrientation = (pendingOrientation + 2) & 3;
            repaint();
            return;
        }

        transformTurnableSelection([](Element& e)
        {
            e.mirrored = ! e.mirrored;
            e.orientation = (e.orientation + 2) & 3;
        });
    }

    void SchematicCanvas::duplicateSelection()
    {
        if (selectedIds.empty() && selectedWireIds.empty())
            return;

        // Offset so the copies are visible and draggable.
        constexpr int offset = 2;

        std::vector<int> copies;

        for (const int id : selectedIds)
        {
            const auto* source = schematic.findElement(id);

            if (source == nullptr)
                continue;

            // Copy before adding: adding can reallocate and invalidate the pointer.
            const auto original = *source;

            // Probes and scopes only while there is room for them; the rest are copied.
            if (! hasRoomFor(original.type))
                continue;

            const int copy = schematic.addElement(original.type,
                                                  original.x + offset, original.y + offset);

            if (auto* placed = schematic.findElement(copy))
            {
                // copyPropertiesTo() leaves out position, and orientation is part of it,
                // so the turn and the mirror are copied here as cloneElement()
                // does. Left out, every copy came out upright: its pins moved, and the
                // wires copied with it no longer met them.
                original.copyPropertiesTo(*placed);
                placed->x = original.x + offset;
                placed->y = original.y + offset;
                placed->orientation = original.orientation;
                placed->mirrored = original.mirrored;
                copies.push_back(copy);
            }
        }

        // Selected wires are copied at the same offset. addWire only splits diagonals, so each
        // copy is the last wire added.
        std::vector<int> wireCopies;

        for (const int id : selectedWireIds)
        {
            const auto* source = schematic.findWire(id);

            if (source == nullptr)
                continue;

            const juce::Point<int> delta(offset, offset);
            const auto count = schematic.getWires().size();
            schematic.addWire(source->a + delta, source->b + delta);

            if (schematic.getWires().size() > count)
                wireCopies.push_back(schematic.getWires().back().id);
        }

        // Nothing was actually duplicated (e.g. probe/scope at the 12-trace limit): keep
        // selection and history untouched.
        if (copies.empty() && wireCopies.empty())
            return;

        // The copies become the selection.
        setSelection(std::move(copies), std::move(wireCopies));
        notifyChanged();
    }

    void SchematicCanvas::deleteSelection()
    {
        if (selectedIds.empty() && selectedWireIds.empty())
            return;

        // Copied first: removing parts would change the selection mid-loop.
        const auto doomed = selectedIds;
        const auto doomedWires = selectedWireIds;
        setSelection({}, {});

        for (const int id : doomed)
            schematic.removeElement(id);

        for (const int id : doomedWires)
            schematic.removeWire(id);

        notifyChanged();
    }

    bool SchematicCanvas::deleteAt(juce::Point<float> pixel)
    {
        const int hit = elementAt(pixel);

        if (hit >= 0)
        {
            schematic.removeElement(hit);

            if (isSelected(hit))
            {
                auto remaining = selectedIds;
                remaining.erase(std::remove(remaining.begin(), remaining.end(), hit), remaining.end());
                auto keepWires = selectedWireIds;
                setSelection(std::move(remaining), std::move(keepWires));
            }

            notifyChanged();
            return true;
        }

        // No part here: delete wires passing through the snapped point.
        if (schematic.removeWiresAt(painter.toGrid(pixel)) > 0)
        {
            if (! selectedWireIds.empty())
            {
                std::vector<int> surviving;
                for (const int id : selectedWireIds)
                    if (schematic.findWire(id) != nullptr)
                        surviving.push_back(id);

                if (surviving.size() != selectedWireIds.size())
                    setSelectedWires(std::move(surviving));
            }

            notifyChanged();
            return true;
        }

        return false;
    }
} // namespace Celine
