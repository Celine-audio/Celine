#pragma once

#include <CelineEngine/Engine.h>
#include "Element.h"

#include <map>
#include <vector>

/** The SPICE card a library model is: the parameters each kind of device offers in the
    Library panel (ModelLibrary.h), and how they become the engine's model.

    A card stands on its own. It holds every field of the engine's model that a factory model
    sets, the thermal voltage aside (every model shares it), so a factory model duplicated
    into the library is that model to the bit, and one typed in from a datasheet is whatever
    the datasheet says. What is not a number is the model's **kind**: a diode's Silicon,
    Germanium, Schottky, LED or Zener, which is its symbol only (a Zener is a diode with a
    BV); a BJT's NPN or PNP, either of them a Darlington pair; a FET's N- or P-channel.

    A parameter a card does not hold takes its default, SPICE's where SPICE has one: what a
    card copied from a datasheet means when it leaves a value out. Values are kept by SPICE
    name and saved that way, so this list can grow: a name a file carries and this build
    does not know is kept and written back. */
namespace SchematicModel
{
    /** Which values a parameter takes. */
    enum class SpiceRange
    {
        positive,    // above zero: a current scale, a gain, an emission coefficient
        nonNegative, // zero or more, zero meaning none: a capacitance, a resistance, BV, VAF
        any          // a pinch-off or a threshold, either sign
    };

    struct SpiceParameter
    {
        /** The SPICE name, as a card writes it and as the file stores it: "IS", "BF". */
        const char* name;

        /** What the value is shown in: "A", "F", "Ω", "A/V²", "/V"; empty for a pure number.
            UTF-8, so read it through getUnit(): a plain char pointer is taken as ASCII. */
        const char* unit;

        /** A few words for the column's tooltip. No full stop. */
        const char* tooltip;

        SpiceRange range;

        /** What a card without it gets: SPICE's default where SPICE has one. */
        double defaultValue;

        juce::String getUnit() const { return juce::String::fromUTF8(unit); }
    };

    /** A card's values, by SPICE name. */
    using SpiceValues = std::map<juce::String, double>;

    /** The parameters a type's library models offer, in the panel's column order; empty for
        a type without them (see supportsLibraryModels()). */
    const std::vector<SpiceParameter>& getSpiceParameters(ElementType type);

    /** The most any type offers: a Triode's sixteen (Koren + Dempwolf-Zolzer). */
    inline constexpr int maxSpiceParameters = 16;

    /** A type's parameter by its SPICE name, or null. */
    const SpiceParameter* findSpiceParameter(ElementType type, const juce::String& name);

    /** Whether `value` is one `parameter` can take. */
    bool isValidSpiceValue(const SpiceParameter& parameter, double value) noexcept;

    /** Why a value is refused, in a few words ("BF must be above zero"). */
    juce::String describeSpiceRange(const SpiceParameter& parameter);

    /** Every parameter at its default: what a new model starts from. */
    SpiceValues getDefaultSpiceValues(ElementType type);

    /** A factory model's own figures for its type's parameters: what the panel's factory rows
        show, and what duplicating one copies. */
    SpiceValues getFactorySpiceValues(ElementType type, int factoryIndex);

    /** The first value out of its parameter's range, or null: what the build refuses, since a
        file can carry anything. Names the values do not hold are not checked. */
    const SpiceParameter* findInvalidSpiceValue(ElementType type, const SpiceValues& values);

    /** True for the core parameters shown in the library panel's collapsed (BASIC) view. */
    bool isBasicSpiceParameter(ElementType type, const juce::String& name);

    /** True when `name` is actively used by `kind` (e.g. Koren vs Dempwolf-Zolzer triode
        formulations). Always true for device types whose kinds share all parameters. */
    bool isParameterActiveForKind(ElementType type, const juce::String& kind, const juce::String& name);

    /** Returns a warning if a mathematically valid value is far outside typical device ranges
        and may hurt solver convergence; empty string when normal. */
    juce::String checkSpiceSoftRange(const SpiceParameter& parameter, double value);

