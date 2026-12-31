#!/usr/bin/env python3
"""python3 tools/schematic-import/test_celine_import.py -- needs no build."""
import copy
import contextlib
import io
import json
import random
import tempfile
import unittest
from pathlib import Path

import celine_import as ci

TABLE = ci.load_table()
EXAMPLE = json.loads((ci.HERE / "examples/lm386-gain-200.json").read_text())


def load(spec):
    problems = ci.Problems()
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "c.json"
        path.write_text(json.dumps(spec))
        spec, parts = ci.read_circuit(path, TABLE, problems)
        if not problems.errors:
            ci.check_circuit(spec, parts, problems)
        return spec, parts, problems


def errors_after(change):
    spec = copy.deepcopy(EXAMPLE)
    change(spec)
    return " | ".join(load(spec)[2].errors)


def draw(spec):
    spec, parts, problems = load(spec)
    assert not problems.errors, problems.errors
    sheet, fallbacks = ci.draw(parts, TABLE, [n for n in spec.get("supplies", {})])
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "c.celsch"
        ci.write_sheet(path, sheet, parts, TABLE)
        ci.compare_connectivity(parts, ci.read_sheet_nets(path, TABLE), problems, "the drawing")
    return problems.errors, fallbacks


class Values(unittest.TestCase):
    def test_readings(self):
        for text, unit, value in (("4k7", "ohm", 4700), ("1M", "ohm", 1e6), ("2M2", "ohm", 2.2e6), ("470R", "ohm", 470),
                                  ("4R7", "ohm", 4.7), ("0.022uF", "F", 22e-9), ("4n7", "F", 4.7e-9), ("500mmf", "F", 5e-10),
                                  (".1mfd", "F", 1e-7), ("47 µF", "F", 47e-6), ("9V", "V", 9), ("500mH", "H", 0.5)):
            self.assertAlmostEqual(ci.parse_value(text, unit) / value, 1, msg=text)

    def test_unclear_readings_are_refused(self):
        for text, unit in ((".022", "F"), (0.022, "F"), ("10m", "ohm"), ("10mF", "F"), ("abc", "ohm"), ("4.7k2", "ohm")):
            with self.assertRaises(ValueError, msg=str(text)):
                ci.parse_value(text, unit)

    def test_standard_values(self):
        for value in (4700, 22e-9, 1e6, 2.5e-10, 1.21e3):
            self.assertTrue(ci.is_standard(value), value)
        for value in (4100, 72e3, 23e-9):
            self.assertFalse(ci.is_standard(value), value)


class Checks(unittest.TestCase):
    def test_the_example_is_clean(self):
        self.assertEqual(load(EXAMPLE)[2].errors, [])

    def test_misreadings_are_caught(self):
        def part(spec, ref):
            return next(p for p in spec["parts"] if p["ref"] == ref)
        self.assertIn("read as 100", errors_after(lambda s: part(s, "R1").update(value="100")))
        self.assertIn("second", errors_after(lambda s: part(s, "C2")["pins"].update({"1": "p1"})))
        self.assertTrue(errors_after(lambda s: s["parts"].remove(part(s, "R1"))))
        self.assertIn("pins should be", errors_after(lambda s: part(s, "P1")["pins"].pop("w")))
        self.assertIn("no FOO", errors_after(lambda s: part(s, "U1").update(model="FOO")))
        swapped = {"+": "p8", "-": "p1"}
        self.assertIn("reading", errors_after(lambda s: part(s, "C1").update(pins=swapped)))


def tiny_pdf(rotate, *pages):
    """A PDF of 720 x 360 point pages; each page is a list of (x, y, text), y up."""
    objects = ["<< /Type /Catalog /Pages 2 0 R >>", "", "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"]
    kids = []
    for page in pages:
        stream = "".join(f"BT /F1 12 Tf {x} {y} Td ({text}) Tj ET\n" for x, y, text in page)
        kids.append(f"{len(objects) + 1} 0 R")
        objects.append(f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 720 360] /Rotate {rotate} "
                       f"/Resources << /Font << /F1 3 0 R >> >> /Contents {len(objects) + 2} 0 R >>")
        objects.append(f"<< /Length {len(stream)} >>\nstream\n{stream}endstream")
    objects[1] = f"<< /Type /Pages /Kids [{' '.join(kids)}] /Count {len(kids)} >>"
    body, offsets = "%PDF-1.4\n", []
    for number, content in enumerate(objects, 1):
        offsets.append(len(body))
        body += f"{number} 0 obj\n{content}\nendobj\n"
    table = "".join(f"{o:010d} 00000 n \n" for o in offsets)
    return (f"{body}xref\n0 {len(objects) + 1}\n0000000000 65535 f \n{table}trailer\n"
            f"<< /Size {len(objects) + 1} /Root 1 0 R >>\nstartxref\n{len(body)}\n%%EOF\n").encode()


