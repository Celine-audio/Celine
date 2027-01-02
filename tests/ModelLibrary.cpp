#include "helpers/test_helpers.h"

#include <PluginEditor.h>
#include <PluginProcessor.h>
#include <Schematic/ExampleSchematics.h>
#include <Schematic/ModelLibrary.h>
#include <interchange/KiCadSchematic.h>
#include <ui/EditorPanels.h>
#include <ui/ModelLibraryPanel.h>
#include <ui/UiScale.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

// The model library: the user's SPICE cards for diodes and transistors, kept on the machine,
// carried by the sheets that use them, and built with. See ModelLibrary.h.

using namespace SchematicModel;

namespace
{
    const std::vector<ElementType>& libraryTypes() { return Celine::ModelLibraryPanel::getTypes(); }

    /** The library pointed at a scratch file for the test, and put back as it was after. */
    struct ScratchLibrary
    {
        ScratchLibrary()
            : file (juce::File::getSpecialLocation (juce::File::tempDirectory)
                        .getChildFile ("celine-models-" + juce::Uuid().toString() + ".xml")),
              previous (ModelLibrary::instance().getFile())
        {
            ModelLibrary::instance().resetForTesting (file);
        }

        ~ScratchLibrary()
        {
            file.deleteFile();
            otherMachineFile.deleteFile();
            ModelLibrary::instance().resetForTesting (previous);
        }

        /** Another machine: the library emptied and pointed at its own fresh file. */
        void moveToAnotherMachine()
        {
            otherMachineFile.deleteFile();
            otherMachineFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                   .getChildFile ("celine-models-other-" + juce::Uuid().toString() + ".xml");
            ModelLibrary::instance().resetForTesting (otherMachineFile);
        }

        juce::File file, otherMachineFile, previous;
    };

    /** A model of `type` duplicated from a factory model (the type's first unless `like`
        names one), renamed, with any values given over its figures. */
    UserModel cardOf (ElementType type, const juce::String& name, const juce::String& like = {}, SpiceValues values = {})
    {
        const int from = like.isNotEmpty() ? findModelById (type, like) : 0;
        REQUIRE (from >= 0);

        auto model = UserModel::duplicateOf (type, from);
        model.name = name;
        model.author = "Tester";

        for (const auto& [parameter, value] : values)
            model.parameters[parameter] = value;

        return model;
    }

    /** A library model's index for a part. */
    int indexOf (ElementType type, const juce::String& id)
    {
        const int index = findModelById (type, id);
        REQUIRE (index >= getFactoryModelCount (type));
        return index;
    }

    /** The engine field each SPICE name is meant to set, written out here rather than read
        from the table, so a name wired to the wrong field is caught. */
    double engineField (const Element& e, const juce::String& name)
    {
        if (e.type == ElementType::Diode)
        {
            const auto m = diodeModelOf (e);
            if (name == "IS")  return m.saturationCurrent;
            if (name == "N")   return m.emissionCoefficient;
            if (name == "RS")  return m.seriesResistance;
            if (name == "CJO") return m.junctionCapacitance;
            if (name == "TT")  return m.transitTime;
            if (name == "BV")  return m.breakdownVoltage;
            if (name == "IBV") return m.breakdownCurrent;
            if (name == "NBV") return m.breakdownEmission;
            if (name == "ISR") return m.guardRingSaturationCurrent;
            if (name == "NR")  return m.guardRingEmission;
        }
        else if (e.type == ElementType::Transistor)
        {
            const auto m = transistorModelOf (e);
            if (name == "IS")  return m.saturationCurrent;
            if (name == "BF")  return m.forwardBeta;
            if (name == "BR")  return m.reverseBeta;
            if (name == "NF")  return m.forwardEmission;
            if (name == "NR")  return m.reverseEmission;
            if (name == "IKF") return m.forwardKneeCurrent;
            if (name == "ISE") return m.baseEmitterLeakage;
            if (name == "NE")  return m.baseEmitterLeakageEmission;
            if (name == "ISC") return m.baseCollectorLeakage;
            if (name == "NC")  return m.baseCollectorLeakageEmission;
            if (name == "VAF") return m.forwardEarlyVoltage;
            if (name == "CJE") return m.capBaseEmitter;
            if (name == "CJC") return m.capBaseCollector;
        }
        else if (e.type == ElementType::Jfet)
        {
            const auto m = jfetModelOf (e);
            if (name == "VTO")    return m.threshold;
            if (name == "BETA")   return m.beta;
            if (name == "LAMBDA") return m.lambda;
            if (name == "IS")     return m.gateSaturationCurrent;
            if (name == "N")      return m.gateEmission;
            if (name == "CGS")    return m.capGateSource;
            if (name == "CGD")    return m.capGateDrain;
        }
        else if (e.type == ElementType::Mosfet)
        {
            const auto m = mosfetModelOf (e);
            if (name == "VTO")    return m.polaritySign() * m.threshold; // SPICE's sign
            if (name == "KP")     return m.transconductance;
            if (name == "LAMBDA") return m.lambda;
            if (name == "RS")     return m.sourceResistance;
            if (name == "NSUB")   return m.subthresholdSlope;
            if (name == "IS")     return m.bodyDiodeSaturationCurrent;
            if (name == "N")      return m.bodyDiodeEmission;
            if (name == "CGS")    return m.capGateSource;
            if (name == "CGD")    return m.capGateDrain;
        }
        else if (e.type == ElementType::Triode)
        {
            const auto m = triodeModelOf (e);
            if (name == "MU")    return m.mu;
            if (name == "EX")    return m.ex;
            if (name == "KG1")   return m.kg1;
            if (name == "KP")    return m.kp;
            if (name == "KVB")   return m.kvb;
            if (name == "GGRID") return m.gridPerveance;
            if (name == "CGK")   return m.capGridCathode;
            if (name == "CGP")   return m.capGridPlate;
            if (name == "CPK")   return m.capPlateCathode;
            if (name == "G")     return m.dzG;
            if (name == "C")     return m.dzC;
            if (name == "GAMMA") return m.dzGamma;
            if (name == "GG")    return m.dzGg;
            if (name == "CG")    return m.dzCg;
            if (name == "XI")    return m.dzXi;
            if (name == "IG0")   return m.dzIg0;
        }
        else if (e.type == ElementType::Pentode)
        {
            const auto m = pentodeModelOf (e);
            if (name == "MU")    return m.mu;
            if (name == "EX")    return m.ex;
            if (name == "KG1")   return m.kg1;
            if (name == "KG2")   return m.kg2;
            if (name == "KP")    return m.kp;
            if (name == "KVB")   return m.kvb;
            if (name == "VA")    return m.plateSlopeVoltage;
            if (name == "GGRID") return m.gridPerveance;
            if (name == "CGK")   return m.capGridCathode;
            if (name == "CGP")   return m.capGridPlate;
            if (name == "CPK")   return m.capPlateCathode;
        }
        else if (e.type == ElementType::VacuumDiode)
        {
            const auto m = rectifierModelOf (e);
            if (name == "PERV") return m.perveance;
        }

        FAIL ("no engine field for " << name);
        return 0.0;
    }

    /** Runs a sine through the sheet and returns every output sample. */
    std::vector<float> render (const Schematic& sheet, float amplitude)
    {
        auto result = buildCircuits (sheet, 48000.0, 1);
        INFO (result.error);
        REQUIRE (result.isValid());

        auto& circuit = *result.circuits[0];
        std::vector<float> out;

        for (int i = 0; i < 960; ++i)
        {
            const double phase = 2.0 * juce::MathConstants<double>::pi * 1000.0 * static_cast<double> (i) / 48000.0;
            out.push_back (circuit.process (amplitude * static_cast<float> (std::sin (phase))));
        }

        for (auto s : out)
            REQUIRE (std::isfinite (s));

        return out;
    }

    double largestDifference (const std::vector<float>& a, const std::vector<float>& b)
    {
        REQUIRE (a.size() == b.size());
        double most = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
            most = std::max (most, std::abs (static_cast<double> (a[i]) - b[i]));
        return most;
    }

    /** The diode clipper's diodes, all set to one model. */
    std::vector<int> setDiodes (Schematic& sheet, int modelIndex)
    {
        std::vector<int> ids;

        for (auto& e : sheet.getElements())
            if (e.type == ElementType::Diode)
            {
                e.modelIndex = modelIndex;
                e.unresolvedModelId.clear();
                ids.push_back (e.id);
            }

        REQUIRE (! ids.empty());
        return ids;
    }

    /** One stage for a BJT, JFET or MOSFET, which share their pin layout: the input straight
        on the base or gate, a collector or drain load to a 9 V supply, an emitter or source
        resistor to ground, the output at the collector or drain. */
    int threePinStage (Schematic& sheet, ElementType type)
    {
        const auto part = sheet.addElement (type, 30, 0);
        auto pin = [&sheet] (int id, int index) { return sheet.findElement (id)->getPinPosition (index); };

        const auto place = [&sheet] (ElementType t, juce::Point<int> onto, int pinIndex = 0, int orientation = 0)
        {
            const auto id = sheet.addElement (t, 0, 0);
            auto* e = sheet.findElement (id);
            e->orientation = orientation;
            const auto at = e->getPinPosition (pinIndex);
            e->x = onto.x - at.x;
            e->y = onto.y - at.y;
            return id;
        };

        const auto drain = pin (part, 0), gate = pin (part, 1), source = pin (part, 2);
        const bool bjt = type == ElementType::Transistor;
        const auto in = bjt ? drain : gate;
        const auto top = bjt ? gate : drain;

        place (ElementType::Input, in);
        place (ElementType::Output, top);

        const auto load = place (ElementType::Resistor, top, 1);
        sheet.findElement (load)->value = 4700.0;

        const auto supply = place (ElementType::VoltageSource, pin (load, 0), 0, 2);
        sheet.findElement (supply)->value = 9.0;
        place (ElementType::Ground, pin (supply, 1));

        const auto tail = place (ElementType::Resistor, source, 0);
        sheet.findElement (tail)->value = 1000.0;
        place (ElementType::Ground, pin (tail, 1));

        return part;
    }

    /** Everything of a kind inside a component. */
    template <typename Kind>
    std::vector<Kind*> allOf (juce::Component& root)
    {
        std::vector<Kind*> found;
        std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
        {
            for (auto* child : c.getChildren())
            {
                if (auto* k = dynamic_cast<Kind*> (child))
                    found.push_back (k);
                walk (*child);
            }
        };
        walk (root);
        return found;
    }
} // namespace

//==============================================================================
TEST_CASE ("The library covers semiconductors and vacuum tubes, and no macromodels", "[models]")
{
    for (int i = 0; i < numElementTypes; ++i)
    {
        const auto type = static_cast<ElementType> (i);
        INFO (getElementInfo (type).name);

        const bool covered = std::find (libraryTypes().begin(), libraryTypes().end(), type) != libraryTypes().end();
        CHECK (covered == supportsLibraryModels (type));
        CHECK (covered == ! getSpiceParameters (type).empty());
        CHECK ((int) getSpiceParameters (type).size() <= maxSpiceParameters);
    }

    for (const auto type : { ElementType::Triode, ElementType::Pentode, ElementType::VacuumDiode })
        CHECK (supportsLibraryModels (type));

    for (const auto type : { ElementType::OpAmp, ElementType::PowerAmp, ElementType::Resistor })
        CHECK (! supportsLibraryModels (type));

    // Each column's tooltip is a few words, with no full stop, and no factory value triggers
    // a soft-range warning on its active parameters.
    for (const auto type : libraryTypes())
    {
        for (const auto& p : getSpiceParameters (type))
        {
            const juce::String tip (p.tooltip);
            CHECK (tip.isNotEmpty());
            CHECK (! tip.endsWithChar ('.'));
            CHECK (tip.length() <= 90);
        }

        for (int i = 0; i < getFactoryModelCount (type); ++i)
        {
            const auto kind = getFactoryModelKind (type, i);
            const auto values = getFactorySpiceValues (type, i);
            for (const auto& p : getSpiceParameters (type))
            {
                if (! isParameterActiveForKind (type, kind, p.name))
                    continue;
                INFO (getModelName (type, i) << " " << p.name << " = " << values.at (p.name));
                CHECK (checkSpiceSoftRange (p, values.at (p.name)).isEmpty());
            }
        }
    }
}

TEST_CASE ("A library model's id is minted once, as author:name:hash", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    const auto id = makeUserModelId (juce::String::fromUTF8 ("Lucas Barraud"), "My BC549 | hot;");
    CHECK (id.startsWith ("lucas-barraud:my-bc549-hot:"));
    CHECK (id.fromLastOccurrenceOf (":", false, false).length() == 8);
    CHECK (! id.containsAnyOf ("|; "));
    CHECK (id == id.toLowerCase());
    CHECK (authorOfModelId (id) == "lucas-barraud");
    CHECK (makeUserModelId ({}, "x").startsWith ("anonymous:x:"));
    CHECK (makeUserModelId ("a", "x") != makeUserModelId ("a", "x"));

    // Made under the library's author when the model names none.
    library.setAuthor ("Ada");
    auto model = cardOf (ElementType::Transistor, "Hot 2N3904");
    model.author.clear();
    const auto made = library.add (model);
    REQUIRE (made.startsWith ("ada:hot-2n3904:"));
    CHECK (! made.startsWith ("celine:"));

    // Renamed, it is still the same id: every sheet naming it still finds it.
    auto renamed = *library.get (ElementType::Transistor, library.find (ElementType::Transistor, made));
    renamed.name = "Warm 2N3904";
    REQUIRE (library.update (renamed));
    CHECK (library.find (ElementType::Transistor, made) == 0);
    CHECK (getModelName (ElementType::Transistor, indexOf (ElementType::Transistor, made)) == "Warm 2N3904");

    // Refused: no name, a value out of range, a type with no card.
    CHECK (library.add (cardOf (ElementType::Diode, "  ")).isEmpty());
    CHECK (library.add (cardOf (ElementType::Diode, "Bad", {}, { { "IS", -1.0 } })).isEmpty());
    auto opamp = cardOf (ElementType::Diode, "OpAmp");
    opamp.type = ElementType::OpAmp;
    CHECK (library.add (opamp).isEmpty());
}