    /** Parses a SPICE `.model NAME TYPE (KEY=VAL ...)` card or a Koren-style tube /
        Darlington `.subckt` card (including `+` continuation lines and `*` comments).
        Populates `out` with type, name, kind, and recognised parameters, lists unrecognised
        parameters in `ignoredOut`, and returns false with `errorOut` on syntax or
        unsupported device errors. */
    struct UserModel;
    bool parseSpiceModelCard(const juce::String& cardText, UserModel& out,
                             juce::StringArray& ignoredOut, juce::String& errorOut);

    /** True when `formatSpiceCard()` emits a `.SUBCKT` rather than a `.model` card
        (Darlington BJTs and all vacuum tubes). */
    bool usesSpiceSubcircuit(ElementType type, const juce::String& kind);

    /** Formats a model as a copy-paste-ready SPICE `.model` or `.SUBCKT` card suitable
        for both Céline's PASTE action and external SPICE simulators (ngspice, LTspice). */
    juce::String formatSpiceCard(ElementType type, const juce::String& name,
                                 const juce::String& kind, const SpiceValues& values);
    juce::String formatSpiceCard(const UserModel& model);
    juce::String formatFactorySpiceCard(ElementType type, int factoryIndex);

    //==========================================================================
    /** The kinds a type's models can be, the first a new model's. Each is also the model's
        group (getModelGroup()), so polarity and symbol are read from it as from a factory
        model's. */
    juce::StringArray getModelKinds(ElementType type);

    /** A factory model's kind: its group, and " Darlington" after a BJT's that is one. */
    juce::String getFactoryModelKind(ElementType type, int factoryIndex);

    /** The factory model nearest a kind: the first of that kind, else of its polarity, else the
        type's first. What the KiCad export writes for a library model. */
    int getClosestFactoryModel(ElementType type, const juce::String& kind);

    //==========================================================================
    // The engine's model for a card of a kind. A name the card lacks takes its default.

    Circuit::DiodeModel diodeModelFrom(const SpiceValues& values, const juce::String& kind);
    Circuit::BjtModel transistorModelFrom(const SpiceValues& values, const juce::String& kind);
    Circuit::JfetModel jfetModelFrom(const SpiceValues& values, const juce::String& kind);
    Circuit::MosfetModel mosfetModelFrom(const SpiceValues& values, const juce::String& kind);
    Circuit::TriodeModel triodeModelFrom(const SpiceValues& values, const juce::String& kind);
    Circuit::PentodeModel pentodeModelFrom(const SpiceValues& values, const juce::String& kind);
    Circuit::VacuumDiodeModel rectifierModelFrom(const SpiceValues& values, const juce::String& kind);

    //==========================================================================
    // The engine's model for a placed part, as the builder stamps it: its factory model,
    // or the card of the library model it names (ModelLibrary.h).

    Circuit::DiodeModel diodeModelOf(const Element& element);
    Circuit::BjtModel transistorModelOf(const Element& element);
    Circuit::JfetModel jfetModelOf(const Element& element);
    Circuit::MosfetModel mosfetModelOf(const Element& element);
    Circuit::TriodeModel triodeModelOf(const Element& element);
    Circuit::PentodeModel pentodeModelOf(const Element& element);
    Circuit::VacuumDiodeModel rectifierModelOf(const Element& element);

    //==========================================================================
    /** A value in SPICE's notation, to four significant figures, and the unit: "5.461nA",
        "0.7048pF", "74.03V", "220.3". A figure below a femto is written with an exponent,
        "3.068e-24A", which SPICE reads as well. */
    juce::String formatSpiceValue(double value, const juce::String& unit);

    /** Reads a value as SPICE does: a number, then an optional scale factor (T, G, MEG, K,
        MIL, M, U, N, P, F, any case: M is milli and F femto, as in every SPICE), then letters
        it ignores, the unit among them. "5.46n", "5.46nA", "1e-14", "0.7pF", "74V",
        "1.32ohm" and "4.7u" all read. False for anything else. */
    bool parseSpiceValue(const juce::String& text, double& valueOut);
} // namespace SchematicModel
