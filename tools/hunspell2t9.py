#!/usr/bin/env python3
"""Turn a hunspell dictionary into the word list predictive T9 looks words up in.

Predictive T9 takes one press per letter - 4, 6, 6, 3 - and offers the words
those keys spell: good, home, gone, hood. That needs every word form of the
language with the digits it is typed with, and an order to offer them in.

The word forms come from the hunspell dictionary the image already carries for
spelling (/usr/share/hunspell, hunspell-dictionaries): every stem in the .dic,
plus every form its affix flags make in the .aff. Hunspell itself cannot list
them - it only checks words - so the affixes are applied here. Compounds
(German Haustür from Haus and Tür) cannot be listed at all; the corpus below
brings in the common ones.

The order comes from the language plugin's own corpus (plugins/<dir>/src/*.txt,
the text presage's word prediction is built from; see plugins/CORPORA.md): how
often each word occurs there. A word of the corpus that is on the keys but not
in the dictionary is taken too, when it occurs at least --min-corpus times.

A language with no hunspell dictionary worth the name (Arabic, Finnish) can
be given a word list instead, or as well: --wordlist, in the format Android
keyboards ship theirs in (AOSP's "combined" lists; AnySoftKeyboard's language
packs), one " word=...,f=N" line per word, gzipped or not. Its words are taken
as the corpus's are, and f, how often the word is used on a 0-255 scale, ranks
them ahead of the corpus's count.

What is on each key comes from src/plugin/t9layouts_generated.cpp, the table
multi-tap uses, so the two cannot disagree. A letter that is not on any key in
the language (é in a German word) is typed as the letter it is written on:
its base letter, e.

    python3 tools/hunspell2t9.py --all /usr/share/hunspell --output-dir t9 \\
        --wordlist ar=lulua.combined.gz --wordlist fi=fi_wordlist.combined.gz

or one language:

    python3 tools/hunspell2t9.py --language de \\
        --dictionary /usr/share/hunspell/de --corpus plugins/de/src/buddenbrooks.txt \\
        --output de.t9

The output is one line per word - digits, tab, word, tab, how often the corpus
has it - sorted by digits and then by that count, most first, and compressed
as Qt's qCompress() does it. T9Dictionary (src/plugin/t9dictionary.cpp) reads
it. At most --max-words are kept: the corpus's words, then the dictionary's
stems, then the forms nearest to them, the shorter first.
"""
import argparse
import collections
import gzip
import pathlib
import re
import struct
import sys
import time
import unicodedata
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
LAYOUTS = ROOT / "src" / "plugin" / "t9layouts_generated.cpp"

# The most words a language keeps. A highly inflected language expands to
# millions of forms, most of them never typed; this many take about 1.5 MiB
# compressed and a few MiB in memory once loaded.
MAX_WORDS = 250000


# --- The keys -----------------------------------------------------------------

def read_layout(language):
    """Key 2-9 letters for a language, from the generated multi-tap table."""
    text = LAYOUTS.read_text(encoding="utf-8")
    match = re.search(r'\{ "%s", \{\n(.*?)\n    \} \},' % re.escape(language), text, re.S)
    if not match:
        raise SystemExit("%s: no keypad layout for %r" % (LAYOUTS.name, language))
    keys = []
    for line in match.group(1).splitlines():
        literal = line.strip().rstrip(",")
        keys.append(literal[1:-1].replace('\\"', '"').replace("\\\\", "\\"))
    if len(keys) != 10:
        raise SystemExit("%s: %d keys for %r" % (LAYOUTS.name, len(keys), language))
    mapping = {}
    for digit in range(2, 10):
        for char in keys[digit]:
            mapping[char] = str(digit)
            mapping.setdefault(char.lower(), str(digit))
    return mapping


def sequence_of(word, mapping):
    """The digits a word is typed with, or None if it cannot be typed."""
    digits = []
    for char in word.lower():
        digit = mapping.get(char)
        if digit is None:
            # é on a keypad that has no é: the e it is written on.
            base = unicodedata.normalize("NFD", char)[0]
            digit = mapping.get(base)
        if digit is None:
            return None
        digits.append(digit)
    return "".join(digits) or None


# --- Hunspell -----------------------------------------------------------------