TEST_CASE ("The library is a file beside the settings, read back as it was written", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    CHECK (ModelLibrary::fileBeside (juce::File ("/tmp/x/Celine.settings")).getFileName() == "Celine models.xml");

    library.setAuthor ("Ada");
    const auto diode = library.add (cardOf (ElementType::Diode, "Soft Si", "celine:diode-1n4001", { { "N", 2.5 } }));
    const auto jfet = library.add (cardOf (ElementType::Jfet, "Hot J201", {}, { { "BETA", 3.0e-3 } }));
    REQUIRE (diode.isNotEmpty());
    REQUIRE (jfet.isNotEmpty());
    REQUIRE (scratch.file.existsAsFile());

    // A fresh start on the same file: the same models, ids, values and author.
    library.resetForTesting (scratch.file);
    CHECK (library.getAuthor() == "Ada");
    REQUIRE (library.getLibraryModels (ElementType::Diode).size() == 1);
    const auto back = library.getLibraryModels (ElementType::Diode).front();
    CHECK (back.id == diode);
    CHECK (back.name == "Soft Si");
    CHECK (back.kind == "Silicon");
    CHECK (back.parameters.at ("N") == Catch::Approx (2.5));
    CHECK (library.find (ElementType::Jfet, jfet) == 0);

    // Taken out: gone from the file, kept as a sheet's model while the process runs.
    REQUIRE (library.remove (ElementType::Diode, diode));
    CHECK (library.getLibraryModels (ElementType::Diode).empty());
    CHECK (library.getSheetModels (ElementType::Diode).size() == 1);
    CHECK (findModelById (ElementType::Diode, diode) >= 0);

    library.resetForTesting (scratch.file);
    CHECK (library.find (ElementType::Diode, diode) == -1);
    CHECK (library.find (ElementType::Jfet, jfet) == 0);

    // Another instance saves a model: refreshing merges it in, the slots already here kept.
    const int jfetSlot = library.find (ElementType::Jfet, jfet);
    auto fromOther = cardOf (ElementType::Mosfet, "Other's");
    fromOther.id = "bob:others:12345678";

    auto onDisk = juce::ValueTree::fromXml (*juce::XmlDocument::parse (scratch.file));
    onDisk.appendChild (fromOther.toValueTree(), nullptr);
    REQUIRE (onDisk.createXml()->writeTo (scratch.file));

    library.refreshFromDisk();
    CHECK (library.find (ElementType::Mosfet, fromOther.id) == 0);
    CHECK (library.getOrigin (ElementType::Mosfet, 0) == ModelLibrary::Origin::library);
    CHECK (library.find (ElementType::Jfet, jfet) == jfetSlot);
}

TEST_CASE ("A library model is named, grouped and drawn like a factory one", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    const auto pnp = library.add (cardOf (ElementType::Transistor, "My PNP", "celine:bjt-2n3906"));
    const auto zener = library.add (cardOf (ElementType::Diode, "My Zener", "celine:zener-5v1"));
    const int pnpIndex = indexOf (ElementType::Transistor, pnp);
    const int zenerIndex = indexOf (ElementType::Diode, zener);

    CHECK (isUserModelIndex (ElementType::Transistor, pnpIndex));
    CHECK (! isUserModelIndex (ElementType::Transistor, 0));
    CHECK (getModelId (ElementType::Transistor, pnpIndex) == pnp);
    CHECK (getModelName (ElementType::Transistor, pnpIndex) == "My PNP");
    CHECK (getModelAuthor (ElementType::Transistor, pnpIndex) == "Tester");
    CHECK (getModelAuthor (ElementType::Transistor, 0) == juce::String::fromUTF8 ("Céline"));

    // Polarity and symbol from the base's group, never the name.
    CHECK (getModelGroup (ElementType::Transistor, pnpIndex) == "PNP");
    CHECK (isReversePolarity (ElementType::Transistor, pnpIndex));
    CHECK (getModelGroup (ElementType::Diode, zenerIndex) == "Zener");
    CHECK (transistorModelOf ([&] { Element e; e.type = ElementType::Transistor; e.modelIndex = pnpIndex; return e; }()).polarity
           == Circuit::BjtModel::Polarity::PNP);

    // The factory's list stays the factory's.
    CHECK (! getModelChoices (ElementType::Transistor).contains ("My PNP"));

    // The inspector offers it under Library, after the factory's groups.
    Celine::ElementInspector inspector;
    inspector.setSize (Celine::Theme::inspectorWidth, 900);
    Element part;
    part.id = 1;
    part.type = ElementType::Transistor;
    inspector.setElement (&part);

    juce::ComboBox* modelBox = nullptr;
    for (auto* box : allOf<juce::ComboBox> (inspector))
        if (box->isVisible() && box->indexOfItemId (pnpIndex + 1) >= 0)
            modelBox = box;

    REQUIRE (modelBox != nullptr);
    CHECK (modelBox->getItemText (modelBox->indexOfItemId (pnpIndex + 1)) == "My PNP");

    modelBox->setSelectedId (pnpIndex + 1, juce::sendNotificationSync);
    CHECK (part.modelIndex == pnpIndex);
}

TEST_CASE ("Every factory model duplicated is that model to the bit", "[models]")
{
    ScratchLibrary scratch;

    const auto same = [] (double a, double b) { return juce::exactlyEqual (a, b); };

    for (const auto type : libraryTypes())
        for (int i = 0; i < getFactoryModelCount (type); ++i)
        {
            INFO (getModelName (type, i));
            const auto copy = UserModel::duplicateOf (type, i);
            CHECK (copy.name == getModelName (type, i) + " copy");
            CHECK (copy.kind == getFactoryModelKind (type, i));
            CHECK (copy.findInvalidValue() == nullptr);

            if (type == ElementType::Diode)
            {
                const auto a = diodeModelFor (i), b = diodeModelFrom (copy.parameters, copy.kind);
                CHECK (same (a.saturationCurrent, b.saturationCurrent));
                CHECK (same (a.emissionCoefficient, b.emissionCoefficient));
                CHECK (same (a.thermalVoltage, b.thermalVoltage));
                CHECK (same (a.breakdownVoltage, b.breakdownVoltage));
                CHECK (same (a.breakdownCurrent, b.breakdownCurrent));
                CHECK (same (a.breakdownEmission, b.breakdownEmission));
                CHECK (same (a.seriesResistance, b.seriesResistance));
                CHECK (same (a.guardRingSaturationCurrent, b.guardRingSaturationCurrent));
                CHECK (same (a.guardRingEmission, b.guardRingEmission));
                CHECK (same (a.junctionCapacitance, b.junctionCapacitance));
                CHECK (same (a.transitTime, b.transitTime));
            }
            else if (type == ElementType::Transistor)
            {
                const auto a = transistorModelFor (i), b = transistorModelFrom (copy.parameters, copy.kind);
                CHECK (a.polarity == b.polarity);
                CHECK (a.darlington == b.darlington);
                CHECK (same (a.saturationCurrent, b.saturationCurrent));
                CHECK (same (a.forwardBeta, b.forwardBeta));
                CHECK (same (a.reverseBeta, b.reverseBeta));
                CHECK (same (a.forwardEmission, b.forwardEmission));
                CHECK (same (a.reverseEmission, b.reverseEmission));
                CHECK (same (a.thermalVoltage, b.thermalVoltage));
                CHECK (same (a.baseEmitterLeakage, b.baseEmitterLeakage));
                CHECK (same (a.baseEmitterLeakageEmission, b.baseEmitterLeakageEmission));
                CHECK (same (a.baseCollectorLeakage, b.baseCollectorLeakage));
                CHECK (same (a.baseCollectorLeakageEmission, b.baseCollectorLeakageEmission));
                CHECK (same (a.capBaseEmitter, b.capBaseEmitter));
                CHECK (same (a.capBaseCollector, b.capBaseCollector));
                CHECK (same (a.forwardEarlyVoltage, b.forwardEarlyVoltage));
                CHECK (same (a.forwardKneeCurrent, b.forwardKneeCurrent));
            }
            else if (type == ElementType::Jfet)
            {
                const auto a = jfetModelFor (i), b = jfetModelFrom (copy.parameters, copy.kind);
                CHECK (a.channel == b.channel);
                CHECK (same (a.threshold, b.threshold));
                CHECK (same (a.beta, b.beta));
                CHECK (same (a.lambda, b.lambda));
                CHECK (same (a.gateSaturationCurrent, b.gateSaturationCurrent));
                CHECK (same (a.gateEmission, b.gateEmission));
                CHECK (same (a.thermalVoltage, b.thermalVoltage));
                CHECK (same (a.capGateSource, b.capGateSource));
                CHECK (same (a.capGateDrain, b.capGateDrain));
            }
            else if (type == ElementType::Mosfet)
            {
                const auto a = mosfetModelFor (i), b = mosfetModelFrom (copy.parameters, copy.kind);
                CHECK (a.channel == b.channel);
                CHECK (same (a.threshold, b.threshold));
                CHECK (same (a.transconductance, b.transconductance));
                CHECK (same (a.subthresholdSlope, b.subthresholdSlope));
                CHECK (same (a.lambda, b.lambda));
                CHECK (same (a.sourceResistance, b.sourceResistance));
                CHECK (same (a.thermalVoltage, b.thermalVoltage));
                CHECK (same (a.bodyDiodeSaturationCurrent, b.bodyDiodeSaturationCurrent));
                CHECK (same (a.bodyDiodeEmission, b.bodyDiodeEmission));
                CHECK (same (a.capGateSource, b.capGateSource));
                CHECK (same (a.capGateDrain, b.capGateDrain));
            }
        }

    // So a stage built on a duplicate plays as the factory part does, to the bit.
    for (const auto type : { ElementType::Transistor, ElementType::Jfet, ElementType::Mosfet })
    {
        INFO (getElementInfo (type).name);
        Schematic stage;
        const auto part = threePinStage (stage, type);
        const auto shipped = render (stage, 0.5f);

        const auto id = ModelLibrary::instance().add (cardOf (type, "Twin"));
        stage.findElement (part)->modelIndex = indexOf (type, id);
        CHECK (largestDifference (render (stage, 0.5f), shipped) == 0.0);
    }
}

TEST_CASE ("A model of one's own needs no factory model: its kind and its card are all of it", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    // Nothing but a name: every value its default, the kind the type's first.
    UserModel bare;
    bare.type = ElementType::Transistor;
    bare.name = "Textbook";
    const auto id = library.add (bare);
    REQUIRE (id.isNotEmpty());

    const auto made = library.getLibraryModels (ElementType::Transistor).front();
    CHECK (made.kind == "NPN");
    CHECK (made.parameters.empty());

    Element e;
    e.type = ElementType::Transistor;
    e.modelIndex = indexOf (ElementType::Transistor, id);
    const auto m = transistorModelOf (e);
    CHECK (m.saturationCurrent == Catch::Approx (1.0e-16));
    CHECK (m.forwardBeta == Catch::Approx (100.0));
    CHECK (! m.darlington);

    // The kind is polarity and pair; changing it in the library changes the part.
    auto edited = made;
    edited.kind = "PNP Darlington";
    REQUIRE (library.update (edited));
    CHECK (transistorModelOf (e).polarity == Circuit::BjtModel::Polarity::PNP);
    CHECK (transistorModelOf (e).darlington);
    CHECK (isReversePolarity (ElementType::Transistor, e.modelIndex));
    CHECK (getModelGroup (ElementType::Transistor, e.modelIndex) == "PNP Darlington");

    // A diode's kind is its symbol: a Zener's is the Zener's, whatever its numbers.
    UserModel zener;
    zener.type = ElementType::Diode;
    zener.name = "Mine";
    zener.kind = "Zener";
    zener.parameters["BV"] = 6.2;
    const auto zenerId = library.add (zener);
    CHECK (getModelGroup (ElementType::Diode, indexOf (ElementType::Diode, zenerId)) == "Zener");

    // A kind the type has not is its first.
    UserModel odd;
    odd.type = ElementType::Jfet;
    odd.name = "Odd";
    odd.kind = "NPN";
    library.add (odd);
    CHECK (library.getLibraryModels (ElementType::Jfet).front().kind == "N-channel");

    // Every type's kinds include each factory model's.
    for (const auto type : libraryTypes())
        for (int i = 0; i < getFactoryModelCount (type); ++i)
            CHECK (getModelKinds (type).contains (getFactoryModelKind (type, i)));
}

TEST_CASE ("A library model's values reach the engine", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    // Each value lands on its own field.
    for (const auto type : libraryTypes())
    {
        SpiceValues values;
        for (const auto& p : getSpiceParameters (type))
            values[p.name] = p.range == SpiceRange::any ? -1.234 : 0.4321;

        const auto id = library.add (cardOf (type, "Distinct", {}, values));
        REQUIRE (id.isNotEmpty());

        Element e;
        e.type = type;
        e.modelIndex = indexOf (type, id);

        for (const auto& p : getSpiceParameters (type))
        {
            INFO (getElementInfo (type).name << " " << p.name);
            CHECK (engineField (e, p.name) == Catch::Approx (values.at (p.name)));
        }
    }

    // The clipper: a library model on the 1N4148's figures is the 1N4148 to the bit, and a
    // larger IS clips lower.
    Schematic sheet;
    Examples::load (sheet, 0);
    const auto shipped = render (sheet, 2.0f);

    const auto same = library.add (cardOf (ElementType::Diode, "Like 1N4148"));
    setDiodes (sheet, indexOf (ElementType::Diode, same));
    CHECK (largestDifference (render (sheet, 2.0f), shipped) == 0.0);

    const auto leaky = library.add (cardOf (ElementType::Diode, "Leaky", {}, { { "IS", diodeModelFor (0).saturationCurrent * 100.0 } }));
    setDiodes (sheet, indexOf (ElementType::Diode, leaky));
    const auto lower = render (sheet, 2.0f);
    CHECK (largestDifference (lower, shipped) > 0.01);
    CHECK (*std::max_element (lower.begin(), lower.end()) < *std::max_element (shipped.begin(), shipped.end()));

    // An edit in the library is heard at the next build.
    auto edited = library.getLibraryModels (ElementType::Diode).back();
    REQUIRE (edited.id == leaky);
    edited.parameters["IS"] = diodeModelFor (0).saturationCurrent;
    REQUIRE (library.update (edited));
    CHECK (largestDifference (render (sheet, 2.0f), shipped) == 0.0);

    // A BJT, a JFET and a MOSFET stage each move with the parameter that sets their current.
    struct Case
    {
        ElementType type;
        const char* parameter;
        double factor;
        float drive;
    };

    for (const auto& c : { Case { ElementType::Transistor, "IS", 10.0, 0.8f },
                           Case { ElementType::Jfet, "BETA", 2.0, 0.3f },
                           Case { ElementType::Mosfet, "KP", 2.0, 4.0f } })
    {
        INFO (getElementInfo (c.type).name << " " << c.parameter);

        Schematic stage;
        const auto part = threePinStage (stage, c.type);
        const auto before = render (stage, c.drive);

        const auto base = getFactorySpiceValues (c.type, 0);
        const auto id = library.add (cardOf (c.type, "Scaled", {}, { { c.parameter, base.at (c.parameter) * c.factor } }));
        stage.findElement (part)->modelIndex = indexOf (c.type, id);

        CHECK (largestDifference (render (stage, c.drive), before) > 1.0e-3);
    }
}

