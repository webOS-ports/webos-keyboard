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

#include "preeditspan.h"

#include <QtTest>

using MaliitKeyboard::PreeditSpan;

class ut_preeditspan : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    //! A client that leaves the word out of its text keeps the cursor at its
    //! start, one that counts it in has it at the end.
    void insideTheWord()
    {
        PreeditSpan s;
        QVERIFY(s.cursorAt(10, 0, 0));
        QVERIFY(s.cursorAt(10, 3, 0));
        QVERIFY(s.cursorAt(13, 3, 0));
    }

    //! A tap elsewhere in the field: the word has to go.
    void cursorMovedAway()
    {
        PreeditSpan s;
        QVERIFY(s.cursorAt(10, 0, 0));
        QVERIFY(!s.cursorAt(4, 3, 0));
        QVERIFY(!s.cursorAt(14, 3, 0));
    }

    //! "is a": the "a" is begun before the application says it took "is ".
    void letterBeforeTheSpaceIsAnswered()
    {
        PreeditSpan s;
        QVERIFY(s.cursorAt(5, 0, 0));
        s.sent(3, 0);
        QVERIFY(s.cursorAt(5, 1, 10));
        QVERIFY(!s.textAnswered());
        QVERIFY(s.cursorAt(8, 1, 20));
        QVERIFY(s.textAnswered());
        // And from there on it is the "a" that is held, at 8.
        QVERIFY(!s.cursorAt(5, 1, 30));
    }

    //! The same, an old answer coming in between the two keys.
    void oldAnswerBeforeTheLetter()
    {
        PreeditSpan s;
        QVERIFY(s.cursorAt(15, 0, 0));
        s.sent(3, 0);
        QVERIFY(s.cursorAt(15, 0, 10));
        QVERIFY(s.cursorAt(17, 0, 20)); // "of" counted in
        QVERIFY(s.cursorAt(15, 1, 30));
        QVERIFY(s.cursorAt(18, 1, 40));
    }

    //! Two words sent before the first is answered.
    void twoWordsAhead()
    {
        PreeditSpan s;
        QVERIFY(s.cursorAt(0, 0, 0));
        s.sent(3, 0);
        s.sent(2, 50);
        QVERIFY(s.cursorAt(3, 1, 60));
        QVERIFY(s.cursorAt(5, 1, 70));
        QVERIFY(!s.cursorAt(3, 1, 80));
    }

    //! Backspace, then a letter, then the answer to the backspace.
    void letterBeforeTheBackspaceIsAnswered()
    {
        PreeditSpan s;
        QVERIFY(s.cursorAt(8, 0, 0));
        s.sent(-1, 0);
        QVERIFY(s.cursorAt(8, 1, 10));
        QVERIFY(s.cursorAt(7, 1, 20));
    }

    //! An application that took nothing (a full field) is not waited for: a
    //! tap a moment later counts again.
    void unansweredTextIsForgotten()
    {
        PreeditSpan s;
        QVERIFY(s.cursorAt(10, 0, 0));
        s.sent(5, 0);
        QVERIFY(s.cursorAt(10, 0, 3000));
        QVERIFY(!s.cursorAt(14, 1, 3100));
    }

    void clearedKnowsNothing()
    {
        PreeditSpan s;
        QVERIFY(s.cursorAt(10, 0, 0));
        s.clear();
        s.sent(3, 0);
        QVERIFY(s.cursorAt(2, 1, 0));
        QVERIFY(!s.cursorAt(9, 1, 0));
    }
};

QTEST_MAIN(ut_preeditspan)
#include "ut_preeditspan.moc"