class Affix:
    __slots__ = ("kind", "flag", "cross", "strip", "add", "flags", "condition")

    def __init__(self, kind, flag, cross, strip, add, flags, condition):
        self.kind = kind
        self.flag = flag
        self.cross = cross
        self.strip = strip
        self.add = add
        self.flags = flags          # continuation flags of the affix
        self.condition = condition  # compiled regex, or None for "."

    def applies(self, word):
        if self.kind == "SFX":
            if self.strip and not word.endswith(self.strip):
                return False
        elif self.strip and not word.startswith(self.strip):
            return False
        return self.condition is None or self.condition.search(word) is not None

    def apply(self, word):
        if self.kind == "SFX":
            stem = word[: len(word) - len(self.strip)] if self.strip else word
            return stem + self.add
        return self.add + word[len(self.strip):]


def condition_regex(condition, kind):
    """A hunspell condition ("[^aeiou]y", ".") as a regex anchored at the
    end (suffix) or the start (prefix) of the word."""
    if condition == ".":
        return None
    out = []
    i = 0
    while i < len(condition):
        char = condition[i]
        if char == "[":
            end = condition.find("]", i + 1)
            if end < 0:
                return None  # malformed: hunspell treats it as matching
            body = condition[i + 1:end]
            negate = body.startswith("^")
            if negate:
                body = body[1:]
            out.append("[" + ("^" if negate else "") + re.escape(body) + "]")
            i = end + 1
        elif char == ".":
            out.append(".")
            i += 1
        else:
            out.append(re.escape(char))
            i += 1
    pattern = "".join(out)
    return re.compile(pattern + "$" if kind == "SFX" else "^" + pattern)


class Hunspell:
    def __init__(self, aff_path):
        self.flag_type = "char"
        self.aliases = []
        self.affixes = {"PFX": collections.defaultdict(list), "SFX": collections.defaultdict(list)}
        self.cross = {}
        self.needaffix = None
        self.onlyincompound = None
        self.forbidden = None
        self.circumfix = None
        self._read(aff_path)

    def split_flags(self, text):
        if not text:
            return set()
        if self.aliases and text.isdigit():
            index = int(text)
            if 1 <= index <= len(self.aliases):
                return set(self.aliases[index - 1])
        if self.flag_type == "long":
            return {text[i:i + 2] for i in range(0, len(text) - 1, 2)}
        if self.flag_type == "num":
            return {f for f in text.split(",") if f}
        return set(text)

    def _read(self, path):
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        # FLAG and AF first: the affix lines are read with them.
        for raw in lines:
            parts = raw.split()
            if len(parts) >= 2 and parts[0] == "FLAG":
                self.flag_type = parts[1].lower().replace("utf-8", "char")
        for raw in lines:
            parts = raw.split()
            if len(parts) >= 2 and parts[0] == "AF" and not parts[1].isdigit():
                self.aliases.append(self.split_flags(parts[1]))
        for raw in lines:
            parts = raw.split()
            if not parts:
                continue
            name = parts[0]
            if name in ("NEEDAFFIX", "PSEUDOROOT") and len(parts) > 1:
                self.needaffix = parts[1]
            elif name == "ONLYINCOMPOUND" and len(parts) > 1:
                self.onlyincompound = parts[1]
            elif name == "FORBIDDENWORD" and len(parts) > 1:
                self.forbidden = parts[1]
            elif name == "CIRCUMFIX" and len(parts) > 1:
                self.circumfix = parts[1]
            elif name in ("PFX", "SFX") and len(parts) >= 4:
                flag = parts[1]
                if len(parts) == 4 and parts[2] in ("Y", "N") and parts[3].isdigit():
                    self.cross[(name, flag)] = parts[2] == "Y"
                    continue
                if len(parts) < 5 and len(parts) != 4:
                    continue
                strip = "" if parts[2] == "0" else parts[2]
                add, _, cont = parts[3].partition("/")
                add = "" if add == "0" else add
                condition = parts[4] if len(parts) > 4 else "."
                self.affixes[name][flag].append(Affix(
                    name, flag, self.cross.get((name, flag), False), strip, add,
                    self.split_flags(cont), condition_regex(condition, name)))

    def expand(self, word, flags, deep=True):
        """Every form of a stem, each with how far it is from the stem: 1 the
        stem itself (unless it needs an affix), 2 one prefix or suffix its
        flags allow, 3 a second suffix those suffixes allow, a prefix on a
        suffixed form, or a suffix a prefix brings."""
        forms = {}

        def add(form, tier):
            if form and forms.get(form, 9) > tier:
                forms[form] = tier

        circumfix = self.circumfix
        if self.needaffix not in flags and (circumfix is None or circumfix not in flags):
            add(word, 1)

        suffixed = []  # (form, affix)
        for flag in flags:
            for affix in self.affixes["SFX"].get(flag, ()):
                if not affix.applies(word):
                    continue
                if self.onlyincompound is not None and self.onlyincompound in affix.flags:
                    continue
                form = affix.apply(word)
                if not form:
                    continue
                suffixed.append((form, affix))
                if self.needaffix not in affix.flags and (circumfix is None or circumfix not in affix.flags):
                    add(form, 2)
                # Twofold suffixes: the suffix's own continuation flags.
                for cont in (affix.flags if deep else ()):
                    for second in self.affixes["SFX"].get(cont, ()):
                        if second.applies(form) and self.needaffix not in second.flags:
                            add(second.apply(form), 3)

        for flag in flags:
            for affix in self.affixes["PFX"].get(flag, ()):
                if not affix.applies(word):
                    continue
                if self.onlyincompound is not None and self.onlyincompound in affix.flags:
                    continue
                circum = circumfix is not None and circumfix in affix.flags
                if not circum and self.needaffix not in affix.flags:
                    add(affix.apply(word), 2)
                if affix.cross and deep:
                    # A prefix on each suffixed form whose suffix allows it; a
                    # circumfix only with a suffix that is one too.
                    for form, suffix in suffixed:
                        if not suffix.cross:
                            continue
                        if circum != (circumfix is not None and circumfix in suffix.flags):
                            continue
                        if affix.applies(form):
                            add(affix.apply(form), 3)
                # A prefix may carry suffix flags of its own.
                for cont in (affix.flags if deep else ()):
                    for suffix in self.affixes["SFX"].get(cont, ()):
                        if suffix.applies(word):
                            inner = suffix.apply(word)
                            if inner and affix.applies(inner):
                                add(affix.apply(inner), 3)
        return forms