@unittest.skipUnless(any((ci.REPO / "Builds/schematic-import-python").glob("**/pypdfium2")), "run `celine_import.py view` once first")
class Pdfs(unittest.TestCase):
    def view(self, data, page=None):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "s.pdf"
            source.write_bytes(data)
            with contextlib.redirect_stdout(io.StringIO()):
                code = ci.run_view(source, None, page)
            made = {p.name: p.read_text() if p.suffix == ".json" else "" for p in Path(folder).glob("s-pages/*")}
        return code, made

    def test_words_land_where_they_are_drawn(self):
        # Near the top left of the page as stored; a quarter turn clockwise puts that top right.
        for rotate, size, place in ((0, [1600, 800], (240, 80)), (90, [800, 1600], (720, 240))):
            code, made = self.view(tiny_pdf(rotate, [(100, 320, "R1 4k7")]))
            self.assertEqual(code, 0)
            page = json.loads(made["page-1-text.json"])
            self.assertEqual(page["size"], size)
            self.assertEqual([w[0] for w in page["words"]], ["R1", "4k7"])
            for wanted, got in zip(place, page["words"][0][1:]):
                self.assertAlmostEqual(wanted, got, delta=20, msg=f"rotated {rotate}")
            self.assertTrue(any("-r1c" in name for name in made), "no close-ups")

    def test_a_long_file_gives_overviews_first(self):
        data = tiny_pdf(0, [(100, 100, "Contents")], [(100, 100, "R1")])
        self.assertEqual({"page-1.png", "page-2.png"}, {n for n in self.view(data)[1] if n.endswith(".png")})
        self.assertTrue(any(n.startswith("page-2-r") for n in self.view(data, "2")[1]))

    def test_a_broken_file_is_an_error(self):
        self.assertNotEqual(self.view(b"%PDF-1.4 nonsense")[0], 0)
        self.assertNotEqual(self.view(b"nothing at all")[0], 0)


class TextLayer(unittest.TestCase):
    def warnings(self, words, **extra):
        spec = {**copy.deepcopy(EXAMPLE), **extra}
        problems = ci.Problems()
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "t.json").write_text(json.dumps({"words": [[w, 10, 10] for w in words]}))
            path = Path(folder) / "c.json"
            path.write_text(json.dumps({"text_layer": "t.json", **spec}))
            spec, parts = ci.read_circuit(path, TABLE, problems)
            problems.warnings.clear()
            ci.check_text_layer(path, spec, parts, problems)
        return " | ".join(problems.warnings)

    PRINTED = ["10", "kΩ", "LM386", "10µF", "0.05uF", "R1", "10", "250", "uF", "8Ω"]

    def test_agreement_is_silent(self):
        self.assertEqual(self.warnings(self.PRINTED), "")

    def test_a_misread_value_is_named(self):
        self.assertIn("C3: 250uF", self.warnings([w for w in self.PRINTED if w != "250"]))

    def test_a_missed_part_is_named(self):
        self.assertIn("R99", self.warnings([*self.PRINTED, "R99"]))
        self.assertEqual(self.warnings([*self.PRINTED, "R99"], left_out=["R99"]), "")

    def test_captions_round_a_scan_are_not_the_drawing(self):
        self.assertEqual(self.warnings(["Typical", "Applications"]), "")

    def test_pages_are_set_side_by_side(self):
        parts = [{"at": [100, 50]}, {"at": [900, 60]}, {"at": [100, 50], "page": 2}]
        ci.side_by_side(parts)
        self.assertEqual([p["at"][0] for p in parts], [100, 900, 1020])


class Models(unittest.TestCase):
    def test_every_alias_names_a_model(self):
        for kind, names in ci.SAME.items():
            for printed in names:
                self.assertIsNotNone(ci.find_model(TABLE, kind, printed), f"{kind} {printed}")


class Drawing(unittest.TestCase):
    def test_examples_draw_what_they_say(self):
        for path in (ci.HERE / "examples").glob("*.json"):
            self.assertEqual(draw(json.loads(path.read_text()))[0], [], path.name)

    def test_random_circuits_draw_what_they_say(self):
        """Any circuit, however tangled, comes back from the file with the nets it went in with."""
        kinds = {"resistor": {"value": "10k"}, "capacitor": {"value": "10n"}, "bjt": {"model": "2N3904"},
                 "opamp": {"model": "TL072", "v+": 9}, "triode": {"model": "12AX7"}, "diode": {"model": "1N4148"},
                 "pot": {"value": "100k", "taper": "B"}, "spdt": {}, "sp3t": {}, "6way": {"throw": "4"}, "pentode": {"model": "EL34"},
                 "transformer_ct": {"primary_turns": 1, "secondary_turns": 20}, "jfet": {"model": "J201"}}
        for seed in range(12):
            rng = random.Random(seed)
            count = rng.randint(8, 30)
            nets = ["gnd", "vcc", "in", "out"] + [f"n{i}" for i in range(count)]
            parts = []
            for i in range(count):
                kind = rng.choice(list(kinds))
                pins = {p: rng.choice(nets) for p in ci.KINDS[kind][1]}
                parts.append({"ref": f"X{i}", "type": kind, "pins": pins, "at": [rng.randint(0, 900), rng.randint(0, 600)],
                              **kinds[kind]})
            parts += [{"ref": "I", "type": "input", "pins": {"1": "in"}, "at": [0, 300]},
                      {"ref": "O", "type": "output", "pins": {"1": "out"}, "at": [900, 300]},
                      {"ref": "G", "type": "resistor", "value": "1M", "pins": {"1": "in", "2": "gnd"}, "at": [20, 400]}]
            problems = ci.Problems()
            with tempfile.TemporaryDirectory() as folder:
                source, target = Path(folder) / "c.json", Path(folder) / "c.celsch"
                source.write_text(json.dumps({"parts": parts, "supplies": {"vcc": 9}}))
                _, read = ci.read_circuit(source, TABLE, problems)
                sheet, _ = ci.draw(read, TABLE, ["vcc"])
                ci.write_sheet(target, sheet, read, TABLE)
                ci.compare_connectivity(read, ci.read_sheet_nets(target, TABLE), problems, "the drawing")
            self.assertEqual(problems.errors, [], f"seed {seed}")


if __name__ == "__main__":
    unittest.main()
