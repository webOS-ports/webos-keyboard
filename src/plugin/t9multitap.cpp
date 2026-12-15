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

#include "t9multitap.h"

#include <algorithm>

namespace MaliitKeyboard {

namespace {

int digitOf(Qt::Key key)
{
    return key >= Qt::Key_0 && key <= Qt::Key_9 ? int(key - Qt::Key_0) : -1;
}

//! "pt_BR", "pt-BR" and "PT" are all Portuguese.
QString baseLanguage(const QString &language)
{
    int end = 0;
    while (end < language.length() && language.at(end) != QLatin1Char('_')
           && language.at(end) != QLatin1Char('-'))
        ++end;
    return language.left(end).toLower();
}

//! Traditional T9's Characters.Email: what may go in an address, of what
//! keys 0 and 1 carry.
const QString EmailCharacters = QStringLiteral("@_ #%{}|^/=*+.-&~`'!?");

QString forEmail(const QString &characters)
{
    QString front;
    QString rest;
    for (const QChar c : characters) {
        if (c == QLatin1Char('@') || c == QLatin1Char('_'))
            front += c;
        else if (EmailCharacters.contains(c))
            rest += c;
    }
    // @ before _, whatever order the key lists them in.
    std::sort(front.begin(), front.end());
    return front + rest;
}

} // namespace

Qt::Key T9Multitap::keypadKey(Qt::Key key, quint32 nativeScanCode)
{
    // linux/input-event-codes.h, and XKB's offset of 8.
    const quint32 xkbOffset = 8;
    const quint32 keySwitchVideoMode = 227; // MediaTek's keypad star
    const quint32 keyNumericStar = 522;
    const quint32 keyNumericPound = 523;

    switch (nativeScanCode) {
    case keySwitchVideoMode + xkbOffset:
    case keyNumericStar + xkbOffset:
        return Qt::Key_Asterisk;
    case keyNumericPound + xkbOffset:
        return Qt::Key_NumberSign;
    default:
        return key;
    }
}

QString T9Multitap::cycleFor(Qt::Key key, const QString &language, bool email)
{
    const int digit = digitOf(key);
    if (digit < 0)
        return QString();

    QString characters = layoutCharacters(baseLanguage(language), digit);
    if (characters.isEmpty())
        characters = layoutCharacters(QStringLiteral("en"), digit);
    // 1 has them too, first: where most phones put @, and where the
    // mindphone's owner went looking for it.
    if (email && digit == 1)
        characters = QStringLiteral("@_") + characters;
    if (email && digit <= 1)
        characters = forEmail(characters);
    return characters + QChar(QLatin1Char(char('0' + digit)));
}

QChar T9Multitap::at(int index) const
{
    const QChar c = m_cycle.at(index);
    return m_capital ? c.toUpper() : c;
}

T9Multitap::Step T9Multitap::press(Qt::Key key, bool sameCharacter, bool capital)
{
    Step step;
    if (sameCharacter && m_cycling && key == m_key) {
        m_index = (m_index + 1) % int(m_cycle.length());
        m_continued = true;
        step.replacesPrevious = true;
    } else {
        const QString cycle = cycleFor(key, m_language, m_email);
        if (cycle.isEmpty())
            return Step();
        m_cycling = true;
        m_key = key;
        m_cycle = cycle;
        m_index = 0;
        m_capital = capital;
        m_continued = false;
    }
    step.character = at(m_index);
    return step;
}

T9Multitap::Hold T9Multitap::hold()
{
    Hold held;
    if (!m_cycling)
        return held;

    if (m_continued) {
        const int length = int(m_cycle.length());
        held.previous = at((m_index + length - 1) % length);
    }
    held.digit = m_cycle.at(m_cycle.length() - 1);
    end();
    return held;
}

void T9Multitap::end()
{
    m_cycling = false;
    m_key = Qt::Key_unknown;
    m_cycle.clear();
    m_index = 0;
    m_capital = false;
    m_continued = false;
}

} // namespace MaliitKeyboard