TEST_CASE ("Sheets carry their library models, and build from them where the library lacks them", "[models][document]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    Schematic sheet;
    Examples::load (sheet, 0);
    const auto id = library.add (cardOf (ElementType::Diode, "Leaky", {}, { { "IS", 1.0e-6 } }));
    const auto diodes = setDiodes (sheet, indexOf (ElementType::Diode, id));
    const auto heard = render (sheet, 2.0f);

    // Saved: the model once, however many parts use it, after the wires.
    const auto tree = sheet.toValueTree();
    const auto models = tree.getChildWithName ("MODELS");
    REQUIRE (models.isValid());
    CHECK (models.getNumChildren() == 1);
    CHECK (models.getChild (0).getProperty ("id").toString() == id);
    CHECK (tree.indexOf (models) == tree.getNumChildren() - 1);
    CHECK (sheet.getUserModelIds() == juce::StringArray { id });

    // Through XML, onto a machine whose library has never heard of it.
    const auto xml = tree.createXml();
    REQUIRE (xml != nullptr);
    const auto text = xml->toString();
    scratch.moveToAnotherMachine();

    Schematic opened;
    opened.restoreFromValueTree (juce::ValueTree::fromXml (text));
    CHECK (opened.takeLoadWarnings().isEmpty());

    const auto notes = opened.takeLoadNotes();
    REQUIRE (notes.size() == 1);
    CHECK (notes[0].contains ("Leaky"));

    for (const auto diodeId : diodes)
    {
        const auto* e = opened.findElement (diodeId);
        REQUIRE (e != nullptr);
        CHECK (e->unresolvedModelId.isEmpty());
        CHECK (getModelId (e->type, e->modelIndex) == id);
    }

    CHECK (largestDifference (render (opened, 2.0f), heard) == 0.0);

    // A sheet model: not in the library, and nothing written to its file.
    const int slot = library.find (ElementType::Diode, id);
    CHECK (library.getOrigin (ElementType::Diode, slot) == ModelLibrary::Origin::sheet);
    CHECK (library.getLibraryModels (ElementType::Diode).empty());

    // Saved again, it still carries it; loaded again, it is said once more and found in the
    // same slot.
    const auto again = opened.toValueTree();
    CHECK (again.getChildWithName ("MODELS").getNumChildren() == 1);
    Schematic twice;
    twice.restoreFromValueTree (again);
    CHECK (library.find (ElementType::Diode, id) == slot);
    CHECK (twice.takeLoadNotes().size() == 1);

    // Kept: in the library, and the sheet says nothing more about it.
    REQUIRE (library.keep (ElementType::Diode, id));
    CHECK (library.getOrigin (ElementType::Diode, slot) == ModelLibrary::Origin::library);
    Schematic kept;
    kept.restoreFromValueTree (again);
    CHECK (kept.takeLoadNotes().isEmpty());
}

TEST_CASE ("A sheet plays from its own snapshot when the library version differs", "[models][document]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    Schematic sheet;
    Examples::load (sheet, 0);
    const auto id = library.add (cardOf (ElementType::Diode, "Edited later"));
    setDiodes (sheet, indexOf (ElementType::Diode, id));
    const auto saved = sheet.toValueTree();
    const auto asSaved = render (sheet, 2.0f);

    auto model = library.getLibraryModels (ElementType::Diode).front();
    const double savedIs = model.parameters.at ("IS");
    model.parameters["IS"] *= 100.0;
    REQUIRE (library.update (model));

    Schematic opened;
    opened.restoreFromValueTree (saved);
    const auto notes = opened.takeLoadNotes();
    CHECK (notes.size() == 1);
    CHECK (notes[0].contains ("differ from your library"));
    CHECK (notes[0].contains ("add it as a new model"));
    CHECK (! notes[0].contains ("update it"));
    CHECK (largestDifference (render (opened, 2.0f), asSaved) < 1.0e-6);

    // And the next save preserves the sheet's snapshot values.
    CHECK (static_cast<double> (opened.toValueTree().getChildWithName ("MODELS").getChild (0)
                                    .getChildWithName ("SPICE").getProperty ("IS"))
           == Catch::Approx (savedIs));
}

TEST_CASE ("A sheet carrying an identical model under a different id stays on its own sheet snapshot", "[models][document]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    auto card = cardOf (ElementType::Diode, "BZX55C3V9 2");
    const auto libId = library.add (card);
    REQUIRE (libId.isNotEmpty());

    // Sheet saved with the exact same name, kind, and parameters, but another random id.
    auto fromSheet = card;
    fromSheet.id = "other:bzx55c3v9-2:deadbeef";

    Schematic sheet;
    Examples::load (sheet, 0);
    auto tree = sheet.toValueTree();

    juce::ValueTree models ("MODELS");
    models.appendChild (fromSheet.toValueTree(), nullptr);
    tree.appendChild (models, nullptr);

    for (auto child : tree)
        if (child.hasType ("ELEMENT") && static_cast<int> (child.getProperty ("type", -1)) == static_cast<int> (ElementType::Diode))
            child.setProperty ("modelId", fromSheet.id, nullptr);

    Schematic opened;
    opened.restoreFromValueTree (tree);
    CHECK (opened.getUserModelIds().contains (fromSheet.id));
    CHECK (! opened.getUserModelIds().contains (libId));
}

TEST_CASE ("A cross-author identical model stays on its own sheet snapshot (no id ping-pong)", "[models][document]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    auto aliceCard = cardOf (ElementType::Diode, "1N4148 custom");
    aliceCard.author = "alice";
    const auto aliceId = library.add (aliceCard);
    REQUIRE (aliceId.isNotEmpty());

    auto bobCard = aliceCard;
    bobCard.author = "bob";
    bobCard.id = "bob:1n4148-custom:11223344";

    const int slot = library.carry (bobCard);
    REQUIRE (slot >= 0);
    CHECK (library.getOrigin (ElementType::Diode, slot) == ModelLibrary::Origin::sheet);
    CHECK (library.get (ElementType::Diode, slot)->id == bobCard.id);
}

TEST_CASE ("contentHash is canonical across XML round-trips, -0.0, and omitted defaults", "[models]")
{
    auto a = cardOf (ElementType::Diode, "HashTest");
    a.id = "alice:hashtest:12345678";
    a.parameters["RS"] = 0.0;
    a.parameters["IS"] = 2.521573928172635e-9;

    auto b = a;
    b.parameters.erase ("RS"); // omitted default
    CHECK (a.contentHash() == b.contentHash());

    auto c = a;
    c.parameters["RS"] = -0.0;
    CHECK (a.contentHash() == c.contentHash());

    // Round-trip through real XML text.
    const auto xmlText = a.toValueTree().createXml()->toString();
    const auto parsedXml = juce::XmlDocument::parse (xmlText);
    REQUIRE (parsedXml != nullptr);
    UserModel roundTripped;
    REQUIRE (UserModel::fromValueTree (juce::ValueTree::fromXml (*parsedXml), roundTripped));
    CHECK (a.contentHash() == roundTripped.contentHash());
}

TEST_CASE ("3-way merge-on-save preserves concurrent edits and respects deletions", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    auto m1 = cardOf (ElementType::Diode, "Model 1");
    auto m2 = cardOf (ElementType::Diode, "Model 2");
    const auto id1 = library.add (m1);
    const auto id2 = library.add (m2);
    REQUIRE (id1.isNotEmpty());
    REQUIRE (id2.isNotEmpty());

    // Simulate another instance editing Model 1 (IS *= 10) and deleting Model 2 on disk.
    auto diskTree = juce::ValueTree::fromXml (*juce::XmlDocument::parse (scratch.file));
    for (int i = diskTree.getNumChildren() - 1; i >= 0; --i)
    {
        auto child = diskTree.getChild (i);
        const auto id = child.getProperty ("id").toString();
        if (id == id1)
        {
            auto spice = child.getChildWithName ("SPICE");
            spice.setProperty ("IS", static_cast<double> (spice.getProperty ("IS")) * 10.0, nullptr);
        }
        else if (id == id2)
        {
            diskTree.removeChild (i, nullptr);
        }
    }
    REQUIRE (diskTree.createXml()->writeTo (scratch.file));

    // Instance A adds Model 3 without calling refreshFromDisk() first.
    const auto id3 = library.add (cardOf (ElementType::Diode, "Model 3"));
    REQUIRE (id3.isNotEmpty());

    // Verify disk and memory: Model 1 has B's edit, Model 2 stays deleted, Model 3 is added.
    const int s1 = library.findLibrarySlot (ElementType::Diode, id1);
    REQUIRE (s1 >= 0);
    CHECK (library.get (ElementType::Diode, s1)->parameters.at ("IS")
           == Catch::Approx (m1.parameters.at ("IS") * 10.0));
    CHECK (library.findLibrarySlot (ElementType::Diode, id2) == -1);
    CHECK (library.findLibrarySlot (ElementType::Diode, id3) >= 0);
}

TEST_CASE ("keepSlot refuses to overwrite an existing library model while addCopyFromSheetSlot adds a separate copy", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    auto libCard = cardOf (ElementType::Diode, "Shared");
    libCard.parameters["IS"] = 5.0e-9;
    const auto id = library.add (libCard);

    auto sheetCard = libCard;
    sheetCard.id = id;
    sheetCard.parameters["IS"] = 2.0e-9;
    const int sheetSlot = library.carry (sheetCard);
    REQUIRE (sheetSlot >= 0);
    CHECK (library.differsFromLibrary (ElementType::Diode, sheetSlot));

    // Must not silently overwrite the active library entry.
    CHECK (! library.keepSlot (ElementType::Diode, sheetSlot));
    CHECK (library.get (ElementType::Diode, library.findLibrarySlot (ElementType::Diode, id))->parameters.at ("IS")
           == Catch::Approx (5.0e-9));

    // Adding from the sheet slot creates a separate model under a unique name and leaves both intact.
    const auto copyId = library.addCopyFromSheetSlot (ElementType::Diode, sheetSlot);
    REQUIRE (copyId.isNotEmpty());
    CHECK (copyId != id);
    const int copySlot = library.findLibrarySlot (ElementType::Diode, copyId);
    REQUIRE (copySlot >= 0);
    CHECK (library.get (ElementType::Diode, copySlot)->name == "Shared copy");
    CHECK (library.get (ElementType::Diode, copySlot)->parameters.at ("IS") == Catch::Approx (2.0e-9));
    CHECK (library.get (ElementType::Diode, library.findLibrarySlot (ElementType::Diode, id))->parameters.at ("IS")
           == Catch::Approx (5.0e-9));

    // Once the original library model is removed, keepSlot can promote the exact snapshot.
    REQUIRE (library.remove (ElementType::Diode, id));
    REQUIRE (library.keepSlot (ElementType::Diode, sheetSlot));

    const int promoted = library.findLibrarySlot (ElementType::Diode, id);
    REQUIRE (promoted == sheetSlot);
    CHECK (library.get (ElementType::Diode, promoted)->parameters.at ("IS") == Catch::Approx (2.0e-9));
}

TEST_CASE ("ModelLibraryPanel addFromSheetSlot adds differing snapshot as a new model and notifies host", "[models][ui]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    auto libCard = cardOf (ElementType::Diode, "Clipper");
    libCard.parameters["BV"] = 10.07;
    const auto id = library.add (libCard);

    auto sheetCard = libCard;
    sheetCard.id = id;
    sheetCard.parameters["BV"] = 10.08;
    const int sheetSlot = library.carry (sheetCard);
    REQUIRE (sheetSlot >= 0);

    Celine::ModelLibraryPanel panel;
    int callbackSlot = -1;
    juce::String callbackNewId;
    panel.onSheetModelAdded = [&] (ElementType type, int slot, const juce::String& newId)
    {
        CHECK (type == ElementType::Diode);
        callbackSlot = slot;
        callbackNewId = newId;
    };

    REQUIRE (panel.addFromSheetSlot (sheetSlot));
    CHECK (callbackSlot == sheetSlot);
    REQUIRE (callbackNewId.isNotEmpty());
    CHECK (callbackNewId != id);
    CHECK (library.getLibraryModels (ElementType::Diode).size() == 2);
    CHECK (library.get (ElementType::Diode, library.findLibrarySlot (ElementType::Diode, id))->parameters.at ("BV")
           == Catch::Approx (10.07));
    CHECK (library.get (ElementType::Diode, library.findLibrarySlot (ElementType::Diode, callbackNewId))->parameters.at ("BV")
           == Catch::Approx (10.08));
}

TEST_CASE ("parseSpiceModelCard handles PCHAN VDMOS, commas, spacing, comments, and preserves silicon BV", "[models]")
{
    UserModel parsed;
    juce::StringArray ignored;
    juce::String error;

    // LTspice P-channel VDMOS with bare `pchan`, header text, and `$` comment.
    const juce::String vdmos =
        "Datasheet excerpt\n"
        ".model IRF9540 VDMOS(pchan Rg=3 Vto=-3.4 KP =2.1 lambda=0.01) $ power FET\n";
    REQUIRE (parseSpiceModelCard (vdmos, parsed, ignored, error));
    CHECK (parsed.type == ElementType::Mosfet);
    CHECK (parsed.kind == "P-channel");
    CHECK (parsed.parameters.at ("VTO") == Catch::Approx (-3.4));
    CHECK (parsed.parameters.at ("KP") == Catch::Approx (2.1));
    CHECK (parsed.parameters.at ("LAMBDA") == Catch::Approx (0.01));
    CHECK (ignored.contains ("RG"));

    // Comma-separated rectifier diode with BV must stay Silicon (not Zener).
    const juce::String diode = ".model 1N4148 D(IS=2.52157e-9, RS=0.568, N=1.752, BV=100, IBV=100u, TT=5.76n)";
    REQUIRE (parseSpiceModelCard (diode, parsed, ignored, error));
    CHECK (parsed.type == ElementType::Diode);
    CHECK (parsed.kind == "Silicon");
    CHECK (parsed.parameters.at ("IS") == Catch::Approx (2.52157e-9));
    CHECK (parsed.parameters.at ("TT") == Catch::Approx (5.76e-9));
    CHECK (parsed.parameters.at ("IBV") == Catch::Approx (1.0e-4));
}

TEST_CASE ("Pasting a SPICE card in BASIC view preserves all hidden parameters and full precision across toggles", "[models][ui]")
{
    ScratchLibrary scratch;
    Celine::ModelLibraryPanel panel;
    REQUIRE (! panel.isShowingAllParameters());

    const juce::String bjt =
        ".model 2N3904X NPN(IS=6.7341234e-15 BF=416.4 BR=0.7371 NF=1.012 VAF=74.03 "
        "IKF=0.06678 ISE=6.734e-15 NE=1.259 CJE=4.493p CJC=3.638p)";
    REQUIRE (panel.pasteSpiceCard (bjt));
    CHECK (panel.getShownType() == ElementType::Transistor);

    // Toggle BASIC -> ALL -> BASIC: draft must remain intact.
    panel.setShowAllParameters (true);
    CHECK (panel.getNewName().getText() == "2N3904X");
    panel.setShowAllParameters (false);
    CHECK (panel.getNewName().getText() == "2N3904X");

    REQUIRE (panel.addNewModel());
    const auto saved = ModelLibrary::instance().getLibraryModels (ElementType::Transistor);
    REQUIRE (saved.size() == 1);
    // Exact pasted precision on visible IS and hidden BR / NF / IKF / NE.
    CHECK (saved[0].parameters.at ("IS") == Catch::Approx (6.7341234e-15).epsilon (1e-12));
    CHECK (saved[0].parameters.at ("BR") == Catch::Approx (0.7371));
    CHECK (saved[0].parameters.at ("NF") == Catch::Approx (1.012));
    CHECK (saved[0].parameters.at ("IKF") == Catch::Approx (0.06678));
    CHECK (saved[0].parameters.at ("NE") == Catch::Approx (1.259));
}

