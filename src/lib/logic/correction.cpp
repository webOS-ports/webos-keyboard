/*
 * This file is part of the LuneOS keyboard.
 *
 * Copyright (C) 2026 Alan Morford <alan-morford@users.noreply.github.com>
 * Copyright (C) 2026 Herman van Hazendonk <github.com@herrie.org>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "correction.h"

#include <QHash>
#include <QSet>

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <vector>

namespace MaliitKeyboard {
namespace Logic {
namespace {

//! The Android Pre Keyboard's (Corrector.CONTRACTIONS).
const QHash<QString, QString> &contractions()
{
    static const QHash<QString, QString> table = {
        { "dont", "don't" }, { "cant", "can't" }, { "wont", "won't" }, { "isnt", "isn't" },
        { "arent", "aren't" }, { "wasnt", "wasn't" }, { "werent", "weren't" }, { "hasnt", "hasn't" },
        { "havent", "haven't" }, { "hadnt", "hadn't" }, { "doesnt", "doesn't" }, { "didnt", "didn't" },
        { "couldnt", "couldn't" }, { "shouldnt", "shouldn't" }, { "wouldnt", "wouldn't" },
        { "mustnt", "mustn't" }, { "neednt", "needn't" }, { "aint", "ain't" },
        { "im", "I'm" }, { "ive", "I've" }, { "id", "I'd" },
        { "youre", "you're" }, { "youve", "you've" }, { "youll", "you'll" }, { "youd", "you'd" },
        { "theyre", "they're" }, { "theyve", "they've" }, { "theyll", "they'll" }, { "theyd", "they'd" },
        { "weve", "we've" }, { "hes", "he's" }, { "shes", "she's" },
        { "thats", "that's" }, { "whats", "what's" }, { "wheres", "where's" }, { "whos", "who's" },
        { "hows", "how's" }, { "theres", "there's" }, { "heres", "here's" }, { "itll", "it'll" },
        { "thatll", "that'll" }, { "wouldve", "would've" }, { "couldve", "could've" },
        { "shouldve", "should've" }, { "mightve", "might've" }, { "mustve", "must've" },
        { "hed", "he'd" }, { "itd", "it'd" }, { "thatd", "that'd" }, { "whod", "who'd" },
        { "wholl", "who'll" }, { "whatll", "what'll" },
        { "yall", "y'all" }, { "oclock", "o'clock" }, { "whatre", "what're" }, { "whove", "who've" },
    };
    return table;
}

/*!
 * English words hunspell lacks whose nearest neighbour is another word, so
 * typing them was "corrected" ("usb" to "sub", "haha" to "aha"): the Android
 * Pre Keyboard's words.txt (1.4.4), from LunaKeyboard's own list
 * (github.com/webOSArchive/Lunacy, Apache 2.0). A word in lower case is left
 * as typed; one with capitals gets them.
 */
const QHash<QString, QString> &extraWords()
{
    static const QHash<QString, QString> table = [] {
        QHash<QString, QString> t;
        for (const char *w : { "pre", "mojo", "homebrew", "HP", "USB", "URL", "URLs", "GIF", "GIFs", "DIY", "ASAP",
                               "Gmail", "app", "max", "haha", "hahaha", "lol", "hm", "jk", "ikr", "xd", "wi" }) {
            const QString word = QString::fromLatin1(w);
            t.insert(word.toLower(), word);
        }
        return t;
    }();
    return table;
}

/*!
 * Everyday words that are also a contraction typed without its apostrophe, and
 * what they follow when they are all but certainly that: "I think ill" is
 * "I'll", "was ill" is ill. The Android Pre Keyboard's (Corrector.AMBIGUOUS,
 * and its contractions.txt where the contraction is ten times likelier).
 */
struct Ambiguous { QString contraction; QSet<QString> after; };
const QHash<QString, Ambiguous> &ambiguous()
{
    static const QHash<QString, Ambiguous> table = [] {
        const struct { const char *word, *contraction, *after; } rows[] = {
        { "hell", "he'll",
            "<,> <s> afraid but hope hopes if knows mary me promised said says someday sure that "
            "think thinks time what whether" },
        { "ill", "I'll",
            "<,> <s> afraid and because but chance day doubt guess hope if know like long mary maybe "
            "now or perhaps promise someday something suppose sure swear that them then think time "
            "today tomorrow way what when where whether" },
        { "its", "it's",
            "<,> <s> afraid assume because believe bet but course glad guess her hope how if know "
            "knows like maybe me much now perhaps say saying says so sometimes suppose sure that them "
            "then think thinks though time today tom unless way what when where whether while why you" },
        { "lets", "let's",
            "<,> <s> but now so" },
        { "shed", "she'd",
            "<s> admitted him hoped if knew like me promised said say says swore that think thought "
            "time tom us what when where whether who why wished" },
        { "shell", "she'll",
            "<,> <s> if me promised said says sure that think thinks tom what when" },
        { "wed", "we'd",
            "<,> <s> hoping if knew said that think thought what where wish" },
        { "well", "we'll",
            "chance guess hope hoping if maybe perhaps sure then think what where whether" },
        { "were", "we're",
            "afraid because believe feel glad hope if know knows like maybe now so think thinks until "
            "whether while" },
        };
        QHash<QString, Ambiguous> t;
        for (const auto &r : rows) {
            const QStringList after = QString::fromLatin1(r.after).split(QLatin1Char(' '));
            t.insert(QString::fromLatin1(r.word),
                     { QString::fromLatin1(r.contraction), QSet<QString>(after.begin(), after.end()) });
        }
        return t;
    }();
    return table;
}

