#include "Schematic.h"
#include "ModelLibrary.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <tuple>
#include <unordered_set>

namespace SchematicModel
{
    namespace
    {
        /** Gives every item a unique, positive id and returns the next free one. Valid,
            unique ids are kept. Lookups return the first match and 0 means "none", so
            duplicate or zero ids from a damaged file must be fixed. */
        template <typename Item>
        int healIds(std::vector<Item>& items)
        {
            constexpr int maxId = std::numeric_limits<int>::max();
            int next = 1;

            for (const auto& item : items)
                if (item.id > 0 && item.id < maxId)
                    next = std::max(next, item.id + 1);

            std::unordered_set<int> seen;
            seen.reserve(items.size());

            // Pre-populate unique valid ids so a fallback search after overflow never collides.
            std::vector<size_t> toFix;

            for (size_t i = 0; i < items.size(); ++i)
            {
                const int id = items[i].id;
                if (id <= 0 || ! seen.insert(id).second)
                    toFix.push_back(i);
            }

            auto allocateId = [&]
            {
                if (next < maxId && ! seen.count(next))
                {
                    const int id = next++;
                    seen.insert(id);
                    return id;
                }

                // Overflow or collision near INT_MAX: find the lowest unused positive id.
                int candidate = 1;
                while (candidate < maxId && seen.count(candidate))
                    ++candidate;

                seen.insert(candidate);
                return candidate;
            };

            for (const size_t idx : toFix)
                items[idx].id = allocateId();

            if (next < maxId && ! seen.count(next))
                return next;

            int freeId = 1;
            while (freeId < maxId && seen.count(freeId))
                ++freeId;

            return freeId;
        }

        double finiteOr(double v, double fallback) noexcept
        {
            return std::isfinite(v) ? v : fallback;
        }

        /** Union-find over connection points, rebuilt on every extraction. */
        struct DisjointSet
        {
            std::vector<int> parent;

            int add()
            {
                parent.push_back(static_cast<int>(parent.size()));
                return static_cast<int>(parent.size()) - 1;
            }

            int find(int i)
            {
                while (parent[static_cast<size_t>(i)] != i)
                {
                    // Path halving.
                    parent[static_cast<size_t>(i)] = parent[static_cast<size_t>(parent[static_cast<size_t>(i)])];
                    i = parent[static_cast<size_t>(i)];
                }

                return i;
            }

            void unite(int a, int b)
            {
                a = find(a);
                b = find(b);

                if (a != b)
                    parent[static_cast<size_t>(b)] = a;
            }
        };

        /** Orders grid points for use as a std::map key. */
        struct PointLess
        {
            bool operator()(juce::Point<int> a, juce::Point<int> b) const noexcept
            {
                return a.y != b.y ? a.y < b.y : a.x < b.x;
            }
        };
        /** Joins each registered point lying along a wire to that wire: pins on a wire, and
            wire ends partway along another. Points are indexed and sorted by coordinate so
            each wire binary-searches only the points inside its span. */
        void joinPointsLyingOnWires(DisjointSet& sets,
                                    const std::map<juce::Point<int>, int, PointLess>& pointIds,
                                    const std::vector<Wire>& wires)
        {
            std::map<int, std::vector<std::pair<int, int>>> byColumn, byRow;

            // pointIds is sorted by (y, x): byColumn arrives sorted by y, byRow by x.
            for (const auto& [point, id] : pointIds)
            {
                byColumn[point.x].emplace_back(point.y, id);
                byRow[point.y].emplace_back(point.x, id);
            }

            const auto joinRange = [&](int wireSet, const std::vector<std::pair<int, int>>& entries, int lo, int hi)
            {
                auto it = std::lower_bound(entries.begin(), entries.end(), lo,
                                           [](const std::pair<int, int>& e, int v) { return e.first < v; });

                for (; it != entries.end() && it->first <= hi; ++it)
                    sets.unite(wireSet, it->second);
            };

            for (const auto& wire : wires)
            {
                const int wireSet = pointIds.at(wire.a);

                // A zero-length wire is both vertical and horizontal, hence two ifs.
                if (wire.isVertical())
                    if (const auto column = byColumn.find(wire.a.x); column != byColumn.end())
                        joinRange(wireSet, column->second,
                                  juce::jmin(wire.a.y, wire.b.y), juce::jmax(wire.a.y, wire.b.y));

                if (wire.isHorizontal())
                    if (const auto row = byRow.find(wire.a.y); row != byRow.end())
                        joinRange(wireSet, row->second,
                                  juce::jmin(wire.a.x, wire.b.x), juce::jmax(wire.a.x, wire.b.x));
            }
        }

    } // namespace

    //==========================================================================
    // Elements
    //==========================================================================

    int Schematic::addElement(ElementType type, int x, int y)
    {
        Element element;
        element.id = nextElementId++;
        element.type = type;
        element.x = x;
        element.y = y;

        const auto& info = getElementInfo(type);
        element.value = info.defaultValue;
        element.valueB = info.defaultValueB;

        elements.push_back(element);
        return element.id;
    }

    void Schematic::removeElement(int id)
    {
        for (size_t i = 0; i < elements.size(); ++i)
        {
            if (elements[i].id == id)
            {
                elements.erase(elements.begin() + static_cast<long>(i));
                return;
            }
        }
    }

