#!/usr/bin/env python3
"""Tests for hunspell2t9.py's word lists (--wordlist).

    python3 -I tools/test_hunspell2t9.py
"""
import gzip
import pathlib
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import hunspell2t9  # noqa: E402

LIST = """dictionary=main:fi,locale=fi,description=Suomi,date=1393228135,version=44
 word=kiitos,f=180,flags=,originalFreq=180
 word=liitos,f=60,flags=
 word=kiitos,f=20,flags=
 word=Moi,f=90,flags=
 word=moi,f=150,flags=
 word=Ong,f=70,flags=
 word=ong,f=10,flags=
 word=a,b,f=50,flags=
 word=xyzzy,f=200,not_a_word=true
 shortcut=kiitti,f=whitelist
 word=MiB,f=120,flags=
"""


def read_t9(path):
    """The lines of a .t9 file: (digits, word, count)."""
    blob = pathlib.Path(path).read_bytes()
    (length,) = struct.unpack(">I", blob[:4])
    text = zlib.decompress(blob[4:]).decode("utf-8")
    assert len(text.encode("utf-8")) == length
    return [tuple(line.split("\t")) for line in text.splitlines()]


class WordList(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.dir.name)

    def tearDown(self):
        self.dir.cleanup()

    def write(self, name, text):
        path = self.root / name
        if name.endswith(".gz"):
            with gzip.open(path, "wt", encoding="utf-8") as out:
                out.write(text)
        else:
            path.write_text(text, encoding="utf-8")
        return str(path)

    def test_reads_plain_and_gzipped_alike(self):
        plain = hunspell2t9.read_wordlist(self.write("fi.combined", LIST))
        packed = hunspell2t9.read_wordlist(self.write("fi.combined.gz", LIST))
        self.assertEqual(plain, packed)

    def test_entries(self):
        found = hunspell2t9.read_wordlist(self.write("fi.combined", LIST))
        # Listed twice: the higher f.
        self.assertEqual(found["kiitos"], 180)
        # A comma in the word is part of it.
        self.assertEqual(found["a,b"], 50)
        # Not words, the header and shortcuts: not taken.
        self.assertNotIn("xyzzy", found)
        self.assertNotIn("kiitti", found)
        self.assertFalse(any(w.startswith("dictionary") for w in found))

    def test_ranked_by_use(self):
        path = self.write("fi.combined.gz", LIST)
        out = self.root / "fi.t9"
        hunspell2t9.build("fi", None, [], 3, out, quiet=True, wordlist=path)
        rows = read_t9(out)
        words = [w for _d, w, _c in rows]
        by_digits = {}
        for digits, word, _count in rows:
            by_digits.setdefault(digits, []).append(word)
        # The more used first, on the same keys.
        self.assertEqual(by_digits["544867"], ["kiitos", "liitos"])
        # Of two cases, the more used one only: moi, and Ong.
        self.assertIn("moi", words)
        self.assertNotIn("Moi", words)
        self.assertIn("Ong", words)
        self.assertNotIn("ong", words)
        # Not letters, or in mixed case: not offered.
        self.assertNotIn("a,b", words)
        self.assertNotIn("MiB", words)

    def test_keeps_the_most_used(self):
        path = self.write("fi.combined", LIST)
        out = self.root / "fi.t9"
        kept = hunspell2t9.build("fi", None, [], 3, out, max_words=2, quiet=True, wordlist=path)
        self.assertEqual(sorted(kept), ["kiitos", "moi"])


if __name__ == "__main__":
    unittest.main()
