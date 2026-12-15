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

#include <QTemporaryDir>
#include <QtTest>

using MaliitKeyboard::T9Dictionary;
using MaliitKeyboard::T9Predictive;

namespace {

// As tools/hunspell2t9.py writes it: by digits, then most used first.
const char Words[] =
    "2\ta\t900\n"
    "4\tI\t800\n"
    "46\tin\t700\n"
    "46\tgo\t300\n"
    "4663\tgood\t200\n"
    "4663\thome\t150\n"
    "4663\tgone\t20\n"
    "4663\thood\t0\n"
    "466337\tgoodbye\t10\n"
    "46637\thomes\t40\n"
    "466464\tgoing\t90\n"
    "8447\tthis\t500\n";

QStringList typed(T9Predictive &t9, const char *digits, bool capital = false)
{
    t9.begin(capital);
    for (const char *d = digits; *d; ++d)
        t9.press(*d - '0');
    return { t9.word() };
}

} // namespace

class TestT9Predictive : public QObject
{
    Q_OBJECT

    T9Dictionary dictionary;

private Q_SLOTS:
    void initTestCase()
    {
        dictionary.setText(QByteArray(Words));
        QCOMPARE(dictionary.size(), 12);
        // In the script's order (by digits, as text), or the search is lost.
        QByteArrayList keys;
        for (const QByteArray &line : QByteArray(Words).split('\n'))
            if (!line.isEmpty())
                keys.append(line.left(line.indexOf('\t')));
        QByteArrayList sorted = keys;
        std::stable_sort(sorted.begin(), sorted.end());
        QCOMPARE(keys, sorted);
    }

    void exactWordsMostUsedFirst()
    {
        QCOMPARE(dictionary.words("4663", 10),
                 QStringList({ "good", "home", "gone", "hood" }));
        QCOMPARE(dictionary.words("4663", 2), QStringList({ "good", "home" }));
        QVERIFY(dictionary.words("466", 10).isEmpty());
        QVERIFY(dictionary.words("", 10).isEmpty());
        QVERIFY(dictionary.words("99", 10).isEmpty());
    }

    void completionsMostUsedFirst()
    {
        // Longer only, by use: going (90) before homes (40) before goodbye.
        QCOMPARE(dictionary.completions("466", 10),
                 QStringList({ "good", "home", "going", "homes", "gone", "goodbye", "hood" }));
        QCOMPARE(dictionary.completions("4663", 10), QStringList({ "homes", "goodbye" }));
        QCOMPARE(dictionary.completions("4663", 1), QStringList({ "homes" }));
        QVERIFY(dictionary.completions("8447", 10).isEmpty());
    }

    // What a list that is no list, or none at all, does: nothing.
    void loadsWhatTheScriptWrites()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("en.t9"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(qCompress(QByteArray(Words), 9));
        }
        T9Dictionary loaded;
        QVERIFY(loaded.load(path));
        QCOMPARE(loaded.words("8447", 5), QStringList({ "this" }));

