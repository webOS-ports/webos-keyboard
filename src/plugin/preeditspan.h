/*
 * This file is part of the LuneOS keyboard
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

#ifndef MALIIT_KEYBOARD_PREEDITSPAN_H
#define MALIIT_KEYBOARD_PREEDITSPAN_H

#include <QtGlobal>

namespace MaliitKeyboard {

/*!
 * \brief Where the application's cursor can be while the word being typed is ours.
 *
 * The application says where its cursor is, but not that it moved it. A cursor
 * outside the word being typed has left it, and the word must go: it is sent
 * in full on every key, and would land wherever the cursor went.
 *
 * It answers late, though. Typed fast, "is a" has the "a" begun before the
 * application says it took "is ", and that cursor, three characters on, looked
 * like one that had left: the "a" was dropped. So what was sent and not yet
 * seen in an answer widens the span: text put in, a line break, a deletion.
 *
 * A client may leave the word being typed out of the text it reports, its
 * cursor then at the word's start, or count it in, the cursor then at its end.
 */
class PreeditSpan
{
public:
    //! Nothing is known: the next answer says where the cursor is.
    void clear()
    {
        m_start = -1;
        m_added = m_removed = 0;
    }

    //! Text of this length was sent to the application (negative: deleted).
    void sent(int change, qint64 now)
    {
        if (m_start < 0)
            return;
        if (change > 0)
            m_added += change;
        else
            m_removed -= change;
        m_sentAt = now;
    }

    /*!
     * \brief The application's cursor is at \a position, with \a preeditLength
     * characters being typed. False: it left them, and they have to go.
     */
    bool cursorAt(int position, int preeditLength, qint64 now)
    {
        const bool pending = m_added || m_removed;
        const int start = m_start + m_added - m_removed;

        if (m_start < 0) {
            settle(position);
            return true;
        }

        if (position < first() || position > last(preeditLength)) {
            if (preeditLength > 0)
                return false;
            settle(position);
            return true;
        }

        if (preeditLength < 1) {
            // Not yet where what was sent ends: an answer from before it. An
            // application that did something else with it is not waited for.
            if (!pending || position == start || now - m_sentAt > kAnswerWaitMs)
                settle(position);
        } else if (pending && position >= start && position <= start + preeditLength) {
            settle(start);
        }
        return true;
    }

    //! Whether the answers so far show all the text sent: one from before it
    //! is not what the text is now.
    bool textAnswered() const { return !m_added; }

    int first() const { return m_start - m_removed; }
    int last(int preeditLength) const { return m_start + m_added + preeditLength; }

private:
    static const int kAnswerWaitMs = 2000;

    void settle(int start)
    {
        m_start = start;
        m_added = m_removed = 0;
    }

    int m_start = -1;
    int m_added = 0;
    int m_removed = 0;
    qint64 m_sentAt = 0;
};

} // namespace MaliitKeyboard

#endif // MALIIT_KEYBOARD_PREEDITSPAN_H