//! [word]'s contraction when that is what it means after [context]; empty otherwise.
QString contractionMeant(const QString &word, const QString &context)
{
    if (context.isEmpty()) return QString();
    const auto it = ambiguous().constFind(word.toLower());
    return it != ambiguous().constEnd() && it->after.contains(context) ? it->contraction : QString();
}

/*!
 * How common a contraction is, on Dictionary::score's scale: presage's counts
 * have them in pieces ("don", "t"). From the Android Pre Keyboard's dictionary.
 */
int contractionScore(const QString &contraction)
{
    static const QHash<QString, int> table = {
        { "don't", 21 }, { "can't", 21 }, { "i'm", 22 }, { "i've", 20 }, { "i'd", 20 }, { "i'll", 21 },
        { "didn't", 19 }, { "that's", 21 }, { "it's", 22 }, { "you're", 20 }, { "won't", 18 }, { "isn't", 18 },
        { "doesn't", 18 }, { "wasn't", 17 }, { "haven't", 17 }, { "couldn't", 17 }, { "wouldn't", 17 },
        { "he's", 19 }, { "she's", 18 }, { "there's", 19 }, { "what's", 19 }, { "they're", 19 }, { "we're", 19 },
        { "we'll", 18 }, { "you'll", 18 }, { "we've", 18 }, { "you've", 18 }, { "let's", 18 },
    };
    return table.value(contraction.toLower(), 15);
}

//! The Android Pre Keyboard's weights (Corrector.kt, 1.4.5), LunaKeyboard's.
//! How many log2-frequency points one unit of slip cost is worth.
constexpr float COST_WEIGHT = 8.f;
constexpr float NEAR_KEY = 0.6f, SWAPPED = 0.6f, DOUBLED = 0.5f, MISSED = 0.9f;
constexpr float EXTRA_NEAR = 0.9f, EXTRA_FAR = 1.15f, WRONG_VOWEL = 1.1f, WRONG_KEY = 1.3f;
constexpr float FIRST_LETTER = 0.3f;
//! Two words run together: the space missed, and more when they are not two small words ("up fate").
constexpr float MISSED_SPACE = 0.6f, UNPAIRED = 5.f;
//! The space hit as a letter just above it ("theynare"), and two little words that don't go together ("to on").
constexpr float SPACE_AS_LETTER = 0.8f, LITTLE_PAIR = 4.f;
//! For a word that often follows the word before it: about a word 3 times as common.
constexpr float CONTEXT_BONUS = 1.5f;
//! A contraction found through a slip in it costs this on top; a possessive's apostrophe left out, this.
constexpr float CONTRACTION_SLIP = 0.6f, MISSED_APOSTROPHE = 0.3f;
//! The dearest single slip, first letter and all: what costs more is two.
constexpr float ONE_SLIP = 1.6f;
//! A known word the counts lack gives way to one the word before calls for when that is this much likelier.
constexpr float REAL_WORD_MARGIN = 4.f;
//! How common a word must be to be found two keys off, or with a slip in a split.
constexpr int FOUR_TWO_SCORE = 12, SLIPPED_SCORE = 12;
//! A three-letter word known only with capitals gets them when at least this common ("Tim", not "Jan").
constexpr int SHORT_CAPITAL_SCORE = 13;
//! Nothing longer is taken for words run together.
constexpr int MAX_LENGTH = 24;
//! What a word the counts don't have scores: the swipe words' (Pre::SwipeWords) hunspell stem, and name.
constexpr int UNCOUNTED = 8, UNCOUNTED_NAME = 6;

const QStringList &qwerty()
{
    static const QStringList rows = { QStringLiteral("qwertyuiop"), QStringLiteral("asdfghjkl"),
                                      QStringLiteral("zxcvbnm") };
    return rows;
}

//! Where [c] is on the Pre's grid of [rows], whose rows sit in matching columns (Z under S); false if not there.
bool keyAt(const QStringList &rows, QChar c, int &col, int &row)
{
    for (int r = 0; r < rows.size() && r < 3; ++r) {
        const int i = int(rows.at(r).indexOf(c));
        if (i >= 0) { col = i + (r == 2 ? 1 : 0); row = r; return true; }
    }
    return false;
}

bool nextTo(const QStringList &rows, QChar a, QChar b)
{
    int ac, ar, bc, br;
    if (a == b || !keyAt(rows, a, ac, ar) || !keyAt(rows, b, bc, br)) return false;
    return std::abs(ac - bc) <= 1 && std::abs(ar - br) <= 1;
}

bool isVowel(QChar c) { return QStringLiteral("aeiouy").contains(c); }