    Element* Schematic::findElement(int id) noexcept
    {
        for (auto& element : elements)
            if (element.id == id)
                return &element;

        return nullptr;
    }

    const Element* Schematic::findElement(int id) const noexcept
    {
        for (const auto& element : elements)
            if (element.id == id)
                return &element;

        return nullptr;
    }

    juce::Rectangle<int> Schematic::getElementBounds(const Element& element) const noexcept
    {
        // Min/max by hand (Rectangle::getUnion ignores zero-sized rectangles). The centre is
        // included because some symbols are drawn around it. A Text note spans its text.
        if (element.type == ElementType::Text)
        {
            const int halfWidth = element.getTextHalfWidth();
            return juce::Rectangle<int>(element.x - halfWidth, element.y - 1,
                                        halfWidth * 2 + 1, 3);
        }

        // A Rectangle is exactly its bounds.
        if (element.type == ElementType::Rectangle)
            return element.getRectangleBounds();

        // A Node is its tag, grown by one (Rectangle::contains excludes the far edges).
        if (element.type == ElementType::Node)
        {
            const auto tag = element.getNodeBounds();
            return {tag.getX(), tag.getY(), tag.getWidth() + 1, tag.getHeight() + 1};
        }

        int minX = element.x, maxX = element.x;
        int minY = element.y, maxY = element.y;

        for (int pin = 0; pin < element.getPinCount(); ++pin)
        {
            const auto p = element.getPinPosition(pin);
            minX = juce::jmin(minX, p.x);
            maxX = juce::jmax(maxX, p.x);
            minY = juce::jmin(minY, p.y);
            maxY = juce::jmax(maxY, p.y);
        }

        // Grown by a square so the body and one-pin terminals are easy to click.
        return juce::Rectangle<int>(minX, minY, maxX - minX + 1, maxY - minY + 1).expanded(1);
    }

    bool Schematic::hitTest(const Element& element, juce::Point<int> gridPoint) const noexcept
    {
        // A group box is grabbed by its outline (a square either side), so the parts inside
        // stay clickable.
        if (element.type == ElementType::Rectangle)
        {
            const auto bounds = element.getRectangleBounds();
            return bounds.expanded(1).contains(gridPoint) && ! bounds.reduced(1).contains(gridPoint);
        }

        return getElementBounds(element).contains(gridPoint);
    }

    int Schematic::findElementAt(juce::Point<int> gridPoint) const noexcept
    {
        // Parts first, then boxes, since boxes are drawn behind.
        for (const bool boxes : {false, true})
            for (auto it = elements.rbegin(); it != elements.rend(); ++it)
                if ((it->type == ElementType::Rectangle) == boxes && hitTest(*it, gridPoint))
                    return it->id;

        return -1;
    }

    int Schematic::countElementsOfType(ElementType type) const noexcept
    {
        int count = 0;

        for (const auto& element : elements)
            if (element.type == type)
                ++count;

        return count;
    }

    juce::Rectangle<int> Schematic::getContentBounds() const noexcept
    {
        juce::Rectangle<int> bounds;
        bool first = true;

        auto include = [&](juce::Rectangle<int> box)
        {
            bounds = first ? box : bounds.getUnion(box);
            first = false;
        };

        for (const auto& element : elements)
            include(getElementBounds(element));

        // Expanded first: a straight wire's rectangle has zero size in one dimension.
        for (const auto& wire : wires)
            include(juce::Rectangle<int>(wire.a, wire.b).expanded(1));

        return first ? juce::Rectangle<int>{} : bounds;
    }

    Schematic::Merged Schematic::merge(const Schematic& other, juce::Point<int> delta)
    {
        Merged arrived;
        arrived.elementIds.reserve(other.elements.size());
        arrived.wireIds.reserve(other.wires.size());

        // Copied whole, positions included, so an import keeps its layout.
        for (const auto& source : other.elements)
        {
            Element copy = source;
            copy.id = nextElementId++;
            copy.x += delta.x;
            copy.y += delta.y;

            arrived.elementIds.push_back(copy.id);
            elements.push_back(std::move(copy));
        }

        for (const auto& source : other.wires)
        {
            Wire copy = source;
            copy.id = nextWireId++;
            copy.a += delta;
            copy.b += delta;

            arrived.wireIds.push_back(copy.id);
            wires.push_back(copy);
        }

        if (! other.wires.empty())
            ++wireRevision;

        return arrived;
    }

    //==========================================================================
    // Wires
    //==========================================================================

    void Schematic::addWire(juce::Point<int> from, juce::Point<int> to)
    {
        if (from == to)
            return;

        if (from.x == to.x || from.y == to.y)
        {
            wires.push_back({nextWireId++, from, to});
            ++wireRevision;
            return;
        }

        // A diagonal drag becomes an L (across then down): two wires sharing the corner.
        const juce::Point<int> corner{to.x, from.y};
        wires.push_back({nextWireId++, from, corner});
        wires.push_back({nextWireId++, corner, to});
        ++wireRevision;
    }

    const Wire* Schematic::findWire(int id) const noexcept
    {
        const auto it = std::find_if(wires.begin(), wires.end(),
                                     [id](const Wire& w) { return w.id == id; });

        return it == wires.end() ? nullptr : &(*it);
    }