TEST_CASE ("uniqueCopyName numbers repeated duplicates cleanly", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    auto base = cardOf (ElementType::Diode, "Foo");
    REQUIRE (library.add (base).isNotEmpty());
    CHECK (library.uniqueCopyName (ElementType::Diode, "Foo") == "Foo copy");

    base.name = "Foo copy";
    REQUIRE (library.add (base).isNotEmpty());
    CHECK (library.uniqueCopyName (ElementType::Diode, "Foo copy") == "Foo copy 2");

    base.name = "Foo copy 2";
    REQUIRE (library.add (base).isNotEmpty());
    CHECK (library.uniqueCopyName (ElementType::Diode, "Foo copy 2 copy") == "Foo copy 3");
    CHECK (library.uniqueCopyName (ElementType::Diode, "Foo copy2") == "Foo copy2 copy");
}

TEST_CASE ("3-way merge-on-save preserves model order on disk when editing an earlier entry", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    const auto id1 = library.add (cardOf (ElementType::Diode, "First"));
    const auto id2 = library.add (cardOf (ElementType::Diode, "Second"));
    const auto id3 = library.add (cardOf (ElementType::Diode, "Third"));

    auto edited = *library.get (ElementType::Diode, library.findLibrarySlot (ElementType::Diode, id1));
    edited.parameters["N"] = 2.1;
    REQUIRE (library.update (edited));

    // Reloading from disk must keep creation order: First, Second, Third.
    library.resetForTesting (scratch.file);
    const auto reloaded = library.getLibraryModels (ElementType::Diode);
    REQUIRE (reloaded.size() == 3);
    CHECK (reloaded[0].id == id1);
    CHECK (reloaded[0].parameters.at ("N") == Catch::Approx (2.1));
    CHECK (reloaded[1].id == id2);
    CHECK (reloaded[2].id == id3);
}

TEST_CASE ("keepSlot and keep refuse invalid out-of-range sheet models and relink matching library entries", "[models][ui]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    // 1. Out-of-range carried model cannot be promoted into the permanent library.
    auto bad = cardOf (ElementType::Diode, "Corrupt");
    bad.id = "alice:corrupt:12345678";
    bad.parameters["N"] = -2.0;
    const int badSlot = library.carry (bad);
    REQUIRE (badSlot >= 0);
    CHECK (! library.keepSlot (ElementType::Diode, badSlot));
    CHECK (! library.keep (ElementType::Diode, bad.id));
    CHECK (library.getLibraryModels (ElementType::Diode).empty());

    // 2. Snapshot that later converges to match the library slot relinks cleanly via keepSlot.
    auto libCard = cardOf (ElementType::Diode, "Clipper");
    libCard.parameters["BV"] = 10.07;
    const auto id = library.add (libCard);

    auto sheetCard = libCard;
    sheetCard.id = id;
    sheetCard.parameters["BV"] = 10.08;
    const int sheetSlot = library.carry (sheetCard);
    REQUIRE (sheetSlot >= 0);
    REQUIRE (library.differsFromLibrary (ElementType::Diode, sheetSlot));

    // Edit the library model so it now matches the sheet snapshot's values.
    auto updated = *library.get (ElementType::Diode, library.findLibrarySlot (ElementType::Diode, id));
    updated.parameters["BV"] = 10.08;
    REQUIRE (library.update (updated));
    CHECK (! library.differsFromLibrary (ElementType::Diode, sheetSlot));

    Celine::ModelLibraryPanel panel;
    int relinkedSlot = -1;
    juce::String relinkedId;
    panel.onSheetModelAdded = [&] (ElementType type, int slot, const juce::String& newId)
    {
        CHECK (type == ElementType::Diode);
        relinkedSlot = slot;
        relinkedId = newId;
    };

    REQUIRE (panel.keepSlot (sheetSlot));
    CHECK (relinkedSlot == sheetSlot);
    CHECK (relinkedId == id);
    CHECK (library.getLibraryModels (ElementType::Diode).size() == 1);
}

TEST_CASE ("Editing a library parameter does not destroy and rebuild rows on refresh", "[models][ui]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    const auto id = library.add (cardOf (ElementType::Transistor, "Steady"));
    Celine::ModelLibraryPanel panel;
    panel.showType (ElementType::Transistor);

    auto* bfBefore = panel.getLibraryField (id, "BF");
    auto* vafBefore = panel.getLibraryField (id, "VAF");
    REQUIRE (bfBefore != nullptr);
    REQUIRE (vafBefore != nullptr);

    bfBefore->setText ("333");
    panel.commitLibraryField (id, "BF");
    panel.refresh();

    // Exact same TextEditor instances survive refresh so focus in a neighbour cell is kept.
    CHECK (panel.getLibraryField (id, "BF") == bfBefore);
    CHECK (panel.getLibraryField (id, "VAF") == vafBefore);
    CHECK (library.getLibraryModels (ElementType::Transistor).front().parameters.at ("BF") == Catch::Approx (333.0));
}

TEST_CASE ("NewRow preserves manual edits to non-BASIC parameters across BASIC/ALL toggles", "[models][ui]")
{
    ScratchLibrary scratch;
    Celine::ModelLibraryPanel panel;
    panel.showType (ElementType::Transistor);
    panel.setShowAllParameters (true);

    // 1. Manually typed non-BASIC parameter survives ALL -> BASIC -> ADD.
    panel.getNewName().setText ("ManualBJT");
    auto* br = panel.getNewValueField ("BR");
    REQUIRE (br != nullptr);
    br->setText ("3.5");

    panel.setShowAllParameters (false);
    REQUIRE (panel.addNewModel());
    auto saved = ModelLibrary::instance().getLibraryModels (ElementType::Transistor);
    REQUIRE (saved.size() == 1);
    CHECK (saved[0].parameters.at ("BR") == Catch::Approx (3.5));

    // 2. Manual override of a pasted non-BASIC parameter is not reverted by ALL -> BASIC -> ALL.
    panel.setShowAllParameters (true);
    REQUIRE (panel.pasteSpiceCard (".model EditedPaste NPN(BF=250 BR=0.75)"));
    auto* brPaste = panel.getNewValueField ("BR");
    REQUIRE (brPaste != nullptr);
    brPaste->setText ("2.25");

    panel.setShowAllParameters (false);
    panel.setShowAllParameters (true);
    auto* brAfter = panel.getNewValueField ("BR");
    REQUIRE (brAfter != nullptr);
    CHECK (brAfter->getText() == "2.25");

    REQUIRE (panel.addNewModel());
    saved = ModelLibrary::instance().getLibraryModels (ElementType::Transistor);
    REQUIRE (saved.size() == 2);
    CHECK (saved[1].parameters.at ("BR") == Catch::Approx (2.25));
}

TEST_CASE ("A sheet mixing two different snapshots with the same modelId round-trips both parts cleanly via modelHash", "[models][document]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    auto libCard = cardOf (ElementType::Diode, "Mixed");
    libCard.parameters["BV"] = 10.07;
    const auto id = library.add (libCard);
    REQUIRE (id.isNotEmpty());
    const int libSlot = library.findLibrarySlot (ElementType::Diode, id);
    REQUIRE (libSlot >= 0);

    auto sheetCard = libCard;
    sheetCard.id = id;
    sheetCard.parameters["BV"] = 10.08;
    const int sheetSlot = library.carry (sheetCard);
    REQUIRE (sheetSlot >= 0);
    REQUIRE (sheetSlot != libSlot);

    // Build a sheet with at least two diodes: first on the sheet snapshot (10.08),
    // second on the library slot (10.07) — both sharing `id`.
    Schematic sheet;
    Examples::load (sheet, 0);
    const int factoryCount = getFactoryModelCount (ElementType::Diode);
    std::vector<int> diodeIds;

    for (auto& element : sheet.getElements())
    {
        if (element.type != ElementType::Diode)
            continue;
        element.modelIndex = factoryCount + (diodeIds.empty() ? sheetSlot : libSlot);
        diodeIds.push_back (element.id);
    }
    REQUIRE (diodeIds.size() >= 2);

    // Ambiguous elements get `modelHash`; both snapshot entries are written in MODELS.
    const auto savedTree = sheet.toValueTree();
    int hashedCount = 0;
    for (const auto child : savedTree)
        if (child.hasType ("ELEMENT") && static_cast<int> (child.getProperty ("type", -1)) == static_cast<int> (ElementType::Diode))
            if (child.hasProperty ("modelHash"))
                ++hashedCount;
    CHECK (hashedCount == static_cast<int> (diodeIds.size()));

    // Round-trip through real XML text and restore into a fresh Schematic.
    const auto xmlText = savedTree.createXml()->toString();
    const auto parsedXml = juce::XmlDocument::parse (xmlText);
    REQUIRE (parsedXml != nullptr);

    Schematic restored;
    restored.restoreFromValueTree (juce::ValueTree::fromXml (*parsedXml));

    std::vector<double> restoredBvs;
    for (const auto& element : restored.getElements())
    {
        if (element.id != diodeIds[0] && element.id != diodeIds[1])
            continue;
        const int slot = element.modelIndex - factoryCount;
        const auto m = library.get (ElementType::Diode, slot);
        REQUIRE (m.has_value());
        restoredBvs.push_back (m->parameters.at ("BV"));
    }
    REQUIRE (restoredBvs.size() == 2);
    CHECK (restoredBvs[0] == Catch::Approx (10.08));
    CHECK (restoredBvs[1] == Catch::Approx (10.07));

    // Normal single-version sheets do not emit `modelHash`.
    for (auto& element : sheet.getElements())
        if (element.type == ElementType::Diode)
            element.modelIndex = factoryCount + libSlot;
    const auto cleanTree = sheet.toValueTree();
    for (const auto child : cleanTree)
        if (child.hasType ("ELEMENT"))
            CHECK (! child.hasProperty ("modelHash"));
}

TEST_CASE ("Review regressions: failed/corrupt save, celine author, disk keep clash, strict numbers, precision, SPICE edge cases", "[models][document]")
{
    // 1.3 Author "Celine" must never mint a reserved `celine:` id.
    {
        const auto id = makeUserModelId ("Celine", "Test");
        CHECK (! id.startsWith ("celine:"));
        CHECK (id.startsWith ("celine-user:"));
    }

    // 2.1 contentHash keeps full double precision (13-digit truncations must differ).
    {
        auto a = cardOf (ElementType::Diode, "Precision");
        a.parameters["IS"] = 1.0000000000000e-9;
        auto b = a;
        b.parameters["IS"] = 1.0000000000005e-9;
        CHECK (a.contentHash() != b.contentHash());
    }

    // 2.2 readNumber rejects malformed numeric XML properties ("1.2.3", "1e", "abc").
    {
        UserModel out;
        juce::ValueTree tree ("MODEL");
        tree.setProperty ("type", static_cast<int> (ElementType::Diode), nullptr);
        tree.setProperty ("id", "alice:badnum:12345678", nullptr);
        tree.setProperty ("name", "BadNum", nullptr);
        tree.setProperty ("author", "alice", nullptr);
        tree.setProperty ("kind", "Silicon", nullptr);
        juce::ValueTree spice ("SPICE");
        spice.setProperty ("IS", "1.2.3", nullptr);
        spice.setProperty ("RS", "1e", nullptr);
        spice.setProperty ("N", "abc", nullptr);
        spice.setProperty ("BV", "5.1", nullptr);
        tree.appendChild (spice, nullptr);
        REQUIRE (UserModel::fromValueTree (tree, out));
        CHECK (out.parameters.find ("IS") == out.parameters.end());
        CHECK (out.parameters.find ("RS") == out.parameters.end());
        CHECK (out.parameters.find ("N") == out.parameters.end());
        CHECK (out.parameters.at ("BV") == Catch::Approx (5.1));
    }

    // 2.4 Broken SPICE assignments must not swallow the next key or VDMOS PCHAN flag.
    {
        UserModel parsed;
        juce::StringArray ignored;
        juce::String error;
        REQUIRE (parseSpiceModelCard (".model DTEST D(IS= RS=2)", parsed, ignored, error));
        CHECK (parsed.parameters.at ("RS") == Catch::Approx (2.0));
        CHECK (ignored.contains ("IS (missing value)"));

        REQUIRE (parseSpiceModelCard (".model MTEST VDMOS(VTO= PCHAN KP=3)", parsed, ignored, error));
        CHECK (parsed.kind == "P-channel");
        CHECK (parsed.parameters.at ("KP") == Catch::Approx (3.0));
        CHECK (ignored.contains ("VTO (missing value)"));
    }

    // 2.6 Extreme/subnormal SPICE values & 0.99999995 F formatting.
    {
        double v = 0.0;
        CHECK (! parseSpiceValue ("1e-999", v));
        CHECK (parseSpiceValue ("1e-309", v));
        CHECK (v > 0.0);
        const auto huge = formatSpiceValue (1.0e70, "");
        double hugeBack = 0.0;
        REQUIRE (parseSpiceValue (huge, hugeBack));
        CHECK (hugeBack == Catch::Approx (1.0e70).epsilon (1e-3));
        CHECK (formatSpiceValue (0.99999995, "F") != "1F");
    }

    // Additional audit regressions: 2.2p XML round-trip hash stability, MOSFET NSUB ignored,
    // soft-range UTF-8 message safety, and SchematicHistory::amend pass-through-origin drag.
    {
        UserModel parsed;
        juce::StringArray ignored;
        juce::String error;
        REQUIRE (parseSpiceModelCard (".model D2P D(CJO=2.2p IS=1e-14)", parsed, ignored, error));
        parsed.id = "alice:d2p:12345678";
        const auto xml = parsed.toValueTree().createXml();
        REQUIRE (xml != nullptr);
        UserModel reloaded;
        REQUIRE (UserModel::fromValueTree (juce::ValueTree::fromXml (*xml), reloaded));
        CHECK (parsed.contentHash() == reloaded.contentHash());

        UserModel mos;
        REQUIRE (parseSpiceModelCard (".model MNSUB NMOS(VTO=2 KP=0.5 NSUB=1e16)", mos, ignored, error));
        CHECK (ignored.contains ("NSUB"));
        CHECK (mos.parameters.at ("VTO") == Catch::Approx (2.0));
        CHECK (mos.parameters.at ("KP") == Catch::Approx (0.5));

        const auto* rsParam = findSpiceParameter (ElementType::Diode, "RS");
        REQUIRE (rsParam != nullptr);
        const auto soft = checkSpiceSoftRange (*rsParam, 1.0e9);
        CHECK (soft.isNotEmpty());

        SchematicHistory hist;
        juce::ValueTree stateA ("SCHEMATIC");
        stateA.setProperty ("pos", 0, nullptr);
        juce::ValueTree stateB ("SCHEMATIC");
        stateB.setProperty ("pos", 1, nullptr);
        juce::ValueTree stateC ("SCHEMATIC");
        stateC.setProperty ("pos", 2, nullptr);

        hist.reset (stateA);
        hist.record (stateB);
        hist.amend (stateA); // dragged back over starting point
        CHECK_FALSE (hist.canUndo());
        hist.amend (stateC); // continued dragging past starting point
        CHECK (hist.canUndo());
        const auto undone = hist.undo();
        CHECK (static_cast<int> (undone.getProperty ("pos", -1)) == 0);
    }

    // 1.1 & 1.2 Corrupt file must never be overwritten, and failed saves must roll back memory.
    {
        ScratchLibrary scratch;
        auto& library = ModelLibrary::instance();
        const juce::String corrupt = "<MODELLIBRARY><BROKEN";
        REQUIRE (scratch.file.replaceWithText (corrupt));
        CHECK (library.add (cardOf (ElementType::Diode, "Ghost")).isEmpty());
        CHECK (library.getLibraryModels (ElementType::Diode).empty());
        CHECK (scratch.file.loadFileAsString() == corrupt);
        CHECK (! library.setAuthor ("Blocked"));
        CHECK (library.getAuthor().isEmpty());
    }

    // 1.4 keepSlot must refuse to overwrite an id that another instance put on disk.
    {
        ScratchLibrary scratch;
        auto& library = ModelLibrary::instance();
        auto diskCard = cardOf (ElementType::Diode, "SharedDisk");
        diskCard.id = "bob:shareddisk:aaaa1111";
        diskCard.parameters["BV"] = 9.0;

        juce::ValueTree root ("MODELLIBRARY");
        root.setProperty ("author", "bob", nullptr);
        root.appendChild (diskCard.toValueTree(), nullptr);
        REQUIRE (root.createXml()->writeTo (scratch.file));

        auto sheetCard = diskCard;
        sheetCard.parameters["BV"] = 4.0;
        const int slot = library.carry (sheetCard);
        REQUIRE (slot >= 0);
        CHECK (! library.keepSlot (ElementType::Diode, slot));
    }

    // 1.6 Unmatched explicit modelHash must NOT fall back to a different copy sharing the id.
    {
        ScratchLibrary scratch;
        auto& library = ModelLibrary::instance();
        auto card = cardOf (ElementType::Diode, "HashOnly");
        const auto id = library.add (card);

        Schematic sheet;
        Examples::load (sheet, 0);
        auto tree = sheet.toValueTree();
        juce::ValueTree models ("MODELS");
        auto fromSheet = card;
        fromSheet.id = id;
        models.appendChild (fromSheet.toValueTree(), nullptr);
        tree.appendChild (models, nullptr);

        for (auto child : tree)
            if (child.hasType ("ELEMENT") && static_cast<int> (child.getProperty ("type", -1)) == static_cast<int> (ElementType::Diode))
            {
                child.setProperty ("modelId", id, nullptr);
                child.setProperty ("modelHash", "0000000000000000", nullptr);
            }

        Schematic opened;
        opened.restoreFromValueTree (tree);
        bool sawUnresolved = false;
        for (const auto& e : opened.getElements())
            if (e.unresolvedModelId == id)
                sawUnresolved = true;
        CHECK (sawUnresolved);
    }

    // 2.3 Duplicate ids keep the first entry consistently across read and save, and type keys are isolated.
    {
        ScratchLibrary scratch;
        auto& library = ModelLibrary::instance();
        auto d1 = cardOf (ElementType::Diode, "Dup");
        d1.id = "alice:dup:11112222";
        d1.parameters["IS"] = 1.0e-9;
        auto d2 = d1;
        d2.parameters["IS"] = 2.0e-9;
        auto q1 = cardOf (ElementType::Transistor, "Dup");
        q1.id = d1.id;

        juce::ValueTree root ("MODELLIBRARY");
        root.appendChild (d1.toValueTree(), nullptr);
        root.appendChild (d2.toValueTree(), nullptr);
        root.appendChild (q1.toValueTree(), nullptr);
        REQUIRE (root.createXml()->writeTo (scratch.file));

        library.refreshFromDisk();
        CHECK (library.get (ElementType::Diode, library.findLibrarySlot (ElementType::Diode, d1.id))->parameters.at ("IS")
               == Catch::Approx (1.0e-9));
        REQUIRE (library.remove (ElementType::Diode, d1.id));
        CHECK (library.findLibrarySlot (ElementType::Transistor, q1.id) >= 0);
    }
}