//! Words elided before a vowel or a silent h (the Android Pre Keyboard's), longest first.
QStringList elisions(const QString &family)
{
    if (family == QLatin1String("fr"))
        return { "jusqu", "lorsqu", "puisqu", "quoiqu", "quelqu", "presqu", "qu",
                 "l", "d", "j", "m", "n", "s", "t", "c" };
    if (family == QLatin1String("it"))
        return { "nient", "quest", "quell", "dell", "dall", "nell", "sull", "coll", "bell", "sant", "tutt",
                 "senz", "anch", "all", "cos", "dov", "com", "un", "l", "d", "c", "s", "m", "t", "v", "n" };
    return {};
}

//! The small words typed onto another without the space ("ofthe", "alot"): one of a split's two must be one.
QStringList small(const QString &family)
{
    if (family == QLatin1String("en"))
        return { "a", "an", "the", "of", "to", "in", "on", "at", "by", "for", "and", "or", "but", "is", "am",
                 "are", "was", "be", "it", "i", "my", "me", "we", "you", "he", "she", "they", "this", "that",
                 "with", "from", "as", "not", "so", "do", "no", "up", "if", "all", "lot" };
    if (family == QLatin1String("de"))
        return { "der", "die", "das", "den", "dem", "ein", "eine", "und", "in", "im", "zu", "an", "auf", "ist",
                 "es", "ich", "du", "er", "sie", "wir", "mit", "von", "nicht" };
    if (family == QLatin1String("fr"))
        return { "le", "la", "les", "de", "du", "des", "un", "une", "et", "à", "en", "je", "il", "elle", "on",
                 "ne", "pas", "que", "est" };
    if (family == QLatin1String("es"))
        return { "el", "la", "los", "las", "de", "del", "en", "y", "a", "un", "una", "que", "es", "no", "se" };
    if (family == QLatin1String("it"))
        return { "il", "lo", "la", "i", "gli", "le", "di", "e", "a", "in", "un", "una", "che", "non", "è" };
    if (family == QLatin1String("nl"))
        return { "de", "het", "een", "en", "van", "in", "op", "te", "is", "ik", "je", "niet", "dat" };
    return {};
}

//! The letters with accents in a language, each standing in for its plain letter.
QString accents(const QString &family)
{
    if (family == QLatin1String("fr")) return QStringLiteral("éèàçêùâôîëïûüÿ");
    if (family == QLatin1String("de")) return QStringLiteral("äöüß");
    if (family == QLatin1String("es")) return QStringLiteral("ñéáóíúü");
    if (family == QLatin1String("it")) return QStringLiteral("èàùòìéóí");
    if (family == QLatin1String("pt")) return QStringLiteral("ãõçáéíóúâêôà");
    if (family == QLatin1String("nl")) return QStringLiteral("ëïéèö");
    if (family == QLatin1String("sv") || family == QLatin1String("fi")) return QStringLiteral("åäö");
    if (family == QLatin1String("da") || family == QLatin1String("no")) return QStringLiteral("æøå");
    if (family == QLatin1String("cs")) return QStringLiteral("áčďéěíňóřšťúůýž");
    if (family == QLatin1String("pl")) return QStringLiteral("ąćęłńóśźż");
    if (family == QLatin1String("hu")) return QStringLiteral("áéíóöőúüű");
    return QString();
}

QChar plain(QChar c)
{
    if (c == QChar(0x00DF)) return QLatin1Char('s');
    if (c == QChar(0x0142)) return QLatin1Char('l');
    if (c == QChar(0x00F8)) return QLatin1Char('o');
    if (c == QChar(0x00E6)) return QLatin1Char('a');
    const QString d = c.decomposition();
    return d.isEmpty() ? c : d.at(0);
}

bool isApostrophe(QChar c) { return c == QLatin1Char('\'') || c == QChar(0x2019); }

/*!
 * The one-letter words of the languages with Latin letters, commonest first
 * (the Android Pre Keyboard's dictionaries, those a lone letter becomes), then
 * the other letters left as typed: rarer words, and English shorthand ("u"
 * for you, "k" for OK). Empty where there are none.
 */
struct Singles { const char *family; QString words, kept; };
const Singles *singles(const QString &family)
{
    static const Singles table[] = {
        { "en", QStringLiteral("ia"), QStringLiteral("uk") },
        { "fr", QStringLiteral("aày"), QString() },
        { "es", QStringLiteral("ayo"), QStringLiteral("eu") },
        { "it", QStringLiteral("eaèi"), QStringLiteral("o") },
        { "pt", QStringLiteral("oae"), QStringLiteral("à") },
        { "nl", QStringLiteral("u"), QString() },
        { "sv", QStringLiteral("i"), QStringLiteral("åö") },
        { "da", QStringLiteral("i"), QStringLiteral("å") },
        { "cs", QStringLiteral("asvoz"), QStringLiteral("iku") },
        { "pl", QStringLiteral("iwzao"), QStringLiteral("u") },
        { "hu", QStringLiteral("a"), QStringLiteral("s") },
    };
    for (const Singles &s : table)
        if (family == QLatin1String(s.family)) return &s;
    return nullptr;
}

bool allCaps(const QString &w) { return w.size() > 1 && w == w.toUpper() && w != w.toLower(); }

//! A suggestion fit to be put in for [typed]: not a part word ("auto-") nor an acronym typed small.
bool fit(const QString &typed, const QString &s)
{
    if (s.isEmpty() || s.startsWith(QLatin1Char('-')) || s.endsWith(QLatin1Char('-'))) return false;
    if (s.contains(QLatin1Char('-')) && !typed.contains(QLatin1Char('-'))) return false;
    return !allCaps(s) || allCaps(typed);
}