    bool Schematic::removeWire(int id)
    {
        const auto it = std::find_if(wires.begin(), wires.end(),
                                     [id](const Wire& w) { return w.id == id; });

        if (it == wires.end())
            return false;

        wires.erase(it);
        ++wireRevision;
        return true;
    }

    void Schematic::moveWire(int id, juce::Point<int> delta)
    {
        if (delta.isOrigin())
            return;

        for (auto& wire : wires)
        {
            if (wire.id != id)
                continue;

            wire.a += delta;
            wire.b += delta;
            ++wireRevision;
            return;
        }
    }

    bool Schematic::resizeWireEnd(int id, int end, juce::Point<int> gridPoint)
    {
        for (auto& wire : wires)
        {
            if (wire.id != id)
                continue;

            auto& moving = end == 0 ? wire.a : wire.b;
            const auto anchor = end == 0 ? wire.b : wire.a;

            // Only the coordinate along the wire follows the pointer, keeping it straight. A
            // zero-length wire is treated as vertical.
            auto wanted = wire.isVertical() ? juce::Point<int>(anchor.x, gridPoint.y)
                                            : juce::Point<int>(gridPoint.x, anchor.y);

            // The moving end may pass the anchor but not land on it.
            if (wanted == anchor || wanted == moving)
                return false;

            moving = wanted;
            ++wireRevision;
            return true;
        }

        return false;
    }

    int Schematic::mergeCollinearWires(int preferredId)
    {
        const auto before = wires.size();

        if (before < 2)
            return 0;

        // Pre-index element pins once (elements never change during wire merging).
        std::vector<juce::Point<int>> pinPoints;
        pinPoints.reserve(elements.size() * 2);

        for (const auto& element : elements)
            for (int pin = 0; pin < element.getPinCount(); ++pin)
                pinPoints.push_back(element.getPinPosition(pin));

        std::sort(pinPoints.begin(), pinPoints.end(), PointLess{});
        pinPoints.erase(std::unique(pinPoints.begin(), pinPoints.end()), pinPoints.end());

        // Track live wires, endpoint multiplicities, and collinear line buckets so
        // seam-survival and overlap tests avoid scanning the whole sheet.
        std::vector<bool> alive(wires.size(), true);
        std::map<juce::Point<int>, int, PointLess> endCounts;
        std::map<int, std::vector<size_t>> verticalsByX, horizontalsByY;

        for (size_t i = 0; i < wires.size(); ++i)
        {
            ++endCounts[wires[i].a];
            ++endCounts[wires[i].b];

            if (wires[i].isVertical())
                verticalsByX[wires[i].a.x].push_back(i);

            if (wires[i].isHorizontal())
                horizontalsByY[wires[i].a.y].push_back(i);
        }

        // Collinear wires whose spans touch or overlap.
        const auto joinable = [](const Wire& x, const Wire& y)
        {
            if (x.isVertical() && y.isVertical() && x.a.x == y.a.x)
            {
                const int lo = juce::jmax(juce::jmin(x.a.y, x.b.y), juce::jmin(y.a.y, y.b.y));
                const int hi = juce::jmin(juce::jmax(x.a.y, x.b.y), juce::jmax(y.a.y, y.b.y));
                return lo <= hi;
            }

            if (x.isHorizontal() && y.isHorizontal() && x.a.y == y.a.y)
            {
                const int lo = juce::jmax(juce::jmin(x.a.x, x.b.x), juce::jmin(y.a.x, y.b.x));
                const int hi = juce::jmin(juce::jmax(x.a.x, x.b.x), juce::jmax(y.a.x, y.b.x));
                return lo <= hi;
            }

            return false;
        };

        // Whether a point keeps a connection that exists only because a wire ends there.
        const auto seamSurvives = [&](juce::Point<int> point, const Wire& x, const Wire& y)
        {
            if (std::binary_search(pinPoints.begin(), pinPoints.end(), point, PointLess{}))
                return true;

            int selfEnds = 0;
            if (x.a == point) ++selfEnds;
            if (x.b == point) ++selfEnds;
            if (y.a == point) ++selfEnds;
            if (y.b == point) ++selfEnds;

            const auto it = endCounts.find(point);
            return it != endCounts.end() && it->second > selfEnds;
        };

        // Whether some other live wire relies on the seam to reach these two.
        const auto somethingRunsThrough = [&](juce::Point<int> point, size_t idxX, size_t idxY)
        {
            if (const auto col = verticalsByX.find(point.x); col != verticalsByX.end())
                for (const size_t k : col->second)
                    if (k != idxX && k != idxY && alive[k] && wires[k].contains(point))
                        return true;

            if (const auto row = horizontalsByY.find(point.y); row != horizontalsByY.end())
                for (const size_t k : row->second)
                    if (k != idxX && k != idxY && alive[k] && wires[k].contains(point))
                        return true;

            return false;
        };

        const auto tryMergeBucket = [&](std::vector<size_t>& bucket) -> bool
        {
            bool anyMerged = false;

            for (size_t a = 0; a < bucket.size(); ++a)
            {
                const size_t i = bucket[a];
                if (! alive[i])
                    continue;

                for (size_t b = a + 1; b < bucket.size(); ++b)
                {
                    const size_t j = bucket[b];
                    if (! alive[j])
                        continue;

                    const auto& first = wires[i];
                    const auto& second = wires[j];

                    if (! joinable(first, second))
                        continue;

                    // The merged span: the outermost pair of ends.
                    const juce::Point<int> low{
                        juce::jmin(juce::jmin(first.a.x, first.b.x), juce::jmin(second.a.x, second.b.x)),
                        juce::jmin(juce::jmin(first.a.y, first.b.y), juce::jmin(second.a.y, second.b.y))};
                    const juce::Point<int> high{
                        juce::jmax(juce::jmax(first.a.x, first.b.x), juce::jmax(second.a.x, second.b.x)),
                        juce::jmax(juce::jmax(first.a.y, first.b.y), juce::jmax(second.a.y, second.b.y))};

                    // Skip if merging would disconnect something at the seam.
                    bool stranding = false;

                    for (const auto point : { first.a, first.b, second.a, second.b })
                        if (point != low && point != high
                            && ! seamSurvives(point, first, second)
                            && somethingRunsThrough(point, i, j))
                        {
                            stranding = true;
                            break;
                        }

                    if (stranding)
                        continue;

                    --endCounts[first.a];
                    --endCounts[first.b];
                    --endCounts[second.a];
                    --endCounts[second.b];
                    ++endCounts[low];
                    ++endCounts[high];

                    // Keep the preferred id if it is in the pair, else the older id.
                    const int keep = (wires[j].id == preferredId) ? wires[j].id : wires[i].id;

                    wires[i].id = keep;
                    wires[i].a = low;
                    wires[i].b = high;
                    alive[j] = false;

                    anyMerged = true;
                }
            }

            return anyMerged;
        };

        // Repeat per collinear line until nothing joins: one merge can bridge two others.
        for (bool merged = true; merged;)
        {
            merged = false;

            for (auto& [x, bucket] : verticalsByX)
                if (bucket.size() > 1)
                    merged |= tryMergeBucket(bucket);

            for (auto& [y, bucket] : horizontalsByY)
                if (bucket.size() > 1)
                    merged |= tryMergeBucket(bucket);
        }

        // Compact surviving wires in order.
        size_t writePos = 0;

        for (size_t i = 0; i < wires.size(); ++i)
            if (alive[i])
                wires[writePos++] = wires[i];

        wires.resize(writePos);

        const auto removed = static_cast<int>(before - wires.size());

        if (removed > 0)
            ++wireRevision;

        return removed;
    }