TEST_CASE ("PluginProcessor relinkUserModelSlot relinks open-sheet parts safely and parseSpiceModelCard skips .models prose", "[models][document]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    // `.models` prose line must be skipped until the actual `.model` card line.
    UserModel parsed;
    juce::StringArray ignored;
    juce::String error;
    REQUIRE (parseSpiceModelCard (".models listed below:\n.model QTEST NPN(BF=180)\n", parsed, ignored, error));
    CHECK (parsed.name == "QTEST");
    CHECK (parsed.parameters.at ("BF") == Catch::Approx (180.0));

    // Omitted default equals explicit default under sameAs().
    auto a = cardOf (ElementType::Diode, "Defaults");
    a.parameters["RS"] = 0.0;
    auto b = a;
    b.parameters.erase ("RS");
    CHECK (a.sameAs (b));

    // PluginProcessor::relinkUserModelSlot updates all matching parts under documentLock.
    PluginProcessor plugin;
    Examples::load (plugin.getSchematic(), 0);
    auto libCard = cardOf (ElementType::Diode, "Orig");
    libCard.parameters["BV"] = 10.07;
    const auto id = library.add (libCard);

    auto sheetCard = libCard;
    sheetCard.id = id;
    sheetCard.parameters["BV"] = 10.08;
    const int sheetSlot = library.carry (sheetCard);
    REQUIRE (sheetSlot >= 0);

    const int factoryCount = getFactoryModelCount (ElementType::Diode);
    setDiodes (plugin.getSchematic(), factoryCount + sheetSlot);

    const auto copyId = library.addCopyFromSheetSlot (ElementType::Diode, sheetSlot);
    REQUIRE (copyId.isNotEmpty());
    const int newSlot = library.findLibrarySlot (ElementType::Diode, copyId);
    REQUIRE (newSlot >= 0);

    REQUIRE (plugin.relinkUserModelSlot (ElementType::Diode, sheetSlot, newSlot));
    CHECK (plugin.getOpenSheetUserModelIds() == juce::StringArray { copyId });
    CHECK (! plugin.relinkUserModelSlot (ElementType::Diode, sheetSlot, newSlot));
}

TEST_CASE ("A model taken out of the library keeps playing on the sheet that uses it", "[models][document]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    Schematic sheet;
    Examples::load (sheet, 0);
    const auto id = library.add (cardOf (ElementType::Diode, "Doomed", {}, { { "N", 2.2 } }));
    const int index = indexOf (ElementType::Diode, id);
    setDiodes (sheet, index);
    const auto before = render (sheet, 2.0f);

    REQUIRE (library.remove (ElementType::Diode, id));
    CHECK (findModelById (ElementType::Diode, id) == index);
    CHECK (largestDifference (render (sheet, 2.0f), before) == 0.0);
    CHECK (sheet.toValueTree().getChildWithName ("MODELS").getNumChildren() == 1);
}

TEST_CASE ("A model nobody here has is kept, and says whom to ask", "[models][document]")
{
    ScratchLibrary scratch;

    Schematic sheet;
    Examples::load (sheet, 0);
    auto tree = sheet.toValueTree();

    for (auto child : tree)
        if (child.hasType ("ELEMENT") && static_cast<int> (child.getProperty ("type")) == static_cast<int> (ElementType::Diode))
            child.setProperty ("modelId", "ada:lost-diode:0000beef", nullptr);

    Schematic opened;
    opened.restoreFromValueTree (tree);

    const auto warnings = opened.takeLoadWarnings();
    REQUIRE (! warnings.isEmpty());
    CHECK (warnings[0].contains ("ada:lost-diode:0000beef"));
    CHECK (warnings[0].contains ("Ask ada"));

    for (const auto& e : opened.getElements())
        if (e.type == ElementType::Diode)
        {
            CHECK (e.unresolvedModelId == "ada:lost-diode:0000beef");
            CHECK (e.modelIndex == 0);
        }

    // Written back as it came, and no MODELS for what nobody has.
    const auto again = opened.toValueTree();
    CHECK (! again.getChildWithName ("MODELS").isValid());
    bool kept = false;
    for (const auto& child : again)
        kept = kept || child.getProperty ("modelId").toString() == "ada:lost-diode:0000beef";
    CHECK (kept);

    // A carried model that claims the factory's namespace, or has no name, is not read.
    UserModel fake;
    CHECK (! UserModel::fromValueTree (cardOf (ElementType::Diode, "x").toValueTree().setProperty ("id", "celine:diode-1n4148", nullptr), fake));
    CHECK (! UserModel::fromValueTree (cardOf (ElementType::Diode, "").toValueTree().setProperty ("id", "a:b:c", nullptr), fake));
}

TEST_CASE ("A library value out of range stops the build and names the part", "[models]")
{
    ScratchLibrary scratch;

    // The panel refuses one, but a sheet can carry anything.
    Schematic sheet;
    Examples::load (sheet, 0);
    const auto id = ModelLibrary::instance().add (cardOf (ElementType::Diode, "Fine"));
    setDiodes (sheet, indexOf (ElementType::Diode, id));

    auto tree = sheet.toValueTree();
    tree.getChildWithName ("MODELS").getChild (0).getChildWithName ("SPICE").setProperty ("N", -3.0, nullptr);
    scratch.moveToAnotherMachine();

    Schematic opened;
    opened.restoreFromValueTree (tree);
    const auto result = buildCircuits (opened, 48000.0, 1);
    CHECK (! result.isValid());

    bool named = false;
    for (const auto& d : result.diagnostics)
        named = named || (d.isError() && d.elementId > 0 && d.text.contains ("Fine") && d.text.contains ("N must be above zero"));
    CHECK (named);
}

TEST_CASE ("A document carries its library models through the processor", "[models][document]")
{
    ScratchLibrary scratch;

    juce::String saved;
    std::vector<float> heard;
    {
        PluginProcessor plugin;
        Examples::load (plugin.getSchematic(), 0);
        const auto id = ModelLibrary::instance().add (cardOf (ElementType::Diode, "Doc diode", {}, { { "IS", 5.0e-7 } }));
        setDiodes (plugin.getSchematic(), indexOf (ElementType::Diode, id));
        heard = render (plugin.getSchematic(), 2.0f);

        const auto xml = plugin.createDocument().createXml();
        REQUIRE (xml != nullptr);
        saved = xml->toString();
    }

    scratch.moveToAnotherMachine();

    PluginProcessor plugin;
    REQUIRE (plugin.restoreDocument (juce::ValueTree::fromXml (saved)));
    CHECK (largestDifference (render (plugin.getSchematic(), 2.0f), heard) == 0.0);

    // The rebuild says, as information, that it plays from the sheet's copy.
    plugin.getSchematic().addLoadNote ("probe");
    const auto result = plugin.rebuild();
    REQUIRE (result.isValid());

    bool informed = false;
    for (const auto& d : result.diagnostics)
        informed = informed || (d.severity == Diagnostic::Severity::Info && d.text == "probe");
    CHECK (informed);

    // The session's state carries it too.
    juce::MemoryBlock state;
    plugin.getStateInformation (state);
    scratch.moveToAnotherMachine();

    PluginProcessor restored;
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    CHECK (largestDifference (render (restored.getSchematic(), 2.0f), heard) == 0.0);
}

TEST_CASE ("The KiCad export writes a library model as the nearest factory part, and says so", "[models][kicad]")
{
    ScratchLibrary scratch;

    Schematic sheet;
    Examples::load (sheet, 0);
    const auto id = ModelLibrary::instance().add (cardOf (ElementType::Diode, "Custom glow", "celine:diode-bat46", { { "IS", 1.0e-6 } }));
    setDiodes (sheet, indexOf (ElementType::Diode, id));

    // A Schottky: the first factory Schottky, the 1N5817.
    const auto project = Interchange::toKiCadProject (sheet, "library");
    CHECK (project.schematic.contains ("\"1N5817\""));
    CHECK (! project.schematic.contains ("Custom glow"));

    bool warned = false;
    for (const auto& w : project.warnings)
        warned = warned || (w.startsWith ("Library models") && w.contains ("Custom glow as 1N5817"));
    CHECK (warned);

    // The nearest factory model by kind: the same kind, else the same polarity.
    CHECK (getModelName (ElementType::Transistor, getClosestFactoryModel (ElementType::Transistor, "NPN Darlington")) == "MPSA13");
    CHECK (isReversePolarity (ElementType::Transistor, getClosestFactoryModel (ElementType::Transistor, "PNP Darlington")));
    CHECK (getModelName (ElementType::Mosfet, getClosestFactoryModel (ElementType::Mosfet, "P-channel")) == "BS250");
    CHECK (getModelGroup (ElementType::Diode, getClosestFactoryModel (ElementType::Diode, "LED")) == "LED");
    CHECK (getModelGroup (ElementType::Triode, getClosestFactoryModel (ElementType::Triode, "Koren")) == "Koren");
    CHECK (getModelGroup (ElementType::Triode, getClosestFactoryModel (ElementType::Triode, "Dempwolf-Zolzer")) == "Dempwolf-Zolzer");
    CHECK (getModelGroup (ElementType::Pentode, getClosestFactoryModel (ElementType::Pentode, "Koren")) == "Koren");
    CHECK (getModelGroup (ElementType::VacuumDiode, getClosestFactoryModel (ElementType::VacuumDiode, "Child-Langmuir")) == "Child-Langmuir");

    // The sheet itself is untouched.
    for (const auto& e : sheet.getElements())
        if (e.type == ElementType::Diode)
            CHECK (getModelId (e.type, e.modelIndex) == id);
}

