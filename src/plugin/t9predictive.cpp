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

#include "t9predictive.h"
#include "t9multitap.h"

#include <QFile>

#include <algorithm>
#include <utility>

namespace MaliitKeyboard {

namespace {

//! Longer words looked at for completions: past this many, the most used of
//! those seen are offered. Bounds a lookup after one key, which every word
//! starting on that key's letters would otherwise go through.
const int MaxCompletionScan = 4000;

//! How many longer words the bar offers after those of exactly the keys.
const int CompletionsOffered = 5;

//! Most words one sequence has, in any language: a bar shows a handful.
const int WordsOffered = 24;

} // namespace

bool T9Dictionary::load(const QString &path)
{
    m_text.clear();
    m_lines.clear();

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray compressed = file.readAll();
    // qUncompress() takes the length first; one that is not a list says so
    // with an empty result rather than a crash.
    setText(qUncompress(compressed));
    return !isEmpty();
}

void T9Dictionary::setText(const QByteArray &text)
{
    m_text = text;
    m_lines.clear();
    int start = 0;
    const int length = int(m_text.size());
    while (start < length) {
        int end = int(m_text.indexOf('\n', start));
        if (end < 0)
            end = length;
        // A line needs digits, a tab, a word: anything else is skipped.
        const int tab = int(m_text.indexOf('\t', start));
        if (tab > start && tab + 1 < end)
            m_lines.append(start);
        start = end + 1;
    }
}

QByteArray T9Dictionary::sequenceAt(int line) const
{
    const int start = m_lines.at(line);
    const int tab = int(m_text.indexOf('\t', start));
    return QByteArray::fromRawData(m_text.constData() + start, tab - start);
}

QString T9Dictionary::wordAt(int line) const
{
    const int start = int(m_text.indexOf('\t', m_lines.at(line))) + 1;
    int end = int(m_text.indexOf('\t', start));
    const int newline = int(m_text.indexOf('\n', start));
    if (end < 0 || (newline >= 0 && newline < end))
        end = newline < 0 ? int(m_text.size()) : newline;
    return QString::fromUtf8(m_text.constData() + start, end - start);
}

int T9Dictionary::countAt(int line) const
{
    const int word = int(m_text.indexOf('\t', m_lines.at(line))) + 1;
    const int tab = int(m_text.indexOf('\t', word));
    int newline = int(m_text.indexOf('\n', word));
    if (newline < 0)
        newline = int(m_text.size());
    if (tab < 0 || tab > newline)
        return 0;
    return QByteArray::fromRawData(m_text.constData() + tab + 1, newline - tab - 1).toInt();
}

int T9Dictionary::lowerBound(const QByteArray &sequence) const
{
    int low = 0;
    int high = int(m_lines.size());
    while (low < high) {
        const int middle = low + (high - low) / 2;
        if (sequenceAt(middle) < sequence)
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

QStringList T9Dictionary::words(const QByteArray &sequence, int limit) const
{
    QStringList found;
    if (sequence.isEmpty())
        return found;
    for (int line = lowerBound(sequence);
         line < m_lines.size() && found.size() < limit && sequenceAt(line) == sequence; ++line)
        found.append(wordAt(line));
    return found;
}

QStringList T9Dictionary::completions(const QByteArray &sequence, int limit) const
{
    QStringList found;
    if (sequence.isEmpty() || limit <= 0)
        return found;

    QVector<std::pair<int, int>> seen; // (count, line)
    for (int line = lowerBound(sequence); line < m_lines.size() && seen.size() < MaxCompletionScan; ++line) {
        const QByteArray digits = sequenceAt(line);
        if (!digits.startsWith(sequence))
            break;
        if (digits.size() > sequence.size())
            seen.append({countAt(line), line});
    }
    // Most used first; of equal use, the shorter, which is the earlier line.
    std::stable_sort(seen.begin(), seen.end(),
                     [](const std::pair<int, int> &a, const std::pair<int, int> &b) {
                         return a.first > b.first;
                     });
    for (int i = 0; i < seen.size() && found.size() < limit; ++i)
        found.append(wordAt(seen.at(i).second));
    return found;
}

void T9Predictive::begin(bool capital, bool allCapitals)
{
    reset();
    m_capital = capital;
    m_allCapitals = allCapitals;
}

void T9Predictive::press(int digit)
{
    if (digit < 2 || digit > 9)
        return;
    m_sequence.append(char('0' + digit));
    m_current = 0;
    lookup();
}

bool T9Predictive::backspace()
{
    if (m_sequence.isEmpty())
        return false;
    m_sequence.chop(1);
    m_current = 0;
    if (m_sequence.isEmpty()) {
        const bool capital = m_capital;
        const bool allCapitals = m_allCapitals;
        reset();
        m_capital = capital;
        m_allCapitals = allCapitals;
        return false;
    }
    // The word as it was before the last key: looked up again, its own
    // fallback being rebuilt from the start.
    const QByteArray digits = m_sequence;
    m_sequence.clear();
    m_word.clear();
    for (const char digit : digits) {
        m_sequence.append(digit);
        lookup();
    }
    return true;
}

void T9Predictive::next()
{
    if (m_exact <= 1)
        return;
    m_current = (m_current + 1) % m_exact;
    m_word = m_candidates.at(m_current);
}

QString T9Predictive::hold()
{
    // What the keys before the held one spell; nothing, if it was the first.
    QString spelt;
    if (m_sequence.size() > 1 && backspace())
        spelt = m_word;
    reset();
    return spelt;
}

void T9Predictive::reset()
{
    m_sequence.clear();
    m_word.clear();
    m_candidates.clear();
    m_exact = 0;
    m_current = 0;
    m_capital = false;
    m_allCapitals = false;
}

QString T9Predictive::cased(const QString &word) const
{
    if (m_allCapitals)
        return word.toUpper();
    if (!m_capital || word.isEmpty())
        return word;
    return word.at(0).toUpper() + word.mid(1);
}

void T9Predictive::lookup()
{
    const QString before = m_word;
    m_candidates.clear();
    m_exact = 0;

    QStringList exact;
    QStringList longer;
    if (m_dictionary) {
        exact = m_dictionary->words(m_sequence, WordsOffered);
        longer = m_dictionary->completions(m_sequence, exact.isEmpty() ? WordsOffered : CompletionsOffered);
    }

    for (const QString &found : std::as_const(exact))
        m_candidates.append(cased(found));
    m_exact = int(m_candidates.size());
    for (const QString &found : std::as_const(longer)) {
        const QString c = cased(found);
        if (!m_candidates.contains(c))
            m_candidates.append(c);
    }

    if (m_exact > 0) {
        m_word = m_candidates.at(qMin(m_current, m_exact - 1));
    } else if (!longer.isEmpty()) {
        // On the way to a longer word: as much of it as has been typed.
        m_word = cased(longer.first().left(m_sequence.size()));
    } else {
        // Nothing in the list goes this way: the word so far, and the
        // first letter of the key, so every press still shows something.
        const Qt::Key key = Qt::Key(Qt::Key_0 + (m_sequence.back() - '0'));
        const QString letters = T9Multitap::cycleFor(key, m_language);
        QString spelt = before.left(m_sequence.size() - 1);
        if (!letters.isEmpty())
            spelt += letters.at(0);
        m_word = spelt.size() == 1 || m_allCapitals ? cased(spelt) : spelt;
    }
}

} // namespace MaliitKeyboard