    int Schematic::removeWiresAt(juce::Point<int> gridPoint)
    {
        const auto before = wires.size();

        std::erase_if(wires, [gridPoint](const Wire& w) { return w.contains(gridPoint); });

        const auto removed = static_cast<int>(before - wires.size());

        if (removed > 0)
            ++wireRevision;

        return removed;
    }

    std::vector<juce::Point<int>> Schematic::findJunctions() const
    {
        // Junction dots: three or more wire ends at a point, or a wire ending partway along
        // another.
        std::map<juce::Point<int>, int, PointLess> endCount;

        for (const auto& wire : wires)
        {
            ++endCount[wire.a];
            ++endCount[wire.b];
        }

        // Wires indexed by the line they run along, so the T-junction search is near-linear.
        std::map<int, std::vector<const Wire*>> verticalsByX, horizontalsByY;

        for (const auto& wire : wires)
        {
            if (wire.isVertical())
                verticalsByX[wire.a.x].push_back(&wire);

            // Not "else": a zero-length wire is both.
            if (wire.isHorizontal())
                horizontalsByY[wire.a.y].push_back(&wire);
        }

        std::vector<juce::Point<int>> junctions;

        for (const auto& [point, count] : endCount)
        {
            if (count >= 3)
            {
                junctions.push_back(point);
                continue;
            }

            // Copied out of the structured binding: some Clang versions can't capture a binding.
            const auto at = point;

            // A T: this point is an end of one or two wires and lies strictly inside a third.
            const auto touches = [&at](const std::vector<const Wire*>& candidates)
            {
                for (const auto* wire : candidates)
                    if (wire->a != at && wire->b != at && wire->contains(at))
                        return true;

                return false;
            };

            bool found = false;

            if (const auto column = verticalsByX.find(point.x); column != verticalsByX.end())
                found = touches(column->second);

            if (! found)
                if (const auto row = horizontalsByY.find(point.y); row != horizontalsByY.end())
                    found = touches(row->second);

            if (found)
                junctions.push_back(point);
        }

        return junctions;
    }

    //==========================================================================
    // Connectivity
    //==========================================================================

