// Céline's own colour accessors, included inside namespace Celine::Theme by
// CelineUI/Theme.h. Roles are declared in PluginThemeRoles.h. A fragment: no include
// guard; its one include is LEAN's greys, accessors in the same namespace.

#include <CelineUI/Lean/LeanTheme.h>

        // ======================================================================
        // The drawing.

        /** A wire. */
        inline juce::Colour wire() { return colour (Role::wire); }

        /** A part that is not selected. */
        inline juce::Colour element() { return colour (Role::element); }

        /** A selected part. */
        inline juce::Colour selected() { return colour (Role::selected); }

        /** The ruler's cursor marker. */
        inline juce::Colour cursorMark() { return colour (Role::cursorMark); }

        /** The circuit has been edited and not rebuilt. */
        inline juce::Colour pending() { return colour (Role::pending); }

        // ======================================================================
        // Part captions.

        /** A part's name or model. */
        inline juce::Colour captionName() { return colour (Role::captionName); }

        /** A value that has been entered. */
        inline juce::Colour captionValue() { return colour (Role::captionValue); }

        /** A value still at zero (the build refuses it). */
        inline juce::Colour captionUnset() { return colour (Role::captionUnset); }

        // ======================================================================
        // Selection box rules.

        /** Left-to-right: takes only what fits entirely inside. */
        inline juce::Colour boxEnclose() { return colour (Role::boxEnclose); }

        /** Right-to-left: takes anything it touches. */
        inline juce::Colour boxCrossing() { return colour (Role::boxCrossing); }

        //======================================================================

        // ======================================================================
        // The panels. Light under VITALO, LEAN's greys now: kept as names because they
        // say what each is for.

        /** The ground of a floating panel: the palette, inspector, console, strip. */
        inline juce::Colour panel() { return phTile(); }

        /** Text on a panel. */
        inline juce::Colour textOnPanel() { return phInk(); }

        /** A row on a panel: a palette entry, a listed part. */
        inline juce::Colour pill() { return phControl(); }

        /** Diagnostic severity: notice (below warning and error). */
        inline juce::Colour notice() { return colour (Role::notice); }

        /** Diagnostic severity: warning. */
        inline juce::Colour warning() { return colour (Role::warning); }

        /** Delete button. */
        inline juce::Colour discard() { return colour (Role::discard); }

        // ======================================================================
        // The probes' and scopes' traces, on the light panel: eight hues checked together
        // as a categorical palette against it for colour-blind separation. Three fall under
        // 3:1 contrast on it, which is why every trace is named in the legend too.

        /** The n-th trace's hue, 1 to 8; past eight they come round again (the trace window
            darkens the second round, TraceWindow::colourFor). */
        inline juce::Colour traceColour (int n)
        {
            switch ((n - 1) % 8 + 1)
            {
                case 2: return colour (Role::traceSecond);
                case 3: return colour (Role::traceThird);
                case 4: return colour (Role::traceFourth);
                case 5: return colour (Role::traceFifth);
                case 6: return colour (Role::traceSixth);
                case 7: return colour (Role::traceSeventh);
                case 8: return colour (Role::traceEighth);
                default: return colour (Role::traceFirst);
            }
        }

        // ======================================================================
        // Group box colours, offered by name in the box's colour menu.

        inline juce::Colour boxGrey()   { return colour (Role::boxGrey); }
        inline juce::Colour boxBlue()   { return colour (Role::boxBlue); }
        inline juce::Colour boxGreen()  { return colour (Role::boxGreen); }
        inline juce::Colour boxAmber()  { return colour (Role::boxAmber); }
        inline juce::Colour boxRed()    { return colour (Role::boxRed); }
        inline juce::Colour boxViolet() { return colour (Role::boxViolet); }

        /** Indexed by the Box model's position in Element.h, so a colour added there needs
            one here. Out of range gives grey. */
        inline juce::Colour groupBox (int modelIndex)
        {
            switch (modelIndex)
            {
                case 1:  return boxBlue();
                case 2:  return boxGreen();
                case 3:  return boxAmber();
                case 4:  return boxRed();
                case 5:  return boxViolet();
                default: return boxGrey();
            }
        }


        // ======================================================================
        // Layout constants.

        /** How much larger than its own pixels the window draws everything: every control,
            word and panel, applied once as the editor's transform (PluginEditor::setScaleFactor),
            on top of whatever the host or the screen asks for. The sheet divides its zoom by
            it (SchematicCanvas::setUiScale), so circuits are drawn the size they always were.
            Every number below is in the window's own pixels, before this. */
        inline constexpr float uiScale = 1.1f;

        /** Fixed width of the preset field. */
        inline constexpr int presetWidth = 302;
        inline constexpr int rebuildWidth = 91;


        /** Fixed width of the inspector card. */
        inline constexpr int inspectorWidth = 260;

        /** Palette row pitch; the pill inside is 4 px shorter. */
        inline constexpr int paletteRowHeight = 35;

        /** Largest palette font size; it shrinks if the longest name does not fit
            paletteColumnWidth. */
        inline constexpr float paletteFontHeight = 11.5f;

        /** Width of one of the palette's two columns: symbol, longest name, padding. */
        inline constexpr int paletteColumnWidth = 126;

        /** Font size of the bottom band's captions and knob values. */
        inline constexpr float bandCaptionFontHeight = 12.6f;
        inline constexpr float bandValueFontHeight = 11.55f;

        /** Margin between a floating panel and the ruler, sheet edge, bottom band or another
            panel. */
        inline constexpr int floatingMargin = 16;

        /** Corner radii of the floating panels and palette entries: none, as LEAN draws. */
        inline constexpr float paletteCornerRadius = 0.0f;
        inline constexpr float paletteEntryCornerRadius = 0.0f;
        inline constexpr float inspectorCornerRadius = 0.0f;
        inline constexpr float consoleCornerRadius = 0.0f;

        /** Corner radius of the bottom band's three bars: none, as LEAN draws. */
        inline constexpr float bandCornerRadius = 0.0f;
