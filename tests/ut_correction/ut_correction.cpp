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

#include "correction.h"
#include "correctiondata.h"
#include "hunspelldictionary.h"
#include "wordcounts.h"

#include <QBuffer>
#include <QDir>
#include <QHash>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

#include <sqlite3.h>

using MaliitKeyboard::Logic::Correction;
using MaliitKeyboard::Logic::CorrectionData;
using MaliitKeyboard::Logic::hunspellDictionary;
using MaliitKeyboard::Logic::hunspellDictionaries;
namespace WordCounts = MaliitKeyboard::Logic::WordCounts;

namespace {

/*!
 * A dictionary as hunspell is to the word engine: the words it knows, and for
 * a word it doesn't, its suggestions in its order. The suggestions here are
 * hunspell's own for these words (en_AU, de, fr, es, it as LuneOS ships them).
 */
struct FakeDictionary
{
    QSet<QString> words;
    QHash<QString, QStringList> suggestions;
    //! Word counts' scores, as WordCounts gives them; empty for none.
    QHash<QString, int> scores;
    //! What follows a word, as WordCounts::Pairs gives it.
    QHash<QString, QStringList> next;
    QSet<QString> owned;

    Correction::Dictionary dictionary() const
    {
        Correction::Dictionary d;
        d.spell = [this](const QString &w) { return words.contains(w); };
        d.suggest = [this](const QString &w) { return suggestions.value(w); };
        if (!scores.isEmpty()) d.score = [this](const QString &w) { return scores.value(w); };
        if (!next.isEmpty()) d.following = [this](const QString &w) { return next.value(w); };
        d.owned = [this](const QString &w) { return owned.contains(w); };
        return d;
    }
};

} // namespace

