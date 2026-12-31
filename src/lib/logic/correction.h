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

#ifndef MALIIT_KEYBOARD_CORRECTION_H
#define MALIIT_KEYBOARD_CORRECTION_H

#include <QString>
#include <QStringList>

#include <functional>

namespace MaliitKeyboard {
namespace Logic {

/*!
 * What space puts in for a word typed: the word, or what it was meant to be.
 *
 * Presage's first guess was the correction, and it guesses by the letters
 * typed so far, so a word spelt right became a longer one ("hes" ->
 * "hesitated", "merci" -> "mercier") and one spelt wrong whatever began like
 * it ("hund" -> "hundert", "perche" -> "percherons"). The spelling checker
 * usually has the right word, but not always first. This picks, in order:
 *
 * 1. English contractions typed without the apostrophe ("dont" -> "don't",
 *    "im" -> "I'm"), and "i" -> "I": always, as the Android Pre Keyboard does.
 *    And English words hunspell lacks ("usb" -> "USB", "lol", "haha"; see
 *    extraWord()).
 *    Those that are also words ("ill", "its", "were") only after a word that
 *    makes it all but certain: "I think ill" -> "I'll", but "was ill".
 *    Which words these are, and after what, is the language's data
 *    (CorrectionData: data/correction/<language>.tsv, counted from Tatoeba's
 *    sentences), not a list here. Any language with such a file gets the
 *    same: the words that are words without their apostrophe too after the
 *    words that settle it (Dutch "zon" -> "zo'n"), the others when the
 *    dictionary doesn't know them as typed (rule 2) and does with the
 *    apostrophe ("cest" -> "c'est", "fotos" -> "foto's", "пять" -> "п'ять").
 * 2. A word the dictionary knows stays as it is. Except (Android 1.4.5) a
 *    letter on its own that is no word, which is the one-letter word on a key
 *    beside it ("s" -> "a", "o" -> "I"; not "u", "k" or "plan b"); and a word
 *    the counts lack where the word before calls for a common one a slip away
 *    ("I dint" -> "I don't").
 * 3. The checker's suggestion that differs only in capitals, accents,
 *    apostrophes or a hyphen: German nouns ("haus" -> "Haus"), "ecole" ->
 *    "école", "didnt" -> "didn't", "cest" -> "c'est". Not a short word's
 *    capitals, though, as on Android (1.4.4): the dictionary's two-letter
 *    capitals are chemical symbols and the ends of names ("os" is not
 *    osmium's "Os", nor "ur" the city of Ur), and its rarer three-letter ones
 *    no likelier ("jan"); such a word is left as typed. "ok" is "OK".
 * 4. The word with one letter given its accent ("fur" -> "für", "nino" ->
 *    "niño"), when the dictionary knows it.
 * 5. A word presage expects that the checker suggests too ("becaus" -> "because").
 * 6. An elision without its apostrophe, French and Italian ("lecole" -> "l'école").
 * 7. With the language's word counts (Dictionary::score), the likeliest of the
 *    checker's suggestions, weighing how common a word is against how likely
 *    the slip from it: the key next door, two letters swapped or one doubled
 *    cost less than another letter, a first letter changed costs more, and
 *    two words run together more again unless both are small ones. The
 *    Android Pre Keyboard's (1.4.4, from LunaKeyboard): "trest" is "treat",
 *    "upfate" "update", "yu" "you". Hunspell orders its suggestions by
 *    spelling alone ("yu": "yew" before "you"). Since Android 1.4.5 a word
 *    that often follows the one before counts for more, and what the checker
 *    doesn't think of is weighed too: a slip in a contraction ("csnt" ->
 *    "can't"), a name's possessive ("mandys" -> "Mandy's"), a four-letter word
 *    two keys off ("glsf" -> "glad"), and words run together with the space
 *    hit as a letter ("theynare"), a slip in one of them, or three of them
 *    ("idontknow" -> "I don't know").
 * 8. Without counts: two letters the wrong way round ("taht" -> "that"), or two
 *    words run together ("ofthe" -> "of the"), whichever the checker has
 *    first; else its first suggestion that isn't two words; with none,
 *    presage's first guess.
 *
 * Whatever it picks gets the typed word's first capital.
 */
class Correction
{
public:
    struct Dictionary {
        std::function<bool(const QString &word)> spell;
        std::function<QStringList(const QString &word)> suggest;
        /*!
         * How common [word] is (lower case): log2 of its count on the scale of
         * the Pre Keyboard's swipe words, 10 to 25, 0 for a word the counts
         * don't have. Unset, the checker's order decides (rule 8).
         */
        std::function<int(const QString &word)> score;
        //! The letter rows, for which keys are next to which; empty is QWERTY.
        QStringList rows;
        /*!
         * The few words that most often follow [context], commonest first, lower
         * case and as presage has them ("don" for "don't"). Unset for none.
         */
        std::function<QStringList(const QString &context)> following;
        //! Whether [word] is one the owner added, never to be changed. Unset for none.
        std::function<bool(const QString &word)> owned;
    };

    /*!
     * The correction for [typed] in [language] ("en", "de_AT"); [typed] itself
     * to keep it. [context] is what it follows, as contextOf() has it.
     */
    static QString choose(const QString &typed, const QString &language, const Dictionary &dictionary,
                          const QStringList &predictions, const QString &context = QString());

    /*!
     * What a word typed after the text [left] follows: the word before it, lower
     * case, "<s>" at a sentence's start or "<,>" after a comma. Empty for
     * anything else, and for no text at all, which may be a field that doesn't
     * tell.
     */
    static QString contextOf(const QString &left);

    /*!
     * Rule 1 alone: [word] as English writes it when it is a contraction
     * without its apostrophe or the letter "i" ("dont" -> "don't", "i" ->
     * "I"); empty for any other word, or another language. Presage's next
     * words come out of its lower-case tokens, and get this too. Not the
     * contractions that are words too ("ill"), which go by the word before.
     */
    static QString english(const QString &word, const QString &language);

    /*!
     * [word] as English writes it when it is one of the words hunspell lacks
     * that the Android Pre Keyboard adds (its words.txt, from LunaKeyboard):
     * "usb" -> "USB", "gmail" -> "Gmail", "lol" as it is. Empty for any other
     * word, or another language.
     */
    static QString extraWord(const QString &word, const QString &language);

    /*!
     * What the slip from [word] to [typed] costs, both lower case, the
     * Android Pre Keyboard's way (1.4.4): a key next to the right one 0.6,
     * two letters swapped 0.6, a letter doubled or one of a pair missed 0.5,
     * a letter missed 0.9, a letter too many 0.9 beside its neighbour's key
     * and 1.15 elsewhere, one vowel for another 1.1, any other letter 1.3,
     * and 0.3 more when the first letter is not the one typed (two swapped
     * first letters excepted). [rows] as Dictionary::rows.
     */
    static float slipCost(const QString &typed, const QString &word, const QStringList &rows = QStringList());

    //! [word] lower case without accents, apostrophes, hyphens or spaces: what was typed for it.
    static QString fold(const QString &word);
    //! [word] with its first letter a capital when [like]'s is.
    static QString casedLike(const QString &like, const QString &word);
};

} // namespace Logic
} // namespace MaliitKeyboard

#endif // MALIIT_KEYBOARD_CORRECTION_H
