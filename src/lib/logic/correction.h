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
 * 2. A word the dictionary knows stays as it is.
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
 *    spelling alone ("yu": "yew" before "you").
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
    };

    //! The correction for [typed] in [language] ("en", "de_AT"); [typed] itself to keep it.
    static QString choose(const QString &typed, const QString &language, const Dictionary &dictionary,
                          const QStringList &predictions);

    /*!
     * Rule 1 alone: [word] as English writes it when it is a contraction
     * without its apostrophe or the letter "i" ("dont" -> "don't", "i" ->
     * "I"); empty for any other word, or another language. Presage's next
     * words come out of its lower-case tokens, and get this too.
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