//! [w] with one letter given one of [marks] (its accented forms), each that the dictionary knows.
QString accented(const QString &w, const QString &marks, const Correction::Dictionary &d)
{
    const QString lower = w.toLower();
    for (int i = 0; i < lower.size(); ++i) {
        for (QChar m : marks) {
            if (plain(m) != lower.at(i)) continue;
            QString v = lower;
            v[i] = m;
            if (m == QChar(0x00DF)) {
                // ß stands for "ss".
                if (i + 1 >= lower.size() || lower.at(i + 1) != QLatin1Char('s')) continue;
                v = lower.left(i) + m + lower.mid(i + 2);
            }
            if (d.spell(v)) return v;
            // A German noun: with its capital.
            const QString capital = v.left(1).toUpper() + v.mid(1);
            if (d.spell(capital)) return capital;
        }
    }
    return QString();
}

//! [w], or the same word with its accents, if the dictionary knows one ("ecole" -> "école").
QString known(const QString &w, const QString &family, const Correction::Dictionary &d)
{
    if (d.spell(w)) return w;
    const QString f = Correction::fold(w);
    for (const QString &s : d.suggest(w))
        if (fit(w, s) && !s.contains(QLatin1Char(' ')) && Correction::fold(s) == f) return s;
    return accented(w, accents(family), d);
}

/*!
 * [word] (lower case) as presage has it before another: what is after its
 * apostrophe ("don't" is "don", "t"; "l'homme" "homme"), English's short
 * verbs in full, as its texts mostly write them ("i'm going" as "am going").
 */
QString lastPart(const QString &word)
{
    int at = int(word.size());
    while (at > 0 && !isApostrophe(word.at(at - 1))) --at;
    if (at == 0) return word;
    static const QHash<QString, QString> full = {
        { "m", "am" }, { "re", "are" }, { "ve", "have" }, { "ll", "will" }, { "d", "would" }, { "s", "is" },
    };
    const QString part = word.mid(at);
    return full.value(part, part);
}

/*!
 * What rule 7 weighs a typed word's likeliest meanings with: the dictionary's
 * words by how common they are, how they follow the word before, and the ways
 * the checker doesn't look (words run together, a slip in a contraction).
 */
class Ranking
{
public:
    struct Found {
        QString word;
        float value = -std::numeric_limits<float>::max();
        bool isNull() const { return word.isEmpty(); }
    };

    Ranking(const Correction::Dictionary &dictionary, const QString &family, const QString &context)
        : d(dictionary), rows(dictionary.rows.isEmpty() ? qwerty() : dictionary.rows), english(family == QLatin1String("en")),
          smallWords(small(family)), context(context) {}

    //! [w]'s score; one the counts lack is a word all the same.
    int common(const QString &w) const
    {
        if (english && w.contains(QLatin1Char('\''))) {
            const bool possessive = w.endsWith(QLatin1String("'s")) && !contractions().contains(Correction::fold(w));
            return possessive ? common(w.chopped(2)) : contractionScore(w);
        }
        const int s = d.score(w.toLower());
        return s > 0 ? s : w.at(0).isUpper() ? UNCOUNTED_NAME : UNCOUNTED;
    }

    //! [w] commonly follows [before]. Presage's words stop at an apostrophe: "don't" follows as "don" does.
    bool follows(const QString &before, const QString &w) const
    {
        if (before.isEmpty() || !d.following) return false;
        return d.following(lastPart(before)).contains(w.toLower().section(QLatin1Char('\''), 0, 0));
    }
    //! How much likelier [w] is for the word before.
    float fits(const QString &w) const
    {
        return !w.contains(QLatin1Char(' ')) && follows(context, w) ? CONTEXT_BONUS : 0.f;
    }

    //! The contraction [lower] is one slip from, typed without its apostrophe ("csnt" -> "can't").
    Found contraction(const QString &lower) const
    {
        Found best;
        if (!english) return best;
        const auto &all = contractions();
        for (auto it = all.cbegin(); it != all.cend(); ++it) {
            // Not a short one: "om" is no slip for "I'm".
            if (it.key().size() < 4 || std::abs(it.key().size() - lower.size()) > 1) continue;
            const float cost = Correction::slipCost(lower, it.key(), rows);
            if (cost > ONE_SLIP) continue;
            better(best, it.value(), common(it.value()) - COST_WEIGHT * (cost + CONTRACTION_SLIP) + fits(it.value()));
        }
        return best;
    }

    //! A name's possessive without its apostrophe ("mandys" -> "Mandy's"). English only: German writes it so.
    Found possessive(const QString &lower) const
    {
        Found best;
        if (!english || lower.size() < 4 || !lower.endsWith(QLatin1Char('s'))) return best;
        const QString stem = lower.chopped(1), name = stem.left(1).toUpper() + stem.mid(1);
        // Names only: "emails" is likelier a plural.
        if (!d.spell(stem) && d.spell(name))
            better(best, name + QLatin1String("'s"), common(name) - COST_WEIGHT * MISSED_APOSTROPHE);
        return best;
    }

