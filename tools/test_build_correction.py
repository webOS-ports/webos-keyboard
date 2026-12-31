#!/usr/bin/env python3
"""Tests for build_correction.py.

    python3 -I tools/test_build_correction.py
"""
import bz2
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import build_correction as bc  # noqa: E402


def counts(*sentences):
    """Counts of (sentence, times) pairs."""
    c = bc.Counts()
    for sentence, times in sentences:
        for _ in range(times):
            c.add(sentence)
    return c


def table(c, language="en"):
    return {bare: (written, rule, before) for bare, written, _, rule, before in bc.rows(c, language)}


class Context(unittest.TestCase):
    def test_as_the_keyboard_has_it(self):
        # Correction::contextOf() in src/lib/logic/correction.cpp; see its tests.
        self.assertEqual(bc.context("think"), "think")
        self.assertEqual(bc.context("don't"), "t")
        self.assertEqual(bc.context("i'm"), "am")
        self.assertEqual(bc.context("we'll"), "will")
        self.assertEqual(bc.context("it's"), "is")
        self.assertEqual(bc.context("l'homme"), "homme")

    def test_what_a_word_follows(self):
        c = counts(("I'm sure it\u2019s late, peut-\u00eatre oui. (Well) \u00abDone\u00bb 5 now", 1))
        self.assertEqual(dict(c.after["i'm"]), {"<s>": 1})
        self.assertEqual(dict(c.after["sure"]), {"am": 1})
        # The typographic apostrophe is the plain one.
        self.assertEqual(dict(c.after["it's"]), {"sure": 1})
        self.assertEqual(dict(c.after["late"]), {"is": 1})
        self.assertEqual(dict(c.after["peut"]), {"<,>": 1})
        # After a hyphen, a bracket or a number there is no telling; nor after a word joined to one.
        for word in ("\u00eatre", "oui", "well", "done", "now"):
            self.assertNotIn(word, c.after)
        self.assertEqual(c.words["\u00eatre"], 1)


class Rows(unittest.TestCase):
    def test_always(self):
        t = table(counts(("We don't know.", 30), ("They dont care.", 2)))
        self.assertEqual(t, {"dont": ("don't", "always", [])})

    def test_too_few(self):
        self.assertEqual(table(counts(("We don't know.", bc.MIN_FORM - 1))), {})

    def test_after(self):
        t = table(counts(("We think we'll go.", 30), ("We were well.", 40), ("We hope we'll go", 9)))
        self.assertEqual(t, {"well": ("we'll", "after", ["think"])})

    def test_after_nothing_is_left_out(self):
        self.assertEqual(table(counts(("They said we'll go.", 30), ("They said well done.", 30))), {})

    def test_the_bare_word_far_commoner_is_left_out(self):
        t = table(counts(("So what time's good?", 20), ("Many times over.", 20 * bc.ALWAYS)), "nl")
        self.assertEqual(t, {})

    def test_unless(self):
        t = table(counts(("We won't go.", 800), ("As was his wont.", 6)))
        self.assertEqual(t, {"wont": ("won't", "unless", ["his"])})

    def test_capitals(self):
        t = table(counts(("Now I'm here.", 30), ("See what Tom's got.", 30), ("Ask Mr O'Brien now.", 30)))
        self.assertEqual(t, {"im": ("I'm", "always", [])})

    def test_names_are_not_words_before(self):
        t = table(counts(("Says Tom we'll go.", 30), ("We guess we'll go.", 30), ("All is well.", 60)))
        self.assertEqual(t["well"], ("we'll", "after", ["guess"]))

    def test_english_possessives(self):
        c = counts(("Here it's good.", 300), ("Here the dog's bowl is.", 30), ("One day's work is good.", 30),
                   ("Some days are good.", 31), ("It is a day.", 300), ("Not its own.", 300))
        self.assertEqual(sorted(table(c)), ["its"])
        # Dutch plurals are written so.
        self.assertEqual(table(counts(("Twee foto's hier.", 30)), "nl"), {"fotos": ("foto's", "always", [])})

    def test_score(self):
        self.assertEqual(bc.score(0, 100), 0)
        self.assertEqual(bc.score(100, 100), 25)
        self.assertEqual(bc.score(1, 1000), 12)
        self.assertEqual(bc.rows(counts(("Don't.", 50), ("The the the the.", 50)), "en")[0][2], 21)


class Files(unittest.TestCase):
    def test_all(self):
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            with bz2.open(d / "eng_sentences.tsv.bz2", "wt", encoding="utf-8") as f:
                f.write("a line that is no sentence\n")
                for i in range(30):
                    f.write(f"{i}\teng\tWe don't know.\n")
            with open(d / "nld_sentences.tsv.bz2", "wb") as f:
                f.write(bz2.compress("1\tnld\tNiets hier.\n".encode()))
            (d / "nl.tsv").write_text("old\n")
            with contextlib.redirect_stdout(io.StringIO()) as said:
                self.assertEqual(bc.main(["--all", str(d), "--output-dir", str(d)]), 0)
            self.assertIn("en: 1 words", said.getvalue())
            self.assertIn("nl: 0 words, no file", said.getvalue())
            lines = (d / "en.tsv").read_text(encoding="utf-8").splitlines()
            self.assertTrue(all(line.startswith("#") for line in lines[:-1]))
            self.assertIn("CC BY 2.0 FR", "\n".join(lines))
            self.assertEqual(lines[-1], "dont\tdon't\t25\talways")
            # A language with no such words has no file, not an empty one.
            self.assertFalse((d / "nl.tsv").exists())

            plain = d / "one.tsv"
            plain.write_text("1\teng\tWe think we'll go. We were well.\n" * 30, encoding="utf-8")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(
                    bc.main(["--language", "en", "--sentences", str(plain), "--output", str(d / "o.tsv")]), 0)
            self.assertEqual((d / "o.tsv").read_text(encoding="utf-8").splitlines()[-1],
                             "well\twe'll\t23\tafter\tthink")

    def test_arguments(self):
        for argv in ([], ["--all", "x"], ["--language", "en"]):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                bc.main(argv)


if __name__ == "__main__":
    unittest.main()