def read_dic(path, hunspell):
    """(stem, flags) for every entry of a .dic."""
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    for raw in lines[1:]:
        if not raw or raw[0] in "#\t ":
            continue
        # Morphological fields follow a tab or a space.
        entry = re.split(r"[\t ]", raw, maxsplit=1)[0]
        # A slash in the word itself is written \/.
        cut = -1
        i = 0
        while i < len(entry):
            if entry[i] == "\\":
                i += 2
                continue
            if entry[i] == "/":
                cut = i
                break
            i += 1
        if cut >= 0:
            word, flags = entry[:cut], entry[cut + 1:]
        else:
            word, flags = entry, ""
        yield word.replace("\\/", "/"), hunspell.split_flags(flags)


def typable(word):
    """A word worth offering: letters only, and not an acronym or an
    abbreviation in mixed case (MiB)."""
    if len(word) < 1 or not all(c.isalpha() for c in word):
        return False
    if len(word) > 1 and any(c.isupper() for c in word[1:]):
        return False
    return True


# --- The corpus ---------------------------------------------------------------

def corpus_counts(paths):
    """How often each word occurs, case folded, and as written."""
    counts = collections.Counter()
    written = collections.Counter()
    for path in paths:
        text = pathlib.Path(path).read_text(encoding="utf-8", errors="replace")
        for token in re.findall(r"[^\W\d_]+", text):
            counts[token.lower()] += 1
            written[token] += 1
    return counts, written


# --- A word list ----------------------------------------------------------------

def read_wordlist(path):
    """word -> f (0-255) from an AOSP "combined" word list, gzipped or not.
    The header line, shortcuts and entries marked not_a_word are skipped; a
    word listed twice keeps its higher f."""
    opener = gzip.open if str(path).endswith(".gz") else open
    found = {}
    with opener(path, "rt", encoding="utf-8", errors="replace") as lines:
        for line in lines:
            if not line.startswith(" word="):
                continue
            fields = {}
            # The word itself may hold a comma; it is everything up to ",f=".
            body = line.strip()[len("word="):]
            word, sep, rest = body.partition(",f=")
            if not sep:
                continue
            for item in ("f=" + rest).split(","):
                key, _, value = item.partition("=")
                fields[key] = value
            if fields.get("not_a_word") == "true":
                continue
            try:
                f = int(fields.get("f", "0"))
            except ValueError:
                continue
            if f > found.get(word, -1):
                found[word] = f
    return found


# --- Every language plugin ---------------------------------------------------