    //! A four-letter word with two of its letters the keys next door ("glsf" -> "glad").
    Found nextDoorTwice(const QString &lower) const
    {
        Found best;
        if (lower.size() != 4) return best;
        QString s = lower;
        for (int i = 0; i < s.size(); ++i) {
            for (QChar a : nextDoor(lower.at(i))) {
                s[i] = a;
                for (int j = i + 1; j < s.size(); ++j) {
                    for (QChar b : nextDoor(lower.at(j))) {
                        s[j] = b;
                        if (d.score(s) >= FOUR_TWO_SCORE && d.spell(s))
                            better(best, s, d.score(s) - COST_WEIGHT * Correction::slipCost(lower, s, rows) + fits(s));
                    }
                    s[j] = lower.at(j);
                }
            }
            s[i] = lower.at(i);
        }
        return best;
    }

    /*!
     * [w] as words whose space was missed ("theyare") or hit as a letter just
     * above the space bar ("theynare"). One of two may have a slip of its own
     * ("thatsycks" -> "that sucks"), or the second be two words again
     * ("idontknow" -> "I don't know"); not when [deep] is false. Each must be
     * an everyday word, so a typo isn't taken apart into rare bits.
     */
    Found split(const QString &w, const QString &before, bool deep = true) const
    {
        Found best;
        if (w.size() < 3) return best;
        const auto consider = [&](const QString &a, const QString &b, float cost) {
            Found fa = whole(a), fb = whole(b);
            if (fa.isNull() && fb.isNull()) return;
            if (fa.isNull()) {
                if (deep) fa = slipped(a);
            } else if (fb.isNull() && deep) {
                fb = slipped(b);
                const Found two = split(b, a, false);
                if (!two.isNull()) better(fb, two.word, two.value);
            }
            if (fa.isNull() || fb.isNull()) return;
            const QString second = fb.word.section(QLatin1Char(' '), 0, 0);
            const bool bothSmall = smallWords.contains(fa.word.toLower()) && smallWords.contains(second.toLower());
            // Two of the smallest have to go together: "toon" is no "to on"; "alot" is "a lot".
            const bool paired = (bothSmall && (a.size() + second.size() >= 5 || (a.size() == 1 && second.size() >= 3)))
                                || follows(fa.word.toLower(), second);
            // Elsewhere than in English, only a small word is taken off another, as rule 8.
            if (!english && !paired && !smallWords.contains(fa.word.toLower()) && !smallWords.contains(second.toLower()))
                return;
            // A contraction without its apostrophe ("itd") is half of a split only beside a word it goes with.
            const auto bare = [](const QString &x, const QString &t) {
                return x.contains(QLatin1Char('\'')) && !t.contains(QLatin1Char('\''));
            };
            if (!paired && (bare(fa.word, a) || bare(second, b))) return;
            const bool little = !paired && fa.word.size() + second.size() < 6 && std::max(fa.word.size(), second.size()) < 4;
            better(best, fa.word + QLatin1Char(' ') + fb.word,
                   std::min(fa.value, fb.value) - COST_WEIGHT * cost - (paired ? 0.f : UNPAIRED) - (little ? LITTLE_PAIR : 0.f)
                       + (follows(before, fa.word) ? CONTEXT_BONUS : 0.f));
        };
        for (int i = 1; i < w.size(); ++i) consider(w.left(i), w.mid(i), MISSED_SPACE);
        for (int i = 1; i + 1 < w.size(); ++i)
            if (QStringLiteral("cvbn").contains(w.at(i))) consider(w.left(i), w.mid(i + 1), SPACE_AS_LETTER);
        return best;
    }

    /*!
     * [lower], a word the dictionary knows but the counts don't, as one that
     * commonly follows the word before and is a slip away: "dint" after "I" is
     * "don't". Null to leave it.
     */
    Found realWordSlip(const QString &lower) const
    {
        Found best;
        if (context.isEmpty() || !d.following || lower.size() < 3 || d.score(lower) > 0) return best;
        const QStringList next = d.following(context);
        for (const QString &w : next) {
            // Half of a contraction is no word ("don").
            if (w.size() < 3 || w.at(0) != lower.at(0) || std::abs(w.size() - lower.size()) > 1 || heads().contains(w)) continue;
            const float cost = Correction::slipCost(lower, w, rows);
            if (cost < ONE_SLIP && d.spell(w)) better(best, w, common(w) - COST_WEIGHT * cost + CONTEXT_BONUS);
        }
        if (english) {
            const Found c = contraction(lower);
            if (!c.isNull() && follows(context, c.word)) better(best, c.word, c.value);
        }
        return best.value >= UNCOUNTED + REAL_WORD_MARGIN ? best : Found();
    }

    static void better(Found &best, const QString &word, float value)
    {
        if (value > best.value) best = { word, value };
    }

private:
    //! What presage has of the n't contractions: "don" of "don't".
    static const QSet<QString> &heads()
    {
        static const QSet<QString> set = [] {
            QSet<QString> s;
            for (const QString &c : contractions())
                if (c.endsWith(QLatin1String("n't"))) s << c.chopped(2);
            return s;
        }();
        return set;
    }

    //! The letters on the keys around [c].
    QString nextDoor(QChar c) const
    {
        QString out;
        for (const QString &row : rows)
            for (QChar k : row)
                if (nextTo(rows, c, k)) out += k;
        return out;
    }