TEST_CASE ("Custom triode, pentode and rectifier library models simulate, carry, parse and export", "[models][document][ui]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    auto place = [] (Schematic& s, ElementType t, juce::Point<int> onto, int pinIndex = 0, int orientation = 0)
    {
        const auto id = s.addElement (t, 0, 0);
        auto* e = s.findElement (id);
        e->orientation = orientation;
        const auto at = e->getPinPosition (pinIndex);
        e->x = onto.x - at.x;
        e->y = onto.y - at.y;
        return id;
    };

    // 1. Triode stage: every factory triode (both Koren and Dempwolf-Zolzer) duplicated
    // into the library produces bit-identical output, and editing MU or DZ G moves the signal.
    {
        Schematic stage;
        const auto tube = stage.addElement (ElementType::Triode, 30, 0);
        auto pin = [&] (int id, int idx) { return stage.findElement (id)->getPinPosition (idx); };

        const auto plate = pin (tube, 0), grid = pin (tube, 1), cathode = pin (tube, 2);
        place (stage, ElementType::Input, grid);
        place (stage, ElementType::Output, plate);

        const auto ra = place (stage, ElementType::Resistor, plate, 1);
        stage.findElement (ra)->value = 100000.0;
        const auto bplus = place (stage, ElementType::VoltageSource, pin (ra, 0), 0, 2);
        stage.findElement (bplus)->value = 250.0;
        place (stage, ElementType::Ground, pin (bplus, 1));

        const auto rk = place (stage, ElementType::Resistor, cathode, 0);
        stage.findElement (rk)->value = 1500.0;
        place (stage, ElementType::Ground, pin (rk, 1));

        for (int f = 0; f < getFactoryModelCount (ElementType::Triode); ++f)
        {
            INFO (getModelName (ElementType::Triode, f));
            stage.findElement (tube)->modelIndex = f;
            const auto shipped = render (stage, 0.5f);

            auto dup = UserModel::duplicateOf (ElementType::Triode, f);
            const auto dupId = library.add (dup);
            REQUIRE (dupId.isNotEmpty());

            stage.findElement (tube)->modelIndex = indexOf (ElementType::Triode, dupId);
            CHECK (largestDifference (render (stage, 0.5f), shipped) == 0.0);
        }

        // Editing a Koren triode changes gain.
        const auto korenId = library.add (cardOf (ElementType::Triode, "Hot Koren", "celine:triode-12ax7-jj", { { "MU", 140.0 } }));
        REQUIRE (korenId.isNotEmpty());
        stage.findElement (tube)->modelIndex = 0;
        const auto baselineKoren = render (stage, 0.5f);
        stage.findElement (tube)->modelIndex = indexOf (ElementType::Triode, korenId);
        CHECK (largestDifference (render (stage, 0.5f), baselineKoren) > 1.0e-2);

        // Editing a Dempwolf-Zolzer triode changes output.
        const int rsd = findModelById (ElementType::Triode, "celine:triode-12ax7-rsd");
        REQUIRE (rsd >= 0);
        stage.findElement (tube)->modelIndex = rsd;
        const auto baselineDz = render (stage, 0.5f);
        const auto dzId = library.add (cardOf (ElementType::Triode, "Hot DZ", "celine:triode-12ax7-rsd", { { "G", 3.5e-3 } }));
        REQUIRE (dzId.isNotEmpty());
        stage.findElement (tube)->modelIndex = indexOf (ElementType::Triode, dzId);
        const auto heardDz = render (stage, 0.5f);
        CHECK (largestDifference (heardDz, baselineDz) > 1.0e-2);

        // Sheet carries custom tube model cleanly to another machine.
        const auto xmlText = stage.toValueTree().createXml()->toString();
        scratch.moveToAnotherMachine();
        Schematic reopened;
        reopened.restoreFromValueTree (juce::ValueTree::fromXml (xmlText));
        CHECK (reopened.takeLoadWarnings().isEmpty());
        CHECK (reopened.takeLoadNotes().size() == 1);
        CHECK (largestDifference (render (reopened, 0.5f), heardDz) == 0.0);

        // KiCad export maps custom triode to nearest factory part with a warning.
        const auto kicad = Interchange::toKiCadProject (reopened, "custom_triode");
        CHECK (std::any_of (kicad.warnings.begin(), kicad.warnings.end(),
                            [] (const juce::String& w) { return w.contains ("Hot DZ as 12AX7 RSD"); }));
    }

    // 2. Pentode stage: duplicate matches bit-for-bit, custom KG1/VA moves output, KiCad exports cleanly.
    {
        Schematic stage;
        const auto tube = stage.addElement (ElementType::Pentode, 30, 0);
        auto pin = [&] (int id, int idx) { return stage.findElement (id)->getPinPosition (idx); };

        const auto plate = pin (tube, 0), screen = pin (tube, 1), grid = pin (tube, 2), cathode = pin (tube, 3);
        place (stage, ElementType::Input, grid);
        place (stage, ElementType::Output, plate);

        const auto ra = place (stage, ElementType::Resistor, plate, 1);
        stage.findElement (ra)->value = 2500.0;
        const auto bplus = place (stage, ElementType::VoltageSource, pin (ra, 0), 0, 2);
        stage.findElement (bplus)->value = 300.0;
        place (stage, ElementType::Ground, pin (bplus, 1));

        const auto vg2 = place (stage, ElementType::VoltageSource, screen, 0, 1);
        stage.findElement (vg2)->value = 250.0;
        place (stage, ElementType::Ground, pin (vg2, 1));

        const auto rk = place (stage, ElementType::Resistor, cathode, 0);
        stage.findElement (rk)->value = 220.0;
        place (stage, ElementType::Ground, pin (rk, 1));

        for (int f = 0; f < getFactoryModelCount (ElementType::Pentode); ++f)
        {
            INFO (getModelName (ElementType::Pentode, f));
            stage.findElement (tube)->modelIndex = f;
            const auto shipped = render (stage, 1.0f);

            const auto dupId = library.add (UserModel::duplicateOf (ElementType::Pentode, f));
            REQUIRE (dupId.isNotEmpty());
            stage.findElement (tube)->modelIndex = indexOf (ElementType::Pentode, dupId);
            CHECK (largestDifference (render (stage, 1.0f), shipped) == 0.0);
        }

        stage.findElement (tube)->modelIndex = 0;
        const auto baseOut = render (stage, 1.0f);
        const auto customPentId = library.add (cardOf (ElementType::Pentode, "Custom EL34", "celine:pentode-el34-jj", { { "KG1", 450.0 }, { "VA", 500.0 } }));
        REQUIRE (customPentId.isNotEmpty());
        stage.findElement (tube)->modelIndex = indexOf (ElementType::Pentode, customPentId);
        CHECK (largestDifference (render (stage, 1.0f), baseOut) > 1.0e-2);

        const auto kicad = Interchange::toKiCadProject (stage, "custom_pentode");
        CHECK (std::any_of (kicad.warnings.begin(), kicad.warnings.end(),
                            [] (const juce::String& w) { return w.contains ("Custom EL34 as EL34 JJ"); }));
    }

    // 3. Vacuum diode (rectifier): duplicate matches bit-for-bit, custom PERV changes sag.
    {
        Schematic stage;
        const auto rect = stage.addElement (ElementType::VacuumDiode, 30, 0);
        auto pin = [&] (int id, int idx) { return stage.findElement (id)->getPinPosition (idx); };

        const auto plate = pin (rect, 0), cathode = pin (rect, 1);
        const auto bias = place (stage, ElementType::VoltageSource, plate, 0, 2);
        stage.findElement (bias)->value = 200.0;
        place (stage, ElementType::Input, pin (bias, 1));

        place (stage, ElementType::Output, cathode);
        const auto load = place (stage, ElementType::Resistor, cathode, 0);
        stage.findElement (load)->value = 2200.0;
        place (stage, ElementType::Ground, pin (load, 1));

        for (int f = 0; f < getFactoryModelCount (ElementType::VacuumDiode); ++f)
        {
            INFO (getModelName (ElementType::VacuumDiode, f));
            stage.findElement (rect)->modelIndex = f;
            const auto shipped = render (stage, 20.0f);

            const auto dupId = library.add (UserModel::duplicateOf (ElementType::VacuumDiode, f));
            REQUIRE (dupId.isNotEmpty());
            stage.findElement (rect)->modelIndex = indexOf (ElementType::VacuumDiode, dupId);
            CHECK (largestDifference (render (stage, 20.0f), shipped) == 0.0);
        }

        stage.findElement (rect)->modelIndex = 0;
        const auto stiff = render (stage, 20.0f);
        const auto saggyId = library.add (cardOf (ElementType::VacuumDiode, "Saggy Rect", "celine:rect-gz34-jj", { { "PERV", 2.0e-4 } }));
        REQUIRE (saggyId.isNotEmpty());
        stage.findElement (rect)->modelIndex = indexOf (ElementType::VacuumDiode, saggyId);
        CHECK (largestDifference (render (stage, 20.0f), stiff) > 1.0e-2);

        const auto kicad = Interchange::toKiCadProject (stage, "custom_rect");
        CHECK (std::any_of (kicad.warnings.begin(), kicad.warnings.end(),
                            [] (const juce::String& w) { return w.contains ("Saggy Rect as GZ34 JJ"); }));
    }

    // 4. SPICE card & Koren .SUBCKT PARAMS: pasting for Triode, Pentode, and Rectifier.
    {
        UserModel parsed;
        juce::StringArray ignored;
        juce::String error;

        const juce::String korenTriodeSubckt =
            "* Norman Koren style triode\n"
            ".SUBCKT 12AX7_KOREN 1 2 3 ; P G C\n"
            "X1 1 2 3 TRIODE PARAMS: MU=100 EX=1.4 KG1=1060 KP=600 KVB=300\n"
            "+ RGI=2000 CCG=2.3P CGP=2.4P CCP=.9P\n"
            ".ENDS\n";
        REQUIRE (parseSpiceModelCard (korenTriodeSubckt, parsed, ignored, error));
        CHECK (parsed.type == ElementType::Triode);
        CHECK (parsed.name == "12AX7_KOREN");
        CHECK (parsed.kind == "Koren");
        CHECK (parsed.parameters.at ("MU") == Catch::Approx (100.0));
        CHECK (parsed.parameters.at ("KG1") == Catch::Approx (1060.0));
        CHECK (parsed.parameters.at ("CGK") == Catch::Approx (2.3e-12));
        CHECK (parsed.parameters.at ("CGP") == Catch::Approx (2.4e-12));
        CHECK (parsed.parameters.at ("CPK") == Catch::Approx (0.9e-12));
        CHECK (ignored.contains ("RGI"));

        const juce::String korenPentodeSubckt =
            ".SUBCKT EL34_CUSTOM P S G K PARAMS: MU=11 EX=1.35 KG1=650 KG2=4200 KP=60 KVB=24 VA=1800 CCG1=15P CGA=1.1P CAK=8P\n"
            ".ENDS\n";
        REQUIRE (parseSpiceModelCard (korenPentodeSubckt, parsed, ignored, error));
        CHECK (parsed.type == ElementType::Pentode);
        CHECK (parsed.name == "EL34_CUSTOM");
        CHECK (parsed.kind == "Koren");
        CHECK (parsed.parameters.at ("KG2") == Catch::Approx (4200.0));
        CHECK (parsed.parameters.at ("VA") == Catch::Approx (1800.0));
        CHECK (parsed.parameters.at ("CGK") == Catch::Approx (15.0e-12));
        CHECK (parsed.parameters.at ("CGP") == Catch::Approx (1.1e-12));
        CHECK (parsed.parameters.at ("CPK") == Catch::Approx (8.0e-12));
        CHECK (ignored.isEmpty());

        const juce::String dzTriodeCard =
            ".model 12AX7_MEASURED TRIODE (MU=98 G=2.1m C=3.5 GAMMA=1.27 GG=500u CG=10.2 XI=1.3 IG0=50n)\n";
        REQUIRE (parseSpiceModelCard (dzTriodeCard, parsed, ignored, error));
        CHECK (parsed.type == ElementType::Triode);
        CHECK (parsed.kind == "Dempwolf-Zolzer");
        CHECK (parsed.parameters.at ("G") == Catch::Approx (2.1e-3));
        CHECK (parsed.parameters.at ("GAMMA") == Catch::Approx (1.27));
        CHECK (parsed.parameters.at ("IG0") == Catch::Approx (50.0e-9));

        const juce::String rectCard = ".model 5U4_CUSTOM VDIODE (PERV=750u)\n";
        REQUIRE (parseSpiceModelCard (rectCard, parsed, ignored, error));
        CHECK (parsed.type == ElementType::VacuumDiode);
        CHECK (parsed.kind == "Child-Langmuir");
        CHECK (parsed.parameters.at ("PERV") == Catch::Approx (750.0e-6));

        // Unrelated non-tube subcircuit is cleanly rejected.
        CHECK_FALSE (parseSpiceModelCard (".SUBCKT MY_OPAMP 1 2 3\nR1 1 2 10k\n.ENDS\n", parsed, ignored, error));
        CHECK (error.isNotEmpty());

        // Panel paste + Triode Koren <-> Dempwolf-Zolzer active field visibility.
        Celine::ModelLibraryPanel panel;
        panel.setSize (panel.getPreferredWidth(), 700);
        REQUIRE (panel.pasteSpiceCard (korenTriodeSubckt));
        CHECK (panel.getShownType() == ElementType::Triode);
        REQUIRE (panel.addNewModel());
        const auto pasted = library.getLibraryModels (ElementType::Triode).back();
        CHECK (pasted.name == "12AX7_KOREN");
        CHECK (pasted.parameters.at ("CGK") == Catch::Approx (2.3e-12)); // preserved even in BASIC view

        // Switching to Dempwolf-Zolzer hides Koren-only fields and enables DZ fields in ALL view.
        panel.setShowAllParameters (true);
        panel.getNewKind().setText ("Dempwolf-Zolzer", juce::sendNotificationSync);
        REQUIRE (panel.getNewValueField ("MU") != nullptr);
        CHECK (panel.getNewValueField ("MU")->isVisible());
        REQUIRE (panel.getNewValueField ("EX") != nullptr);
        CHECK_FALSE (panel.getNewValueField ("EX")->isVisible());
        REQUIRE (panel.getNewValueField ("G") != nullptr);
        CHECK (panel.getNewValueField ("G")->isVisible());
    }
}

