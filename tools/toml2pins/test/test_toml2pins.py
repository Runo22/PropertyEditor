"""Tests for toml2pins.py:  python -m unittest discover -s tools/toml2pins/test"""

import io
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import toml2pins  # noqa: E402


def run(toml_text, *args):
    """Convert TOML text; returns (exit code, pin list text, warnings)."""
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "in.toml")
        with open(src, "w", encoding="utf-8") as f:
            f.write(toml_text)
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            try:
                code = toml2pins.main([src, "-c", "Comp_*_T", *args])
            except SystemExit as e:  # argparse errors
                code = e.code
        warnings = [l[len("warning: "):] for l in err.getvalue().splitlines() if l.startswith("warning: ")]
        return code, out.getvalue(), warnings


def body(text):
    """The field lines only (no header, no blank lines)."""
    return [l for l in text.splitlines() if l and not l.startswith("#") and not l.startswith("@")]


class Sample(unittest.TestCase):
    def test_sample_matches_expected(self):
        with open(os.path.join(HERE, "sample_expected.txt"), encoding="utf-8") as f:
            expected = f.read()
        out = io.StringIO()
        with redirect_stdout(out), redirect_stderr(io.StringIO()):
            code = toml2pins.main([os.path.join(HERE, "sample.toml"), "-c", "ExtU_ModelA_*_T", "--fix-arrays"])
        self.assertEqual(code, 0)
        self.assertEqual(out.getvalue(), expected)


class Entries(unittest.TestCase):
    def test_numbers(self):
        _, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\n'
                         'a = { range = { min = -1e4, max = 2.5e-3, step = 1, precision = 2.0 } }\n')
        self.assertEqual(body(text), ["[T]", "a | min=-10000 max=0.0025 step=1 precision=2"])
        self.assertEqual(w, [])

    def test_empty_table_is_a_plain_line(self):
        _, text, _ = run('[[filters]]\ntitle="T"\n[filters.filter]\na = {}\n"b[0]" = {}\n')
        self.assertEqual(body(text), ["[T]", "a", "b[0]"])

    def test_alias_only(self):
        _, text, _ = run('[[filters]]\ntitle="T"\n[filters.filter]\na = { alias = "Speed" }\n')
        self.assertEqual(body(text), ["[T]", "a | Speed"])

    def test_alias_that_reads_like_options_gets_a_third_column(self):
        _, text, _ = run('[[filters]]\ntitle="T"\n[filters.filter]\na = { alias = "k=1" }\n')
        self.assertEqual(body(text), ["[T]", "a | k=1 |"])

    def test_alias_with_bar_and_comment(self):
        _, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\na = { alias = "x | y # z" }\n')
        self.assertEqual(body(text), ["[T]", "a | x / y #z"])
        self.assertEqual(len(w), 2)

    def test_combo_bad_values(self):
        _, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\n'
                         'a = { combobox = [0.0, "on", 1.0, 1] }\nb = { combobox = [] }\n')
        self.assertEqual(body(text), ["[T]", "a | combo=0,1", "b"])
        self.assertTrue(any("'on' is not a number" in x for x in w))
        self.assertTrue(any("twice" in x for x in w))
        self.assertTrue(any("empty" in x for x in w))

    def test_bools_in_combo(self):
        _, text, _ = run('[[filters]]\ntitle="T"\n[filters.filter]\na = { combobox = [false, true] }\n')
        self.assertEqual(body(text), ["[T]", "a | combo=0,1"])

    def test_unknown_keys_are_kept_as_comments(self):
        _, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\n'
                         'a = { unit = "deg", range = { min = 0, max = 1, wrap = true } }\n')
        self.assertIn("# left out: unit = 'deg'", text)
        self.assertIn("# left out: range.wrap = True", text)
        self.assertEqual(body(text), ["[T]", "a | min=0 max=1"])
        self.assertEqual(len(w), 2)

    def test_min_above_max_is_kept_and_warned(self):
        _, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\na = { range = { min = 5, max = 1 } }\n')
        self.assertEqual(body(text), ["[T]", "a | min=5 max=1"])
        self.assertTrue(any("above max" in x for x in w))

    def test_bad_precision(self):
        _, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\na = { range = { precision = 1.5 } }\n')
        self.assertEqual(body(text), ["[T]", "a"])
        self.assertTrue(any("precision" in x for x in w))

    def test_not_a_table(self):
        _, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\na = 3\n')
        self.assertIn("# was: a = 3", text)
        self.assertEqual(body(text), ["[T]", "a"])
        self.assertEqual(len(w), 1)

    def test_field_with_space(self):
        _, _, w = run('[[filters]]\ntitle="T"\n[filters.filter]\n"a b" = {}\n')
        self.assertTrue(any("space" in x for x in w))


