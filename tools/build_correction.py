#!/usr/bin/env python3
"""Build data/correction/<language>.tsv: what a language writes with an apostrophe,
for autocorrect to put in when it is typed without ("dont" -> "don't", "cest" ->
"c'est", "пять" -> "п'ять").

Nothing in it is written by hand. Every word comes from Tatoeba's sentences in the
language (https://tatoeba.org, CC BY 2.0 FR - so the generated files are too; see
plugins/CORPORA.md), counted as they are written there:

    curl -LO https://downloads.tatoeba.org/exports/per_language/eng/eng_sentences.tsv.bz2
    python3 tools/build_correction.py --language en --sentences eng_sentences.tsv.bz2 \\
        --output data/correction/en.tsv

or every language whose export is in a folder (<iso 639-3>_sentences.tsv.bz2):

    python3 tools/build_correction.py --all <folder> --output-dir data/correction

A word is taken when the sentences write it with an apostrophe inside at least
MIN_FORM times. What is typed for it is the same letters without the apostrophe,
and how often the sentences have *that* as a word of its own (MIN_BARE times at
least) decides the rule:

  always  the apostrophe is all but always meant: the word without it is at
          least ALWAYS times rarer ("dont", "im").
  unless  the same, but the word without it is one too after some words, where
          it stays ("wont" is "won't", but "as was his wont").
  after   the word without it is an everyday word ("ill", "its", "lets"): the
          apostrophe is meant only after the words that make it CERTAIN times
          likelier, seen MIN_EVIDENCE times at least ("I think ill" -> "I'll",
          "was ill" stays).

A word that is neither - no word before it settling it ("la" and "l'a"), or the
bare word ALWAYS times the commoner ("times" and "time's") - is left out, and
stays as typed.

Names are left out (a word the sentences mostly capitalise in mid-sentence:
"Tom's", "O'Brien"), both as words and as the words before. In English a
possessive ("father's") is too: "'s" is kept on the COMMONEST words alone, and
of those on the ones written with it more often than without (not "day's",
"time's": the plural is the commoner), which leaves the words where it is "is"
or "us" ("it's", "that's", "let's") and a few more ("people's", "today's"). A
name's possessive is Correction's own rule.

Output, one line per word, sorted:

    bare<TAB>written<TAB>score<TAB>rule[<TAB>words before, space separated]

score is how common the written word is, on the scale of WordCounts::score()
(src/lib/logic/wordcounts.cpp): 10 to 25, the commonest word of the sentences 25.
"<s>" among the words before is the start of a sentence, "<,>" straight after a
comma, as Correction::contextOf() has them. CorrectionData
(src/lib/logic/correctiondata.cpp) reads the file.
"""
import argparse
import bz2
import collections
import math
import pathlib
import re
import sys

#: Plugin folder (plugins/<folder>, the language's two letters) -> Tatoeba's export.
LANGUAGES = {
    "cs": "ces", "da": "dan", "de": "deu", "en": "eng", "es": "spa", "fi": "fin", "fr": "fra",
    "hu": "hun", "it": "ita", "nl": "nld", "no": "nob", "pl": "pol", "pt": "por", "ru": "rus",
    "sv": "swe", "uk": "ukr",
}
# Not Arabic or Hebrew: an apostrophe there is a mark on a letter of a borrowed
# word or name, and nothing in the script tells a name from a word.

MIN_FORM = 20        # a word written with an apostrophe fewer times is noise
MIN_BARE = 5         # ...and without it fewer times, a slip of the sentences' own ("dont")
ALWAYS = 100         # ...and this many times commoner than without, it is always meant
CERTAIN = 10         # a word before makes it this many times likelier,
MIN_EVIDENCE = 10    # seen this often at least
KEPT = 3             # "unless": the bare word seen this often after a word, and more than the other
COMMONEST = 200      # English "'s" is kept on words this common

#: Languages where a final "'s" is mostly a possessive, of any noun.
POSSESSIVE = {"en": "'s"}

APOSTROPHES = "'\u2019\u02bc"
TOKEN = re.compile(r"[^\W\d_]+(?:[%s][^\W\d_]+)*|[.!?\u061f]+|[,\u060c]|\d+|[^\s\w]" % APOSTROPHES)
#: What a word may be written straight after and still follow the word before it.
OPENERS = "([{\"\u201c\u2018\u00ab\u00bf\u00a1"
#: English's short verbs in full, as lastPart() in src/lib/logic/correction.cpp has them.
FULL = {"m": "am", "re": "are", "ve": "have", "ll": "will", "d": "would", "s": "is"}


def context(word):
    """[word] as the word before another, as Correction::contextOf() gives it: what is
    after its apostrophe ("don't" is "t", "l'homme" "homme"), English's short verbs in
    full ("I'm" is "am"). The two must stay in step."""
    part = word.rpartition("'")[2]
    return FULL.get(part, part)