# Plugin language -> the hunspell dictionary in hunspell-dictionaries it is
# spelled with. None: there is none (Arabic, Finnish); the corpus, and a
# --wordlist if one is given, are the list. The pinyin plugin has no letters
# on its keys and no list.
DICTIONARIES = {
    "ar": None, "cs": "cs", "da": "da", "de": "de", "en": "en_US", "es": "es",
    "fi": None, "fr": "fr", "he": "he", "hu": "hu", "it": "it", "nl": "nl",
    "no": "nb", "pl": "pl", "pt": "pt", "ru": "ru", "sv": "sv", "uk": "uk",
}


def build_all(hunspell_dir, output_dir, min_corpus, max_words, wordlists=None):
    wordlists = wordlists or {}
    unknown = set(wordlists) - set(DICTIONARIES)
    if unknown:
        raise SystemExit("--wordlist for a language with no plugin: %s" % ", ".join(sorted(unknown)))
    output_dir = pathlib.Path(output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    for language, name in sorted(DICTIONARIES.items()):
        corpus = sorted(str(p) for p in (ROOT / "plugins" / language / "src").glob("*.txt"))
        dictionary = None
        if name:
            candidate = pathlib.Path(hunspell_dir) / name
            if candidate.with_suffix(".dic").is_file():
                dictionary = str(candidate)
            else:
                print("%s: no %s.dic in %s - the corpus only" % (language, name, hunspell_dir), file=sys.stderr)
        build(language, dictionary, corpus, min_corpus, output_dir / ("%s.t9" % language), max_words,
              wordlist=wordlists.get(language))


# --- Main ---------------------------------------------------------------------

def build(language, dictionary, corpus, min_corpus, output, max_words=MAX_WORDS, quiet=False, wordlist=None):
    started = time.time()
    mapping = read_layout(language)
    counts, written = corpus_counts(corpus)

    # The word list's f, by the word in lower case, and as written: it ranks
    # ahead of the corpus's count, which only breaks its ties.
    listed = read_wordlist(wordlist) if wordlist else {}
    listed_lower = {}
    for word, f in listed.items():
        if f > listed_lower.get(word.lower(), -1):
            listed_lower[word.lower()] = f
    weight = 1000000

    def score(word):
        return listed_lower.get(word.lower(), 0) * weight + counts.get(word.lower(), 0)

    # word -> tier: 0 the corpus uses it, then as Hunspell.expand() says.
    tiers = {}
    expanded = 0
    if dictionary:
        hunspell = Hunspell(pathlib.Path(dictionary + ".aff"))
        forbidden = set()
        # Forms past this many in one tier cannot make the cut anyway; not
        # holding them keeps a dictionary whose clitics multiply (Hebrew,
        # Italian) in memory.
        tier_cap = 4 * max_words
        per_tier = collections.Counter()
        for stem, flags in read_dic(pathlib.Path(dictionary + ".dic"), hunspell):
            if hunspell.forbidden is not None and hunspell.forbidden in flags:
                forbidden.add(stem)
                continue
            if hunspell.onlyincompound is not None and hunspell.onlyincompound in flags:
                continue
            # Once the third tier is full, its forms are not even made:
            # Hebrew's prefixes multiply to a hundred million of them.
            deep = per_tier[3] < tier_cap
            for form, tier in hunspell.expand(stem, flags, deep).items():
                expanded += 1
                if counts.get(form.lower(), 0):
                    tier = 0
                old = tiers.get(form)
                if old is not None and old <= tier:
                    continue
                if old is None and tier >= 2 and per_tier[tier] >= tier_cap:
                    continue
                if not typable(form) or sequence_of(form, mapping) is None:
                    continue
                if old is not None:
                    per_tier[old] -= 1
                tiers[form] = tier
                per_tier[tier] += 1
        for word in forbidden:
            tiers.pop(word, None)

    # The word list's words are used words, as the corpus's are. Written as
    # the list has them: of "Good" and "good" the more used, the plain one
    # on a tie.
    for word, f in listed.items():
        if not typable(word) or sequence_of(word, mapping) is None:
            continue
        other = word.lower() if word != word.lower() else None
        if other is not None and listed.get(other, -1) >= f:
            continue
        tiers[word] = 0

    # "Good" beside "good": the capital is the keyboard's to add, at the start
    # of a sentence, so one of the two goes. The lower case one, unless the
    # corpus writes the word with its capital nearly always (English I) - a
    # count that sentence starts alone do not reach.
    for word in [w for w in tiers if w != w.lower() and w.lower() in tiers]:
        lower = word.lower()
        if listed and (word in listed or lower in listed):
            keep_capital = listed.get(word, -1) > listed.get(lower, -1)
        else:
            keep_capital = written[word] > 10 * written[lower]
        if keep_capital:
            del tiers[lower]
        else:
            del tiers[word]
    # Hunspell lists the letters of the alphabet and abbreviations as words
    # ("h", "Md"). Of one or two letters, only those the corpus uses.
    for word in [w for w in tiers if len(w) <= 2 and score(w) == 0]:
        del tiers[word]

    # What the corpus has that the dictionary does not: compounds, mostly.
    lowered = {w.lower() for w in tiers}
    added = 0
    # As the corpus writes it most: a name keeps its capital.
    spelling = {}
    for form, count in written.items():
        best = spelling.get(form.lower())
        if best is None or count > written[best]:
            spelling[form.lower()] = form
    for token, count in counts.items():
        if count < min_corpus or token in lowered:
            continue
        form = spelling.get(token, token)
        if typable(form) and sequence_of(form, mapping):
            tiers[form] = 0
            added += 1

    # Too many to carry (Czech, Polish and Ukrainian make three million
    # forms): the corpus's words, then the stems, then the forms nearest to
    # them, the shorter first.
    # A word list ranks by use alone: shorter is not commoner.
    if listed:
        ranked = sorted(tiers, key=lambda w: (tiers[w], -score(w), len(w), w))
    else:
        ranked = sorted(tiers, key=lambda w: (tiers[w], len(w), -score(w), w))
    kept = ranked[:max_words]

    # Within one key sequence: the corpus's count, then nearer the stem, then
    # a plain word before a name (phone before Rhone).
    rows = sorted(((sequence_of(w, mapping), -score(w), tiers[w], w[:1].isupper(), w)
                   for w in kept))
    lines = ["%s\t%s\t%d" % (seq, word, -negative) for seq, negative, _tier, _name, word in rows]
    data = ("\n".join(lines) + "\n").encode("utf-8")
    # qUncompress()'s format: the length, big-endian, then a zlib stream.
    blob = struct.pack(">I", len(data)) + zlib.compress(data, 9)
    pathlib.Path(output).write_bytes(blob)
    if not quiet:
        print("%s: %d words kept of %d (%d forms expanded, %d listed, %d from the corpus only), %d KiB, %.1fs" % (
            language, len(kept), len(tiers), expanded, len(listed), added, len(blob) // 1024,
            time.time() - started))
    return kept


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--all", metavar="HUNSPELL_DIR",
                        help="every language plugin, from the dictionaries in this directory, into --output-dir")
    parser.add_argument("--output-dir")
    parser.add_argument("--language", help="plugin language code, as in the layout table")
    parser.add_argument("--dictionary", help="hunspell dictionary, without .dic/.aff")
    parser.add_argument("--corpus", action="append", default=[], help="text to count words in; repeatable")
    parser.add_argument("--min-corpus", type=int, default=3,
                        help="times a word must occur in the corpus to be taken without the dictionary")
    parser.add_argument("--max-words", type=int, default=MAX_WORDS)
    parser.add_argument("--output")
    parser.add_argument("--wordlist", action="append", default=[],
                        help="a word list with use counts (AOSP combined format, .gz or not); "
                             "with --all as LANGUAGE=PATH, repeatable")
    args = parser.parse_args()
    if args.all:
        if not args.output_dir:
            raise SystemExit("--all needs --output-dir")
        wordlists = {}
        for item in args.wordlist:
            language, sep, path = item.partition("=")
            if not sep or not path:
                raise SystemExit("--wordlist with --all is LANGUAGE=PATH: %s" % item)
            if not pathlib.Path(path).is_file():
                raise SystemExit("%s: not there" % path)
            wordlists[language] = path
        build_all(args.all, args.output_dir, args.min_corpus, args.max_words, wordlists)
        return
    if len(args.wordlist) > 1:
        raise SystemExit("one --wordlist for one language")
    if not args.language or not args.output:
        raise SystemExit("need --language and --output, or --all")
    if not args.dictionary and not args.corpus and not args.wordlist:
        raise SystemExit("need a dictionary, a corpus or a word list")
    if args.dictionary and not pathlib.Path(args.dictionary + ".dic").is_file():
        raise SystemExit("%s.dic: not there" % args.dictionary)
    build(args.language, args.dictionary, args.corpus, args.min_corpus, args.output, args.max_words,
          wordlist=args.wordlist[0] if args.wordlist else None)


if __name__ == "__main__":
    main()