TEST_CASE ("Every factory and custom library model exports a valid SPICE .model or .subckt that round-trips cleanly", "[models][ui]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    // 1. Every single factory model across all 7 types exports and parses back losslessly.
    for (const auto type : libraryTypes())
    {
        for (int f = 0; f < getFactoryModelCount (type); ++f)
        {
            const auto expectedKind = getFactoryModelKind (type, f);
            const auto expectedValues = getFactorySpiceValues (type, f);
            const auto card = formatFactorySpiceCard (type, f);

            INFO (getModelName (type, f) << ":\n" << card);
            REQUIRE (card.isNotEmpty());

            if (usesSpiceSubcircuit (type, expectedKind))
            {
                CHECK (card.contains (".SUBCKT "));
                CHECK (card.contains (".ENDS "));
            }
            else
            {
                CHECK (card.contains (".model "));
            }

            UserModel parsed;
            juce::StringArray ignored;
            juce::String error;
            REQUIRE (parseSpiceModelCard (card, parsed, ignored, error));
            CHECK (error.isEmpty());
            CHECK (ignored.isEmpty());
            CHECK (parsed.type == type);
            CHECK (parsed.kind == expectedKind);

            for (const auto& p : getSpiceParameters (type))
            {
                if (! isParameterActiveForKind (type, expectedKind, p.name))
                    continue;
                INFO (getModelName (type, f) << " param " << p.name);
                CHECK (parsed.parameters.at (p.name)
                       == Catch::Approx (expectedValues.at (p.name)).epsilon (1.0e-12).margin (1.0e-30));
            }
        }
    }

    // 2. Custom edge cases: MOSFET non-default NSUB + VDMOS CGDMAX/CGDMIN, PNP Darlington,
    //    Koren triode with explicit zero capacitances/grid conduction, and Pentode VA=0.
    {
        auto customMos = cardOf (ElementType::Mosfet, "Custom P-MOS", "celine:mosfet-bs250",
                                 { { "NSUB", 2.35 }, { "CGD", 14.5e-12 }, { "CGS", 33.0e-12 } });
        const auto mosCard = formatSpiceCard (customMos);
        CHECK (mosCard.contains ("VDMOS(PCHAN "));
        CHECK (mosCard.contains ("CGDMAX=1.45e-11 CGDMIN=1.45e-11"));
        CHECK (mosCard.contains ("* celine: nsub=2.35"));

        UserModel parsed;
        juce::StringArray ignored;
        juce::String error;
        REQUIRE (parseSpiceModelCard (mosCard, parsed, ignored, error));
        CHECK (ignored.isEmpty());
        CHECK (parsed.kind == "P-channel");
        CHECK (parsed.parameters.at ("NSUB") == Catch::Approx (2.35));
        CHECK (parsed.parameters.at ("CGD") == Catch::Approx (14.5e-12));

        auto customDarl = cardOf (ElementType::Transistor, "PNP Pair", "celine:bjt-mpsa13", { { "BF", 180.0 } });
        customDarl.kind = "PNP Darlington";
        const auto darlCard = formatSpiceCard (customDarl);
        CHECK (darlCard.contains (".SUBCKT PNP_Pair C B E"));
        CHECK (darlCard.contains ("Q1 C B INT PNP_Pair_DIE"));
        CHECK (darlCard.contains ("Q2 C INT E PNP_Pair_DIE"));
        CHECK (darlCard.contains (".model PNP_Pair_DIE PNP("));
        REQUIRE (parseSpiceModelCard (darlCard, parsed, ignored, error));
        CHECK (ignored.isEmpty());
        CHECK (parsed.type == ElementType::Transistor);
        CHECK (parsed.kind == "PNP Darlington");
        CHECK (parsed.parameters.at ("BF") == Catch::Approx (180.0));

        auto zeroCapTriode = cardOf (ElementType::Triode, "Dry 12AX7", "celine:triode-12ax7-jj",
                                     { { "GGRID", 0.0 }, { "CGK", 0.0 }, { "CGP", 0.0 }, { "CPK", 0.0 } });
        const auto dryCard = formatSpiceCard (zeroCapTriode);
        CHECK_FALSE (dryCard.contains ("\nCgk "));
        CHECK_FALSE (dryCard.contains ("\nBg "));
        REQUIRE (parseSpiceModelCard (dryCard, parsed, ignored, error));
        CHECK (ignored.isEmpty());
        CHECK (parsed.parameters.at ("GGRID") == 0.0);
        CHECK (parsed.parameters.at ("CGK") == 0.0);
        CHECK (parsed.parameters.at ("CGP") == 0.0);
        CHECK (parsed.parameters.at ("CPK") == 0.0);
    }

    // 3. UI copy button works on factory, library, and sheet rows and round-trips via pasteSpiceCard.
    {
        Celine::ModelLibraryPanel panel;
        panel.setSize (panel.getPreferredWidth(), 700);

        panel.showType (ElementType::Triode);
        const auto factoryCard = panel.copyFactorySpiceCard (0);
        REQUIRE (factoryCard.contains (".SUBCKT 12AX7_JJ "));
        CHECK (panel.getStatus().contains ("Copied SPICE .subckt for 12AX7 JJ"));

        // Paste right back into the panel from another type tab.
        panel.showType (ElementType::Diode);
        REQUIRE (panel.pasteSpiceCard (factoryCard));
        CHECK (panel.getShownType() == ElementType::Triode);
        REQUIRE (panel.addNewModel());

        const auto added = library.getLibraryModels (ElementType::Triode).back();
        const auto customCard = panel.copyModelSpiceCard (added.id);
        REQUIRE (customCard.contains (".SUBCKT 12AX7_JJ "));
        CHECK (panel.getStatus().contains ("Copied SPICE .subckt for 12AX7_JJ"));

        // Sheet-only ("Not in your library") row copy works too.
        auto sheetDiode = cardOf (ElementType::Diode, "Brought Zener", "celine:zener-5v1", { { "BV", 6.8 } });
        sheetDiode.id = "friend:brought-zener:12345678";
        sheetDiode.author = "Friend";
        REQUIRE (library.carry (sheetDiode) >= 0);

        panel.showType (ElementType::Diode);
        const auto sheetCard = panel.copyModelSpiceCard (sheetDiode.id);
        REQUIRE (sheetCard.contains (".model Brought_Zener D("));
        CHECK (sheetCard.contains ("* celine: kind=Zener"));
        CHECK (panel.getStatus().contains ("Copied SPICE .model for Brought Zener"));
    }
}

TEST_CASE ("SPICE values read and write as SPICE writes them", "[models]")
{
    const auto read = [] (const juce::String& text)
    {
        double v = -999.0;
        return parseSpiceValue (text, v) ? v : std::numeric_limits<double>::quiet_NaN();
    };

    CHECK (read ("5.46n") == Catch::Approx (5.46e-9));
    CHECK (read ("5.46nA") == Catch::Approx (5.46e-9));
    CHECK (read ("1e-14") == Catch::Approx (1.0e-14));
    CHECK (read ("0.7pF") == Catch::Approx (0.7e-12));
    CHECK (read ("74V") == Catch::Approx (74.0));
    CHECK (read (juce::String::fromUTF8 ("1.32\xce\xa9")) == Catch::Approx (1.32));
    CHECK (read (juce::String::fromUTF8 ("4.7\xc2\xb5")) == Catch::Approx (4.7e-6));
    CHECK (read ("2MEG") == Catch::Approx (2.0e6));
    CHECK (read ("2M") == Catch::Approx (2.0e-3)); // milli, as SPICE has it
    CHECK (read ("-2.16") == Catch::Approx (-2.16));
    CHECK (read (juce::String::fromUTF8 ("787uA/V\xc2\xb2")) == Catch::Approx (787.0e-6));

    for (const auto* bad : { "", "abc", "1.2.3", "n5", "5n-", "--1" })
    {
        INFO (bad);
        CHECK (std::isnan (read (bad)));
    }

    // Every factory figure the panel shows reads back as itself, to four figures.
    for (const auto type : libraryTypes())
        for (int m = 0; m < getFactoryModelCount (type); ++m)
            for (const auto& [name, value] : getFactorySpiceValues (type, m))
            {
                const SpiceParameter* p = nullptr;
                for (const auto& candidate : getSpiceParameters (type))
                    if (name == candidate.name)
                        p = &candidate;

                REQUIRE (p != nullptr);
                const auto text = formatSpiceValue (value, p->getUnit());
                INFO (getModelName (type, m) << " " << name << " " << value << " -> " << text);
                double back = 0.0;
                REQUIRE (parseSpiceValue (text, back));
                CHECK (back == Catch::Approx (value).epsilon (1.0e-3).margin (1.0e-30));
                CHECK (isValidSpiceValue (*p, value));
            }
}

TEST_CASE ("The Library panel lists a type's models and adds, edits, takes out and keeps", "[models][ui]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    library.setAuthor ("Ada");
    Celine::ModelLibraryPanel panel;
    panel.setSize (panel.getPreferredWidth(), 700);

    juce::StringArray changed;
    panel.onModelChanged = [&changed] (const juce::String& id) { changed.add (id); };

    for (const auto type : libraryTypes())
    {
        panel.showType (type);
        CHECK (panel.countRows (Celine::ModelLibraryPanel::RowKind::factory) == getFactoryModelCount (type));
        CHECK (panel.countRows (Celine::ModelLibraryPanel::RowKind::library) == 0);
        CHECK (panel.getNewValueField (getSpiceParameters (type).front().name) != nullptr);
    }

    // Nothing in the panel takes the keyboard but a field.
    for (auto* button : allOf<juce::Button> (panel))
        CHECK (! button->getWantsKeyboardFocus());

    // Every control has a few words for a tooltip, without a full stop.
    for (auto* client : allOf<juce::Component> (panel))
        if (auto* tip = dynamic_cast<juce::SettableTooltipClient*> (client); tip != nullptr && tip->getTooltip().isNotEmpty())
        {
            CHECK (! tip->getTooltip().endsWithChar ('.'));
            CHECK (tip->getTooltip().length() <= 90);
        }

    panel.showType (ElementType::Transistor);

    // A name first.
    CHECK (! panel.addNewModel());
    CHECK (panel.isStatusError());

    // A PNP of its own: BF typed, the rest SPICE's defaults.
    panel.getNewName().setText ("Hot PNP");
    panel.getNewKind().setText ("PNP", juce::sendNotificationSync);

    // A value BF cannot take is refused, and nothing is added.
    panel.getNewValueField ("BF")->setText ("-5");
    CHECK (! panel.addNewModel());
    CHECK (panel.getStatus().contains ("BF must be above zero"));
    CHECK (library.getLibraryModels (ElementType::Transistor).empty());

    panel.getNewValueField ("BF")->setText ("300");
    REQUIRE (panel.addNewModel());
    REQUIRE (library.getLibraryModels (ElementType::Transistor).size() == 1);

    const auto made = library.getLibraryModels (ElementType::Transistor).front();
    CHECK (made.name == "Hot PNP");
    CHECK (made.kind == "PNP");
    CHECK (made.parameters.at ("BF") == Catch::Approx (300.0));
    CHECK (made.parameters.at ("IS") == Catch::Approx (findSpiceParameter (ElementType::Transistor, "IS")->defaultValue));
    CHECK (isReversePolarity (ElementType::Transistor, indexOf (ElementType::Transistor, made.id)));
    CHECK (changed.contains (made.id));
    CHECK (panel.countRows (Celine::ModelLibraryPanel::RowKind::library) == 1);
    CHECK (panel.getNewName().isEmpty());

    // Edited in its row: a value it can take is kept, one it cannot is put back.
    auto* bf = panel.getLibraryField (made.id, "BF");
    REQUIRE (bf != nullptr);
    bf->setText ("1.5k");
    panel.commitLibraryField (made.id, "BF");
    CHECK (library.getLibraryModels (ElementType::Transistor).front().parameters.at ("BF") == Catch::Approx (1500.0));

    bf->setText ("lots");
    panel.commitLibraryField (made.id, "BF");
    CHECK (library.getLibraryModels (ElementType::Transistor).front().parameters.at ("BF") == Catch::Approx (1500.0));
    CHECK (bf->getText() == formatSpiceValue (1500.0, {}));
    CHECK (panel.isStatusError());

    auto* name = panel.getLibraryField (made.id, "NAME");
    REQUIRE (name != nullptr);
    name->setText ("Warm PNP");
    panel.commitLibraryField (made.id, "NAME");
    CHECK (library.getLibraryModels (ElementType::Transistor).front().name == "Warm PNP");
    CHECK (library.getLibraryModels (ElementType::Transistor).front().id == made.id);

    // Its kind, chosen in its row.
    auto* kindBox = panel.getLibraryKindBox (made.id);
    REQUIRE (kindBox != nullptr);
    kindBox->setText ("NPN", juce::sendNotificationSync);
    CHECK (library.getLibraryModels (ElementType::Transistor).front().kind == "NPN");

    // Duplicated: a factory row to the bit, a library row as it is.
    const int mpsa13 = findModelById (ElementType::Transistor, "celine:bjt-mpsa13");
    REQUIRE (panel.duplicateFactoryModel (mpsa13));
    panel.refresh();
    REQUIRE (library.getLibraryModels (ElementType::Transistor).size() == 2);
    const auto twin = library.getLibraryModels (ElementType::Transistor).back();
    CHECK (twin.name == "MPSA13 copy");
    CHECK (twin.kind == "NPN Darlington");
    CHECK (twin.parameters == getFactorySpiceValues (ElementType::Transistor, mpsa13));
    CHECK (twin.author == "Ada");

    REQUIRE (panel.duplicateModel (made.id));
    panel.refresh();
    REQUIRE (library.getLibraryModels (ElementType::Transistor).size() == 3);
    const auto again = library.getLibraryModels (ElementType::Transistor).back();
    CHECK (again.name == "Warm PNP copy");
    CHECK (again.id != made.id);
    CHECK (again.parameters == library.getLibraryModels (ElementType::Transistor).front().parameters);
    CHECK (panel.countRows (Celine::ModelLibraryPanel::RowKind::library) == 3);

    for (const auto& id : { twin.id, again.id })
        library.remove (ElementType::Transistor, id);

    panel.refresh();

    // Taken out, then kept again.
    REQUIRE (panel.removeModel (made.id));
    panel.refresh();
    CHECK (panel.countRows (Celine::ModelLibraryPanel::RowKind::library) == 0);
    CHECK (panel.countRows (Celine::ModelLibraryPanel::RowKind::sheet) == 3);

    REQUIRE (panel.keepModel (made.id));
    panel.refresh();
    CHECK (panel.countRows (Celine::ModelLibraryPanel::RowKind::library) == 1);
    CHECK (panel.countRows (Celine::ModelLibraryPanel::RowKind::sheet) == 2);
}