    //! [h], a part of a split, as an everyday word as typed ("dont" as "don't").
    Found whole(const QString &h) const
    {
        if (english) {
            if (h == QLatin1String("i")) return { QStringLiteral("I"), 24.f };
            const QString c = contractions().value(h);
            if (!c.isEmpty()) return { c, float(common(c)) };
        }
        if (h.size() == 1) return smallWords.contains(h) ? Found{ h, float(common(h)) } : Found();
        // How common it must be: very, when it is short. A small word is.
        const int least = smallWords.contains(h) ? 1 : h.size() == 2 ? 18 : h.size() == 3 ? 14 : 10;
        const int s = d.score(h);
        return s >= least && d.spell(h) ? Found{ h, float(s) } : Found();
    }

    //! [h], a part of a split, as the likeliest everyday word one key off it ("sycks" -> "sucks").
    Found slipped(const QString &h) const
    {
        Found best;
        // Any slip in any word took words the dictionary lacks apart.
        if (h.size() < 5) return best;
        QString s = h;
        for (int i = 0; i < h.size(); ++i) {
            for (QChar c : nextDoor(h.at(i))) {
                s[i] = c;
                // One the counts lack too ("sucks"): they come of few texts, and old ones.
                const int score = d.score(s) > 0 ? d.score(s) : UNCOUNTED;
                if ((score == UNCOUNTED || score >= SLIPPED_SCORE) && d.spell(s))
                    better(best, s, score - COST_WEIGHT * Correction::slipCost(h, s, rows));
            }
            s[i] = h.at(i);
        }
        return best;
    }

    const Correction::Dictionary &d;
    const QStringList &rows;
    const bool english;
    const QStringList smallWords;
    const QString context;
};

/*!
 * A letter on its own that is no word: the one-letter word on a key next to it
 * ("s" -> "a", "o" -> "I"), one that goes with the word before first. Empty to
 * leave it: it is a word, shorthand for one, or near none ("plan b").
 */
QString loneLetter(const QString &typed, const QString &family, const QString &context, const Correction::Dictionary &d)
{
    const Singles *s = singles(family);
    const QChar c = typed.at(0).toLower();
    if (!s || !c.isLetter() || s->words.contains(c) || s->kept.contains(c)) return QString();
    const QStringList &rows = d.rows.isEmpty() ? qwerty() : d.rows;
    const QStringList next = context.isEmpty() || !d.following ? QStringList() : d.following(context);
    QString best;
    for (QChar w : s->words) {
        const QString word = family == QLatin1String("en") && w == QLatin1Char('i') ? QStringLiteral("I") : QString(w);
        if (!nextTo(rows, c, w) || !d.spell(word)) continue;
        if (next.contains(QString(w))) return word;
        if (best.isEmpty()) best = word;
    }
    return best;
}

} // namespace

QString Correction::contextOf(const QString &left)
{
    int end = int(left.size());
    while (end > 0 && left.at(end - 1).isSpace()) --end;
    // Nothing there may be a field that doesn't say what is: no telling.
    if (end == 0) return QString();
    if (left.indexOf(QLatin1Char('\n'), end) >= 0) return QStringLiteral("<s>");
    const QChar last = left.at(end - 1);
    if (QStringLiteral(".!?؟").contains(last)) return QStringLiteral("<s>");
    if (last == QLatin1Char(',') || last == QChar(0x060C)) return QStringLiteral("<,>");
    // Joined to the word being typed ("un-"), or no word.
    if (end == left.size() || !last.isLetter()) return QString();
    int start = end;
    while (start > 0 && (left.at(start - 1).isLetter() || left.at(start - 1).isMark()
                         || isApostrophe(left.at(start - 1)))) --start;
    if (start > 0 && !left.at(start - 1).isSpace()
        && !QStringLiteral("([{\"“‘«¿¡").contains(left.at(start - 1)))
        return QString();
    return lastPart(left.mid(start, end - start).toLower());
}

QString Correction::fold(const QString &word)
{
    QString out;
    out.reserve(word.size());
    for (QChar c : word.toLower()) {
        if (isApostrophe(c) || c == QLatin1Char('-') || c == QLatin1Char(' ')) continue;
        if (c == QChar(0x00DF)) { out += QLatin1String("ss"); continue; }
        out += plain(c);
    }
    return out;
}

QString Correction::casedLike(const QString &like, const QString &word)
{
    if (like.isEmpty() || word.isEmpty() || !like.at(0).isUpper() || !word.at(0).isLower()) return word;
    return word.left(1).toUpper() + word.mid(1);
}

QString Correction::english(const QString &word, const QString &language)
{
    if (word.isEmpty() || language.left(2).toLower() != QLatin1String("en")) return QString();
    const QString lower = word.toLower();
    const QString c = contractions().value(lower);
    if (!c.isEmpty()) return casedLike(word, c);
    if (lower == QLatin1String("i")) return QStringLiteral("I");
    if (lower.size() > 2 && lower.startsWith(QLatin1Char('i')) && isApostrophe(lower.at(1)))
        return QLatin1Char('I') + word.mid(1);
    return QString();
}

