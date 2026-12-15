/*
 * This file is part of the LuneOS keyboard
 *
 * Copyright (C) 2026 Herman van Hazendonk <github.com@herrie.org>
 *
 * Redistribution and use in source and binary forms, with or without modification,
 * are permitted provided that the following conditions are met:
 *
 * Redistributions of source code must retain the above copyright notice, this list
 * of conditions and the following disclaimer.
 * Redistributions in binary form must reproduce the above copyright notice, this list
 * of conditions and the following disclaimer in the documentation and/or other materials
 * provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
 * EXPRESS OR IMPLIED WARRANTIES ARE DISCLAIMED.
 */

#ifndef MALIIT_KEYBOARD_T9PREDICTIVE_H
#define MALIIT_KEYBOARD_T9PREDICTIVE_H

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace MaliitKeyboard {

/*! \brief A language's words by the digits a keypad types them with.
 *
 * The list tools/hunspell2t9.py makes: one line per word, digits, tab, word,
 * tab, how often the language's corpus has it; sorted by digits, then most
 * used first; compressed as qCompress() does it. Held as it is read, with
 * where each line starts, and searched by halving: a quarter of a million
 * words take a few MiB and no time to look up.
 */
class T9Dictionary
{
public:
    //! Reads a list. False, and empty, when there is none or it is not one.
    bool load(const QString &path);
    //! The same from the list's text, uncompressed (for the unit test).
    void setText(const QByteArray &text);

    bool isEmpty() const { return m_lines.isEmpty(); }
    int size() const { return int(m_lines.size()); }

    //! The words typed with exactly these digits, most used first.
    QStringList words(const QByteArray &sequence, int limit) const;
    //! Longer words whose digits begin with these, most used first.
    QStringList completions(const QByteArray &sequence, int limit) const;

private:
    //! Line i's digits, word and count.
    QByteArray sequenceAt(int line) const;
    QString wordAt(int line) const;
    int countAt(int line) const;
    //! The first line whose digits are not before these.
    int lowerBound(const QByteArray &sequence) const;

    QByteArray m_text;
    QVector<int> m_lines;
};

/*! \brief Predictive T9: one press per letter, and the word they spell.
 *
 * 4, 6, 6, 3 is good, home, gone or hood; the most used is offered, and the
 * others in turn. The keys typed so far are the sequence; the word offered
 * is the most used word of exactly that sequence, or, while none is that
 * short, the start of the most used longer one ("go" for 4, 6 on the way to
 * "good"), or, where nothing goes on from there, the word so far with the
 * key's first letter after it. InputMethod puts the word in the preedit and
 * the candidates on the bar. This holds the rules, so that a unit test can
 * drive them without a Maliit plugin behind it.
 */
class T9Predictive
{
public:
    //! Where the words come from. Not owned; may be null (nothing found).
    void setDictionary(const T9Dictionary *dictionary) { m_dictionary = dictionary; }
    //! The language whose keys give the first-letter fallback.
    void setLanguage(const QString &language) { m_language = language; }

    //! Starts a word. capital: it begins with a capital (Shift, the start of
    //! a sentence); allCapitals: every letter is one (caps lock).
    void begin(bool capital, bool allCapitals = false);
    //! A key 2-9 of the word.
    void press(int digit);
    //! Takes the last key back. False when that leaves no word.
    bool backspace();
    //! The next word for the same keys, coming round again after the last.
    void next();
    //! The word without its last key, for a key held for its digit: the
    //! digit goes after what the others spell. Ends the word.
    QString hold();
    //! Ends the word.
    void reset();

    bool active() const { return !m_sequence.isEmpty(); }
    const QByteArray &sequence() const { return m_sequence; }
    //! The word on offer.
    const QString &word() const { return m_word; }
    //! Everything for these keys, the word on offer among them: the words
    //! of exactly these keys, then a few longer ones they begin.
    const QStringList &candidates() const { return m_candidates; }
    //! How many of candidates() are words of exactly these keys.
    int exactCount() const { return m_exact; }

private:
    void lookup();
    QString cased(const QString &word) const;

    const T9Dictionary *m_dictionary = nullptr;
    QString m_language;
    QByteArray m_sequence;
    bool m_capital = false;
    bool m_allCapitals = false;
    QString m_word;
    QStringList m_candidates;
    int m_exact = 0;
    int m_current = 0;
};

} // namespace MaliitKeyboard

#endif // MALIIT_KEYBOARD_T9PREDICTIVE_H