    NetList Schematic::extractNets() const
    {
        NetList result;
        result.netOfPin.assign(elements.size(), {});

        for (auto& pins : result.netOfPin)
            pins.fill(-1);

        // Every connection point: pins and wire ends. Coincident points share an entry, so
        // touching pins connect without a wire.
        DisjointSet sets;
        std::map<juce::Point<int>, int, PointLess> pointIds;

        auto idOf = [&](juce::Point<int> p)
        {
            auto it = pointIds.find(p);
            if (it != pointIds.end())
                return it->second;

            const int id = sets.add();
            pointIds.emplace(p, id);
            return id;
        };

        for (size_t e = 0; e < elements.size(); ++e)
            for (int pin = 0; pin < elements[e].getPinCount(); ++pin)
                result.netOfPin[e][static_cast<size_t>(pin)] = idOf(elements[e].getPinPosition(pin));

        for (const auto& wire : wires)
            sets.unite(idOf(wire.a), idOf(wire.b));

        // Nodes with the same label are one net. Joined here (not by naming), so it still
        // works when the net is later named by a Ground or Output.
        {
            std::map<juce::String, int> firstPinOfLabel;

            for (size_t e = 0; e < elements.size(); ++e)
            {
                if (elements[e].type != ElementType::Node)
                    continue;

                const auto label = elements[e].label.trim().toLowerCase();

                // Unlabelled nodes stay separate.
                if (label.isEmpty())
                    continue;

                const int pinId = result.netOfPin[e][0];

                if (const auto seen = firstPinOfLabel.find(label); seen != firstPinOfLabel.end())
                    sets.unite(seen->second, pinId);
                else
                    firstPinOfLabel.emplace(label, pinId);
            }
        }

        joinPointsLyingOnWires(sets, pointIds, wires);

        // Map roots to dense net indices.
        std::map<int, int> netOfRoot;

        auto netIndexOf = [&](int pointId)
        {
            const int root = sets.find(pointId);
            auto it = netOfRoot.find(root);

            if (it != netOfRoot.end())
                return it->second;

            const int net = static_cast<int>(netOfRoot.size());
            netOfRoot.emplace(root, net);
            return net;
        };

        // Numbered in point order, so numbering is stable when unrelated parts are added.
        for (const auto& [point, id] : pointIds)
        {
            juce::ignoreUnused(point);
            netIndexOf(id);
        }

        for (size_t e = 0; e < elements.size(); ++e)
            for (int pin = 0; pin < elements[e].getPinCount(); ++pin)
            {
                auto& slot = result.netOfPin[e][static_cast<size_t>(pin)];
                slot = netIndexOf(slot);
            }

        result.netNames.assign(netOfRoot.size(), {});

        // Terminals name their net, in priority order: Ground wins over anything sharing its
        // net, so two Grounds become one node. Nodes are skipped (already joined above).
        const std::pair<ElementType, const char*> namingOrder[] = {
            {ElementType::Ground, "gnd"},
            {ElementType::Input, "in"},
            {ElementType::Output, "out"},
        };

        for (const auto& [type, name] : namingOrder)
            for (size_t e = 0; e < elements.size(); ++e)
            {
                const int net = result.netOfPin[e][0];

                if (net < 0 || elements[e].type != type)
                    continue;

                auto& slot = result.netNames[static_cast<size_t>(net)];
                if (slot.isEmpty())
                    slot = name;
            }

        int autoNumber = 1;

        for (auto& name : result.netNames)
            if (name.isEmpty())
                name = "n" + juce::String(autoNumber++);

        // Count connections per net, to flag nets with only one.
        std::vector<int> connectionCount(result.netNames.size(), 0);

        for (size_t e = 0; e < elements.size(); ++e)
            for (int pin = 0; pin < elements[e].getPinCount(); ++pin)
                ++connectionCount[static_cast<size_t>(result.netOfPin[e][static_cast<size_t>(pin)])];

        for (size_t net = 0; net < connectionCount.size(); ++net)
            if (connectionCount[net] == 1)
                result.danglingNets.push_back(static_cast<int>(net));

        return result;
    }

    //==========================================================================
    // Whole-sheet operations
    //==========================================================================

    void Schematic::clear()
    {
        elements.clear();
        wires.clear();
        loadWarnings.clear();
        loadNotes.clear();
        nextElementId = 1;
        nextWireId = 1;
        ++wireRevision;
    }

    //==========================================================================
    // Persistence
    //==========================================================================