class Groups(unittest.TestCase):
    def test_missing_title(self):
        _, text, w = run('[[filters]]\n[filters.filter]\na = {}\n')
        self.assertEqual(body(text), ["[Group 1]", "a"])
        self.assertTrue(any("no title" in x for x in w))

    def test_brackets_in_title(self):
        _, text, _ = run('[[filters]]\ntitle="A [x]"\n[filters.filter]\na = {}\n')
        self.assertEqual(body(text)[0], "[A (x)]")

    def test_same_field_twice(self):
        _, _, w = run('[[filters]]\ntitle="A"\n[filters.filter]\na = {}\n'
                      '[[filters]]\ntitle="B"\n[filters.filter]\na = {}\n')
        self.assertTrue(any("shows it once" in x for x in w))

    def test_empty_group(self):
        _, text, w = run('[[filters]]\ntitle="A"\n')
        self.assertEqual(body(text), ["[A]"])
        self.assertTrue(any("no fields" in x for x in w))

    def test_no_filters(self):
        _, _, w = run('x = 1\n')
        self.assertTrue(any("no [[filters]]" in x for x in w))


class Arrays(unittest.TestCase):
    def test_two_arrays_sharing_an_index_are_not_one(self):
        code, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\n'
                            '"flap1[0]" = {}\n"flap2[0]" = {}\n', "--fix-arrays")
        self.assertEqual(body(text), ["[T]", "flap1[0]", "flap2[0]"])
        self.assertEqual(w, [])

    def test_no_clear_spelling(self):
        _, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\n'
                         '"enabledFlags[0]" = {}\n"enabeldFlags[1]" = {}\n', "--fix-arrays")
        self.assertEqual(body(text), ["[T]", "enabledFlags[0]", "enabeldFlags[1]"])
        self.assertTrue(any("no clear spelling" in x for x in w))

    def test_majority_wins(self):
        _, text, _ = run('[[filters]]\ntitle="T"\n[filters.filter]\n'
                         '"enabledFlags[0]" = {}\n"enabledFlags[1]" = {}\n"enabeldFlags[2]" = {}\n', "--fix-arrays")
        self.assertEqual(body(text), ["[T]", "enabledFlags[0]", "enabledFlags[1]", "enabledFlags[2]"])

    def test_without_fix_only_a_warning(self):
        _, text, w = run('[[filters]]\ntitle="T"\n[filters.filter]\n'
                         'enabledFlags = {}\n"enabeldFlags[1]" = {}\n')
        self.assertIn("enabeldFlags[1]", body(text))
        self.assertTrue(any("Probably enabledFlags" in x for x in w))


class Command(unittest.TestCase):
    def test_strict(self):
        code, _, _ = run('[[filters]]\n[filters.filter]\na = {}\n', "--strict")
        self.assertEqual(code, 1)

    def test_not_toml(self):
        code, _, _ = run('[[filters\n')
        self.assertEqual(code, 2)

    def test_bad_component(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "in.toml")
            open(src, "w").close()
            with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as e:
                toml2pins.main([src, "-c", "Comp.T"])
            self.assertEqual(e.exception.code, 2)

    def test_output_file(self):
        with tempfile.TemporaryDirectory() as d:
            src, dst = os.path.join(d, "in.toml"), os.path.join(d, "pins.txt")
            with open(src, "w") as f:
                f.write('[[filters]]\ntitle="T"\n[filters.filter]\na = { alias = "Hız" }\n')
            with redirect_stderr(io.StringIO()):
                self.assertEqual(toml2pins.main([src, "-c", "C", "-o", dst]), 0)
            with open(dst, encoding="utf-8") as f:
                self.assertIn("a | Hız", f.read())


if __name__ == "__main__":
    unittest.main()