QString Correction::extraWord(const QString &word, const QString &language)
{
    if (word.isEmpty() || language.left(2).toLower() != QLatin1String("en")) return QString();
    const QString w = extraWords().value(word.toLower());
    return w.isEmpty() ? QString() : casedLike(word, w);
}

float Correction::slipCost(const QString &typed, const QString &word, const QStringList &rows)
{
    const QStringList &grid = rows.isEmpty() ? qwerty() : rows;
    const QString &t = typed, &w = word;
    const int n = int(t.size()), m = int(w.size());
    // An extra letter typed: cheaper doubling its neighbour, or beside its key.
    const auto extra = [&](int i) {
        if (i > 0 && t.at(i) == t.at(i - 1)) return DOUBLED;
        if ((i > 0 && nextTo(grid, t.at(i), t.at(i - 1))) || (i + 1 < n && nextTo(grid, t.at(i), t.at(i + 1))))
            return EXTRA_NEAR;
        return EXTRA_FAR;
    };
    // A letter of the word not typed: cheaper when it is one of a pair.
    const auto missed = [&](int j) {
        return (j > 0 && w.at(j) == w.at(j - 1)) || (j + 1 < m && w.at(j) == w.at(j + 1)) ? DOUBLED : MISSED;
    };
    const auto wrong = [&](QChar a, QChar b) {
        if (a == b) return 0.f;
        if (nextTo(grid, a, b)) return NEAR_KEY;
        if (isVowel(a) && isVowel(b)) return WRONG_VOWEL;
        return WRONG_KEY;
    };
    // The cheapest way from the typed letters to the word's, swaps included.
    std::vector<float> d(size_t((n + 1) * (m + 1)), std::numeric_limits<float>::max());
    const auto at = [&](int i, int j) -> float & { return d[size_t(i * (m + 1) + j)]; };
    at(0, 0) = 0;
    for (int i = 0; i <= n; ++i) {
        for (int j = 0; j <= m; ++j) {
            if (i == 0 && j == 0) continue;
            float best = std::numeric_limits<float>::max();
            if (i > 0) best = std::min(best, at(i - 1, j) + extra(i - 1));
            if (j > 0) best = std::min(best, at(i, j - 1) + missed(j - 1));
            if (i > 0 && j > 0) best = std::min(best, at(i - 1, j - 1) + wrong(t.at(i - 1), w.at(j - 1)));
            if (i > 1 && j > 1 && t.at(i - 1) == w.at(j - 2) && t.at(i - 2) == w.at(j - 1) && t.at(i - 1) != t.at(i - 2))
                best = std::min(best, at(i - 2, j - 2) + SWAPPED);
            at(i, j) = best;
        }
    }
    float cost = at(n, m);
    // The first letter is the one people get right; two swapped ("hte") are a swap.
    if (n > 0 && m > 0 && t.at(0) != w.at(0)
        && !(n > 1 && m > 1 && w.at(0) == t.at(1) && w.at(1) == t.at(0)))
        cost += FIRST_LETTER;
    return cost;
}