    juce::ValueTree Schematic::toValueTree() const
    {
        juce::ValueTree tree("SCHEMATIC");

        // Detect any (type, id) referenced by more than one distinct slot on this sheet so
        // `modelHash` can disambiguate them without cluttering normal sheets.
        std::map<std::pair<ElementType, juce::String>, int> firstSlotForId;
        std::vector<std::pair<ElementType, juce::String>> ambiguousModelIds;

        for (const auto& element : elements)
        {
            if (! isUserModelIndex(element.type, element.modelIndex) || element.unresolvedModelId.isNotEmpty())
                continue;

            const int slot = element.modelIndex - getFactoryModelCount(element.type);
            const auto modelId = getModelId(element.type, element.modelIndex);
            if (modelId.isEmpty())
                continue;

            const std::pair<ElementType, juce::String> key { element.type, modelId };
            const auto [it, inserted] = firstSlotForId.emplace(key, slot);
            if (! inserted && it->second != slot
                && std::find(ambiguousModelIds.begin(), ambiguousModelIds.end(), key) == ambiguousModelIds.end())
                ambiguousModelIds.push_back(key);
        }

        for (const auto& element : elements)
        {
            juce::ValueTree node("ELEMENT");
            node.setProperty("id", element.id, nullptr);
            node.setProperty("type", static_cast<int>(element.type), nullptr);
            node.setProperty("x", element.x, nullptr);
            node.setProperty("y", element.y, nullptr);
            node.setProperty("orientation", element.orientation, nullptr);
            node.setProperty("mirrored", element.mirrored, nullptr);
            node.setProperty("value", element.value, nullptr);

            // Only written for parts with a second value.
            if (element.hasSecondValue())
                node.setProperty("valueB", element.valueB, nullptr);

            // Only Rectangles have a size.
            if (element.type == ElementType::Rectangle)
            {
                node.setProperty("width", element.width, nullptr);
                node.setProperty("height", element.height, nullptr);
            }

            // Only scopes have axes; probes keep the shared display's time base.
            if (element.type == ElementType::Scope || element.type == ElementType::Probe)
            {
                node.setProperty("scopeAuto", element.scopeAutoScale, nullptr);
                node.setProperty("scopeMin", element.scopeMin, nullptr);
                node.setProperty("scopeMax", element.scopeMax, nullptr);
                node.setProperty("scopeSeconds", element.scopeSeconds, nullptr);
            }

            if (element.controlOrder != 0)
                node.setProperty("controlOrder", element.controlOrder, nullptr);
            // The model id, never the index. An unknown id is written back unchanged so the
            // reference isn't lost.
            const auto id = element.unresolvedModelId.isNotEmpty()
                              ? element.unresolvedModelId
                              : getModelId(element.type, element.modelIndex);

            if (id.isNotEmpty())
            {
                node.setProperty("modelId", id, nullptr);

                if (isUserModelIndex(element.type, element.modelIndex) && element.unresolvedModelId.isEmpty())
                {
                    const std::pair<ElementType, juce::String> key { element.type, id };
                    if (std::find(ambiguousModelIds.begin(), ambiguousModelIds.end(), key) != ambiguousModelIds.end())
                    {
                        const int slot = element.modelIndex - getFactoryModelCount(element.type);
                        if (const auto model = ModelLibrary::instance().get(element.type, slot))
                            node.setProperty("modelHash", model->contentHash(), nullptr);
                    }
                }
            }
            node.setProperty("label", element.label, nullptr);
            node.setProperty("taper", static_cast<int>(element.taper), nullptr);
            node.setProperty("polarised", element.polarised, nullptr);
            node.setProperty("closed", element.closed, nullptr);

            // A changeover's action and lever position. `closed` (above) is true on throw A, for
            // older builds.
            if (element.type == ElementType::Spdt)
            {
                node.setProperty("action", static_cast<int>(element.switchAction), nullptr);
                node.setProperty("switchPosition", element.switchPosition, nullptr);
            }

            // Only pots have a position.
            if (element.type == ElementType::Potentiometer)
                node.setProperty("controlPosition", element.controlPosition, nullptr);

            // Only Output carries a cabinet; written even when off, to keep the chosen file.
            if (element.type == ElementType::Output)
            {
                node.setProperty("cab", element.cabEnabled, nullptr);
                node.setProperty("cabFile", element.cabFile, nullptr);
            }

            tree.appendChild(node, nullptr);
        }

        for (const auto& wire : wires)
        {
            juce::ValueTree node("WIRE");
            node.setProperty("id", wire.id, nullptr);
            node.setProperty("x1", wire.a.x, nullptr);
            node.setProperty("y1", wire.a.y, nullptr);
            node.setProperty("x2", wire.b.x, nullptr);
            node.setProperty("y2", wire.b.y, nullptr);
            tree.appendChild(node, nullptr);
        }

        // A copy of every library model the parts use, so the sheet builds on a machine whose
        // library lacks them. Last, after the wires: a build from before the library reads
        // the elements and wires it knows and passes over the rest.
        juce::ValueTree models("MODELS");
        std::vector<std::pair<ElementType, int>> writtenSlots;

        for (const auto& element : elements)
        {
            if (! isUserModelIndex(element.type, element.modelIndex) || element.unresolvedModelId.isNotEmpty())
                continue;

            const int slot = element.modelIndex - getFactoryModelCount(element.type);
            const std::pair<ElementType, int> key { element.type, slot };

            if (std::find(writtenSlots.begin(), writtenSlots.end(), key) != writtenSlots.end())
                continue;

            const auto model = ModelLibrary::instance().get(element.type, slot);
            if (model.has_value())
            {
                writtenSlots.push_back(key);
                models.appendChild(model->toValueTree(), nullptr);
            }
        }

        if (models.getNumChildren() > 0)
            tree.appendChild(models, nullptr);

        return tree;
    }

    juce::StringArray Schematic::getUserModelIds() const
    {
        juce::StringArray ids;

        for (const auto& element : elements)
            if (isUserModelIndex(element.type, element.modelIndex) && element.unresolvedModelId.isEmpty())
                ids.addIfNotAlreadyThere(getModelId(element.type, element.modelIndex));

        ids.removeEmptyStrings();
        return ids;
    }

    std::vector<std::pair<ElementType, int>> Schematic::getUserModelSlots() const
    {
        std::vector<std::pair<ElementType, int>> used;

        for (const auto& element : elements)
        {
            if (! isUserModelIndex(element.type, element.modelIndex) || element.unresolvedModelId.isNotEmpty())
                continue;

            const std::pair<ElementType, int> key { element.type, element.modelIndex - getFactoryModelCount(element.type) };
            if (std::find(used.begin(), used.end(), key) == used.end())
                used.push_back(key);
        }

        return used;
    }