class Counts:
    """How often each word is in the sentences, as written and after what."""

    def __init__(self):
        self.words = collections.Counter()          # lower case, apostrophes as '
        self.spelt = collections.defaultdict(collections.Counter)   # lower -> as written in mid-sentence
        self.after = collections.defaultdict(collections.Counter)   # lower -> the word before

    def add(self, sentence):
        before, first = "<s>", True
        for match in TOKEN.finditer(sentence):
            token, at = match.group(), match.start()
            if token[0] in ".!?\u061f":
                before, first = "<s>", True
            elif token in ",\u060c":
                before = "<,>"
            elif token[0].isalpha():
                for a in APOSTROPHES[1:]:
                    token = token.replace(a, "'")
                word = token.lower()
                self.words[word] += 1
                if not first:
                    self.spelt[word][token] += 1
                if before is not None:
                    self.after[word][before] += 1
                # Joined to what is before it ("peut-etre"), it is no word to follow.
                joined = at > 0 and not sentence[at - 1].isspace() and sentence[at - 1] not in OPENERS
                before, first = (None if joined else context(word)), False
            else:
                before = None        # quotes, dashes, digits: no telling what it follows
                if token.isdigit():
                    first = False

    def written(self, word):
        """[word] in the capitals the sentences mostly give it in mid-sentence."""
        spelt = self.spelt.get(word)
        return max(sorted(spelt), key=spelt.get) if spelt else word

    def name(self, word):
        return self.written(word)[:1].isupper()


def read(path, counts=None):
    """Counts of the sentences in Tatoeba export [path] (id, language, sentence; .bz2 or not)."""
    counts = counts or Counts()
    opener = bz2.open if str(path).endswith(".bz2") else open
    with opener(path, "rt", encoding="utf-8") as f:
        for line in f:
            parts = line.rstrip("\n").split("\t")
            if len(parts) >= 3:
                counts.add(parts[2])
    return counts


def score(count, most):
    """WordCounts::score()."""
    if count <= 0 or most <= 0:
        return 0
    share = math.log2(count + 1) / math.log2(max(count, most) + 1)
    return min(25, 10 + int(math.floor(15 * share + 0.5)))


def rows(counts, language):
    """The file's lines for [language], as (bare, written, score, rule, [words before])."""
    most = max(counts.words.values(), default=0)
    commonest = {w for w, _ in counts.words.most_common(COMMONEST)}
    possessive = POSSESSIVE.get(language)
    best = {}                                       # bare -> (count, word)
    for word, n in counts.words.items():
        if "'" not in word or n < MIN_FORM:
            continue
        written = counts.written(word)
        head = written.split("'")[0]
        # A name: a capital, unless it is a one-letter word's ("I'm") and the only one.
        if written[:1].isupper() and (len(head) > 1 or written[1:] != written[1:].lower()):
            continue
        bare = word.replace("'", "")
        if possessive and word.endswith(possessive):
            stem = word[:-len(possessive)]
            if stem not in commonest or counts.words.get(bare, 0) > n:
                continue
        if (n, word) > best.get(bare, (0, "")):
            best[bare] = (n, word)

    out = []
    for bare, (n, word) in sorted(best.items()):
        plain = counts.words.get(bare, 0)
        if plain < MIN_BARE:
            plain = 0
        contexts = set(counts.after[word]) | set(counts.after.get(bare, ()))
        contexts = {c for c in contexts if c.startswith("<") or not counts.name(c)}
        meant = lambda c: counts.after[word][c]
        stays = lambda c: counts.after[bare][c] if bare in counts.after else 0
        if plain * ALWAYS <= n:
            kept = sorted(c for c in contexts if stays(c) >= KEPT and stays(c) > meant(c))
            rule, before = ("unless", kept) if kept else ("always", [])
        elif n * ALWAYS <= plain:
            continue
        else:
            before = sorted(c for c in contexts
                            if meant(c) >= MIN_EVIDENCE and meant(c) >= CERTAIN * stays(c))
            if not before:
                continue
            rule = "after"
        out.append((bare, counts.written(word), score(n, most), rule, before))
    return out


HEADER = """\
# What {language} writes with an apostrophe, typed without it: for autocorrect.
# Generated by tools/build_correction.py from Tatoeba's sentences
# (https://tatoeba.org), licensed CC BY 2.0 FR. Do not edit: run the tool.
# bare<TAB>written<TAB>score<TAB>always|unless|after[<TAB>words before]
"""


def write(path, language, lines):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(HEADER.format(language=language))
        for bare, written, s, rule, before in lines:
            f.write("\t".join([bare, written, str(s), rule] + ([" ".join(before)] if before else [])) + "\n")


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--language", help="the plugin's folder: en, fr, ...")
    p.add_argument("--sentences", help="Tatoeba's export for it (.tsv or .tsv.bz2)")
    p.add_argument("--output", help="the file to write")
    p.add_argument("--all", metavar="FOLDER", help="every language whose export is in FOLDER")
    p.add_argument("--output-dir", help="where --all writes <language>.tsv")
    a = p.parse_args(argv)
    if a.all:
        if not a.output_dir:
            p.error("--all needs --output-dir")
        jobs = [(lang, pathlib.Path(a.all) / f"{iso}_sentences.tsv.bz2",
                 pathlib.Path(a.output_dir) / f"{lang}.tsv") for lang, iso in sorted(LANGUAGES.items())]
        jobs = [j for j in jobs if j[1].exists()]
    elif a.language and a.sentences and a.output:
        jobs = [(a.language, pathlib.Path(a.sentences), pathlib.Path(a.output))]
    else:
        p.error("give --language, --sentences and --output, or --all and --output-dir")
    for language, sentences, output in jobs:
        lines = rows(read(sentences), language)
        if lines:
            write(output, language, lines)
        elif output.exists():
            output.unlink()
        print(f"{language}: {len(lines)} words" + (f" -> {output}" if lines else ", no file"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