QString Correction::choose(const QString &typed, const QString &language, const Dictionary &dictionary,
                           const QStringList &predictions, const QString &context)
{
    const Dictionary &d = dictionary;
    if (typed.isEmpty() || !d.spell || !d.suggest) return typed;
    // Joined to a number ("5pm", "mp3") it is no word to correct, as on Android.
    if (std::any_of(typed.cbegin(), typed.cend(), [](QChar c) { return c.isDigit(); })) return typed;
    const QString family = language.left(2).toLower();
    const QString lower = typed.toLower();

    const QString spelledOut = english(typed, language);
    if (!spelledOut.isEmpty()) return spelledOut;
    const QString extra = extraWord(typed, language);
    if (!extra.isEmpty()) return extra;
    const bool en = family == QLatin1String("en");
    // The owner's own words stay, whatever they look like.
    const auto owned = [&] { return d.owned && d.owned(typed); };
    const bool plainCase = typed == lower || typed == casedLike(typed, lower);
    if (en && plainCase) {
        const QString meant = contractionMeant(lower, context);
        if (!meant.isEmpty() && !owned()) return casedLike(typed, meant);
    }
    // The checkers know every letter.
    if (typed.size() == 1) {
        const QString word = loneLetter(typed, family, context, d);
        if (!word.isEmpty() && !owned()) return casedLike(typed, word);
    }
    if (d.spell(typed)) {
        if (d.score && plainCase) {
            const Ranking::Found slip = Ranking(d, family, context).realWordSlip(lower);
            if (!slip.isNull() && !owned()) return casedLike(typed, slip.word);
        }
        return typed;
    }

    const QStringList suggested = d.suggest(typed);
    const QString folded = fold(typed);
    // A short word the dictionary knows only in other capitals: as typed ("os"
    // is not "Os", "Ok" not "O"), or with an accent it lacks ("ca" -> "ça");
    // but "ok" is "OK", and a common three-letter name gets its capital ("tim"
    // -> "Tim").
    if (lower.size() <= 3) {
        for (const QString &s : suggested) {
            if (s == typed || s.toLower() != lower) continue;
            if (lower == QLatin1String("ok") && typed == lower) return s;
            if (typed == lower && lower.size() == 3 && (!d.score || d.score(lower) >= SHORT_CAPITAL_SCORE)) break;
            const QString a = accented(typed, accents(family), d);
            return a.isEmpty() ? typed : casedLike(typed, a);
        }
    }
    // Capitals ("Haus"), accents, apostrophes, a hyphen.
    for (const QString &s : suggested)
        if (fit(typed, s) && !s.contains(QLatin1Char(' ')) && fold(s) == folded) return casedLike(typed, s);
    // One letter's accent the checker missed.
    const QString a = accented(typed, accents(family), d);
    if (!a.isEmpty()) return casedLike(typed, a);
    // What presage expects, spelt as the checker would ("becaus" -> "because", not "beaut if").
    for (const QString &p : predictions)
        for (const QString &s : suggested)
            if (fit(typed, s) && s.compare(p, Qt::CaseInsensitive) == 0) return casedLike(typed, s);
    // An elision ("lecole" -> "l'école"), before a vowel or a silent h.
    if (!typed.contains(QLatin1Char('\'')) && !typed.contains(QChar(0x2019))) {
        for (const QString &e : elisions(family)) {
            if (lower.size() < e.size() + 2 || !lower.startsWith(e)) continue;
            const QString rest = known(lower.mid(e.size()), family, d);
            if (rest.isEmpty() || !QStringLiteral("aeiouyh").contains(plain(rest.at(0).toLower()))) continue;
            for (QChar apostrophe : { QChar(0x2019), QChar(QLatin1Char('\'')) }) {
                const QString w = typed.left(e.size()) + apostrophe + rest;
                if (d.spell(w)) return w;
            }
        }
    }
    const QStringList smallWords = small(family);
    const auto runTogether = [&](const QString &s) {
        if (s.count(QLatin1Char(' ')) != 1 || fold(s) != folded) return false;
        // A word typed onto a small one: "of the", "a lot"; not "diff rent" for "diffrent".
        const QStringList parts = s.toLower().split(QLatin1Char(' '));
        const bool first = smallWords.contains(parts.at(0)), second = smallWords.contains(parts.at(1));
        // The other a word of its own, not a scrap: "he lo" is no "hello".
        return (first && second) || (first && parts.at(1).size() >= 3) || (second && parts.at(0).size() >= 3);
    };
    // The likeliest, by how common each is and what slip made the typed word of it.
    if (d.score) {
        const Ranking rank(d, family, context);
        Ranking::Found best;
        // Whether one slip explains it: only else are two looked for.
        bool oneSlip = false;
        for (const QString &s : suggested) {
            if (!fit(typed, s)) continue;
            if (s.contains(QLatin1Char(' '))) {
                // split() weighs everyday words; the checker's are for when nothing else is near ("the widget").
                if (!runTogether(s)) continue;
                const QStringList parts = s.split(QLatin1Char(' '));
                const bool pair = smallWords.contains(parts.at(0).toLower()) && smallWords.contains(parts.at(1).toLower());
                Ranking::better(best, s, std::min(rank.common(parts.at(0)), rank.common(parts.at(1)))
                                             - COST_WEIGHT * (MISSED_SPACE + (pair ? 0.f : UNPAIRED)));
                continue;
            }
            const float cost = slipCost(lower, s.toLower(), d.rows);
            oneSlip = oneSlip || cost <= ONE_SLIP;
            // Level, the checker's order.
            Ranking::better(best, s, rank.common(s) - COST_WEIGHT * cost + rank.fits(s));
        }
        const bool letters = std::all_of(lower.cbegin(), lower.cend(), [](QChar c) { return c.isLetter(); });
        if (letters && lower.size() <= MAX_LENGTH) {
            QList<Ranking::Found> more = { rank.contraction(lower), rank.possessive(lower), rank.split(lower, context) };
            if (!oneSlip) more << rank.nextDoorTwice(lower);
            for (const Ranking::Found &f : more)
                if (!f.isNull()) Ranking::better(best, f.word, f.value);
        }
        if (!best.isNull()) {
            // A slip in a word that is also a contraction ("wrll" -> "well"), where that is what is meant.
            const QString meant = en ? contractionMeant(best.word, context) : QString();
            return casedLike(typed, meant.isEmpty() ? best.word : meant);
        }
        return predictions.isEmpty() ? typed : casedLike(typed, predictions.first());
    }
    // Two letters the wrong way round ("taht" -> "that"), or two words run together ("alot" ->
    // "a lot"): whichever the checker puts first.
    const auto swapped = [&](const QString &s) {
        if (s.size() != typed.size()) return false;
        const QString t = s.toLower();
        qsizetype i = 0;
        while (i < t.size() && t.at(i) == lower.at(i)) ++i;
        return i + 1 < t.size() && t.at(i) == lower.at(i + 1) && t.at(i + 1) == lower.at(i)
               && t.mid(i + 2) == lower.mid(i + 2);
    };
    for (const QString &s : suggested)
        if (fit(typed, s) && (swapped(s) || runTogether(s))) return casedLike(typed, s);
    // Two words only as above: "diff rent" is no "diffrent".
    for (const QString &s : suggested)
        if (fit(typed, s) && (!s.contains(QLatin1Char(' ')) || runTogether(s))) return casedLike(typed, s);
    return predictions.isEmpty() ? typed : casedLike(typed, predictions.first());
}

} // namespace Logic
} // namespace MaliitKeyboard