TEST_CASE ("The palette's Library entry opens the library over the sheet, and Escape closes it", "[models][ui]")
{
    ScratchLibrary scratch;

    runWithinPluginEditor ([] (PluginProcessor& plugin)
    {
        auto* editor = dynamic_cast<PluginEditor*> (plugin.getActiveEditor());
        REQUIRE (editor != nullptr);
        editor->setSize (1400, 900);

        auto& content = Celine::UiScale::contentOf (*editor);

        Celine::ModelLibraryPanel* panel = nullptr;
        Celine::ElementPalette* palette = nullptr;
        Celine::SchematicCanvas* canvas = nullptr;
        Celine::WorkflowTabs* tabs = nullptr;

        for (auto* child : content.getChildren())
        {
            if (auto* p = dynamic_cast<Celine::ModelLibraryPanel*> (child)) panel = p;
            if (auto* p = dynamic_cast<Celine::ElementPalette*> (child)) palette = p;
            if (auto* c = dynamic_cast<Celine::SchematicCanvas*> (child)) canvas = c;
            if (auto* t = dynamic_cast<Celine::WorkflowTabs*> (child)) tabs = t;
        }

        REQUIRE (tabs != nullptr);
        REQUIRE (panel != nullptr);
        REQUIRE (palette != nullptr);
        REQUIRE (canvas != nullptr);
        CHECK (! panel->isVisible());

        juce::Button* entry = nullptr;
        for (auto* button : allOf<juce::Button> (*palette))
            if (button->getButtonText() == "Library")
                entry = button;

        REQUIRE (entry != nullptr);
        CHECK (entry->getTooltip() == "Model library");
        CHECK (entry->getHeight() >= 28); // a row of words, as Undo and Redo are
        CHECK (! entry->getWantsKeyboardFocus());

        // The window nobody sees opens it at once: flush right, clear of the palette.
        entry->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        CHECK (panel->isVisible());
        CHECK (panel->getRight() >= content.getWidth() - 12);
        CHECK (panel->getX() >= palette->getRight());
        CHECK (panel->getWidth() <= panel->getPreferredWidth());

        // One width whatever type it shows: it never jumps at the next resize.
        const auto shownAt = panel->getBounds();
        for (const auto type : Celine::ModelLibraryPanel::getTypes())
        {
            panel->showType (type);
            editor->setSize (1401, 900);
            editor->setSize (1400, 900);
            CHECK (panel->getBounds() == shownAt);
        }

        // Folding the palette under it moves it along: it widens into the room, and back.
        juce::Button* fold = nullptr;
        for (auto* button : allOf<juce::Button> (*palette))
            if (button->getName() == "Fold palette")
                fold = button;

        REQUIRE (fold != nullptr);
        const int openLeft = panel->getX();
        fold->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        CHECK (palette->isCollapsed());
        CHECK (panel->getX() >= palette->getRight());
        CHECK (panel->getX() <= openLeft);
        fold->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        CHECK (! palette->isCollapsed());
        CHECK (panel->getX() == openLeft);
        CHECK (panel->getX() >= palette->getRight());

        // A wheel over the new model's row, the column titles or the scroll bar scrolls the
        // table sideways, as one over the rows does.
        panel->showType (SchematicModel::ElementType::Transistor);
        juce::Viewport* table = nullptr;
        for (auto* child : panel->getChildren())
            if (auto* v = dynamic_cast<juce::Viewport*> (child))
                table = v;

        REQUIRE (table != nullptr);
        REQUIRE (table->getHorizontalScrollBar().isVisible());

        const auto wheelOver = [&] (juce::Component& over, float dx, float dy)
        {
            juce::MouseWheelDetails wheel {};
            wheel.deltaX = dx;
            wheel.deltaY = dy;
            const auto centre = over.getLocalBounds().getCentre().toFloat();
            const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), centre, juce::ModifierKeys(), juce::MouseInputSource::defaultPressure,
                                      0.0f, 0.0f, 0.0f, 0.0f, &over, &over, juce::Time::getCurrentTime(), centre,
                                      juce::Time::getCurrentTime(), 0, false);
            over.mouseWheelMove (e, wheel);

            // A scroll bar tells its viewport asynchronously.
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        };

        for (auto* over : { static_cast<juce::Component*> (&panel->getNewName()), static_cast<juce::Component*> (&table->getHorizontalScrollBar()) })
        {
            INFO (over->getName());
            table->setViewPosition (0, 0);
            wheelOver (*over, 0.0f, -0.5f);
            CHECK (table->getViewPositionX() > 0);

            table->setViewPosition (0, 0);
            wheelOver (*over, -0.5f, 0.0f);
            CHECK (table->getViewPositionX() > 0);
        }

        // Scrolled to the far right, the new row and both rows of titles still reach the
        // panel's edge: each is a holder's one child, as wide as the holder at least.
        table->setViewPosition (table->getViewedComponent()->getWidth(), 0);
        int spans = 0;
        for (auto* holder : panel->getChildren())
            if (holder->getNumChildComponents() == 1 && dynamic_cast<juce::Viewport*> (holder) == nullptr
                && dynamic_cast<juce::Button*> (holder) == nullptr && dynamic_cast<juce::TextEditor*> (holder) == nullptr)
            {
                INFO (holder->getBounds().toString());
                CHECK (holder->getChildComponent (0)->getRight() >= holder->getWidth());
                ++spans;
            }

        CHECK (spans >= 3);
        table->setViewPosition (0, 0);

        // Escape on the sheet closes it before anything else.
        CHECK (canvas->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
        CHECK (! panel->isVisible());

        // Another page closes it too.
        entry->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        CHECK (panel->isVisible());
        tabs->setWorkflow (Celine::Workflow::bench, juce::sendNotificationSync);
        CHECK (! panel->isVisible());
        tabs->setWorkflow (Celine::Workflow::design, juce::sendNotificationSync);
    });
}

/*
    A click away from a library field ends the typing. A window nobody sees cannot hold the
    keyboard, so this puts the editor on the desktop for a moment: hidden, like the other
    tests that do.

        ./Tests "[.libraryfocus]"
*/
TEST_CASE ("A click away from a library field commits it, clears its selection and gives the sheet the keyboard back", "[.libraryfocus]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();
    const auto id = library.add (cardOf (ElementType::Transistor, "Warm"));

    runWithinPluginEditor ([&] (PluginProcessor& plugin)
    {
        auto* editor = dynamic_cast<PluginEditor*> (plugin.getActiveEditor());
        REQUIRE (editor != nullptr);
        editor->setSize (1400, 900);
        editor->addToDesktop (juce::ComponentPeer::windowIsTemporary);
        editor->setVisible (true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

        auto& content = Celine::UiScale::contentOf (*editor);
        Celine::ModelLibraryPanel* panel = nullptr;
        Celine::ElementPalette* palette = nullptr;
        Celine::SchematicCanvas* canvas = nullptr;

        for (auto* child : content.getChildren())
        {
            if (auto* p = dynamic_cast<Celine::ModelLibraryPanel*> (child)) panel = p;
            if (auto* p = dynamic_cast<Celine::ElementPalette*> (child)) palette = p;
            if (auto* c = dynamic_cast<Celine::SchematicCanvas*> (child)) canvas = c;
        }

        REQUIRE (panel != nullptr);
        REQUIRE (palette != nullptr);
        REQUIRE (canvas != nullptr);

        for (auto* button : allOf<juce::Button> (*palette))
            if (button->getButtonText() == "Library")
                button->triggerClick();

        juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
        panel->showType (ElementType::Transistor);

        // Typed into, then a click on the row's own kind box, on the panel's status line, and
        // on the palette: each time the field lets go, commits, and the sheet has the
        // keyboard. A click on the field itself keeps it.
        int typed = 0;
        for (const auto& away : { juce::String ("kind box"), juce::String ("status line"), juce::String ("palette") })
        {
            INFO (away);
            auto* field = panel->getLibraryField (id, "BF");
            REQUIRE (field != nullptr);
            field->grabKeyboardFocus();
            REQUIRE (field->hasKeyboardFocus (true));
            const double bf = 201.0 + typed++;
            field->setText (juce::String (bf), false);
            field->selectAll();

            editor->releaseLibraryField (field);
            CHECK (field->hasKeyboardFocus (true));

            if (away == "kind box")
                editor->releaseLibraryField (panel->getLibraryKindBox (id));
            else if (away == "status line")
                editor->releaseLibraryField (panel);
            else
                editor->releaseLibraryField (palette);

            // The field reports losing the keyboard as a message of its own.
            juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
            INFO ("field now reads " << field->getText() << ", the status " << panel->getStatus());
            CHECK (! field->hasKeyboardFocus (true));
            CHECK (field->getHighlightedRegion().isEmpty()); // nothing left lit
            CHECK (canvas->hasKeyboardFocus (true));
            CHECK (library.getLibraryModels (ElementType::Transistor).front().parameters.at ("BF") == Catch::Approx (bf));
        }

        editor->removeFromDesktop();
    });
}

TEST_CASE ("Adjacent IEEE-754 double values remain distinct across contentHash, XML, update, and carry", "[models]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();

    const double baseIs = 2.52e-9;
    const double nextIs = std::nextafter (baseIs, 1.0);
    REQUIRE_FALSE (juce::exactlyEqual (baseIs, nextIs));

    auto m1 = cardOf (ElementType::Diode, "Precision", {}, { { "IS", baseIs }, { "RS", 0.568 } });
    const auto id = library.add (m1);
    REQUIRE (id.isNotEmpty());

    auto m2 = m1;
    m2.id = id;
    m2.parameters["IS"] = nextIs;

    // 1. Exact IEEE-754 contentHash separates 1-ULP neighbors.
    CHECK (m1.contentHash() != m2.contentHash());
    CHECK_FALSE (m1.sameSimulationAs (m2));

    // 2. XML round-trip preserves exact bit patterns and hashes.
    {
        const auto xml = m2.toValueTree().createXml();
        REQUIRE (xml != nullptr);
        const auto parsedXml = juce::XmlDocument::parse (xml->toString());
        REQUIRE (parsedXml != nullptr);
        UserModel roundTripped;
        REQUIRE (UserModel::fromValueTree (juce::ValueTree::fromXml (*parsedXml), roundTripped));
        CHECK (juce::exactlyEqual (roundTripped.parameters.at ("IS"), nextIs));
        CHECK (roundTripped.contentHash() == m2.contentHash());
    }

    // 3. carry() with a 1-ULP-different sheet copy must NOT alias onto the library copy.
    const int libSlot = library.findLibrarySlot (ElementType::Diode, id);
    REQUIRE (libSlot >= 0);
    const int carriedSlot = library.carry (m2);
    CHECK (carriedSlot >= 0);
    CHECK (carriedSlot != libSlot);
    CHECK (library.differsFromLibrary (ElementType::Diode, carriedSlot));

    // 4. update() with a 1-ULP change persists the new double instead of treating it as unchanged.
    REQUIRE (library.update (m2));
    const auto stored = library.get (ElementType::Diode, libSlot);
    REQUIRE (stored.has_value());
    CHECK (juce::exactlyEqual (stored->parameters.at ("IS"), nextIs));

    // 5. Legacy %.14e modelHash in an older saved sheet still resolves cleanly.
    Schematic oldSheet;
    Examples::load (oldSheet, 0);
    setDiodes (oldSheet, indexOf (ElementType::Diode, id));
    auto oldTree = oldSheet.toValueTree();
    const auto legacyHash = stored->legacyContentHash();
    for (int i = 0; i < oldTree.getNumChildren(); ++i)
    {
        auto child = oldTree.getChild (i);
        if (child.hasType ("ELEMENT") && child.hasProperty ("modelHash"))
            child.setProperty ("modelHash", legacyHash, nullptr);
    }

    Schematic reopened;
    reopened.restoreFromValueTree (oldTree);
    CHECK (reopened.getLoadWarnings().isEmpty());
}

TEST_CASE ("Loading a preset with an invalid carried model surfaces build failure in the editor console", "[models][plugin][ui]")
{
    ScratchLibrary scratch;

    const auto tempFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("celine-bad-carried-" + juce::Uuid().toString() + ".celsch");
    {
        PluginProcessor writer;
        Examples::load (writer.getSchematic(), 0);
        const auto id = ModelLibrary::instance().add (cardOf (ElementType::Diode, "Fine", {}, { { "N", 1.7 } }));
        setDiodes (writer.getSchematic(), indexOf (ElementType::Diode, id));

        auto doc = writer.createDocument();
        auto drawing = doc.getChildWithName ("SCHEMATIC");
        auto models = drawing.getChildWithName ("MODELS");
        REQUIRE (models.getNumChildren() == 1);
        auto spice = models.getChild (0).getChildWithName ("SPICE");
        REQUIRE (spice.isValid());
        spice.setProperty ("N", "0", nullptr);
        // Keep modelHash aligned with the corrupted carried snapshot.
        UserModel broken;
        REQUIRE (UserModel::fromValueTree (models.getChild (0), broken));
        for (int i = 0; i < drawing.getNumChildren(); ++i)
            if (auto el = drawing.getChild (i); el.hasType ("ELEMENT") && el.hasProperty ("modelHash"))
                el.setProperty ("modelHash", broken.contentHash(), nullptr);

        const auto xml = doc.createXml();
        REQUIRE (xml != nullptr);
        REQUIRE (xml->writeTo (tempFile));
    }

    scratch.moveToAnotherMachine();

    runWithinPluginEditor ([&] (PluginProcessor& plugin)
    {
        auto* editor = dynamic_cast<PluginEditor*> (plugin.getActiveEditor());
        REQUIRE (editor != nullptr);
        editor->setSize (1280, 840);

        Celine::MessageConsole* console = nullptr;
        Celine::RebuildButton* rebuildBtn = nullptr;
        std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
        {
            if (auto* cn = dynamic_cast<Celine::MessageConsole*> (&c)) console = cn;
            if (auto* rb = dynamic_cast<Celine::RebuildButton*> (&c)) rebuildBtn = rb;
            for (auto* child : c.getChildren()) walk (*child);
        };
        walk (*editor);
        REQUIRE (console != nullptr);
        REQUIRE (rebuildBtn != nullptr);

        const bool loadReturned = editor->loadPresetFile (tempFile);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);

        CHECK_FALSE (loadReturned);
        CHECK (plugin.didLastBuildFail());
        CHECK (console->hasProblems());
        CHECK (console->isVisible());
        CHECK (rebuildBtn->isFailed());
    });

    tempFile.deleteFile();
}

/*
    The library open over DESIGN, rendered to look at, with a model of the user's and one a
    sheet brought. Hidden; written to the folder LIBRARY_PICTURES names, else
    library-pictures in the temp folder.

        ./Tests "[.librarypictures]"
*/
TEST_CASE ("The model library over the sheet (pictures)", "[.librarypictures]")
{
    ScratchLibrary scratch;
    auto& library = ModelLibrary::instance();
    library.setAuthor ("Ada");
    library.add (cardOf (ElementType::Transistor, "Hot 2N3906", "celine:bjt-2n3906", { { "BF", 320.0 } }));

    auto brought = cardOf (ElementType::Transistor, "Bob's AC128", "celine:bjt-ac128", { { "BF", 85.0 } });
    brought.id = "bob:bobs-ac128:0badf00d";
    brought.author = "Bob";
    library.carry (brought);

    const auto folderName = juce::SystemStats::getEnvironmentVariable ("LIBRARY_PICTURES", {});
    const auto folder = folderName.isNotEmpty() ? juce::File (folderName)
                                                : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("library-pictures");
    folder.createDirectory();

    runWithinPluginEditor ([&] (PluginProcessor& plugin)
    {
        auto* editor = plugin.getActiveEditor();
        REQUIRE (editor != nullptr);

        for (const auto& size : { juce::Point<int> (1400, 900), juce::Point<int> (1180, 796), juce::Point<int> (1900, 1000) })
        {
            editor->setSize (size.x, size.y);

            Celine::ModelLibraryPanel* panel = nullptr;
            Celine::ElementPalette* palette = nullptr;
            for (auto* child : Celine::UiScale::contentOf (*editor).getChildren())
            {
                if (auto* p = dynamic_cast<Celine::ModelLibraryPanel*> (child)) panel = p;
                if (auto* p = dynamic_cast<Celine::ElementPalette*> (child)) palette = p;
            }

            REQUIRE (panel != nullptr);
            REQUIRE (palette != nullptr);

            if (! panel->isVisible())
                palette->onLibraryChosen();

            for (const auto type : { ElementType::Diode, ElementType::Transistor, ElementType::Mosfet,
                                     ElementType::Triode, ElementType::Pentode, ElementType::VacuumDiode })
            {
                panel->showType (type);
                const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f);
                const auto file = folder.getChildFile ("library-" + juce::String (size.x) + "-" + juce::String ((int) type) + ".png");
                file.deleteFile();

                if (auto stream = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream()))
                    juce::PNGImageFormat().writeImageToStream (image, *stream);
            }
        }

        WARN (folder.getFullPathName());
    });
}
