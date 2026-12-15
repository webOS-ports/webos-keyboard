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

#ifndef MALIIT_KEYBOARD_T9MULTITAP_H
#define MALIIT_KEYBOARD_T9MULTITAP_H

#include <QChar>
#include <QString>
#include <Qt>

namespace MaliitKeyboard {

/*! \brief Multi-tap on a telephone keypad: which character a press gives.
 *
 * A keypad's 2 gives a, then b, then c, then 2, each press within the window
 * replacing the character before it; a press of another key, or one after the
 * window, starts a new character. InputMethod owns the window (a timer) and
 * what is done with the character - shown in the preedit, or committed
 * straight away in a field that hides what is typed. This holds only the
 * cycle, so that its rules can be driven by a unit test without a Maliit
 * plugin behind it.
 *
 * What is on each key depends on the language: German 2 is a, b, c, ä, then
 * 2; Russian 2 is а, б, в, г. The letters, the punctuation on 1 and the
 * symbols on 0 are Traditional T9's (see tools/gen_t9_layouts.py). A key ends
 * its cycle with the digit printed on it, and holding a key types that digit
 * straight away.
 */
class T9Multitap
{
public:
    //! What a press gives: the character, and whether it takes the place of
    //! the one before it (the same key again, within the window) or is new.
    //! A null character: the key is not on the keypad.
    struct Step {
        QChar character;
        bool replacesPrevious = false;
    };

    //! What holding the key gives: its digit, as a character of its own.
    //! The character the press put up is taken back first. If that press
    //! continued a cycle, previous is the character it replaced, which goes
    //! back in front of the digit (2, then 2 held: "a2"); if the press began
    //! a character, previous is null and the digit takes its place. A null
    //! digit: nothing is being cycled, nothing to do.
    struct Hold {
        QChar previous;
        QChar digit;
    };

    //! The characters on a key in a language, from Traditional T9, without
    //! the digit. Empty for a language with no table, and for a digit that
    //! is not 0-9. Generated: t9layouts_generated.cpp.
    static QString layoutCharacters(const QString &language, int digit);

    //! A telephone keypad's star and pound as Qt::Key_Asterisk and
    //! Qt::Key_NumberSign, from the X keycode (evdev + 8) the key arrives
    //! with; any other key as it came. The compositor's keymap lets them
    //! through, but a Wayland client is sent the keycode and looks it up in
    //! XKB, which names these XF86Display (MediaTek's star is
    //! KEY_SWITCHVIDEOMODE) and XF86NumericPound - Qt keys nothing knows.
    static Qt::Key keypadKey(Qt::Key key, quint32 nativeScanCode);

    //! The characters a key cycles through, ending with the digit itself.
    //! Empty for a key that is not on the keypad.
    //!
    //! language: a plugin's language code ("de"; "pt_BR" is read as "pt").
    //! One with no table of its own, or none, gets English's.
    //!
    //! email: in an email address field, 0 and 1 keep only what an address
    //! can hold, with @ and _ first - Traditional T9's Characters.Email and
    //! orderByList(). An address has no use for the space 0 starts with.
    static QString cycleFor(Qt::Key key, const QString &language = QString(), bool email = false);

    //! The language and field the next character is typed in. Taken when a
    //! character begins; a character being cycled keeps its own.
    void setLanguage(const QString &language) { m_language = language; }
    void setEmail(bool email) { m_email = email; }

    //! A press of a key. sameCharacter: it continues the character being
    //! cycled (the same key, within the window) rather than starting one.
    //! capital: a character this press begins is a capital, and stays one
    //! for the rest of its cycle (Shift, or the start of a sentence). Ignored
    //! when the press continues a cycle: that was settled when it began.
    Step press(Qt::Key key, bool sameCharacter, bool capital = false);

    //! The key of the last press was held: see Hold. Ends the cycle.
    Hold hold();

    //! The character being cycled is done: the next press starts another.
    void end();

    //! Whether a character is being cycled, and on which key.
    bool cycling() const { return m_cycling; }
    Qt::Key key() const { return m_key; }
    int index() const { return m_index; }
    bool capital() const { return m_capital; }

private:
    QChar at(int index) const;

    QString m_language;
    bool m_email = false;

    bool m_cycling = false;
    Qt::Key m_key = Qt::Key_unknown;
    QString m_cycle;
    int m_index = 0;
    bool m_capital = false;
    //! The last press continued the cycle rather than beginning it.
    bool m_continued = false;
};

/*! \brief Whether a field gets word prediction.
 *
 * What it asks for (all it is asked when it says nothing), and only in free
 * text: not in a field that hides what is typed - suggestions would put it
 * on the candidate bar - nor in a number, phone number, email address or URL.
 * One rule for both of the places that used to decide it between them: one
 * said yes for a number field and the other no, so that every update of one
 * switched prediction on and off again.
 */
inline bool predictionWanted(bool asked, bool askedValid, bool hiddenText, bool freeText)
{
    return (askedValid ? asked : true) && !hiddenText && freeText;
}

/*! \brief Whether a keypad's keys type letters (multi-tap) in a field, or
 * their digits.
 *
 * Letters in free text and email addresses. Letters too in a field of no
 * type Maliit knows that hides what is typed: a web page's password field
 * arrives that way - Chromium gives it the purpose "password", which Maliit
 * has no content type for and calls custom - and a password is letters as
 * often as not. The other custom fields (a date, a time, a terminal) and the
 * number and phone number fields keep their digits, hidden or not: a PIN is
 * typed with the digits printed on the keys.
 */
inline bool multitapWanted(bool lettersField, bool customField, bool hiddenText)
{
    return lettersField || (customField && hiddenText);
}

} // namespace MaliitKeyboard

#endif // MALIIT_KEYBOARD_T9MULTITAP_H