class TestCorrection : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // The languages' data as the repository has it; on a device, as installed.
    void initTestCase()
    {
        const QString source = QStringLiteral(LUNEOS_KEYBOARD_CORRECTION_SOURCE);
        CorrectionData::setDirectory(QDir(source).exists()
                                         ? source : QStringLiteral("/usr/share/maliit/plugins/org/luneos/correction"));
        QVERIFY2(!CorrectionData::of(QStringLiteral("en")).isEmpty(), qPrintable(CorrectionData::directory()));
    }

    // A language's file, and the lines of it that are not as they should be.
    void dataFile()
    {
        QByteArray text = "# a comment\n"
                          "dont\tdon't\t23\talways\n"
                          "wont\twon't\t21\tunless\twas were\n"
                          "ill\tI'll\t21\tafter\t<s>  think\n"
                          "\n"
                          "few\n"
                          "nine\tni'ne\tmany\talways\n"
                          "big\tbi'g\t99\talways\n"
                          "odd\to'dd\t15\tsometimes\n"
                          "bare\tba're\t15\tafter\n"
                          "\tno'ne\t15\talways\n";
        text += QByteArray(40000, 'x') + "\tx'x\t15\talways\n";
        text += "Last\tla'st\t15\talways";
        QBuffer in(&text);
        QVERIFY(in.open(QIODevice::ReadOnly));
        const CorrectionData data = CorrectionData::parse(in);
        QCOMPARE(data.forms().size(), 4);
        QVERIFY(!data.isEmpty());
        QVERIFY(data.form(QStringLiteral("dont")));
        QVERIFY(!data.form(QStringLiteral("big")));
        QCOMPARE(data.form(QStringLiteral("ill"))->before, QSet<QString>({ "<s>", "think" }));

        QCOMPARE(data.meant(QStringLiteral("dont"), QString()), QStringLiteral("don't"));
        QCOMPARE(data.meant(QStringLiteral("dont"), QStringLiteral("was")), QStringLiteral("don't"));
        QCOMPARE(data.meant(QStringLiteral("wont"), QString()), QStringLiteral("won't"));
        QCOMPARE(data.meant(QStringLiteral("wont"), QStringLiteral("i")), QStringLiteral("won't"));
        QCOMPARE(data.meant(QStringLiteral("wont"), QStringLiteral("was")), QString());
        QCOMPARE(data.meant(QStringLiteral("ill"), QStringLiteral("think")), QStringLiteral("I'll"));
        QCOMPARE(data.meant(QStringLiteral("ill"), QStringLiteral("<s>")), QStringLiteral("I'll"));
        QCOMPARE(data.meant(QStringLiteral("ill"), QStringLiteral("was")), QString());
        QCOMPARE(data.meant(QStringLiteral("ill"), QString()), QString());
        QCOMPARE(data.meant(QStringLiteral("last"), QString()), QStringLiteral("la'st"));
        QCOMPARE(data.meant(QStringLiteral("none"), QString()), QString());

        QCOMPARE(data.score(QStringLiteral("DON'T")), 23);
        QCOMPARE(data.score(QStringLiteral("I'll")), 21);
        QCOMPARE(data.score(QStringLiteral("dont")), 0);

        QBuffer nothing;
        QVERIFY(nothing.open(QIODevice::ReadOnly));
        QVERIFY(CorrectionData::parse(nothing).isEmpty());
    }

    // Each language has its own file, or none; and another language's words are its dictionary's.
    void dataOfALanguage()
    {
        const QString repository = CorrectionData::directory();
        // Whatever fails below, the tests after this one read the repository's again.
        const auto restore = qScopeGuard([&repository] { CorrectionData::setDirectory(repository); });
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto write = [&dir](const char *name, const QByteArray &text) {
            QFile f(dir.filePath(QString::fromLatin1(name)));
            return f.open(QIODevice::WriteOnly) && f.write(text) == text.size();
        };
        QVERIFY(write("de.tsv", "habs\thab's\t16\talways\ngehts\tgeht's\t17\tafter\twie\n"
                                "wars\twar's\t15\tunless\tes\n"));
        QVERIFY(write("fr.tsv", "cest\tc'est\t23\talways\n"));
        QVERIFY(write("EN.tsv", "dont\tdon't\t23\talways\n"));
        CorrectionData::setDirectory(dir.path());
        QCOMPARE(CorrectionData::directory(), dir.path());

        QCOMPARE(CorrectionData::of(QStringLiteral("de")).forms().size(), 3);
        QCOMPARE(&CorrectionData::of(QStringLiteral("de")), &CorrectionData::of(QStringLiteral("de")));
        QVERIFY(CorrectionData::of(QStringLiteral("nl")).isEmpty());
        // Only a language's two letters name a file.
        for (const char *name : { "", "d", "deu", "EN", "..", "d/", "é1" })
            QVERIFY2(CorrectionData::of(QString::fromUtf8(name)).isEmpty(), name);
        // English without its file corrects no contraction, and nothing else changes.
        QVERIFY(Correction::english(QStringLiteral("dont"), QStringLiteral("en")).isEmpty());
        QCOMPARE(Correction::english(QStringLiteral("i"), QStringLiteral("en")), QStringLiteral("I"));

        FakeDictionary fake;
        fake.words = { "hab's", "geht's", "gehts", "war's", "c\u2019est", "Hab's" };
        const auto german = [&fake](const char *typed, const char *context) {
            return Correction::choose(QString::fromUtf8(typed), QStringLiteral("de_AT"), fake.dictionary(), {},
                                      QString::fromUtf8(context));
        };
        QCOMPARE(german("habs", ""), QStringLiteral("hab's"));
        QCOMPARE(german("Habs", "<s>"), QStringLiteral("Hab's"));
        // A word of its own too: only after the word that says so.
        QCOMPARE(german("gehts", "wie"), QStringLiteral("geht's"));
        QCOMPARE(german("gehts", "es"), QStringLiteral("gehts"));
        QCOMPARE(german("gehts", ""), QStringLiteral("gehts"));
        QCOMPARE(german("wars", "das"), QStringLiteral("war's"));
        QCOMPARE(german("wars", "es"), QStringLiteral("wars"));
        // Not a word the owner added, nor one typed in capitals of its own.
        fake.owned.insert(QStringLiteral("habs"));
        QCOMPARE(german("habs", ""), QStringLiteral("habs"));
        fake.owned.clear();
        QCOMPARE(german("haBs", ""), QStringLiteral("haBs"));
        // Nor one the dictionary doesn't write that way.
        fake.words.remove(QStringLiteral("hab's"));
        QCOMPARE(german("habs", ""), QStringLiteral("habs"));
        // With the apostrophe the dictionary has it with.
        QCOMPARE(Correction::choose(QStringLiteral("cest"), QStringLiteral("fr"), fake.dictionary(), {}),
                 QStringLiteral("c\u2019est"));
        fake.words = { "c'est", "C'est" };
        QCOMPARE(Correction::choose(QStringLiteral("Cest"), QStringLiteral("fr"), fake.dictionary(), {}),
                 QStringLiteral("C'est"));

        CorrectionData::setDirectory(repository);
        QCOMPARE(Correction::english(QStringLiteral("dont"), QStringLiteral("en")), QStringLiteral("don't"));
    }

    // The files of the repository: every line of them is one that is read.
    void repositoryData()
    {
        const QDir dir(CorrectionData::directory());
        const QStringList files = dir.entryList({ QStringLiteral("*.tsv") }, QDir::Files);
        QVERIFY(files.contains(QStringLiteral("en.tsv")));
        for (const QString &name : files) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::ReadOnly));
            int lines = 0;
            while (!file.atEnd()) {
                const QByteArray line = file.readLine();
                if (!line.startsWith('#') && !line.trimmed().isEmpty()) ++lines;
            }
            const CorrectionData &data = CorrectionData::of(name.left(2));
            QVERIFY2(lines > 0 && data.forms().size() == lines, qPrintable(name));
            for (auto it = data.forms().cbegin(); it != data.forms().cend(); ++it) {
                // What is typed for a word is the word without its apostrophes.
                QString bare = it->written.toLower();
                bare.remove(QLatin1Char('\''));
                QVERIFY2(it.key() == bare, qPrintable(name + QLatin1Char(' ') + it.key()));
                QVERIFY2(it->score >= 10, qPrintable(it.key()));
            }
        }
    }

    // Which dictionary a language is spelled with, by country.
    void dictionaryForCountry_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QString>("country");
        QTest::addColumn<QString>("dictionary");

        // As LuneOS installs them (/usr/share/hunspell on a phone).
        QTest::newRow("en, US") << "en" << "us" << "en_US";
        QTest::newRow("en, UK") << "en" << "gb" << "en_GB";
        QTest::newRow("en, upper case") << "en" << "GB" << "en_GB";
        QTest::newRow("en, Netherlands: British") << "en" << "nl" << "en_GB";
        QTest::newRow("en, Ireland: British") << "en" << "ie" << "en_GB";
        QTest::newRow("en, India: British") << "en" << "in" << "en_GB";
        QTest::newRow("en, Philippines: American") << "en" << "ph" << "en_US";
        QTest::newRow("en, Puerto Rico: American") << "en" << "pr" << "en_US";
        QTest::newRow("en, Australia: its own") << "en" << "au" << "en_AU";
        QTest::newRow("en, Canada: its own") << "en" << "ca" << "en_CA";
        QTest::newRow("en, South Africa: its own") << "en" << "za" << "en_ZA";
        QTest::newRow("en, no country: American") << "en" << "" << "en_US";
        QTest::newRow("de, Germany") << "de" << "de" << "de";
        QTest::newRow("de, Switzerland") << "de" << "ch" << "de_CH";
        QTest::newRow("de, Austria") << "de" << "at" << "de_AT";
        QTest::newRow("de, Netherlands") << "de" << "nl" << "de";
        QTest::newRow("pt, Brazil") << "pt" << "br" << "pt_BR";
        QTest::newRow("pt, Portugal") << "pt" << "pt" << "pt";
        QTest::newRow("no is Bokmål") << "no" << "no" << "nb";
        QTest::newRow("nl") << "nl" << "nl" << "nl";
        QTest::newRow("zh: none") << "zh" << "cn" << "";
        QTest::newRow("no language") << "" << "nl" << "";
    }

    void dictionaryForCountry()
    {
        QFETCH(QString, language);
        QFETCH(QString, country);
        QFETCH(QString, dictionary);
        const QStringList installed = {
            "de", "de_AT", "de_CH", "en_AU", "en_CA", "en_GB", "en_US", "en_ZA",
            "nb", "nl", "nn", "pt", "pt_BR",
        };
        QCOMPARE(hunspellDictionary(language, country, installed), dictionary);
    }

    void dictionaryWhenSomeAreMissing()
    {
        // Only one English: that one, wherever.
        QCOMPARE(hunspellDictionary("en", "nl", { "en_US" }), QString("en_US"));
        QCOMPARE(hunspellDictionary("en", "us", { "en_GB" }), QString("en_GB"));
        // Neither: the first there is.
        QCOMPARE(hunspellDictionary("en", "nl", { "en_ZA", "en_AU" }), QString("en_AU"));
        // A language with only country variants: its home one, then the first.
        QCOMPARE(hunspellDictionary("fr", "be", { "fr_CA", "fr_FR" }), QString("fr_FR"));
        QCOMPARE(hunspellDictionary("fr", "be", { "fr_CA", "fr_CH" }), QString("fr_CA"));
        // "en" is not "eo" or "es".
        QCOMPARE(hunspellDictionary("e", "", { "en_US", "eo", "es" }), QString());
        QCOMPARE(hunspellDictionary("en", "", { "eo", "es" }), QString());

        // A dictionary is a pair: an .aff without its .dic is no dictionary.
        QCOMPARE(hunspellDictionaries({ "en_AU.aff", "en_GB.aff", "en_GB.dic", "en_US.dic", "README" }),
                 QStringList({ "en_GB" }));
    }

    void data_fold()
    {
        QCOMPARE(Correction::fold(QStringLiteral("Don't")), QStringLiteral("dont"));
        QCOMPARE(Correction::fold(QStringLiteral("c\u2019est")), QStringLiteral("cest"));
        QCOMPARE(Correction::fold(QStringLiteral("peut-être")), QStringLiteral("peutetre"));
        QCOMPARE(Correction::fold(QStringLiteral("of the")), QStringLiteral("ofthe"));
        QCOMPARE(Correction::fold(QStringLiteral("Straße")), QStringLiteral("strasse"));
        QCOMPARE(Correction::fold(QStringLiteral("niño")), QStringLiteral("nino"));
        QCOMPARE(Correction::casedLike(QStringLiteral("Dont"), QStringLiteral("don't")), QStringLiteral("Don't"));
        QCOMPARE(Correction::casedLike(QStringLiteral("dont"), QStringLiteral("don't")), QStringLiteral("don't"));
        QCOMPARE(Correction::casedLike(QStringLiteral("Haus"), QStringLiteral("Haus")), QStringLiteral("Haus"));
    }

    void choose_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QStringList>("known");
        QTest::addColumn<QStringList>("suggested");
        QTest::addColumn<QStringList>("predicted");
        QTest::addColumn<QString>("expected");

        const QStringList none;
        // English contractions and I, whatever the dictionary says.
        QTest::newRow("dont") << "en" << "dont" << none << QStringList{ "font", "dint", "don", "dot" } << none << "don't";
        QTest::newRow("Dont") << "en" << "Dont" << none << QStringList{ "Font" } << none << "Don't";
        QTest::newRow("im") << "en" << "im" << none << QStringList{ "mi", "um" } << QStringList{ "impossible" } << "I'm";
        QTest::newRow("cant known") << "en" << "cant" << QStringList{ "cant" } << none << none << "can't";
        QTest::newRow("i") << "en" << "i" << QStringList{ "i" } << none << QStringList{ "it" } << "I";
        QTest::newRow("i'll") << "en_GB" << "i'll" << none << none << none << "I'll";
        QTest::newRow("dont in German") << "de" << "dont" << QStringList{ "dont" } << none << none << "dont";
        // Known: kept, not completed.
        QTest::newRow("merci") << "fr" << "merci" << QStringList{ "merci" } << none << QStringList{ "mercier", "merci" } << "merci";
        QTest::newRow("hola") << "es" << "hola" << QStringList{ "hola" } << none << QStringList{ "holanda" } << "hola";
        // Capitals only: a German noun.
        QTest::newRow("haus") << "de" << "haus" << none << QStringList{ "Haus", "hau", "aus", "hause" } << QStringList{ "hause", "haus" } << "Haus";
        QTest::newRow("auto") << "de" << "auto" << none << QStringList{ "Auto", "auto-", "-auto" } << QStringList{ "autorität" } << "Auto";
        QTest::newRow("CA is no ça") << "fr" << "ca" << QStringList{ "ça" } << QStringList{ "CA", "qua" } << QStringList{ "cardinal" } << "ça";
        // Accents and apostrophes the checker has.
        QTest::newRow("ecole") << "fr" << "ecole" << none << QStringList{ "école" } << none << "école";
        QTest::newRow("Ecole") << "fr" << "Ecole" << none << QStringList{ "école" } << none << "École";
        QTest::newRow("tres") << "fr" << "tres" << none << QStringList{ "très", "tees" } << QStringList{ "tressaillit" } << "très";
        QTest::newRow("didnt") << "en" << "didnt" << none << QStringList{ "dint", "didn't" } << none << "didn't";
        QTest::newRow("cest") << "fr" << "cest" << none << QStringList{ "c\u2019est" } << none << "c\u2019est";
        QTest::newRow("cancion") << "es" << "cancion" << none << QStringList{ "canción" } << QStringList{ "canciones" } << "canción";
        QTest::newRow("mussen") << "de" << "mussen" << none << QStringList{ "missen", "mussten", "messen", "müssen" } << none << "müssen";
        QTest::newRow("gross") << "de" << "gross" << none << QStringList{ "groß" } << none << "groß";
        QTest::newRow("peut-etre") << "fr" << "peut-etre" << none << QStringList{ "peut-être" } << none << "peut-être";
        // An accent the checker missed.
        QTest::newRow("fur") << "de" << "fur" << QStringList{ "für" } << QStringList{ "ruf", "fuhr" } << QStringList{ "furcht" } << "für";
        QTest::newRow("nino") << "es" << "nino" << QStringList{ "niño" } << QStringList{ "bino", "mino" } << none << "niño";
        QTest::newRow("strasse") << "de" << "strasse" << QStringList{ "Straße" } << QStringList{ "stresse" } << none << "Straße";
        QTest::newRow("no accents in English") << "en" << "cafx" << QStringList{ "cafè" } << QStringList{ "calf" } << none << "calf";
        // What presage expects, when the checker has it too.
        QTest::newRow("beautif") << "en" << "beautif" << none << QStringList{ "beautify", "beaut if", "beautiful" } << QStringList{ "beautiful" } << "beautiful";
        QTest::newRow("hund") << "de" << "hund" << QStringList{ "Hund" } << QStringList{ "Hund", "und" } << QStringList{ "hundert", "hund" } << "Hund";
        // Swapped letters, and words run together: whichever the checker puts first.
        QTest::newRow("taht") << "en" << "taht" << none << QStringList{ "that", "tat", "ta ht" } << none << "that";
        QTest::newRow("alot") << "en" << "alot" << none << QStringList{ "a lot", "alto" } << none << "a lot";
        QTest::newRow("tothe") << "en" << "tothe" << none << QStringList{ "tithe", "tote", "to the" } << none << "to the";
        QTest::newRow("diff rent") << "en" << "diffrent" << none << QStringList{ "diff rent", "different" } << none << "different";
        QTest::newRow("he lo") << "en" << "helo" << none << QStringList{ "he lo", "hole" } << none << "hole";
        QTest::newRow("ofthe") << "en" << "Ofthe" << none << QStringList{ "of the" } << none << "Of the";
        QTest::newRow("swap first") << "en" << "teh" << none << QStringList{ "eh", "the" } << none << "the";
        QTest::newRow("no swap: the rest differs") << "en" << "abcd" << none << QStringList{ "zzzz", "bacx" } << none << "zzzz";
        QTest::newRow("no split: other letters") << "en" << "tothe" << none << QStringList{ "to them", "tithe" } << none << "tithe";
        QTest::newRow("no part word, hyphen typed") << "fr" << "peut-etrz" << none << QStringList{ "peut-", "peut-être" } << none << "peut-être";
        QTest::newRow("no hyphen not typed") << "en" << "xauto" << none << QStringList{ "x-auto", "Xanto" } << none << "Xanto";
        QTest::newRow("swap not at the end") << "en" << "tah" << none << QStringList{ "hat", "tea" } << none << "hat";
        // Elisions, French and Italian.
        QTest::newRow("lecole") << "fr" << "lecole" << QStringList{ "l\u2019école" } << QStringList{ "recolle" } << none << "l\u2019école";
        QTest::newRow("quil") << "fr" << "quil" << QStringList{ "qu\u2019il", "il" } << QStringList{ "cil", "kil" } << none << "qu\u2019il";
        QTest::newRow("Lhomme") << "fr" << "Lhomme" << QStringList{ "L\u2019homme", "homme" } << none << none << "L\u2019homme";
        QTest::newRow("lacqua") << "it" << "lacqua" << QStringList{ "l'acqua", "acqua" } << QStringList{ "acqua" } << none << "l'acqua";
        QTest::newRow("no elision before a consonant") << "fr" << "lmaison" << QStringList{ "maison", "l\u2019maison" } << QStringList{ "maison" } << none << "maison";
        QTest::newRow("no elisions in Spanish") << "es" << "lagua" << QStringList{ "agua", "l\u2019agua" } << QStringList{ "lagos" } << none << "lagos";
        // The rest: the checker's first, else presage's.
        QTest::newRow("teh") << "en" << "teh" << none << QStringList{ "the", "eh" } << none << "the";
        QTest::newRow("only presage") << "en" << "xyzzq" << none << none << QStringList{ "xyzzqa" } << "xyzzqa";
        QTest::newRow("nothing") << "en" << "xyzzq" << none << none << none << "xyzzq";
        QTest::newRow("a part word") << "de" << "xauto" << none << QStringList{ "-auto", "Xanto" } << none << "Xanto";
    }

    void choose()
    {
        QFETCH(QString, language);
        QFETCH(QString, typed);
        QFETCH(QStringList, known);
        QFETCH(QStringList, suggested);
        QFETCH(QStringList, predicted);
        QFETCH(QString, expected);
        FakeDictionary fake;
        fake.words = QSet<QString>(known.begin(), known.end());
        fake.suggestions.insert(typed, suggested);
        // An elision's word, looked up on its own.
        fake.suggestions.insert(QStringLiteral("ecole"), { QStringLiteral("école") });
        QCOMPARE(Correction::choose(typed, language, fake.dictionary(), predicted), expected);
    }

    /*
     * Short words keep their case (Android 1.4.4): a two-letter capital is a
     * chemical symbol or the end of a name, a rare three-letter one no
     * likelier. "ok" is "OK"; "Ok" stays (it once went to "O"). Suggestions
     * are hunspell's en_US.
     */
    void shortWordsKeepTheirCase_data()
    {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QStringList>("suggested");
        QTest::addColumn<int>("score");
        QTest::addColumn<QString>("expected");
        QTest::newRow("os") << "os" << QStringList{ "OS", "och", "so", "Os", "is" } << 0 << "os";
        QTest::newRow("ur") << "ur" << QStringList{ "Ur", "yr", "u", "r", "urn", "our" } << 0 << "ur";
        QTest::newRow("cd") << "cd" << QStringList{ "CD", "dc", "Cd", "cs" } << 0 << "cd";
        QTest::newRow("ok") << "ok" << QStringList{ "OK", "och", "pk" } << 0 << "OK";
        QTest::newRow("Ok") << "Ok" << QStringList{ "OK", "O", "K", "Os" } << 0 << "Ok";
        QTest::newRow("jan, rare") << "jan" << QStringList{ "Jan", "jab", "jam" } << 11 << "jan";
        QTest::newRow("tim, common") << "tim" << QStringList{ "chm", "teem", "Tim" } << 15 << "Tim";
        QTest::newRow("tim, no counts") << "tim" << QStringList{ "chm", "teem", "Tim" } << -1 << "Tim";
        QTest::newRow("london: long") << "london" << QStringList{ "London" } << 0 << "London";
    }

    void shortWordsKeepTheirCase()
    {
        QFETCH(QString, typed);
        QFETCH(QStringList, suggested);
        QFETCH(int, score);
        FakeDictionary fake;
        fake.suggestions.insert(typed, suggested);
        if (score >= 0) fake.scores.insert(QStringLiteral("the"), 25);
        if (score > 0) fake.scores.insert(typed.toLower(), score);
        QTEST(Correction::choose(typed, QStringLiteral("en"), fake.dictionary(), {}), "expected");
    }

    // English words hunspell lacks (Android 1.4.4's words.txt): kept, or given their capitals.
    void extraWords()
    {
        FakeDictionary fake;
        fake.suggestions.insert(QStringLiteral("usb"), { QStringLiteral("USB"), QStringLiteral("sub") });
        fake.suggestions.insert(QStringLiteral("lol"), { QStringLiteral("lo"), QStringLiteral("ll") });
        fake.suggestions.insert(QStringLiteral("haha"), { QStringLiteral("aha"), QStringLiteral("ha ha") });
        const auto en = [&](const char *w) {
            return Correction::choose(QString::fromLatin1(w), QStringLiteral("en"), fake.dictionary(), {});
        };
        QCOMPARE(en("usb"), QStringLiteral("USB"));
        QCOMPARE(en("lol"), QStringLiteral("lol"));
        QCOMPARE(en("Lol"), QStringLiteral("Lol"));
        QCOMPARE(en("haha"), QStringLiteral("haha"));
        QCOMPARE(en("gmail"), QStringLiteral("Gmail"));
        QCOMPARE(en("urls"), QStringLiteral("URLs"));
        // English only.
        QCOMPARE(Correction::choose(QStringLiteral("lol"), QStringLiteral("de"), fake.dictionary(), {}),
                 QStringLiteral("lo"));
        QVERIFY(Correction::extraWord(QStringLiteral("think"), QStringLiteral("en")).isEmpty());
    }

    // What a slip costs, Android 1.4.4's: the key next door is likelier than a letter dropped.
    void slipCost()
    {
        const auto cost = [](const char *typed, const char *word, const QStringList &rows = QStringList()) {
            return Correction::slipCost(QString::fromUtf8(typed), QString::fromUtf8(word), rows);
        };
        QCOMPARE(cost("the", "the"), 0.f);
        QCOMPARE(cost("trest", "treat"), 0.6f);           // s is next to a
        QVERIFY(qFuzzyCompare(cost("trest", "rest"), 0.9f + 0.3f));   // t too many, by the r, and a first letter
        QCOMPARE(cost("taht", "that"), 0.6f);             // swapped
        QCOMPARE(cost("hte", "the"), 0.6f);               // swapped first letters are no wrong first letter
        QCOMPARE(cost("lok", "look"), 0.5f);              // one of a pair missed
        QCOMPARE(cost("thw", "the"), 0.6f);
        QCOMPARE(cost("yu", "you"), 0.9f);                // missed
        QVERIFY(qFuzzyCompare(cost("yu", "yew"), 1.1f + 0.9f));
        QCOMPARE(cost("tood", "good"), 0.6f + 0.3f);      // the first letter, next door
        // German keys: Z is next to T, Y to X.
        const QStringList qwertz = { "qwertzuiop", "asdfghjkl", "yxcvbnm" };
        QCOMPARE(cost("tzp", "typ", qwertz), 1.3f);
        QCOMPARE(cost("xz", "xy", qwertz), 1.3f);
        QCOMPARE(cost("yx", "yy", qwertz), 0.6f);
    }

    /*
     * With word counts, the likeliest of the checker's words: how common
     * against how likely the slip. Suggestions are hunspell's en_US for these
     * typos, in its order; the counts are as the mako's English database has
     * them (WordCounts::score).
     */
    void ranked_data()
    {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QStringList>("suggested");
        QTest::addColumn<QString>("expected");
        QTest::newRow("trest") << "trest" << QStringList{ "treat", "test", "rest", "truest", "tress" } << "treat";
        QTest::newRow("upfate") << "upfate" << QStringList{ "update", "up fate", "up-fate" } << "update";
        QTest::newRow("yu") << "yu" << QStringList{ "yew", "y", "u", "you", "yum", "yup" } << "you";
        QTest::newRow("thuink") << "thuink" << QStringList{ "thunk", "think" } << "think";
        QTest::newRow("loopk") << "loopk" << QStringList{ "loop", "look", "loops", "loo pk" } << "look";
        QTest::newRow("tve") << "tve" << QStringList{ "vet", "tee", "eve", "tie", "the" } << "the";
        QTest::newRow("Ths") << "Ths" << QStringList{ "ts", "this", "thus", "the", "tho" } << "The";
        QTest::newRow("hte") << "hte" << QStringList{ "the", "ht", "he", "hate" } << "the";
        QTest::newRow("ofthe") << "ofthe" << QStringList{ "of the", "oft he", "often" } << "of the";
        QTest::newRow("alot") << "alot" << QStringList{ "a lot", "alto", "allot" } << "a lot";
        QTest::newRow("thewidget: a word not counted") << "thewidget" << QStringList{ "the widget" } << "the widget";
        QTest::newRow("no part word") << "xauto" << QStringList{ "-auto", "Xanto" } << "Xanto";
        QTest::newRow("nothing") << "xyzzq" << QStringList() << "xyzzq";
    }

    void ranked()
    {
        QFETCH(QString, typed);
        QFETCH(QStringList, suggested);
        FakeDictionary fake;
        fake.suggestions.insert(typed, suggested);
        // database_en.db's counts, scored: the commonest 3947 times.
        const QList<QPair<const char *, int>> counts = {
            { "the", 3947 }, { "of", 1800 }, { "a", 1700 }, { "you", 1515 }, { "this", 520 }, { "what", 400 },
            { "think", 127 }, { "look", 91 }, { "lot", 60 }, { "thus", 30 }, { "test", 12 }, { "rest", 20 },
            { "treat", 6 }, { "update", 2 }, { "tie", 8 }, { "loop", 0 }, { "up", 600 }, { "he", 900 },
            { "hate", 10 }, { "eve", 3 },
        };
        for (const auto &c : counts)
            if (c.second > 0) fake.scores.insert(QString::fromLatin1(c.first), WordCounts::score(c.second, 3947));
        QTEST(Correction::choose(typed, QStringLiteral("en"), fake.dictionary(), {}), "expected");
    }

    /*
     * Android 1.4.5's: what the checker doesn't think of, and what the word
     * before says. Counts and pairs are the mako's database_en.db's;
     * suggestions hunspell's en_US for these typos.
     */
    void smarter_data()
    {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("context");
        QTest::addColumn<QStringList>("suggested");
        QTest::addColumn<QString>("expected");
        const QStringList none;
        const auto row = [&](const char *typed, const char *context, const QStringList &suggested, const char *expected) {
            QTest::newRow(qPrintable(QStringLiteral("%1 after '%2'").arg(typed, context)))
                << QString::fromLatin1(typed) << QString::fromLatin1(context) << suggested << QString::fromLatin1(expected);
        };
        // A letter that is no word is the one beside it; not shorthand, nor one near none.
        row("s", "is", none, "a");
        row("S", "<s>", none, "A");
        row("o", "", none, "I");
        row("a", "", none, "a");
        row("u", "", none, "u");
        row("k", "", none, "k");
        row("b", "plan", none, "b");
        // A slip in a contraction, but a word stays the word.
        row("csnt", "", { "cent", "cant" }, "can't");
        row("wpuldnt", "", { "wouldn't" }, "wouldn't");
        row("om", "", { "mo", "on" }, "on");
        // A name's possessive; not a plural.
        row("mandys", "", { "mandamus" }, "Mandy's");
        row("dogs", "", none, "dogs");
        // Two keys off, only when nothing is one off.
        row("glsf", "", { "glassful" }, "glad");
        // Run together: with a slip, and three words.
        row("theynare", "", { "they're" }, "they are");
        row("thatsycks", "", { "hatchecks" }, "that sucks");
        row("seeyounsoon", "", { "counselor" }, "see you soon");
        row("idontknow", "", { "idolization" }, "I don't know");
        row("imgoingnhome", "", { "homecoming" }, "I'm going home");
        row("alot", "", { "allot", "a lot", "alto" }, "a lot");
        row("toon", "", { "too", "ton" }, "too");
        // A rare word where the word before wants a common one; the owner's own is left.
        row("dint", "i", none, "don't");
        row("Dint", "i", none, "Don't");
        row("dint", "by", none, "dint");
        row("dint", "<s>", none, "dint");
        row("dint", "", none, "dint");
        row("hist", "i", none, "hist");
        // With a number in it, no word.
        row("5hi", "", { "hi" }, "5hi");
        // Words that are contractions too.
        row("ill", "think", none, "I'll");
        row("ill", "was", none, "ill");
        row("its", "of", none, "its");
        row("wrll", "hope", { "well" }, "we'll");
        row("wrll", "", { "well" }, "well");
        row("lets", "<s>", none, "let's");
        row("lets", "he", none, "lets");
        row("id", "<s>", none, "I'd");
        row("id", "the", none, "id");
        row("id", "", none, "id");
        // A contraction that is a word too only where it is one.
        row("wont", "i", none, "won't");
        row("wont", "", none, "won't");
        row("wont", "was", none, "wont");
        row("Wont", "was", none, "Wont");
        // A slip is not looked for in a contraction that is a word too: "hell" is nearer than "he'll".
        row("hwll", "", { "hell" }, "hell");
        // A word with an apostrophe that the language's data lacks: a possessive as its noun, or as a rare word.
        row("dogz", "", { "dog's" }, "dog's");
        row("newr", "", { "ne'er" }, "ne'er");
    }

    void smarter()
    {
        QFETCH(QString, typed);
        QFETCH(QString, context);
        QFETCH(QStringList, suggested);
        FakeDictionary fake;
        fake.suggestions.insert(typed, suggested);
        const QList<QPair<const char *, int>> counts = {
            { "the", 3947 }, { "i", 1694 }, { "a", 1730 }, { "you", 1515 }, { "that", 900 }, { "on", 330 }, { "to", 2100 },
            { "they", 270 }, { "are", 400 }, { "see", 125 }, { "soon", 20 }, { "home", 28 }, { "going", 87 },
            { "know", 177 }, { "glad", 17 }, { "too", 90 }, { "lot", 60 }, { "well", 67 }, { "ill", 6 }, { "its", 100 },
            { "of", 1800 }, { "his", 900 },
        };
        for (const auto &c : counts) {
            fake.scores.insert(QString::fromLatin1(c.first), WordCounts::score(c.second, 3947));
            fake.words.insert(QString::fromLatin1(c.first));
        }
        for (const char *w : { "I", "s", "o", "u", "k", "b", "S", "dint", "Dint", "hist", "dogs", "sucks", "Mandy", "lets", "id", "wont",
                               "Wont", "hell" })
            fake.words.insert(QString::fromLatin1(w));
        fake.owned.insert(QStringLiteral("hist"));
        fake.next = {
            { "i", { "am", "have", "don", "was", "his" } }, { "by", { "the", "a", "which" } }, { "t", { "know" } },
            { "they", { "are", "were" } }, { "see", { "the", "you" } }, { "am", { "not", "going" } },
        };
        QTEST(Correction::choose(typed, QStringLiteral("en"), fake.dictionary(), {}, context), "expected");
    }

    // One-letter words in other languages: "y" and "à" are French, "s" is not.
    void loneLettersElsewhere()
    {
        FakeDictionary fake;
        for (QChar c : QStringLiteral("abcdefghijklmnopqrstuvwxyzà")) fake.words.insert(QString(c));
        const auto choose = [&](const char *w, const char *lang) {
            return Correction::choose(QString::fromUtf8(w), QString::fromLatin1(lang), fake.dictionary(), {});
        };
        QCOMPARE(choose("s", "fr"), QStringLiteral("a"));
        QCOMPARE(choose("y", "fr"), QStringLiteral("y"));
        QCOMPARE(choose("à", "fr"), QStringLiteral("à"));
        QCOMPARE(choose("s", "de"), QStringLiteral("s"));
        QCOMPARE(choose("s", "cs"), QStringLiteral("s"));
        QCOMPARE(choose("s", "ru"), QStringLiteral("s"));
    }

    void contextOf_data()
    {
        QTest::addColumn<QString>("left");
        QTest::addColumn<QString>("context");
        QTest::newRow("a word") << "Now I " << "i";
        QTest::newRow("a sentence's start") << "It is. " << "<s>";
        QTest::newRow("a new line") << "It is\n" << "<s>";
        QTest::newRow("a comma") << "well, " << "<,>";
        // Nothing may be a field that doesn't tell.
        QTest::newRow("nothing") << "" << "";
        QTest::newRow("spaces") << "  " << "";
        QTest::newRow("a number") << "in 1984 " << "";
        QTest::newRow("joined") << "un-" << "";
        QTest::newRow("in a word") << "un" << "";
        QTest::newRow("part of a link") << "a/b " << "";
        QTest::newRow("in quotes") << "said \"I " << "i";
        // As presage has them.
        QTest::newRow("a contraction") << "I don't " << "t";
        QTest::newRow("I'm") << "and I'm " << "am";
        QTest::newRow("an elision") << "l\u2019homme " << "homme";
    }

    void contextOf()
    {
        QFETCH(QString, left);
        QTEST(Correction::contextOf(left), "context");
    }

    // The pairs, from a presage database: the commonest first, none seen only once.
    void pairsFromPresage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(QStringLiteral("pairs.db"));
        sqlite3 *db = nullptr;
        QCOMPARE(sqlite3_open(file.toUtf8().constData(), &db), SQLITE_OK);
        QCOMPARE(sqlite3_exec(db, "CREATE TABLE _2_gram (word_1 TEXT, word TEXT, count INTEGER, UNIQUE(word_1, word));"
                                  "INSERT INTO _2_gram VALUES ('i','was',54), ('i','am',227), ('i','ran',1), ('by','the',61),"
                                  "('i','b',9), ('i','c',8), ('i','d',7), ('i','e',6);",
                              nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_close(db);
        WordCounts::Pairs pairs;
        QVERIFY(pairs.following(QStringLiteral("i")).isEmpty());
        pairs.open(file);
        QCOMPARE(pairs.following(QStringLiteral("i")), QStringList({ "am", "was", "b", "c", "d" }));
        QCOMPARE(pairs.following(QStringLiteral("by")), QStringList({ "the" }));
        QCOMPARE(pairs.following(QStringLiteral("i")).size(), 5);
        QVERIFY(pairs.following(QStringLiteral("zzz")).isEmpty());
        pairs.open(QString());
        QVERIFY(pairs.following(QStringLiteral("i")).isEmpty());
    }

    // The counts, from a presage database: lower case, the commonest 25.
    void wordCountsFromPresage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = WordCounts::presageFile(QStringLiteral("en"), dir.path());
        QVERIFY(QDir().mkpath(dir.path() + QStringLiteral("/en")));
        sqlite3 *db = nullptr;
        QCOMPARE(sqlite3_open(file.toUtf8().constData(), &db), SQLITE_OK);
        QCOMPARE(sqlite3_exec(db, "CREATE TABLE _1_gram (word TEXT, count INTEGER);"
                                  "INSERT INTO _1_gram VALUES ('the', 1000), ('Tim', 5), ('tim', 5), ('zzz', 0);",
                              nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_close(db);
        const QHash<QString, int> c = WordCounts::fromPresage(file);
        QCOMPARE(c.value(QStringLiteral("the")), 25);
        QCOMPARE(c.value(QStringLiteral("tim")), WordCounts::score(10, 1000));
        QVERIFY(!c.contains(QStringLiteral("Tim")));
        QVERIFY(!c.contains(QStringLiteral("zzz")));
        QVERIFY(WordCounts::fromPresage(dir.path() + QStringLiteral("/none.db")).isEmpty());
        QCOMPARE(WordCounts::score(1, 1000), 10 + int(std::lround(15 * 1.0 / std::log2(1001.0))));
    }

    // Rule 1 on its own, for presage's next words: English only, other words untouched.
    void english()
    {
        QCOMPARE(Correction::english(QStringLiteral("i"), QStringLiteral("en")), QStringLiteral("I"));
        QCOMPARE(Correction::english(QStringLiteral("dont"), QStringLiteral("en_GB")), QStringLiteral("don't"));
        QCOMPARE(Correction::english(QStringLiteral("i'm"), QStringLiteral("en")), QStringLiteral("I'm"));
        QCOMPARE(Correction::english(QStringLiteral("Dont"), QStringLiteral("en")), QStringLiteral("Don't"));
        QVERIFY(Correction::english(QStringLiteral("think"), QStringLiteral("en")).isEmpty());
        QVERIFY(Correction::english(QStringLiteral("i"), QStringLiteral("it")).isEmpty());
        QVERIFY(Correction::english(QString(), QStringLiteral("en")).isEmpty());
    }

    void withoutADictionary()
    {
        QCOMPARE(Correction::choose(QStringLiteral("teh"), QStringLiteral("en"), Correction::Dictionary(), {}),
                 QStringLiteral("teh"));
        QCOMPARE(Correction::choose(QString(), QStringLiteral("en"), FakeDictionary().dictionary(), {}), QString());
    }
};

QTEST_GUILESS_MAIN(TestCorrection)
#include "ut_correction.moc"