        QVERIFY(!loaded.load(dir.filePath(QStringLiteral("none.t9"))));
        QVERIFY(loaded.isEmpty());

        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("not a list at all");
        }
        QTest::ignoreMessage(QtWarningMsg, "qUncompress: Input data is corrupted");
        QVERIFY(!loaded.load(path));
        QVERIFY(loaded.words("8447", 5).isEmpty());
    }

    void typesTheMostUsedWord()
    {
        T9Predictive t9;
        t9.setDictionary(&dictionary);
        QCOMPARE(typed(t9, "4663"), QStringList({ "good" }));
        QCOMPARE(t9.exactCount(), 4);
        // The bar: the exact words, then the longer ones they begin.
        QCOMPARE(t9.candidates(),
                 QStringList({ "good", "home", "gone", "hood", "homes", "goodbye" }));
        QVERIFY(t9.active());
    }

    // On the way to a longer word, as much of it as has been typed.
    void showsTheStartOfALongerWord()
    {
        T9Predictive t9;
        t9.setDictionary(&dictionary);
        QCOMPARE(typed(t9, "466"), QStringList({ "goo" }));
        QCOMPARE(t9.exactCount(), 0);
        QCOMPARE(t9.candidates().first(), QStringLiteral("good"));
    }

    // Nothing goes that way: the word so far and the key's first letter.
    void fallsBackToTheFirstLetter()
    {
        T9Predictive t9;
        t9.setDictionary(&dictionary);
        t9.setLanguage(QStringLiteral("en"));
        QCOMPARE(typed(t9, "84479"), QStringList({ "thisw" }));
        QVERIFY(t9.candidates().isEmpty());
        t9.press(2);
        QCOMPARE(t9.word(), QStringLiteral("thiswa"));
        // With no list at all, every key its first letter.
        T9Predictive bare;
        bare.setLanguage(QStringLiteral("de"));
        QCOMPARE(typed(bare, "228"), QStringList({ "aat" }));
    }

    void nextWalksTheExactWords()
    {
        T9Predictive t9;
        t9.setDictionary(&dictionary);
        typed(t9, "4663");
        t9.next();
        QCOMPARE(t9.word(), QStringLiteral("home"));
        t9.next();
        t9.next();
        QCOMPARE(t9.word(), QStringLiteral("hood"));
        t9.next();
        QCOMPARE(t9.word(), QStringLiteral("good")); // not on to "homes"
        // A word alone for its keys stays.
        typed(t9, "8447");
        t9.next();
        QCOMPARE(t9.word(), QStringLiteral("this"));
    }

    void capitalOnTheFirstLetter()
    {
        T9Predictive t9;
        t9.setDictionary(&dictionary);
        QCOMPARE(typed(t9, "4663", true), QStringList({ "Good" }));
        QCOMPARE(t9.candidates().at(1), QStringLiteral("Home"));
        QCOMPARE(typed(t9, "4", false), QStringList({ "I" })); // as the list has it
        t9.setLanguage(QStringLiteral("en"));
        QCOMPARE(typed(t9, "9", true), QStringList({ "W" }));
    }

    // Caps lock: every letter, on the bar, in a fallback, and back through
    // a backspace that empties the word.
    void allCapitalsThroughout()
    {
        T9Predictive t9;
        t9.setDictionary(&dictionary);
        t9.setLanguage(QStringLiteral("en"));
        t9.begin(true, true);
        for (const char *d = "4663"; *d; ++d)
            t9.press(*d - '0');
        QCOMPARE(t9.word(), QStringLiteral("GOOD"));
        QCOMPARE(t9.candidates().at(1), QStringLiteral("HOME"));
        t9.press(9);
        QCOMPARE(t9.word(), QStringLiteral("GOODW"));
        t9.begin(false, true);
        t9.press(2);
        QVERIFY(!t9.backspace());
        t9.press(9);
        QCOMPARE(t9.word(), QStringLiteral("W"));
        // A word begun without it has no capitals left over.
        QCOMPARE(typed(t9, "4663"), QStringList({ "good" }));
    }

    void backspaceTakesTheLastKeyBack()
    {
        T9Predictive t9;
        t9.setDictionary(&dictionary);
        t9.setLanguage(QStringLiteral("en"));
        typed(t9, "46637", true);
        QCOMPARE(t9.word(), QStringLiteral("Homes"));
        QVERIFY(t9.backspace());
        QCOMPARE(t9.word(), QStringLiteral("Good"));
        QCOMPARE(t9.sequence(), QByteArray("4663"));
        // Back through a fallback: rebuilt, not left as it was.
        typed(t9, "84479");
        QVERIFY(t9.backspace());
        QCOMPARE(t9.word(), QStringLiteral("this"));
        // The last key: nothing left.
        typed(t9, "2");
        QVERIFY(!t9.backspace());
        QVERIFY(!t9.active());
        QVERIFY(t9.word().isEmpty());
    }

    // Held: what the keys before it spell, and the word is over.
    void holdGivesTheWordBeforeTheKey()
    {
        T9Predictive t9;
        t9.setDictionary(&dictionary);
        typed(t9, "46632");
        QCOMPARE(t9.hold(), QStringLiteral("good"));
        QVERIFY(!t9.active());
        typed(t9, "2");
        QVERIFY(t9.hold().isEmpty());
        QVERIFY(!t9.active());
        typed(t9, "46", true);
        QCOMPARE(t9.hold(), QStringLiteral("I"));
    }

    void offTheKeysIsIgnored()
    {
        T9Predictive t9;
        t9.setDictionary(&dictionary);
        t9.begin(false);
        t9.press(0);
        t9.press(1);
        t9.press(10);
        QVERIFY(!t9.active());
    }
};

QTEST_GUILESS_MAIN(TestT9Predictive)

#include "ut_t9predictive.moc"