    void Schematic::restoreFromValueTree(const juce::ValueTree& tree)
    {
        if (! tree.hasType("SCHEMATIC"))
            return;

        clear();

        constexpr int maxCoord = 100000;
        constexpr int maxBoxSize = 10000;
        int elementsWithoutModelId = 0;
        int skippedUnknownTypes = 0;

        // Key carried models by (type, id, contentHash) so a sheet mixing two versions of the
        // same id keeps each part on its exact snapshot, with a fallback by (type, id) for
        // older sheets that carry no `modelHash`.
        struct CarriedEntry
        {
            int slot = -1;
            bool differs = false;
            bool sheetOnly = false;
        };
        std::map<std::tuple<ElementType, juce::String, juce::String>, CarriedEntry> carriedSlotsByHash;
        std::map<std::pair<ElementType, juce::String>, CarriedEntry> carriedSlotsById;

        for (const auto& child : tree.getChildWithName("MODELS"))
        {
            UserModel model;

            if (! UserModel::fromValueTree(child, model))
                continue;

            auto& library = ModelLibrary::instance();
            const int slot = library.carry(model);

            if (slot >= 0)
            {
                const bool differs = library.differsFromLibrary(model.type, slot);
                const bool sheetOnly = ! differs && library.getOrigin(model.type, slot) == ModelLibrary::Origin::sheet;
                const CarriedEntry entry { slot, differs, sheetOnly };
                carriedSlotsByHash[{model.type, model.id, model.contentHash()}] = entry;
                carriedSlotsById.try_emplace({model.type, model.id}, entry);
            }
        }

        juce::StringArray carriedUsed;
        juce::StringArray differedUsed;

        for (int i = 0; i < tree.getNumChildren(); ++i)
        {
            const auto node = tree.getChild(i);

            if (node.hasType("ELEMENT"))
            {
                Element element;
                element.id = node.getProperty("id", 0);
                const int type = node.getProperty("type", 0);

                // A type from a later version: skip it and warn.
                if (type < 0 || type >= numElementTypes)
                {
                    ++skippedUnknownTypes;
                    continue;
                }

                element.type = static_cast<ElementType>(type);
                element.x = juce::jlimit(-maxCoord, maxCoord, static_cast<int>(node.getProperty("x", 0)));
                element.y = juce::jlimit(-maxCoord, maxCoord, static_cast<int>(node.getProperty("y", 0)));
                element.orientation = static_cast<int>(node.getProperty("orientation", 0)) & 3;
                element.mirrored = node.getProperty("mirrored", false);
                element.value = finiteOr(static_cast<double>(node.getProperty("value", 0.0)), 0.0);

                // Defaults: 1 for older transformer sheets (ratio in `value`), 0 for a rail.
                const double defaultB = element.isSecondValueRail() ? 0.0 : 1.0;
                element.valueB = finiteOr(static_cast<double>(node.getProperty("valueB", defaultB)), defaultB);

                // Default to a new box's size, clamped to sane grid bounds.
                element.width = juce::jlimit(minRectangleSize, maxBoxSize,
                                             static_cast<int>(node.getProperty("width", element.width)));
                element.height = juce::jlimit(minRectangleSize, maxBoxSize,
                                              static_cast<int>(node.getProperty("height", element.height)));
                element.controlOrder = node.getProperty("controlOrder", 0);
                // Models are stored by id:
                //   known id -> use it;
                //   unknown id -> model 0, and report the id;
                //   no id (a sheet from before model ids) -> model 0, reported once for the sheet.
                if (element.hasModelChoice())
                {
                    const auto id = node.getProperty("modelId", "").toString();

                    if (id.isEmpty())
                    {
                        element.modelIndex = 0;
                        ++elementsWithoutModelId;
                    }
                    else if (const auto* carried = [&]() -> const CarriedEntry*
                             {
                                 const auto hash = node.getProperty("modelHash", "").toString();
                                 if (hash.isNotEmpty())
                                 {
                                     // An explicit modelHash must match exactly; never fall back to a
                                     // different snapshot sharing the same id.
                                     if (const auto it = carriedSlotsByHash.find({element.type, id, hash}); it != carriedSlotsByHash.end())
                                         return &it->second;
                                     return nullptr;
                                 }
                                 if (const auto it = carriedSlotsById.find({element.type, id}); it != carriedSlotsById.end())
                                     return &it->second;
                                 return nullptr;
                             }(); carried != nullptr)
                    {
                        element.modelIndex = getFactoryModelCount(element.type) + carried->slot;

                        if (carried->differs)
                            differedUsed.addIfNotAlreadyThere(getModelName(element.type, element.modelIndex));
                        else if (carried->sheetOnly)
                            carriedUsed.addIfNotAlreadyThere(getModelName(element.type, element.modelIndex));
                    }
                    else if (node.getProperty("modelHash", "").toString().isEmpty()
                             && findModelById(element.type, id) >= 0)
                    {
                        element.modelIndex = findModelById(element.type, id);
                    }
                    else
                    {
                        element.modelIndex = 0;
                        element.unresolvedModelId = id;

                        // A user model the sheet doesn't carry (saved by hand, or by a build
                        // from before sheets carried them): who to ask for it.
                        if (supportsLibraryModels(element.type) && ! id.startsWith("celine:")
                            && authorOfModelId(id).isNotEmpty())
                            loadWarnings.add("\"" + id + "\" model is not in your library and the sheet doesn't carry it. "
                                             "Ask " + authorOfModelId(id) + " for it.");
                        else
                            loadWarnings.add("\"" + id + "\" model not found in this version.");
                    }
                }
                element.label = node.getProperty("label", "").toString();
                element.polarised = node.getProperty("polarised", false);
                element.closed = node.getProperty("closed", true);

                // Missing on older sheets: ON-ON, with `closed` giving the throw.
                element.switchAction = static_cast<SwitchAction>(
                    juce::jlimit(0, numSwitchActions - 1, static_cast<int>(node.getProperty("action", 0))));
                element.switchPosition = juce::jlimit(
                    0, element.getSwitchPositions() - 1,
                    static_cast<int>(node.getProperty("switchPosition", element.closed ? element.getSwitchPositions() - 1 : 0)));

                if (element.type == ElementType::Spdt)
                    element.closed = element.switchPosition == element.getSwitchPositions() - 1;

                // Centred when missing, clamped to [0, 1].
                element.controlPosition = juce::jlimit(
                    0.0, 1.0, finiteOr(static_cast<double>(node.getProperty("controlPosition", 0.5)), 0.5));

                // Missing means no cabinet.
                element.cabEnabled = node.getProperty("cab", false);
                element.cabFile = node.getProperty("cabFile", "").toString();

                // "log" is the older boolean property.
                const int taper = node.getProperty("taper", node.getProperty("log", false) ? 1 : 0);
                element.taper = static_cast<Taper>(juce::jlimit(0, numTapers - 1, taper));

                // Missing means auto-scale.
                element.scopeAutoScale = node.getProperty("scopeAuto", true);
                element.scopeMin = finiteOr(static_cast<double>(node.getProperty("scopeMin", -5.0)), -5.0);
                element.scopeMax = finiteOr(static_cast<double>(node.getProperty("scopeMax", 5.0)), 5.0);

                // Clamped: the time base divides into the column count.
                element.scopeSeconds = juce::jlimit(
                    Element::minScopeSeconds, Element::maxScopeSeconds,
                    finiteOr(static_cast<double>(node.getProperty("scopeSeconds", 0.04)), 0.04));

                elements.push_back(element);
            }
            else if (node.hasType("WIRE"))
            {
                Wire wire;

                wire.id = node.getProperty("id", 0);
                wire.a = {juce::jlimit(-maxCoord, maxCoord, static_cast<int>(node.getProperty("x1", 0))),
                          juce::jlimit(-maxCoord, maxCoord, static_cast<int>(node.getProperty("y1", 0)))};
                wire.b = {juce::jlimit(-maxCoord, maxCoord, static_cast<int>(node.getProperty("x2", 0))),
                          juce::jlimit(-maxCoord, maxCoord, static_cast<int>(node.getProperty("y2", 0)))};

                if (wire.a == wire.b)
                    continue;

                if (wire.a.x == wire.b.x || wire.a.y == wire.b.y)
                {
                    wires.push_back(wire);
                }
                else
                {
                    // Diagonal wires from damaged/hand-edited files become an L, matching addWire().
                    const juce::Point<int> corner{wire.b.x, wire.a.y};
                    wires.push_back({wire.id, wire.a, corner});
                    wires.push_back({0, corner, wire.b});
                }
            }
        }

        // Ids are repaired after reading everything, since a duplicate can only be found once
        // all items are known.
        nextElementId = healIds(elements);
        nextWireId = healIds(wires);
        ++wireRevision;

        if (skippedUnknownTypes > 0)
            loadWarnings.add("Skipped " + juce::String(skippedUnknownTypes)
                             + (skippedUnknownTypes == 1 ? " part" : " parts")
                             + " of an unknown type (saved by a newer version?).");

        // One message for a sheet without model ids, not one per part.
        if (! differedUsed.isEmpty())
            loadNotes.add("This sheet carries " + juce::String(differedUsed.size())
                          + (differedUsed.size() == 1 ? " model" : " models")
                          + " that differ from your library: " + differedUsed.joinIntoString(", ")
                          + (differedUsed.size() == 1 ? ". Using the sheet's copy. Open the Library to add it as a new model."
                                                      : ". Using the sheet's copies. Open the Library to add them as new models."));

        if (! carriedUsed.isEmpty())
            loadNotes.add("This sheet brings " + juce::String(carriedUsed.size())
                          + (carriedUsed.size() == 1 ? " model" : " models")
                          + " your library doesn't have: " + carriedUsed.joinIntoString(", ")
                          + (carriedUsed.size() == 1 ? ". Using the sheet's copy. Open the Library to add it."
                                                     : ". Using the sheet's copies. Open the Library to add them."));

        if (elementsWithoutModelId > 0)
            loadWarnings.add("This sheet predates model ids, so "
                                 + juce::String(elementsWithoutModelId)
                                 + (elementsWithoutModelId == 1 ? " part has" : " parts have")
                                 + " fallen back to the first model in the list. Check them"
                                   " before trusting how it sounds.");
    }
} // namespace SchematicModel
