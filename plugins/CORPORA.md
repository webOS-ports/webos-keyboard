# Word-prediction corpora

Each language plugin ships one plain-text corpus next to its sources. At build
time `<lang>/src/src.pro` runs presage's `text2ngram` over it three times (1-,
2- and 3-grams) to produce `database_<lang>.db`, which is installed to
`/usr/share/maliit/plugins/org/luneos/lib/<lang>/`.

`WesternLanguagesPlugin::_useDatabase()` points presage's
`DefaultSmoothedNgramPredictor.DBFILENAME` at that file on every language
switch, so these databases — not the demo ones presage itself ships in
`/usr/share/presage/` — are what actually drives prediction.

## Provenance

| Languages | Source | Licence |
|---|---|---|
| de, en, es, fr, it, pl, pt | Project Gutenberg, one public-domain novel each, kept verbatim including the PG header | Public domain |
| ar, cs, da, fi, he, hu, nl, no, ru, sv, uk | [Tatoeba](https://tatoeba.org) per-language sentence exports | CC BY 2.0 FR |

The Tatoeba set replaced nine 0-byte `free_ebook.txt` placeholders inherited
from ubuntu-keyboard, which had been producing empty 28 KB databases — those
languages had no prediction at all. Norwegian and Ukrainian were added later,
alongside their keyboard layouts, and were built the same way.

Short everyday sentences also model phone typing considerably better than a
19th-century novel does; compare what the two sources predict after "I":
Tatoeba gives *have / am / will / know / can*, Don Quixote does not.

## Regenerating the Tatoeba corpora

Sources are `https://downloads.tatoeba.org/exports/per_language/<iso639-3>/<iso639-3>_sentences.tsv.bz2`
(`ara ces dan fin heb hun nld nob rus swe ukr`). From the TSV's third column, take
sentences in file order until 500 KB, dropping exact duplicates — 500 KB keeps
each database around 6 MB, in line with the 5.5 MB English one.

Two normalisations are applied that `text2ngram` will not do for you:

- **Lowercase in Unicode, not ASCII.** `text2ngram -l` calls `tolower()` on
  bytes, so capitalised non-ASCII forms end up in separate, unreachable rows —
  `database_fr.db` has `à`=4708 alongside `À`=214, and presage's
  `ContextTracker` lowercases queries before lookup, so those 214 can never be
  matched. The Gutenberg-derived databases still have this defect.
- **Fold Unicode punctuation to ASCII.** presage's tokenizer splits on a
  compiled-in ASCII-only separator set, so anything else stays glued to the
  word: the Arabic question mark was leaving `الكتاب؟` as a 1-gram distinct
  from `الكتاب`. Curly quotes, en/em dashes, ellipsis and the Arabic comma,
  semicolon and full stop are affected the same way.

## Autocorrect's words with an apostrophe

`data/correction/<lang>.tsv` is what autocorrect knows of the words a language
writes with an apostrophe, for when one is typed without: `dont` is `don't`,
`cest` is `c'est`, `fotos` is `foto's`, `пять` is `п'ять`; and for the ones that
are words of their own without it, the words they follow when the apostrophe is
meant (`I think ill` is `I'll`, `was ill` stays). presage's databases cannot
say: its tokenizer splits a word at the apostrophe, so they have `don` and `t`.

| Languages | Source | Licence |
|---|---|---|
| de, en, fr, it, nl, pt, uk | [Tatoeba](https://tatoeba.org) per-language sentence exports, all of each | CC BY 2.0 FR |

No line of them is written by hand. `tools/build_correction.py` counts the
sentences and decides by the counts alone which words are in, and by which
rule; its header has the rules and the thresholds. To regenerate, download the
exports (`deu eng fra ita nld por ukr`, and the other languages' to see that
they still have no such words) into one folder and run

    python3 tools/build_correction.py --all <folder> --output-dir data/correction

then `python3 -I tools/test_build_correction.py` and the `ut_correction` test,
which reads every file. The exports grow by the week, so a few lines move each
time. A language with no file (Tatoeba's sentences have no such words for cs,
da, es, fi, hu, no, pl, ru, sv) has none of this; Arabic and Hebrew are left out
on purpose, see the tool.
