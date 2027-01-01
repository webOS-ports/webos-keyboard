/*
 * This file is part of the LuneOS keyboard: the Pre Keyboard.
 *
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

// The Pre Keyboard on LuneOS's own words: a key for every language plugin's
// letters, and its keys handed to the same editor as every LuneOS layout's.

#include "precontroller.h"
#include "predictation.h"
#include "preemojiwords.h"
#include "prekeyboardview.h"
#include "prekeymap.h"
#include "prelanguage.h"
#include "presettings.h"
#include "preswipedecoder.h"
#include "preswipewords.h"

#include "abstracttexteditor.h"
#include "logic/abstractlanguagefeatures.h"
#include "logic/eventhandler.h"
#include "models/text.h"

#include <QDir>
#include <QFontDatabase>
#include <QImage>
#include <QPainter>
#include <QFileInfo>
#include <QJSEngine>
#include <QJSValueIterator>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QPainter>
#include <QPainterPath>
#include <QPointingDevice>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QtTest>
#include <QClipboard>

#include <cmath>

#include <sqlite3.h>

using namespace MaliitKeyboard;

namespace {

// --- A LuneOS editor that counts what reaches the application ---------------------------------

class NoFeatures : public AbstractLanguageFeatures
{
public:
    bool activateAutoCaps(const QString &) const override { return false; }
    QString appendixForReplacedPreedit(const QString &) const override { return QString(); }
};

class NoWords : public Logic::AbstractWordEngine
{
public:
    AbstractLanguageFeatures *languageFeature() override { return &features; }

private:
    WordCandidateList fetchCandidates(Model::Text *) override { return WordCandidateList(); }
    NoFeatures features;
};

//! Offers [words] for whatever is typed, the first as what space puts in, as WordEngine does.
class SetWords : public Logic::AbstractWordEngine
{
public:
    AbstractLanguageFeatures *languageFeature() override { return &features; }
    QStringList words;
    //! The owner's dictionary.
    QStringList own;
    QStringList userWords() override { return own; }
    //! The words spelt wrong.
    QStringList misspelled;
    bool isMisspelled(const QString &w) override { return misspelled.contains(w) || isBlocked(w); }
    //! What follows anything.
    QStringList next;

protected:
    QStringList predictNext(const QString &) override { return next; }

private:
    WordCandidateList fetchCandidates(Model::Text *text) override
    {
        WordCandidateList out;
        for (const QString &w : words) out << WordCandidate(WordCandidate::SourcePrediction, w);
        text->setPrimaryCandidate(words.value(0));
        return out;
    }
    NoFeatures features;
};

//! Offers the same two words for whatever is typed: [first], then "pi".
class TwoWords : public Logic::AbstractWordEngine
{
public:
    AbstractLanguageFeatures *languageFeature() override { return &features; }
    //! Another language's words.
    QString first = QStringLiteral("pa");

private:
    WordCandidateList fetchCandidates(Model::Text *) override
    {
        return WordCandidateList{ WordCandidate(WordCandidate::SourcePrediction, first),
                                  WordCandidate(WordCandidate::SourcePrediction, QStringLiteral("pi")) };
    }
    NoFeatures features;
};

//! An editor whose application is a string: what it commits goes on the end, a backspace takes one off.
class StringEditor : public AbstractTextEditor
{
public:
    explicit StringEditor(Logic::AbstractWordEngine *words)
        : AbstractTextEditor(EditorOptions(), new Model::Text, words)
    {}

    QString committed;
    QString preedit;

    //! As the application would report it back: the text before the cursor.
    void report()
    {
        text()->setSurrounding(committed);
        text()->setSurroundingOffset(uint(committed.length()));
    }

    //! The word being typed goes in as it is (Bridge::finish).
    using AbstractTextEditor::commitPreedit;

private:
    void sendPreeditString(const QString &p, Model::Text::PreeditFace, const Replacement &) override { preedit = p; }
    void sendCommitString(const QString &s) override { committed += s; preedit.clear(); }
    void sendKeyEvent(const QKeyEvent &ev) override
    {
        if (ev.type() != QEvent::KeyPress) return;
        if (ev.key() == Qt::Key_Backspace) committed.chop(1);
        else if (ev.key() == Qt::Key_Return) committed += QStringLiteral("\r");
    }
    void invokeAction(const QString &, const QKeySequence &) override {}
};

class CountingEditor : public AbstractTextEditor
{
public:
    explicit CountingEditor(Logic::AbstractWordEngine *words = new NoWords)
        : AbstractTextEditor(EditorOptions(), new Model::Text, words)
    {}

    int backspaces = 0;

private:
    void sendPreeditString(const QString &, Model::Text::PreeditFace, const Replacement &) override {}
    void sendCommitString(const QString &) override {}
    void sendKeyEvent(const QKeyEvent &ev) override
    {
        if (ev.type() == QEvent::KeyPress && ev.key() == Qt::Key_Backspace)
            ++backspaces;
    }
    void invokeAction(const QString &, const QKeySequence &) override {}
};

// --- A bridge that writes down what the controller asked for -----------------------------------

struct Recorder
{
    QStringList calls;
    //! The "pre" object last saved.
    QJsonObject saved;
    bool autoCaps = false;
    bool unknown = true;

    Pre::Bridge bridge()
    {
        Pre::Bridge b;
        b.press = [this](const QString &l, const QString &a) { calls << QStringLiteral("press %1|%2").arg(l, a); };
        b.release = [this](const QString &l, const QString &a) { calls << QStringLiteral("release %1|%2").arg(l, a); };
        b.cancelRepeat = [this] { calls << QStringLiteral("cancel"); };
        b.pick = [this](const QString &w) { calls << QStringLiteral("pick ") + w; };
        b.commit = [this](const QString &t) { calls << QStringLiteral("commit ") + t; };
        b.cursor = [this](int dx, int dy, bool s) { calls << QStringLiteral("cursor %1 %2 %3").arg(dx).arg(dy).arg(s); };
        b.autoCaps = [this] { return autoCaps; };
        b.canAdd = [this](const QString &) { return unknown; };
        b.addWord = [this](const QString &w) { calls << QStringLiteral("add ") + w; };
        b.useLanguage = [this](const QString &id) { calls << QStringLiteral("language ") + id; };
        b.luna = [this](const QString &uri, const QString &payload) { calls << QStringLiteral("luna %1 %2").arg(uri, payload); };
        b.savePrefs = [this](const QJsonObject &pre) { calls << QStringLiteral("save"); saved = pre; };
        b.removeWord = [this](const QString &w) { calls << QStringLiteral("remove ") + w; };
        b.hide = [this] { calls << QStringLiteral("hide"); };
        return b;
    }
};

/*!
 * A text field with a cursor, as the bridge sees it: keys type into it (a
 * backspace deletes, Return is "\n"), and words and replacements go in.
 * [onKey] stands in for the editor reacting to a key (autocorrecting).
 */
struct Field
{
    QString text;
    int cursor = 0;
    std::function<void(const QString &)> onKey;

    void set(const QString &t, int at = -1) { text = t; cursor = at < 0 ? int(t.size()) : at; }
    void insert(const QString &t) { text.insert(cursor, t); cursor += int(t.size()); }

    Pre::Bridge bridge(Recorder &rec)
    {
        Pre::Bridge b = rec.bridge();
        const auto press = b.press;
        b.release = [this, press](const QString &l, const QString &a) {
            if (a == QLatin1String("backspace")) {
                if (cursor > 0) { text.remove(cursor - 1, 1); --cursor; }
            } else if (a == QLatin1String("return")) {
                insert(QStringLiteral("\n"));
            } else {
                insert(l);
            }
            if (onKey) onKey(l);
        };
        b.before = [this](int n) { return text.left(cursor).right(n); };
        b.after = [this](int n) { return text.mid(cursor, n); };
        b.position = [this] { return cursor; };
        b.prose = [] { return true; };
        b.replace = [this, &rec](int before, int after, const QString &t) {
            rec.calls << QStringLiteral("replace %1 %2 %3").arg(before).arg(after).arg(t);
            text.replace(cursor - before, before + after, t);
            cursor += int(t.size()) - before;
        };
        return b;
    }
};

/*!
 * Dictation as the controller sees it: the test says what is heard (hear,
 * say) and when listening ends (end); start, stop and cancel are written
 * down. Like the real one, cancel says it stopped at once.
 */
class FakeDictation : public Pre::Dictation
{
public:
    QStringList models = { QStringLiteral("en") };
    QStringList calls;
    bool on = false;

    bool available(const QString &language) const override { return models.contains(language); }
    void start(const QString &language) override { calls << QStringLiteral("start ") + language; on = true; }
    void stop() override { calls << QStringLiteral("stop"); }
    void cancel() override
    {
        calls << QStringLiteral("cancel");
        if (!on) return;
        on = false;
        Q_EMIT stopped(QString());
    }
    bool listening() const override { return on; }

    void hear(const QString &t) { Q_EMIT partial(t); }
    void say(const QString &t) { Q_EMIT final(t); }
    void end(const QString &problem = QString()) { on = false; Q_EMIT stopped(problem); }
};

//! The language codes of the plugins' phone layouts: Keyboard_<code>_phone.qml.
QStringList pluginLanguages()
{
    QStringList ids;
    QDir plugins(QStringLiteral(PLUGINS_DIR));
    for (const QString &dir : plugins.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QDir qml(plugins.filePath(dir + QStringLiteral("/qml")));
        for (const QString &f : qml.entryList({ QStringLiteral("Keyboard_*_phone.qml") }, QDir::Files))
            ids << f.mid(int(strlen("Keyboard_")), f.length() - int(strlen("Keyboard_")) - int(strlen("_phone.qml")));
    }
    ids.sort();
    return ids;
}

QList<const Pre::Key *> charKeys(const Pre::Rows &rows, int row)
{
    QList<const Pre::Key *> out;
    for (const Pre::Slot &s : rows[row])
        if (s.drawn && s.key->kind == Pre::Kind::Char) out << s.key.data();
    return out;
}

} // namespace

class TestPreKeyboard : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // --- Languages and keys ------------------------------------------------------------------

    // Every language plugin has a Pre layout: one added without running
    // tools/gen_pre_keymaps.py again would fall back to English.
    void everyPluginHasALanguage()
    {
        const QStringList plugins = pluginLanguages();
        QVERIFY(plugins.size() >= 19);
        QStringList ids;
        for (const Pre::Language &l : Pre::Language::all()) ids << l.id;
        ids.sort();
        QCOMPARE(ids, plugins);
    }

    void everyLanguageHasFourRowsOfKeys_data()
    {
        QTest::addColumn<QString>("id");
        for (const Pre::Language &l : Pre::Language::all())
            QTest::newRow(qPrintable(l.id)) << l.id;
    }

    void everyLanguageHasFourRowsOfKeys()
    {
        QFETCH(QString, id);
        const Pre::Language lang = Pre::Language::byId(id);
        QVERIFY(lang.isValid());
        QVERIFY(!lang.name.isEmpty());
        const Pre::Rows &rows = Pre::Keymap::letters(lang);
        QCOMPARE(rows.size(), 4);
        // Letters on the first three rows, backspace ending the second, the
        // orange key opening the third and Return ending it.
        for (int r = 0; r < 3; ++r) {
            QVERIFY2(charKeys(rows, r).size() >= 6, qPrintable(QString::number(r)));
            for (const Pre::Key *k : charKeys(rows, r)) QVERIFY(!k->text.isEmpty());
        }
        QCOMPARE(rows[1].last().key->kind, Pre::Kind::Backspace);
        QCOMPARE(rows[2].first().key->kind, Pre::Kind::Orange);
        QCOMPARE(rows[2].last().key->kind, Pre::Kind::Return);
        if (lang.layout == Pre::Layout::Own) {
            // The phone layout's letters, all of them, in its order.
            for (int r = 0; r < 3; ++r) {
                QStringList want, got;
                for (const Pre::LetterKey &k : lang.letters[r]) want << k.text;
                for (const Pre::Key *k : charKeys(rows, r)) got << k->text;
                if (r == 2) got.removeLast(); // the comma
                QCOMPARE(got, want);
            }
        }
    }

    void preGridKeepsThePresAlternates()
    {
        const Pre::Language enLang = Pre::Language::byId(QStringLiteral("en"));
        const Pre::Rows &en = Pre::Keymap::letters(enLang);
        QCOMPARE(charKeys(en, 0).first()->text, QStringLiteral("q"));
        QCOMPARE(charKeys(en, 0).first()->alt, QStringLiteral("/"));
        const Pre::Language deLang = Pre::Language::byId(QStringLiteral("de"));
        const Pre::Rows &de = Pre::Keymap::letters(deLang);
        QCOMPARE(charKeys(de, 0)[5]->text, QStringLiteral("z"));
        const Pre::Language frLang = Pre::Language::byId(QStringLiteral("fr"));
        const Pre::Rows &fr = Pre::Keymap::letters(frLang);
        QCOMPARE(charKeys(fr, 0).first()->text, QStringLiteral("a"));
        // German's own accents first in the holds.
        QCOMPARE(charKeys(de, 1).first()->extended.value(1), QStringLiteral("ä"));
    }

    /*
     * Every key on both pages is in the same place on both, in every language:
     * backspace, Return, the space bar, the period, and the key that changes
     * page (Sym there, ABC back) at the bottom right. Switching page never
     * moves one from under the thumb. Where shift is, the Sym page has the
     * globe.
     */
    void keysOnBothPagesSitInTheSamePlace_data()
    {
        QTest::addColumn<bool>("numberRow");
        QTest::newRow("four rows") << false;
        QTest::newRow("number row") << true;
    }

    void keysOnBothPagesSitInTheSamePlace()
    {
        QFETCH(bool, numberRow);
        const auto place = [](const Pre::KeyboardView &view, Pre::Kind kind, const QString &text = QString()) {
            for (const auto &z : view.m_zones)
                if (z.slot.drawn && z.slot.key->kind == kind && (text.isEmpty() || z.slot.key->text == text))
                    return z.rect;
            return QRectF();
        };
        QStringList problems;
        for (const Pre::Language &l : Pre::Language::all()) {
            Pre::KeyboardView view;
            showKeys(view, l, 1080, 1080, false, Pre::Settings::Height::Medium);
            Pre::Settings numbered = view.settings();
            numbered.numberRow = numberRow;
            view.applySettings(numbered);
            QList<QRectF> letters;
            QList<QPair<Pre::Kind, QString>> keys = {
                { Pre::Kind::Backspace, QString() }, { Pre::Kind::Return, QString() },
                { Pre::Kind::Space, QString() }, { Pre::Kind::Char, QStringLiteral(".") },
                { Pre::Kind::Sym, QString() } };
            // With the number row, its digits are where the Sym page has them.
            if (numberRow)
                for (QChar d : QStringLiteral("1234567890")) keys << qMakePair(Pre::Kind::Char, QString(d));
            for (const auto &k : keys) letters << place(view, k.first, k.second);
            const QRectF shift = place(view, Pre::Kind::Shift);
            view.show(Pre::KeyboardView::Page::Symbols);
            for (int i = 0; i < keys.size(); ++i) {
                const QRectF there = place(view, keys[i].first, keys[i].second);
                if (letters[i].isEmpty() || there != letters[i])
                    problems << QStringLiteral("%1: key %2 at %3,%4 on the letters, %5,%6 on Sym")
                                    .arg(l.id).arg(i).arg(letters[i].x()).arg(letters[i].y()).arg(there.x()).arg(there.y());
            }
            if (place(view, Pre::Kind::Globe) != shift) problems << l.id + QStringLiteral(": the globe is not where shift is");
        }
        if (!problems.isEmpty()) qWarning().noquote() << problems.mid(0, 40).join(QLatin1Char('\n'));
        QCOMPARE(problems.size(), 0);
    }

    // The Sym page's labels: ABC on the key that goes back, and the gear on its Return (Text Assist).
    void symPageKeys()
    {
        const Pre::Rows &sym = Pre::Keymap::symbols();
        QCOMPARE(sym.size(), 4);
        QCOMPARE(sym[1].last().key->kind, Pre::Kind::Backspace);
        QCOMPARE(sym[2].last().key->kind, Pre::Kind::Return);
        QCOMPARE(sym[2].last().key->corner, Pre::Corner::Gear);
        QCOMPARE(sym[3][1].key->kind, Pre::Kind::Globe);
        QCOMPARE(sym[3][5].key->label, QStringLiteral("ABC"));
        // Still the ASCII symbols the letters page lacks.
        QString typed;
        for (const auto &row : sym)
            for (const Pre::Slot &s : row) typed += s.key->text;
        for (QChar ch : QStringLiteral("^~`|\\<>[]{}")) QVERIFY2(typed.contains(ch), qPrintable(QString(ch)));
    }

    /*
     * Backspace, Return, the orange key and the whole bottom row are the same
     * size and in the same place in every language: a row with more letters
     * than the Pre's (Russian's twelve, Hungarian's) shares the Pre's room
     * among them rather than squeezing the keys at its ends.
     */
    void functionKeysKeepTheirPlace()
    {
        const auto functions = [](const Pre::KeyboardView &view) {
            QList<QRectF> out;
            for (const auto &z : view.m_zones)
                if (z.slot.key->kind != Pre::Kind::Char || z.rect.top() == view.m_zones.last().rect.top())
                    out << z.rect;
            return out;
        };
        Pre::KeyboardView english;
        showKeys(english, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        const QList<QRectF> want = functions(english);
        QCOMPARE(want.size(), 3 + 7);
        for (const Pre::Language &l : Pre::Language::all()) {
            Pre::KeyboardView view;
            showKeys(view, l, 1080, 1080, false, Pre::Settings::Height::Medium);
            QVERIFY2(functions(view) == want, qPrintable(l.id));
        }
    }

    /*
     * Arabic writes its comma, question mark and semicolon its own way: the
     * comma key prints and types ، (a plain comma held after it), and the
     * orange key's ? and ; are ؟ and ؛. Every other language keeps the plain
     * ones.
     */
    void arabicPunctuation()
    {
        const auto find = [](const Pre::Rows &rows, const QString &text) -> const Pre::Key * {
            for (const auto &row : rows)
                for (const Pre::Slot &s : row)
                    if (s.drawn && (s.key->text == text || s.key->alt == text)) return s.key.data();
            return nullptr;
        };
        const Pre::Rows &ar = Pre::Keymap::letters(Pre::Language::byId(QStringLiteral("ar")));
        const Pre::Key *comma = find(ar, QStringLiteral(u"\u060C"));
        QVERIFY(comma);
        QCOMPARE(comma->text, QStringLiteral(u"\u060C"));
        QCOMPARE(comma->extended.value(1), QStringLiteral(","));
        QVERIFY(find(ar, QStringLiteral(u"\u061F")));
        QVERIFY(find(ar, QStringLiteral(u"\u061B")));
        QVERIFY(!find(ar, QStringLiteral("?")));
        for (const Pre::Language &l : Pre::Language::all()) {
            if (l.id == QLatin1String("ar")) continue;
            const Pre::Rows &rows = Pre::Keymap::letters(l);
            QVERIFY2(find(rows, QStringLiteral(",")) && find(rows, QStringLiteral("?")), qPrintable(l.id));
        }
    }

    // Shift is not always a capital: Arabic shifts to other letters, Hebrew to
    // Latin ones. Those come from the layout; a capital is left to the view.
    void shiftComesFromTheLayout()
    {
        const Pre::Language arLang = Pre::Language::byId(QStringLiteral("ar"));
        const Pre::Rows &ar = Pre::Keymap::letters(arLang);
        bool found = false;
        for (const Pre::Key *k : charKeys(ar, 0))
            if (k->text == QStringLiteral("غ")) { QCOMPARE(k->shifted, QStringLiteral("إ")); found = true; }
        QVERIFY(found);
        const Pre::Language heLang = Pre::Language::byId(QStringLiteral("he"));
        const Pre::Rows &he = Pre::Keymap::letters(heLang);
        QCOMPARE(charKeys(he, 0)[2]->shifted, QStringLiteral("E"));
        const Pre::Language daLang = Pre::Language::byId(QStringLiteral("da"));
        const Pre::Rows &da = Pre::Keymap::letters(daLang);
        for (const Pre::Key *k : charKeys(da, 0)) QVERIFY2(k->shifted.isEmpty(), qPrintable(k->text));
    }

    // Cyrillic shifts to Cyrillic: Russian's у once shifted to a Latin Y.
    void cyrillicShiftsToCyrillic_data()
    {
        QTest::addColumn<QString>("id");
        QTest::newRow("ru") << QStringLiteral("ru");
        QTest::newRow("uk") << QStringLiteral("uk");
    }

    void cyrillicShiftsToCyrillic()
    {
        QFETCH(QString, id);
        const Pre::Language lang = Pre::Language::byId(id);
        for (const QList<Pre::LetterKey> &row : lang.letters)
            for (const Pre::LetterKey &k : row) {
                const QString up = k.shifted.isEmpty() ? k.text.toUpper() : k.shifted;
                for (QChar c : up)
                    QVERIFY2(c.script() == QChar::Script_Cyrillic, qPrintable(k.text + QStringLiteral(" -> ") + up));
            }
    }

    void unknownLanguageIsEnglish()
    {
        QCOMPARE(Pre::Language::orEnglish(QStringLiteral("xx")).id, QStringLiteral("en"));
        QVERIFY(!Pre::Language::byId(QStringLiteral("xx")).isValid());
    }

    // --- Settings -----------------------------------------------------------------------------

    // The "pre" object holds the look only; the words are LuneOS's.
    void prefsHoldTheLookOnly()
    {
        Pre::Settings s;
        s.style = Pre::Style::White;
        s.height = Pre::Settings::Height::Large;
        s.holdForMore = true;
        s.vibrate = true;
        s.followShift = true;
        s.swipe = false;
        s.suggestions = true;
        const QJsonObject pre = s.toJson(QJsonObject{ { QStringLiteral("recentEmoji"), QJsonArray{ QStringLiteral("🙂") } } });
        const QStringList keys = pre.keys();
        QCOMPARE(QSet<QString>(keys.begin(), keys.end()),
                 (QSet<QString>{ QStringLiteral("style"), QStringLiteral("holdForMore"),
                                 QStringLiteral("vibrate"), QStringLiteral("vibrateLevel"),
                                 QStringLiteral("followShift"), QStringLiteral("doubleSpacePeriod"),
                                 QStringLiteral("emojiSuggestions"), QStringLiteral("numberRow"),
                                 QStringLiteral("hideKeyDigits"),
                                 QStringLiteral("swipe"), QStringLiteral("recentEmoji") }));
        const Pre::Settings back = Pre::Settings::fromJson(pre);
        QCOMPARE(back.style, Pre::Style::White);
        // The height is the keyboard's size, not the "pre" object's.
        QCOMPARE(back.height, Pre::Settings::Height::Medium);
        QCOMPARE(Pre::Settings::fromJson(QJsonObject{ { QStringLiteral("height"), QStringLiteral("large") } }).height,
                 Pre::Settings::Height::Medium);
        QVERIFY(back.holdForMore && back.vibrate && back.followShift && !back.swipe);
        // Swiping is on till the owner turns it off.
        QVERIFY(Pre::Settings::fromJson(QJsonObject()).swipe);
        QVERIFY(!back.suggestions);
    }

    // Text Assist's Keyboard Size is the Pre Keyboard's height: XS and S Small, M Medium, L Large.
    void heightFollowsKeyboardSize()
    {
        using H = Pre::Settings::Height;
        QCOMPARE(Pre::Settings::forSize(QStringLiteral("XS")), H::Small);
        QCOMPARE(Pre::Settings::forSize(QStringLiteral("S")), H::Small);
        QCOMPARE(Pre::Settings::forSize(QStringLiteral("M")), H::Medium);
        QCOMPARE(Pre::Settings::forSize(QStringLiteral("L")), H::Large);
        QCOMPARE(Pre::Settings::forSize(QString()), H::Medium);
        QCOMPARE(Pre::Settings::forSize(QStringLiteral("XL")), H::Medium);

        Pre::Controller c;
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, H::Medium);
        c.setView(&view);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        QSignalSpy resized(&view, &Pre::KeyboardView::geometryChanged);
        const qreal medium = view.keysHeight();
        c.setKeyboardSize(QStringLiteral("L"));
        QCOMPARE(view.settings().height, H::Large);
        QVERIFY(view.keysHeight() > medium);
        QCOMPARE(resized.size(), 1);
        c.setKeyboardSize(QStringLiteral("XS"));
        QCOMPARE(view.settings().height, H::Small);
        QVERIFY(view.keysHeight() < medium);
        // The "pre" object changing leaves it be.
        c.setPrefs(QJsonObject{ { QStringLiteral("style"), QStringLiteral("white") } });
        QCOMPARE(view.settings().height, H::Small);
        c.setKeyboardSize(QStringLiteral("M"));
        QCOMPARE(view.keysHeight(), medium);
    }

    void recentEmojiAreCapped()
    {
        QJsonObject pre;
        for (int i = 0; i < Pre::Settings::RECENT_MAX + 5; ++i)
            pre = Pre::Settings::withRecentEmoji(pre, QString::number(i));
        const QStringList r = Pre::Settings::recentEmoji(pre);
        QCOMPARE(r.size(), Pre::Settings::RECENT_MAX);
        QCOMPARE(r.first(), QString::number(Pre::Settings::RECENT_MAX + 4));
    }

    // --- The controller -----------------------------------------------------------------------

    void keysGoToTheEditorAsLuneOSKeysDo()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.onText(QStringLiteral("a"));
        c.onText(QStringLiteral(" "));
        c.onEnter();
        c.onText(QStringLiteral("🙂"));
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("press a|"), QStringLiteral("release a|"),
                                          QStringLiteral("press  |space"), QStringLiteral("release  |space"),
                                          QStringLiteral("press |return"), QStringLiteral("release |return"),
                                          QStringLiteral("commit 🙂") }));
    }

    void backspaceIsPressedAndReleased()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.onBackspaceHeld(true);
        c.onBackspaceHeld(false, true);
        c.onBackspaceHeld(true);
        c.onBackspaceHeld(false, false);
        // Up without having gone down: nothing.
        c.onBackspaceHeld(false, true);
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("press |backspace"), QStringLiteral("release |backspace"),
                                          QStringLiteral("press |backspace"), QStringLiteral("cancel") }));
    }

    void barPutsWhatSpaceTypesInTheMiddle()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        // A correction: the word as typed on the left, to keep it.
        c.setCandidates(QStringLiteral("teh"), QStringLiteral("the"),
                        { QStringLiteral("the"), QStringLiteral("then"), QStringLiteral("ten") });
        c.onPick(0, Pre::KeyboardView::CAPS_NONE);
        c.onPick(1, Pre::KeyboardView::CAPS_FIRST);
        c.onPick(2, Pre::KeyboardView::CAPS_ALL);
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("pick teh"), QStringLiteral("pick The"),
                                          QStringLiteral("pick THEN") }));
        // No correction: the likeliest in the middle, the next ones either side.
        rec.calls.clear();
        c.setCandidates(QStringLiteral("the"), QString(),
                        { QStringLiteral("the"), QStringLiteral("they"), QStringLiteral("then") });
        for (int i = 0; i < 3; ++i) c.onPick(i, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("pick they"), QStringLiteral("pick the"),
                                          QStringLiteral("pick then") }));
        // No correction for a word the engine does not know (autocorrect off):
        // space keeps it as typed, so that is the middle, not the likeliest word.
        rec.calls.clear();
        c.setCandidates(QStringLiteral("quic"), QString(),
                        { QStringLiteral("quickly"), QStringLiteral("quickened") });
        for (int i = 0; i < 3; ++i) c.onPick(i, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("pick quickly"), QStringLiteral("pick quic"),
                                          QStringLiteral("pick quickened") }));
        // No word typed: the likeliest next word in the middle.
        rec.calls.clear();
        c.setCandidates(QString(), QString(),
                        { QStringLiteral("fox"), QStringLiteral("brown"), QStringLiteral("dog") });
        for (int i = 0; i < 3; ++i) c.onPick(i, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("pick brown"), QStringLiteral("pick fox"),
                                          QStringLiteral("pick dog") }));
    }

    void barIsEmptyWithoutSuggestionsOrWords()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.setKeyboardState(false, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.setCandidates(QStringLiteral("teh"), QStringLiteral("the"), { QStringLiteral("the") });
        c.onPick(1, Pre::KeyboardView::CAPS_NONE);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.setWordsAllowed(false);
        c.onPick(1, Pre::KeyboardView::CAPS_NONE);
        QVERIFY(rec.calls.isEmpty());
    }

    void languagesAreTheKeyboards()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        // A code without a plugin is skipped; the active one is always there.
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("xx"), QStringLiteral("ru") },
                           QStringLiteral("ru"));
        c.onLanguageFlick(1);
        c.onLanguageFlick(-1);
        c.onUseLanguage(QStringLiteral("xx"));
        c.onUseLanguage(QStringLiteral("de"));
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("language en"), QStringLiteral("language en"),
                                          QStringLiteral("language de") }));
        rec.calls.clear();
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("de"));
        c.onLanguageFlick(1);
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("language en") });
    }

    /*
     * Space held still and let go: the languages, over the space bar. Held
     * and slid: the cursor moves, and no menu. With one language, no menu.
     */
    void holdingSpaceStillOffersTheLanguages()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        Pre::KeyboardView view;
        view.setControllerObject(&c);
        const Pre::Language en = Pre::Language::byId(QStringLiteral("en"));
        const Pre::Language de = Pre::Language::byId(QStringLiteral("de"));
        showKeys(view, en, 1080, 1080, false, Pre::Settings::Height::Medium);
        Pre::Settings s = view.settings();
        s.languages = { en, de };
        view.applySettings(s);
        int space = -1;
        for (int i = 0; i < view.m_zones.size(); ++i)
            if (view.m_zones[i].slot.key->kind == Pre::Kind::Space) { space = i; break; }
        QVERIFY(space >= 0);
        const QPointF at = view.m_zones[space].rect.center();

        // Held still, let go: the menu, above the space bar, and no space typed.
        QVERIFY(view.down(at.x(), at.y()));
        view.onHold();
        view.lift(true);
        QCOMPARE(view.m_menu, (QStringList{ en.name, de.name }));
        QVERIFY(view.m_menuFrame.bottom() <= view.m_zones[space].rect.top() + 1);
        QVERIFY(!rec.calls.join(QLatin1Char(',')).contains(QStringLiteral("|space")));
        view.reset();

        // Held and slid: the cursor, and no menu.
        rec.calls.clear();
        QVERIFY(view.down(at.x(), at.y()));
        view.onHold();
        view.move(at.x() + 40 * view.m_dp, at.y());
        view.lift(true);
        QVERIFY(view.m_menu.isEmpty());
        QVERIFY(rec.calls.contains(QStringLiteral("cursor 1 0 0")));
        view.reset();

        // One language: nothing to choose.
        s.languages = { en };
        view.applySettings(s);
        QVERIFY(view.down(at.x(), at.y()));
        view.onHold();
        view.lift(true);
        QVERIFY(view.m_menu.isEmpty());
    }

    // Vibration only when it is on: on till the owner turns it off, at Firmer, a long press included.
    void vibratesOnlyWhenAsked()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.setPrefs(QJsonObject{ { QStringLiteral("vibrate"), false } });
        c.hapticKey();
        c.hapticLongPress();
        QVERIFY(rec.calls.isEmpty());
        c.setPrefs(QJsonObject());
        c.hapticKey();
        c.hapticLongPress();
        QCOMPARE(rec.calls.size(), 2);
        QVERIFY(rec.calls[0].contains(QStringLiteral("\"duration\":40")));
        QVERIFY(rec.calls[1].contains(QStringLiteral("\"duration\":65")));
    }

    // Unset, the letters are small till Shift, as Text Assist shows them.
    void smallLettersUnlessSet()
    {
        QVERIFY(Pre::Settings().followShift);
        QVERIFY(Pre::Settings::fromJson(QJsonObject()).followShift);
        QVERIFY(!Pre::Settings::fromJson(QJsonObject{ { QStringLiteral("followShift"), false } }).followShift);
    }

    /*
     * Shift goes off, once, locked, off (Android 1.4.4): a tap while it is on
     * locks it, however long after the first, and so does a tap while it came
     * on by itself at a sentence's start.
     */
    void shiftTapsGoOnceThenLocked()
    {
        using S = Pre::KeyboardView::Shift;
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        QPointF at;
        for (const auto &z : view.m_zones)
            if (z.slot.drawn && z.slot.key->kind == Pre::Kind::Shift) at = z.rect.center();
        QVERIFY(!at.isNull());
        auto tap = [&] { view.pointerDown(1, at.x(), at.y()); view.pointerUp(1, at.x(), at.y()); };

        QCOMPARE(view.m_shift, S::Off);
        tap(); QCOMPARE(view.m_shift, S::Once);
        QTest::qWait(600);
        tap(); QCOMPARE(view.m_shift, S::Lock);
        tap(); QCOMPARE(view.m_shift, S::Off);

        // At a sentence's start: on by itself, and one tap locks it.
        rec.autoCaps = true;
        view.updateCaps();
        QCOMPARE(view.m_shift, S::Once);
        QVERIFY(view.m_autoShift);
        tap(); QCOMPARE(view.m_shift, S::Lock);
        QVERIFY(!view.m_autoShift);
        view.updateCaps();
        QCOMPARE(view.m_shift, S::Lock);
        tap(); QCOMPARE(view.m_shift, S::Off);
    }

    // Shift cancels the orange key, once or locked (Android 1.4.5): the owner wants letters.
    void shiftCancelsTheOrangeKey()
    {
        using S = Pre::KeyboardView::Shift;
        using A = Pre::Alt;
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        auto tap = [&](Pre::Kind kind) {
            for (const auto &z : view.m_zones) {
                if (!z.slot.drawn || z.slot.key->kind != kind) continue;
                const QPointF at = z.rect.center();
                view.pointerDown(1, at.x(), at.y());
                view.pointerUp(1, at.x(), at.y());
                return;
            }
            QFAIL("no such key");
        };
        tap(Pre::Kind::Orange);
        QCOMPARE(view.m_alt, A::Once);
        tap(Pre::Kind::Shift);
        QCOMPARE(view.m_alt, A::Off);
        QCOMPARE(view.m_shift, S::Once);
        // The next tap is a first one, not the second of a double tap.
        tap(Pre::Kind::Orange);
        QCOMPARE(view.m_alt, A::Once);
        tap(Pre::Kind::Orange);
        QCOMPARE(view.m_alt, A::Lock);
        tap(Pre::Kind::Shift);
        QCOMPARE(view.m_alt, A::Off);
    }

    /*
     * Typing quickly, a finger lands before the last one lifts: each key is
     * typed once, though the second finger's press comes twice. Qt Quick
     * does that with an item under the keys that takes touches (round 1), and
     * LuneOS's compositor sends it in two events, up to 1 ms apart (round 2).
     */
    void overlappingFingersTypeEachKeyOnce()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        QQuickWindow window;
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        QQuickItem under(window.contentItem());
        under.setAcceptedMouseButtons(Qt::LeftButton);
        under.setSize(view.size());
        view.setParentItem(window.contentItem());
        window.resize(qCeil(view.width()), qCeil(view.height()));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        const auto key = [&view](const QString &text) {
            for (const auto &z : view.m_zones)
                if (z.slot.drawn && z.slot.key->text == text) return z.rect.center().toPoint();
            return QPoint();
        };
        const QPoint n = key(QStringLiteral("n")), g = key(QStringLiteral("g"));
        QVERIFY(!n.isNull() && !g.isNull());
        const auto typed = [&rec](const QString &text) {
            return rec.calls.count(QStringLiteral("release %1|").arg(text));
        };
        QScopedPointer<QPointingDevice> screen(QTest::createTouchDevice());

        for (int round = 1; round <= 2; ++round) {
            QTest::touchEvent(&window, screen.data()).press(0, n);
            QTest::touchEvent(&window, screen.data()).move(0, n).press(1, g);
            if (round == 2) QTest::touchEvent(&window, screen.data()).move(0, n).press(1, g);
            QTest::touchEvent(&window, screen.data()).release(0, n).move(1, g);
            QTest::touchEvent(&window, screen.data()).release(1, g);
            QVERIFY2(typed(QStringLiteral("n")) == round && typed(QStringLiteral("g")) == round,
                     qPrintable(rec.calls.join(QLatin1String(", "))));
        }
    }

    /*
     * Light, Firmer and Strong: each a longer buzz than the one before (the
     * vibrator takes no strength), far enough apart to be felt on an on/off
     * motor that hardly spins up in 30 ms, and a long press 25 ms more than a
     * key. Anything else read is Light or Strong; nothing read is Firmer.
     */
    void vibrationHasThreeStrengths()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        QList<int> key, hold;
        for (int level = 1; level <= Pre::Settings::VIBRATE_LEVELS; ++level) {
            c.setPrefs(QJsonObject{ { QStringLiteral("vibrate"), true }, { QStringLiteral("vibrateLevel"), level } });
            rec.calls.clear();
            c.hapticKey();
            c.hapticLongPress();
            QCOMPARE(rec.calls.size(), 2);
            const QRegularExpression ms(QStringLiteral("\"duration\":(\\d+)"));
            key << ms.match(rec.calls[0]).captured(1).toInt();
            hold << ms.match(rec.calls[1]).captured(1).toInt();
        }
        QCOMPARE(key, (QList<int>{ 20, 40, 70 }));
        QCOMPARE(hold, (QList<int>{ 45, 65, 95 }));
        QCOMPARE(Pre::Settings::fromJson(QJsonObject{ { QStringLiteral("vibrateLevel"), 0 } }).vibrateLevel, 1);
        QCOMPARE(Pre::Settings::fromJson(QJsonObject{ { QStringLiteral("vibrateLevel"), 9 } }).vibrateLevel, 3);
        QCOMPARE(Pre::Settings::fromJson(QJsonObject()).vibrateLevel, 2);
    }

    /*
     * Hold a word the dictionaries know, and it can be deleted: kept per
     * language under "removed" in the "pre" object, taken out of the owner's
     * dictionary, and off the bar at once. Adding it again puts it back.
     */
    void wordsCanBeDeleted()
    {
        Recorder rec;
        rec.unknown = false;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("en"));
        QVERIFY(c.canRemove(QStringLiteral("yest")));
        QVERIFY(!c.canRemove(QString()));
        c.setCandidates(QStringLiteral("yes"), QStringLiteral("yest"),
                        { QStringLiteral("yest"), QStringLiteral("yes"), QStringLiteral("yesterday") });
        QVERIFY(c.m_bar.contains(QStringLiteral("yest")));
        rec.calls.clear();
        c.onRemoveWord(QStringLiteral("yest"));
        QVERIFY(rec.calls.contains(QStringLiteral("remove yest")));
        QCOMPARE(Pre::Settings::removed(rec.saved, QStringLiteral("en")), QStringList{ QStringLiteral("yest") });
        QVERIFY(Pre::Settings::removed(rec.saved, QStringLiteral("de")).isEmpty());
        QVERIFY(!c.m_bar.contains(QStringLiteral("yest")));
        // Deleted twice is still one.
        c.setPrefs(rec.saved);
        c.onRemoveWord(QStringLiteral("yest"));
        QCOMPARE(Pre::Settings::removed(rec.saved, QStringLiteral("en")).size(), 1);
        // Wanted after all: added, and off the list.
        c.setPrefs(rec.saved);
        rec.unknown = true;
        c.onAddWord(QStringLiteral("yest"));
        QVERIFY(Pre::Settings::removed(rec.saved, QStringLiteral("en")).isEmpty());
        QVERIFY(!rec.saved.value(QStringLiteral("removed")).toObject().contains(QStringLiteral("en")));
    }

    // The word engine neither offers a deleted word nor puts it in for space, whatever its case.
    void deletedWordsAreNotOffered()
    {
        SetWords words;
        words.setEnabled(true);
        words.words = { QStringLiteral("yest"), QStringLiteral("yes"), QStringLiteral("yesterday") };
        Model::Text text;
        text.setPreedit(QStringLiteral("yes"));
        WordCandidateList got;
        QObject::connect(&words, &Logic::AbstractWordEngine::candidatesChanged,
                         [&](const WordCandidateList &c) { got = c; });
        words.computeCandidates(&text);
        QCOMPARE(text.primaryCandidate(), QStringLiteral("yest"));
        words.setBlockedWords({ QStringLiteral("Yest") });
        QVERIFY(words.isBlocked(QStringLiteral("YEST")));
        QVERIFY(!words.isBlocked(QStringLiteral("yes")));
        words.computeCandidates(&text);
        QStringList offered;
        for (const WordCandidate &c : got) offered << c.word();
        QCOMPARE(offered, (QStringList{ QStringLiteral("yes"), QStringLiteral("yesterday") }));
        QCOMPARE(text.primaryCandidate(), QStringLiteral("yes"));
        words.setBlockedWords({});
        words.computeCandidates(&text);
        QCOMPARE(text.primaryCandidate(), QStringLiteral("yest"));
    }

    /*
     * A word the owner saved keeps its capitals: "webos" typed is "webOS",
     * first in the bar and what space puts in, in place of the dictionary's
     * own guesses at it. Typed as saved, or a different word, nothing changes;
     * a saved word that was deleted isn't put in either.
     */
    void savedWordsKeepTheirCapitals()
    {
        SetWords words;
        words.setEnabled(true);
        words.words = { QStringLiteral("webs"), QStringLiteral("WebOS"), QStringLiteral("web") };
        words.own = { QStringLiteral("LuneOS"), QStringLiteral("webOS") };
        Model::Text text;
        WordCandidateList got;
        QObject::connect(&words, &Logic::AbstractWordEngine::candidatesChanged,
                         [&](const WordCandidateList &c) { got = c; });
        auto offered = [&] {
            QStringList out;
            for (const WordCandidate &c : got) out << c.word();
            return out;
        };

        text.setPreedit(QStringLiteral("webos"));
        words.computeCandidates(&text);
        QCOMPARE(text.primaryCandidate(), QStringLiteral("webOS"));
        QCOMPARE(offered(), (QStringList{ QStringLiteral("webOS"), QStringLiteral("webs"), QStringLiteral("web") }));

        text.setPreedit(QStringLiteral("WEBOS"));
        words.computeCandidates(&text);
        QCOMPARE(text.primaryCandidate(), QStringLiteral("webOS"));

        // As saved: the engine's own answer stands.
        text.setPreedit(QStringLiteral("webOS"));
        words.computeCandidates(&text);
        QCOMPARE(text.primaryCandidate(), QStringLiteral("webs"));

        // Only the whole word: "webo" is on its way to something else.
        text.setPreedit(QStringLiteral("webo"));
        words.computeCandidates(&text);
        QCOMPARE(text.primaryCandidate(), QStringLiteral("webs"));

        words.setBlockedWords({ QStringLiteral("webos") });
        text.setPreedit(QStringLiteral("webos"));
        words.computeCandidates(&text);
        QVERIFY(text.primaryCandidate() != QStringLiteral("webOS"));
    }

    // The editor: a period typed after a word that would be corrected keeps it, and the correction waits.
    void periodAfterACorrectableWordIsKept()
    {
        SetWords *words = new SetWords;
        words->setEnabled(true);
        words->words = { QStringLiteral("the") };
        StringEditor editor(words);
        editor.setPreeditEnabled(true);
        editor.setAutoCorrectEnabled(true);
        Logic::EventHandler handler;
        QObject::connect(&handler, &Logic::EventHandler::keyPressed, &editor, &AbstractTextEditor::onKeyPressed);
        QObject::connect(&handler, &Logic::EventHandler::keyReleased, &editor, &AbstractTextEditor::onKeyReleased);
        auto key = [&](const QString &label, const QString &action = QString()) {
            handler.onKeyPressed(label, action);
            handler.onKeyReleased(label, action);
        };
        auto type = [&](const QString &t) {
            for (const QChar c : t) {
                if (c == QLatin1Char(' ')) key(QStringLiteral(" "), QStringLiteral("space"));
                else key(QString(c));
            }
        };
        // Spelt right: the period goes on the word as typed, and space adds nothing more.
        type(QStringLiteral("teh. "));
        QCOMPARE(editor.committed, QStringLiteral("teh. "));
        // Spelt wrong: corrected, as space would, and the period kept.
        words->misspelled = { QStringLiteral("teh") };
        editor.committed.clear();
        type(QStringLiteral("teh, "));
        QCOMPARE(editor.committed, QStringLiteral("the, "));
        // Inside a word an apostrophe is the word's.
        words->words = { QStringLiteral("don't") };
        words->misspelled.clear();
        editor.committed.clear();
        type(QStringLiteral("don't"));
        QCOMPARE(editor.preedit, QStringLiteral("don't"));
        QVERIFY(editor.committed.isEmpty());
        // Autocorrect off: as typed.
        editor.setAutoCorrectEnabled(false);
        words->words = { QStringLiteral("the") };
        words->misspelled = { QStringLiteral("teh") };
        editor.committed.clear();
        type(QStringLiteral(" teh?"));
        QCOMPARE(editor.committed, QStringLiteral("don't teh?"));
    }

    /*
     * The Pre's punctuation, through the event handler and the editor into a
     * string standing for the application: each case is what was typed, and
     * what the field holds after. "_" is a pause long enough that two spaces
     * are not a double space.
     */
    void punctuation_data()
    {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("field");
        QTest::addColumn<bool>("prose");
        QTest::addColumn<bool>("doubleSpace");
        QTest::newRow("double space") << "hi  " << "hi. " << true << true;
        QTest::newRow("double space, slow") << "hi _ " << "hi  " << true << true;
        QTest::newRow("double space off") << "hi  " << "hi  " << true << false;
        QTest::newRow("double space after nothing") << "  " << "  " << true << true;
        QTest::newRow("period brings a space") << "hi.yo" << "hi. yo" << true << true;
        QTest::newRow("space on the period's") << "hi. yo" << "hi. yo" << true << true;
        QTest::newRow("no space in a number") << "3.14" << "3.14" << true << true;
        QTest::newRow("no space in an address") << "a@b.com" << "a@b.com" << true << true;
        QTest::newRow("no space in www") << "www.x" << "www.x" << true << true;
        // An abbreviation's first letter gets no space, its end does.
        QTest::newRow("e.g.") << "see e.g.this" << "see e.g. this" << true << true;
        QTest::newRow("i.e. typed with a space") << "i.e. so" << "i.e. so" << true << true;
        QTest::newRow("z.B.") << "z.B.so" << "z.B. so" << true << true;
        QTest::newRow("(e.g.") << "(e.g.x" << "(e.g. x" << true << true;
        QTest::newRow("a small letter on its own") << "plan b.so" << "plan b.so" << true << true;
        // A capital on its own is a sentence's end or an initial.
        QTest::newRow("I.") << "it was I.so" << "it was I. so" << true << true;
        QTest::newRow("an initial") << "J.Smith" << "J. Smith" << true << true;
        // A word ending in a letter after an apostrophe is a word.
        QTest::newRow("it's.") << "it's.so" << "it's. so" << true << true;
        QTest::newRow("it’s.") << "it’s.so" << "it’s. so" << true << true;
        QTest::newRow("no space outside prose") << "hi.yo" << "hi.yo" << false << true;
        QTest::newRow("comma after a space") << "hi ,yo" << "hi, yo" << true << true;
        QTest::newRow("question after a space") << "hi ?" << "hi? " << true << true;
        QTest::newRow("ellipsis") << "hi..." << "hi... " << true << true;
        // Against the period, as on Android, then a space of its own: ?! and ... stay together.
        QTest::newRow("question on the period") << "hi.?" << "hi.? " << true << true;
        QTest::newRow("a number's period stays") << "3 .5" << "3 .5" << true << true;
        QTest::newRow("double space, then a comma") << "hi  ," << "hi., " << true << true;
        QTest::newRow("backspace takes the period's space") << "hi.<x" << "hi.x" << true << true;
        QTest::newRow("return drops the period's space") << "hi.>" << "hi.\r" << true << true;
        // , ; : ! ? bring their own space as the period does (Android's 1.4.0).
        QTest::newRow("comma brings a space") << "hi,yo" << "hi, yo" << true << true;
        QTest::newRow("question brings a space") << "hi?yo" << "hi? yo" << true << true;
        QTest::newRow("exclamation brings a space") << "hi!yo" << "hi! yo" << true << true;
        QTest::newRow("colon brings a space") << "note:yes" << "note: yes" << true << true;
        QTest::newRow("semicolon brings a space") << "so;then" << "so; then" << true << true;
        QTest::newRow("space on the comma's") << "hi, yo" << "hi, yo" << true << true;
        QTest::newRow("?! together") << "hi?!" << "hi?! " << true << true;
        QTest::newRow("backspace takes the comma's space") << "hi,<x" << "hi,x" << true << true;
        QTest::newRow("return drops the comma's space") << "hi,>" << "hi,\r" << true << true;
        QTest::newRow("no space in a thousand") << "1,000" << "1,000" << true << true;
        QTest::newRow("no space in a time") << "10:30" << "10:30" << true << true;
        QTest::newRow("no space after https:") << "https://x.org" << "https://x.org" << true << true;
        QTest::newRow("no space after mailto:") << "mailto:a@b" << "mailto:a@b" << true << true;
        QTest::newRow("no comma space in an address") << "a@b,c" << "a@b,c" << true << true;
        QTest::newRow("no comma space at the start") << ",x" << ",x" << true << true;
        QTest::newRow("no comma space outside prose") << "a,b" << "a,b" << false << true;
        QTest::newRow("Arabic comma brings a space") << QStringLiteral(u"ب،ت") << QStringLiteral(u"ب، ت") << true << true;
        QTest::newRow("Arabic question mark brings a space") << QStringLiteral(u"ب؟ت") << QStringLiteral(u"ب؟ ت") << true << true;
    }

    void punctuation()
    {
        QFETCH(QString, typed);
        QFETCH(QString, field);
        QFETCH(bool, prose);
        QFETCH(bool, doubleSpace);
        SetWords *words = new SetWords;
        StringEditor editor(words);
        Logic::EventHandler handler;
        QObject::connect(&handler, &Logic::EventHandler::keyPressed, &editor, &AbstractTextEditor::onKeyPressed);
        QObject::connect(&handler, &Logic::EventHandler::keyReleased, &editor, &AbstractTextEditor::onKeyReleased);
        Pre::Bridge b;
        b.press = [&](const QString &l, const QString &a) { handler.onKeyPressed(l, a); };
        b.release = [&](const QString &l, const QString &a) { handler.onKeyReleased(l, a); };
        b.before = [&](int n) { return (editor.committed + editor.preedit).right(n); };
        b.after = [](int) { return QString(); };
        b.prose = [&] { return prose; };
        qint64 clock = 0;
        Pre::Controller c;
        c.setBridge(b);
        c.setClock([&] { return clock; });
        c.setPrefs(QJsonObject{ { QStringLiteral("doubleSpacePeriod"), doubleSpace } });
        c.startInput();
        for (const QChar ch : typed) {
            clock += 150;
            if (ch == QLatin1Char('_')) clock += 2 * Pre::Controller::DOUBLE_SPACE_MS;
            else if (ch == QLatin1Char('<')) c.onBackspace(false);
            else if (ch == QLatin1Char('>')) c.onEnter();
            else c.onText(QString(ch));
        }
        // Whatever is still being typed, as the field shows it.
        QCOMPARE(editor.committed + editor.preedit, field);
    }

    /*
     * A period in a number gets no space, though the field is a key behind in
     * showing the digit (Android 1.4.5; "1.4.5" came out "1.4. 5"). Once the
     * owner has moved the cursor, the field's word is taken again.
     */
    void periodAfterADigitTheFieldIsSlowToShow()
    {
        Recorder rec;
        Field field;
        Pre::Bridge b = field.bridge(rec);
        QString shown;
        b.before = [&](int n) { return shown.right(n); };
        b.after = [](int) { return QString(); };
        const auto release = b.release;
        b.release = [&](const QString &l, const QString &a) { shown = field.text; release(l, a); };
        Pre::Controller c;
        c.setBridge(b);
        c.startInput();
        for (const QChar ch : QStringLiteral("1.4.5")) c.onText(QString(ch));
        QCOMPARE(field.text, QStringLiteral("1.4.5"));
        c.onCursor(-1, 0, false);
        shown = QStringLiteral("so");
        c.onText(QStringLiteral("."));
        QCOMPARE(field.text, QStringLiteral("1.4.5. "));
    }

    /*
     * Text faces after a space stay together (Android's 1.4.3): the colon
     * that snapped onto the word goes back when the next key carries a face
     * on; a face's letter (":D") waits for what ends it, so "Note : Do" still
     * snaps. "\n" is Return.
     */
    void textFaces_data()
    {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("field");
        for (const char *e : { ":)", ":(", ";)", ";-)", ":-(", ":'(", ":/", ":*", ":|", ":-P", ":'D" }) {
            const QString face = QString::fromUtf8(e);
            QTest::newRow(e) << QStringLiteral("hi ") + face << QStringLiteral("hi ") + face;
        }
        // A face's letter could start a word: it's a face once what follows ends it.
        for (const char *e : { ":D", ":P", ":p", ":O", ":o", ":3", ";P", ";D" }) {
            const QString face = QString::fromUtf8(e);
            QTest::newRow(qPrintable(face + QStringLiteral(" waits")))
                << QStringLiteral("hi ") + face << QStringLiteral("hi") + face.at(0) + QLatin1Char(' ') + face.at(1);
            QTest::newRow(qPrintable(face + QStringLiteral(" ended")))
                << QStringLiteral("hi ") + face + QStringLiteral(" there") << QStringLiteral("hi ") + face + QStringLiteral(" there");
        }
        QTest::newRow("a face's letter, then !") << "hi :D!" << "hi :D! ";
        QTest::newRow("a face's letter, then Return") << "hi :P\n" << "hi :P\r";
        QTest::newRow("a word after all") << "a :book" << "a: book";
        QTest::newRow("Note : Do") << "Note : Do it" << "Note: Do it";
        // It goes on as typed, and the colon still snaps when a word follows.
        QTest::newRow("on after a face") << "hi :) there" << "hi :) there";
        QTest::newRow("Note : see") << "Note : see" << "Note: see";
        // Glued to a word, only a closing mark: "hi:)", but "Note: (see)" and "Note: Do".
        QTest::newRow("glued") << "hi:)" << "hi:)";
        QTest::newRow("glued, prose") << "Note:(see) Do: Done" << "Note: (see) Do: Done";
        // After a symbol, any: ">:(".
        QTest::newRow("after a symbol") << "grr >:(" << "grr >:(";
        // A space typed on the colon's own is absorbed as before; then it's no face.
        QTest::newRow("space on the colon's") << "Note: (see)" << "Note: (see)";
        QTest::newRow("a time") << "at 10:30" << "at 10:30";
    }

    void textFaces()
    {
        QFETCH(QString, typed);
        QFETCH(QString, field);
        SetWords *words = new SetWords;
        StringEditor editor(words);
        Logic::EventHandler handler;
        QObject::connect(&handler, &Logic::EventHandler::keyPressed, &editor, &AbstractTextEditor::onKeyPressed);
        QObject::connect(&handler, &Logic::EventHandler::keyReleased, &editor, &AbstractTextEditor::onKeyReleased);
        Pre::Bridge b;
        b.press = [&](const QString &l, const QString &a) { handler.onKeyPressed(l, a); };
        b.release = [&](const QString &l, const QString &a) { handler.onKeyReleased(l, a); };
        b.before = [&](int n) { return (editor.committed + editor.preedit).right(n); };
        b.after = [](int) { return QString(); };
        b.prose = [] { return true; };
        b.finish = [&] { editor.commitPreedit(); };
        b.replace = [&](int before, int, const QString &t) {
            QVERIFY(editor.preedit.isEmpty());
            editor.committed.chop(before);
            editor.committed += t;
        };
        qint64 clock = 0;
        Pre::Controller c;
        c.setBridge(b);
        c.setClock([&] { return clock; });
        c.startInput();
        for (const QChar ch : typed) {
            clock += 150;
            if (ch == QLatin1Char('\n')) c.onEnter();
            else c.onText(QString(ch));
        }
        QCOMPARE(editor.committed + editor.preedit, field);
    }

    //! After a text face its emoji is on the right of the bar, and picking it replaces the face.
    void aFaceOffersItsEmoji()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        c.setBridge(field.bridge(rec));
        c.setPrefs(QJsonObject{ { QStringLiteral("emojiSuggestions"), true } });
        const QStringList none{ QString(), QString(), QString() };
        const auto offered = [&](const QString &text) {
            field.set(text);
            c.update();
            return c.m_bar.value(2);
        };
        QCOMPARE(offered(QStringLiteral("hi :)")), QStringLiteral("🙂"));
        QCOMPARE(c.m_bar.value(0), QString());
        QCOMPARE(c.m_bar.value(1), QString());
        c.onPick(2, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(field.text, QStringLiteral("hi 🙂 "));
        QCOMPARE(Pre::Settings::recentEmoji(rec.saved).value(0), QStringLiteral("🙂"));
        // With its space after it, and glued to a word; a heart.
        QCOMPARE(offered(QStringLiteral("ok ;) ")), QStringLiteral("😉"));
        QCOMPARE(offered(QStringLiteral("hi:)")), QStringLiteral("🙂"));
        QCOMPARE(offered(QStringLiteral("love <3")), QStringLiteral("❤️"));
        QCOMPARE(offered(QStringLiteral(":D")), QStringLiteral("😃"));
        // Not in a link, a word, a number, nor with a word going on after the cursor.
        for (const char *t : { "https:/", "hi", "10:30", "XDR", "a: bo" })
            QCOMPARE(offered(QString::fromUtf8(t)), QString());
        field.set(QStringLiteral("hi :)x"), 5);
        c.update();
        QCOMPARE(c.m_bar, none);
        // Not with emoji suggestions off.
        c.setPrefs(QJsonObject{ { QStringLiteral("emojiSuggestions"), false } });
        QCOMPARE(offered(QStringLiteral("hi :)")), QString());
    }

    //! A face's letter still waiting ("hi: D"): its emoji, put where the face would go.
    void aWaitingFaceOffersItsEmoji()
    {
        SetWords *words = new SetWords;
        StringEditor editor(words);
        Logic::EventHandler handler;
        QObject::connect(&handler, &Logic::EventHandler::keyPressed, &editor, &AbstractTextEditor::onKeyPressed);
        QObject::connect(&handler, &Logic::EventHandler::keyReleased, &editor, &AbstractTextEditor::onKeyReleased);
        Recorder rec;
        Pre::Bridge b;
        b.press = [&](const QString &l, const QString &a) { handler.onKeyPressed(l, a); };
        b.release = [&](const QString &l, const QString &a) { handler.onKeyReleased(l, a); };
        b.before = [&](int n) { return (editor.committed + editor.preedit).right(n); };
        b.after = [](int) { return QString(); };
        b.prose = [] { return true; };
        b.finish = [&] { editor.commitPreedit(); };
        b.replace = [&](int before, int, const QString &t) { editor.committed.chop(before); editor.committed += t; };
        b.savePrefs = [&](const QJsonObject &pre) { rec.saved = pre; };
        b.pick = [](const QString &) { QFAIL("the face's emoji is no word for the editor"); };
        Pre::Controller c;
        c.setBridge(b);
        c.setPrefs(QJsonObject{ { QStringLiteral("emojiSuggestions"), true } });
        c.startInput();
        for (const QChar ch : QStringLiteral("hi :D")) c.onText(QString(ch));
        QCOMPARE(editor.committed + editor.preedit, QStringLiteral("hi: D"));
        c.update();
        QCOMPARE(c.m_bar.value(2), QStringLiteral("😃"));
        c.onPick(2, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(editor.committed + editor.preedit, QStringLiteral("hi 😃 "));
        QCOMPARE(Pre::Settings::recentEmoji(rec.saved).value(0), QStringLiteral("😃"));
    }

    /*!
     * Backspace held: the editor repeats it, and every deletion moved the
     * cursor and asked presage for the next words again, which on the phone
     * left the deleting behind the finger. As on Android the bar stays for a
     * single tap, empties once backspace repeats, and is asked once when it
     * lets go. Nor are the repeats taken for the owner tapping the text.
     */
    void heldBackspaceWaitsToPredict()
    {
        Recorder rec;
        Field field;
        field.set(QStringLiteral("I think so "));
        Pre::Bridge b = field.bridge(rec);
        // The editor: a tap deletes as backspace comes up; after repeats, nothing more.
        bool repeated = false;
        const auto release = b.release;
        b.release = [&, release](const QString &l, const QString &a) { if (!repeated) release(l, a); };
        int asked = 0;
        b.nextWords = [&](const QString &) { ++asked; return QStringList{ QStringLiteral("think"), QStringLiteral("know") }; };
        qint64 clock = 10000;
        Pre::Controller c;
        c.setClock([&] { return clock; });
        c.setBridge(b);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.m_position = field.cursor;
        c.setCandidates(QString(), QString(), {});
        QCOMPARE(asked, 1);
        const QStringList before = c.m_bar;
        QCOMPARE(before.value(1), QStringLiteral("think"));

        // A tap: the bar stays while it is down, and is asked about what is left.
        c.onBackspaceHeld(true);
        QCOMPARE(c.m_bar, before);
        c.onBackspaceHeld(false, true);
        QCOMPARE(field.text, QStringLiteral("I think so"));
        c.update();
        QVERIFY(c.m_bar.value(1).isEmpty());  // Right after a word: that word's, no next words.

        // Held: the editor's repeats delete and the field tells of each; nobody asks.
        field.set(QStringLiteral("I think so "));
        c.m_position = field.cursor;
        c.setCandidates(QString(), QString(), {});
        const int atPress = asked;
        c.onBackspaceHeld(true);
        repeated = true;
        for (int i = 0; i < 9; ++i) {
            clock += 120;
            field.text.chop(1);
            --field.cursor;
            c.update();
            c.setCandidates(QString(), QString(), {});
        }
        QCOMPARE(field.text, QStringLiteral("I "));
        QCOMPARE(asked, atPress);
        QCOMPARE(c.m_bar, (QStringList{ QString(), QString(), QString() }));
        // Let go: asked about what is left, once.
        clock += 120;
        c.onBackspaceHeld(false, true);
        QCOMPARE(field.text, QStringLiteral("I "));
        QCOMPARE(asked, atPress + 1);
        QCOMPARE(c.m_bar.value(1), QStringLiteral("think"));
        // A second of repeats was the keyboard's doing, not a tap on the text.
        QVERIFY(!c.m_tapped);
    }

    /*
     * Before a word is started - after a space, or at the start - the bar
     * offers the likeliest next words, the likeliest in the middle; tapping
     * one puts it in. Not inside or right after a word, nor with suggestions
     * off, nor in a field that isn't for prose.
     */
    void nextWordsBeforeAWord()
    {
        Recorder rec;
        QString before = QStringLiteral("I ");
        bool prose = true;
        int asked = 0;
        Pre::Bridge b = rec.bridge();
        b.before = [&](int n) { return before.right(n); };
        b.prose = [&] { return prose; };
        b.nextWords = [&](const QString &) { ++asked; return QStringList{ QStringLiteral("think"), QStringLiteral("don't"),
                                                         QStringLiteral("know") }; };
        Pre::Controller c;
        c.setBridge(b);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.setCandidates(QString(), QString(), {});
        QCOMPARE(c.m_bar, (QStringList{ QStringLiteral("don't"), QStringLiteral("think"), QStringLiteral("know") }));
        c.onPick(1, Pre::KeyboardView::CAPS_NONE);
        QVERIFY(rec.calls.contains(QStringLiteral("pick think")));
        // Asked once for the same text.
        c.setCandidates(QString(), QString(), {});
        c.update();
        QCOMPARE(asked, 1);
        // The start of the field.
        before.clear();
        c.setCandidates(QString(), QString(), {});
        QCOMPARE(c.m_bar.value(1), QStringLiteral("think"));
        // Right after a word: that word is the one being typed.
        before = QStringLiteral("I");
        c.setCandidates(QString(), QString(), {});
        QCOMPARE(c.m_bar, (QStringList{ QString(), QString(), QString() }));
        // A word being typed has its own candidates.
        before = QStringLiteral("I th");
        c.setCandidates(QStringLiteral("th"), QString(), { QStringLiteral("the") });
        QCOMPARE(c.m_bar.value(1), QStringLiteral("th"));
        // Not for an address, nor with suggestions off.
        before = QStringLiteral("I ");
        prose = false;
        c.setCandidates(QString(), QString(), {});
        QVERIFY(c.m_bar.value(1).isEmpty());
        prose = true;
        // Swipe keeps the bar up with suggestions off: still no next words.
        QTemporaryDir dir;
        writePresage(dir.filePath(QStringLiteral("lib/en/database_en.db")), { { QStringLiteral("the"), 400 } });
        QSignalSpy loaded(&c, &Pre::Controller::swipeWordsLoaded);
        c.setWordDirs(dir.filePath(QStringLiteral("lib")), dir.filePath(QStringLiteral("dict")));
        QVERIFY(loaded.wait(5000));
        c.setKeyboardState(false, false, { QStringLiteral("en") }, QStringLiteral("en"));
        QVERIFY(c.shown().showsBar());
        c.setCandidates(QString(), QString(), {});
        QVERIFY(c.m_bar.value(1).isEmpty());
    }

    // The engine's next words: at most the number asked, none deleted, none while it is off.
    void nextWordsFromTheEngine()
    {
        SetWords words;
        words.next = { QStringLiteral("think"), QStringLiteral("yest"), QStringLiteral("think"),
                       QStringLiteral("know"), QStringLiteral("am") };
        QVERIFY(words.nextWords(QStringLiteral("I "), 3).isEmpty());
        words.setEnabled(true);
        words.setBlockedWords({ QStringLiteral("yest") });
        QCOMPARE(words.nextWords(QStringLiteral("I "), 3),
                 (QStringList{ QStringLiteral("think"), QStringLiteral("know"), QStringLiteral("am") }));
        QCOMPARE(words.nextWords(QStringLiteral("I "), 1), QStringList{ QStringLiteral("think") });
    }

    // A word's emoji: the first the emoji page has, for the word or what it is the plural or possessive of.
    void emojiForAWord()
    {
        const QString pizza = QStringLiteral("🍕"), box = QStringLiteral("📦"), ab = QStringLiteral("🆎");
        const QString a = QStringLiteral("🅰"), cat = QStringLiteral("🐈"), catFace = QStringLiteral("🐱");
        const Pre::EmojiWords words(
            QStringLiteral("# made up\npizza\t%1\nbox\t%2\nab\tX %3\nnone\tX\n\tY\na\t%4\ncat\t%5 %6\n")
                .arg(pizza, box, ab, a, cat, catFace),
            { pizza, box, ab, a, cat, catFace });
        QCOMPARE(words.size(), 5);
        QCOMPARE(words.forWord(QStringLiteral("cat")), cat);
        QCOMPARE(words.forWord(QStringLiteral("a")), a);
        QVERIFY(words.forWord(QStringLiteral("as")).isEmpty()); // too little left to be a plural
        QCOMPARE(words.forWord(QStringLiteral("Pizza")), pizza);
        QCOMPARE(words.forWord(QStringLiteral("pizzas")), pizza);
        QCOMPARE(words.forWord(QStringLiteral("pizza's")), pizza);
        QCOMPARE(words.forWord(QStringLiteral("pizza\u2019s")), pizza);
        QCOMPARE(words.forWord(QStringLiteral("pizzas'")), pizza);
        QCOMPARE(words.forWord(QStringLiteral("pizzas\u2019")), pizza);
        QCOMPARE(words.forWord(QStringLiteral("boxes")), box);
        QCOMPARE(words.forWord(QStringLiteral("ab")), ab);
        QCOMPARE(words.forWord(QStringLiteral("abs")), ab);
        QVERIFY(words.forWord(QStringLiteral("none")).isEmpty());
        QVERIFY(words.forWord(QStringLiteral("piz")).isEmpty());
        QVERIFY(words.forWord(QStringLiteral("'")).isEmpty());

        // Each language's file, against the emoji page's emoji.
        QSet<QString> page;
        QFile f(QStringLiteral(PRE_DATA_DIR "/emoji.txt"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        for (const QString &line : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'))) {
            const QStringList parts = line.split(QLatin1Char('\t'));
            if (parts.size() == 3) page.insert(parts.at(2));
        }
        // Every language but Chinese (whose words are not its keys' letters) has its own.
        for (const Pre::Language &l : Pre::Language::all()) {
            if (l.id == QLatin1String("zh")) continue;
            const Pre::EmojiWords lang =
                Pre::EmojiWords::load(QStringLiteral(PRE_DATA_DIR "/%1/emoji_words.txt").arg(l.id), page);
            QVERIFY2(lang.size() > 2500, qPrintable(l.id));
        }
        const QList<QPair<QString, QString>> pizzas = {
            { QStringLiteral("en"), QStringLiteral("pizza") }, { QStringLiteral("da"), QStringLiteral("pizza") },
            { QStringLiteral("pl"), QStringLiteral("pizza") }, { QStringLiteral("uk"), QStringLiteral(u"піца") },
            { QStringLiteral("ar"), QStringLiteral(u"بيتزا") }, { QStringLiteral("nl"), QStringLiteral("pepperoni") } };
        for (const auto &p : pizzas) {
            const Pre::EmojiWords lang =
                Pre::EmojiWords::load(QStringLiteral(PRE_DATA_DIR "/%1/emoji_words.txt").arg(p.first), page);
            QCOMPARE(lang.forWord(p.second), pizza);
        }
    }

    /*
     * The emoji page's search, as the Android Pre Keyboard 1.4.2's: every
     * emoji for the word, as the bar would offer them, then those of the words
     * it starts; several words, those they share.
     */
    void emojiSearchFindsEveryEmojiForAWord()
    {
        const QString pizza = QStringLiteral("🍕"), cat = QStringLiteral("🐈"), catFace = QStringLiteral("🐱");
        const QString pig = QStringLiteral("🐷"), heart = QStringLiteral("❤️");
        const Pre::EmojiWords made(
            QStringLiteral("cat\t%1 %2\npizza\t%3\npig\t%4\npigs\t%4 X\nred\t%5\nheart\t%5 %3\n")
                .arg(catFace, cat, pizza, pig, heart),
            { pizza, cat, catFace, pig, heart });
        QCOMPARE(made.search(QStringLiteral("cat")), (QStringList{ catFace, cat }));
        QCOMPARE(made.search(QStringLiteral("Cats")), (QStringList{ catFace, cat }));
        // The word's own first, then the words it starts, shortest first, each emoji once.
        QCOMPARE(made.search(QStringLiteral("pi")), (QStringList{ pig, pizza }));
        // Two words: what they share; nothing shared, what either has.
        QCOMPARE(made.search(QStringLiteral("red heart")), QStringList{ heart });
        QCOMPARE(made.search(QStringLiteral("cat pig")), (QStringList{ catFace, cat, pig }));
        QCOMPARE(made.search(QStringLiteral("  ")), QStringList());
        QCOMPARE(made.search(QStringLiteral("qqzzx")), QStringList());
        QCOMPARE(made.search(QStringLiteral("pi"), 1), QStringList{ pig });

        // English's, as Android's test has it.
        const Pre::EmojiWords en = Pre::EmojiWords::load(QStringLiteral(PRE_DATA_DIR "/en/emoji_words.txt"), {});
        const QStringList cats = en.search(QStringLiteral("cat"));
        QCOMPARE(cats.mid(0, 3), (QStringList{ catFace, cat, QStringLiteral("😺") }));
        QVERIFY(cats.size() > 3);
        QVERIFY(en.search(QStringLiteral("piz")).contains(pizza));
        QVERIFY(en.search(QStringLiteral("Red heart")).contains(heart));
        QVERIFY(en.search(QStringLiteral("qqzzx")).isEmpty());
    }

    /*
     * The Emoji tab's search field: typed on the letters like KLIPY's, Return
     * shows what was found in the grid, a tap puts one in. Leaving the page
     * puts the search away, and the one just used leads the recent ones.
     */
    void emojiTabSearchesEmoji()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.setDataDir(QStringLiteral(PRE_DATA_DIR));
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        Pre::KeyboardView view;
        view.setControllerObject(&c);
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        auto tapAt = [&](const QPointF &at) { view.pointerDown(1, at.x(), at.y()); view.pointerUp(1, at.x(), at.y()); };
        auto key = [&](const std::function<bool(const Pre::Key &)> &is) {
            for (const auto &z : view.m_zones)
                if (z.slot.drawn && is(*z.slot.key)) return z.rect.center();
            return QPointF(-1, -1);
        };

        view.show(Pre::KeyboardView::Page::Emoji);
        QCOMPARE(view.m_emoji.tab(), Pre::EmojiPanel::Tab::Emoji);
        tapAt(view.m_emoji.searchRect().center());
        QVERIFY(view.m_searching);
        QCOMPARE(view.m_searchTab, Pre::EmojiPanel::Tab::Emoji);
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Letters);
        for (const QChar ch : QStringLiteral("cat")) {
            const QPointF at = key([&](const Pre::Key &k) { return k.kind == Pre::Kind::Char && k.text == QString(ch); });
            QVERIFY2(at.x() >= 0, qPrintable(QString(ch)));
            tapAt(at);
        }
        QCOMPARE(view.m_searchText, QStringLiteral("cat"));
        QVERIFY(!rec.calls.join(QLatin1Char(',')).contains(QStringLiteral("press c")));
        tapAt(key([](const Pre::Key &k) { return k.kind == Pre::Kind::Return; }));
        QVERIFY(!view.m_searching);
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Emoji);
        QCOMPARE(view.m_emoji.emojiQuery(), QStringLiteral("cat"));
        QCOMPARE(view.m_emoji.currentCategory(), -1);
        // The first one found, as the bar would offer it.
        const Pre::EmojiPanel &e = view.m_emoji;
        rec.calls.clear();
        tapAt(QPointF(e.m_grid.left() + e.m_cell / 2, e.m_grid.top() + e.cellHeight() / 2));
        QVERIFY2(rec.calls.join(QLatin1Char(',')).contains(QStringLiteral("🐱")), qPrintable(rec.calls.join(QLatin1Char(','))));
        QCOMPARE(c.recentEmoji().value(0), QStringLiteral("🐱"));
        // Its x puts the search away: every category again.
        const QRectF x = e.clearRect();
        tapAt(x.center());
        QVERIFY(view.m_emoji.emojiQuery().isEmpty());
        QVERIFY(view.m_emoji.currentCategory() >= 0);
        // Searched again, then the page left and opened: no search, 🐱 the first recent one.
        view.m_emoji.searched(Pre::EmojiPanel::Tab::Emoji, QStringLiteral("qqzzx"));
        QCOMPARE(view.m_emoji.emojiQuery(), QStringLiteral("qqzzx"));
        QVERIFY(view.m_emoji.m_found.value(0).emoji.isEmpty());
        view.show(Pre::KeyboardView::Page::Letters);
        view.show(Pre::KeyboardView::Page::Emoji);
        QVERIFY(view.m_emoji.emojiQuery().isEmpty());
        QCOMPARE(view.m_emoji.m_categories.value(0).emoji.value(0), QStringLiteral("🐱"));
    }

    /*
     * The emoji page asked for from a physical keyboard (the candidate bar's
     * emoji, or the Q25's Sym): the keys come back on the emoji page, not the
     * letters, and stay there through the panel being shown again. Its ABC
     * goes back to the physical keyboard; asked for any other way, ABC is the
     * letters as ever.
     */
    void emojiFromHardwareKeyboard()
    {
        Recorder rec;
        Pre::Bridge b = rec.bridge();
        b.collapse = [&rec] { rec.calls << QStringLiteral("collapse"); };
        Pre::Controller c;
        c.setBridge(b);
        // No buzz among the calls.
        c.setPrefs(QJsonObject{ { QStringLiteral("vibrate"), false } });
        c.setDataDir(QStringLiteral(PRE_DATA_DIR));
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        auto tapAt = [&](const QPointF &at) { view.pointerDown(1, at.x(), at.y()); view.pointerUp(1, at.x(), at.y()); };
        auto tapAbc = [&] { tapAt(view.m_emoji.abcRect().center()); };
        // Drawn, as the panel draws it: ABC, or the hide key in its place. PRE_SHOTS=<dir> keeps the picture.
        auto paint = [&](const QString &what) {
            QImage img(int(view.width()), int(view.height()), QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::black);
            QPainter p(&img);
            view.paint(&p);
            p.end();
            const QString dir = qEnvironmentVariable("PRE_SHOTS");
            if (!dir.isEmpty()) img.save(QStringLiteral("%1/emoji-%2.png").arg(dir, what));
            return view.m_emoji.m_hideKey;
        };

        // Asked for while the keys are away: no view yet.
        c.openEmojiFromHardware();
        QVERIFY(c.hardwareKeys());
        // The keys come back, and the framework shows the panel again.
        view.setControllerObject(&c);
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Emoji);
        c.startInput();
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Emoji);
        QVERIFY(paint(QStringLiteral("hardware")));

        // ABC, now the hide key: back to the physical keyboard, not the letters.
        rec.calls.clear();
        tapAbc();
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("collapse") });
        QVERIFY(!c.hardwareKeys());
        // Which takes the keys away.
        view.setControllerObject(nullptr);

        // Asked for again, then the keys put away some other way: next time
        // they come up it is for the letters.
        c.openEmojiFromHardware();
        view.setControllerObject(&c);
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Emoji);
        view.setControllerObject(nullptr);
        QVERIFY(!c.hardwareKeys());
        view.setControllerObject(&c);
        c.startInput();
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Letters);

        // From the keys' own emoji key, ABC is the letters and nothing else.
        view.show(Pre::KeyboardView::Page::Emoji);
        QVERIFY(!paint(QStringLiteral("keys")));
        rec.calls.clear();
        tapAbc();
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Letters);
        QVERIFY(!rec.calls.contains(QStringLiteral("collapse")));

        // Already on screen when asked for: straight to the page.
        c.openEmojiFromHardware();
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Emoji);
        view.setControllerObject(nullptr);

        // Sym on the physical keyboard: the symbols page, for what its keys do not print.
        auto symKey = [&] {
            for (const auto &z : view.m_zones)
                if (z.slot.drawn && z.slot.key->kind == Pre::Kind::Sym) return z.rect.center();
            return QPointF(-1, -1);
        };
        QVERIFY(c.openSymbolsFromHardware());
        view.setControllerObject(&c);
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Symbols);
        c.startInput();
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Symbols);
        paint(QStringLiteral("symbols"));
        // Its ABC, the hide key: back to the physical keyboard.
        rec.calls.clear();
        QVERIFY(symKey().x() >= 0);
        tapAt(symKey());
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("collapse") });
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Symbols);
        QVERIFY(!c.hardwareKeys());
        view.setControllerObject(nullptr);

        // Sym again while the page is up puts the keys away, and says not to bring them back.
        QVERIFY(c.openSymbolsFromHardware());
        view.setControllerObject(&c);
        rec.calls.clear();
        QVERIFY(!c.openSymbolsFromHardware());
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("collapse") });
        view.setControllerObject(nullptr);

        // From the symbols on to the emoji: its ABC is the hide key as well.
        QVERIFY(c.openSymbolsFromHardware());
        view.setControllerObject(&c);
        view.show(Pre::KeyboardView::Page::Emoji);
        QVERIFY(paint(QStringLiteral("symbols-emoji")));
        rec.calls.clear();
        tapAbc();
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("collapse") });
        view.setControllerObject(nullptr);

        // The keys' own Sym, nothing asked for from outside: ABC is the letters.
        view.setControllerObject(&c);
        c.startInput();
        tapAt(symKey());
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Symbols);
        rec.calls.clear();
        tapAt(symKey());
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Letters);
        QVERIFY(!rec.calls.contains(QStringLiteral("collapse")));
    }

    /*
     * A page asked for from a physical keyboard goes with the field it was
     * asked for in: the next one has the physical keys alone. A field that
     * loses the focus for a moment keeps it, and so do keys that are up for
     * any other reason.
     */
    void hardwarePageGoesWithItsField()
    {
        Recorder rec;
        Pre::Bridge b = rec.bridge();
        b.collapse = [&rec] { rec.calls << QStringLiteral("collapse"); };
        Pre::Controller c;
        c.setBridge(b);
        c.setDataDir(QStringLiteral(PRE_DATA_DIR));
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        const auto collapses = [&rec] { return rec.calls.count(QStringLiteral("collapse")); };

        for (const bool emoji : { false, true }) {
            rec.calls.clear();
            c.startInput();
            if (emoji) c.openEmojiFromHardware();
            else QVERIFY(c.openSymbolsFromHardware());
            view.setControllerObject(&c);

            // The focus gone and straight back: the page stays.
            c.finishInput();
            c.startInput();
            QTest::qWait(500);
            QCOMPARE(collapses(), 0);
            QVERIFY(c.hardwareKeys());
            QCOMPARE(view.m_page, emoji ? Pre::KeyboardView::Page::Emoji : Pre::KeyboardView::Page::Symbols);

            // The field left: the keys go, once.
            c.finishInput();
            QTRY_COMPARE(collapses(), 1);
            QVERIFY(!c.hardwareKeys());
            view.setControllerObject(nullptr);
        }

        // Keys that are up for typing on are not put away.
        rec.calls.clear();
        view.setControllerObject(&c);
        c.startInput();
        c.finishInput();
        QTest::qWait(500);
        QCOMPARE(collapses(), 0);
    }

    /*
     * Emoji suggestions on: the word being typed, or swiped, has its emoji in
     * the bar's right-hand place; tapping it puts the emoji in for the word,
     * as it is whatever shift says, and it is a recent emoji. Not for the next
     * words, nor with the setting off.
     */
    void emojiSuggestionsInTheBar()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        c.setDataDir(QStringLiteral(PRE_DATA_DIR));
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        const QString pizza = QStringLiteral("🍕");
        c.setCandidates(QStringLiteral("pizza"), QString(), { QStringLiteral("pizza"), QStringLiteral("pizzas") });
        QCOMPARE(c.m_bar, (QStringList{ QStringLiteral("pizzas"), QStringLiteral("pizza"), QString() }));
        c.setPrefs(QJsonObject{ { QStringLiteral("emojiSuggestions"), true } });
        c.setCandidates(QStringLiteral("pizza"), QString(), { QStringLiteral("pizza"), QStringLiteral("pizzas") });
        QCOMPARE(c.m_bar, (QStringList{ QStringLiteral("pizzas"), QStringLiteral("pizza"), pizza }));
        c.onPick(2, Pre::KeyboardView::CAPS_ALL);
        QCOMPARE(rec.calls.value(rec.calls.size() - 2), QStringLiteral("pick ") + pizza);
        QCOMPARE(Pre::Settings::recentEmoji(rec.saved).value(0), pizza);
        // The correction's emoji, the one space would put in.
        c.setCandidates(QStringLiteral("piza"), QStringLiteral("pizza"), { QStringLiteral("pizza") });
        QCOMPARE(c.m_bar, (QStringList{ QStringLiteral("piza"), QStringLiteral("pizza"), pizza }));
        // Picking a word is as before.
        rec.calls.clear();
        c.onPick(1, Pre::KeyboardView::CAPS_FIRST);
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("pick Pizza") });
        // None for a word without one.
        c.setCandidates(QStringLiteral("the"), QString(), { QStringLiteral("the"), QStringLiteral("then") });
        QCOMPARE(c.m_bar.value(2), QString());
        // Nor for the words that might come next.
        Pre::Bridge b = rec.bridge();
        b.before = [](int) { return QStringLiteral("I like "); };
        b.nextWords = [](const QString &) { return QStringList{ QStringLiteral("pizza"), QStringLiteral("it") }; };
        c.setBridge(b);
        c.setCandidates(QString(), QString(), {});
        QCOMPARE(c.m_bar.value(1), QStringLiteral("pizza"));
        QCOMPARE(c.m_bar.value(2), QString());
        // A language without them (Chinese).
        c.setKeyboardState(true, false, { QStringLiteral("zh") }, QStringLiteral("zh"));
        c.setCandidates(QStringLiteral("pizza"), QString(), { QStringLiteral("pizza") });
        QCOMPARE(c.m_bar.value(2), QString());
        // The bar is up for them with suggestions off; not in a field without words.
        c.setKeyboardState(false, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.setCandidates(QStringLiteral("pizza"), QString(), {});
        QCOMPARE(c.m_bar, (QStringList{ QString(), QStringLiteral("pizza"), pizza }));
        c.setWordsAllowed(false);
        QCOMPARE(c.m_bar, (QStringList{ QString(), QString(), QString() }));
    }

    /*
     * With prediction and the spelling checker both off, the word engine is
     * off and letters go straight into the field: no word is being typed. The
     * word the cursor is at the end of has its emoji all the same, and
     * tapping it puts the emoji in place of the word in the field. Not in a
     * field that takes no suggestions (a password, a number), nor with the
     * setting off.
     */
    void emojiSuggestionsWithoutTheWordEngine()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        bool wanted = true, prose = true;
        Pre::Bridge b = field.bridge(rec);
        b.wordsWanted = [&] { return wanted; };
        b.prose = [&] { return prose; };
        c.setBridge(b);
        c.setDataDir(QStringLiteral(PRE_DATA_DIR));
        c.setKeyboardState(false, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.setWordsAllowed(false);
        const QString pizza = QStringLiteral("🍕");
        const QStringList none{ QString(), QString(), QString() };
        field.set(QStringLiteral("I like pizza"));
        c.update();
        QCOMPARE(c.m_bar, none);
        c.setPrefs(QJsonObject{ { QStringLiteral("emojiSuggestions"), true } });
        c.update();
        QCOMPARE(c.m_bar, (QStringList{ QString(), QStringLiteral("pizza"), pizza }));
        // Typed on: the bar follows the field.
        c.onText(QStringLiteral("s"));
        c.update();
        QCOMPARE(field.text, QStringLiteral("I like pizzas"));
        QCOMPARE(c.m_bar, (QStringList{ QString(), QStringLiteral("pizzas"), pizza }));
        c.onPick(2, Pre::KeyboardView::CAPS_ALL);
        QCOMPARE(field.text, QStringLiteral("I like ") + pizza + QLatin1Char(' '));
        QCOMPARE(Pre::Settings::recentEmoji(rec.saved).value(0), pizza);
        QCOMPARE(c.m_bar, none);
        // The word itself: it stays, with a space.
        field.set(QStringLiteral("pizza"));
        c.update();
        c.onPick(1, Pre::KeyboardView::CAPS_ALL);
        QCOMPARE(field.text, QStringLiteral("pizza "));
        // Not when the word in the field is no longer the one the bar was for.
        field.set(QStringLiteral("pizza"));
        c.update();
        field.set(QStringLiteral("pizza x"));
        c.onPick(2, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(field.text, QStringLiteral("pizza x"));
        field.set(QStringLiteral("pizza"));
        c.update();
        field.cursor = 3;
        c.onPick(2, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(field.text, QStringLiteral("pizza"));
        // Nor for a word the cursor is inside, nor for none, nor a word without one.
        field.set(QStringLiteral("pizza"), 3);
        c.update();
        QCOMPARE(c.m_bar, none);
        field.set(QStringLiteral("pizza "));
        c.update();
        QCOMPARE(c.m_bar, none);
        field.set(QStringLiteral("the"));
        c.update();
        QCOMPARE(c.m_bar, none);
        // A password or a field that declines suggestions; a number field; a field not for prose.
        field.set(QStringLiteral("pizza"));
        wanted = false;
        c.update();
        QCOMPARE(c.m_bar, none);
        wanted = true;
        c.setDigits(QStringLiteral("0123456789"));
        c.update();
        QCOMPARE(c.m_bar, none);
        c.setDigits(QString());
        prose = false;
        c.update();
        QCOMPARE(c.m_bar, none);
        prose = true;
        c.update();
        QCOMPARE(c.m_bar.value(2), pizza);
        c.setPrefs(QJsonObject{ { QStringLiteral("emojiSuggestions"), false } });
        c.update();
        QCOMPARE(c.m_bar, none);
        // With the word engine on, it is the word being typed that has one, as before.
        c.setPrefs(QJsonObject{ { QStringLiteral("emojiSuggestions"), true } });
        c.setWordsAllowed(true);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.update();
        QCOMPARE(c.m_bar.value(2), QString());
    }

    /*
     * A word tapped in the text: the bar offers what else it might be, the
     * likeliest in the middle, and tapping one puts it in its place, with the
     * capital the word had. The cursor inside a word offers them too; just
     * after a word the keyboard typed, it doesn't.
     */
    void fixATappedWord()
    {
        Recorder rec;
        Field field;
        qint64 clock = 10000;
        QStringList asked;
        Pre::Bridge b = field.bridge(rec);
        b.alternatives = [&](const QString &w, const QString &left) {
            asked << left + QLatin1Char('|') + w;
            return QStringList{ QStringLiteral("ball"), QStringLiteral("bell"), QStringLiteral("bill"),
                                QStringLiteral("bull"), QStringLiteral("belt") };
        };
        Pre::Controller c;
        c.setClock([&] { return clock; });
        c.setBridge(b);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        field.set(QStringLiteral("I saw a bell here"), 12);
        c.update();
        QCOMPARE(c.m_bar, (QStringList{ QStringLiteral("bill"), QStringLiteral("ball"), QStringLiteral("bull") }));
        QCOMPARE(asked, QStringList{ QStringLiteral("I saw a |bell") });
        QCOMPARE(c.m_candidates.size(), 3);
        c.update();
        QCOMPARE(asked.size(), 1); // asked once for the same word
        c.onPick(1, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls.last(), QStringLiteral("replace 4 0 ball"));
        QCOMPARE(field.text, QStringLiteral("I saw a ball here"));
        // Still the word to fix: its others now.
        c.update();
        QCOMPARE(c.m_bar.value(1), QStringLiteral("bell"));

        // A capital stays; the cursor in the middle of the word.
        clock += 1000;
        field.set(QStringLiteral("Bell rang"), 2);
        c.update();
        QCOMPARE(c.m_bar.value(1), QStringLiteral("Ball"));
        c.onPick(0, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls.last(), QStringLiteral("replace 2 2 Bill"));
        QCOMPARE(field.text, QStringLiteral("Bill rang"));
        QCOMPARE(field.cursor, 4);

        // The word changed under it: nothing replaced.
        clock += 1000;
        field.set(QStringLiteral("a bell"), 6);
        c.update();
        QCOMPARE(c.m_bar.value(1), QStringLiteral("ball"));
        field.set(QStringLiteral("a belly"), 7);
        rec.calls.clear();
        c.onPick(1, Pre::KeyboardView::CAPS_NONE);
        QVERIFY(rec.calls.isEmpty());

        // Just after a word the keyboard typed: not tapped, no fixes.
        clock += 1000;
        field.set(QStringLiteral("the bell"), 0);
        c.update();
        c.key(QStringLiteral("x"));
        field.set(QStringLiteral("the bell"));
        clock += 50;
        c.update();
        QCOMPARE(c.m_bar, (QStringList{ QString(), QString(), QString() }));
        // Inside one, though, yes.
        field.set(QStringLiteral("the bell"), 6);
        clock += 50;
        c.update();
        QCOMPARE(c.m_bar.value(1), QStringLiteral("ball"));

        // Not part of an address, a link, a tag or a number; not a word that runs on past what was asked.
        for (const QString &t : { QStringLiteral("me@bell"), QStringLiteral("bell@me"), QStringLiteral("a.bell"),
                                  QStringLiteral("#bell"), QStringLiteral("3rd"), QStringLiteral("bell3"),
                                  QString(70, QLatin1Char('b')) }) {
            clock += 1000;
            field.set(t, int(t.size()) - 1);
            c.update();
            QVERIFY2(c.m_bar.value(1).isEmpty(), qPrintable(t));
        }
        // Not with suggestions off, nor outside prose.
        clock += 1000;
        field.set(QStringLiteral("a bell"), 4);
        c.setKeyboardState(false, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.update();
        QVERIFY(c.m_candidates.isEmpty());
    }

    // Typing over the word tapped: the bar is the typed word's, and a pick is a pick.
    void typingOverATappedWord()
    {
        Recorder rec;
        Field field;
        Pre::Bridge b = field.bridge(rec);
        b.alternatives = [](const QString &, const QString &) { return QStringList{ QStringLiteral("ball") }; };
        Pre::Controller c;
        c.setClock([] { return qint64(10000); });
        c.setBridge(b);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        field.set(QStringLiteral("a bell"));
        c.update();
        QCOMPARE(c.m_bar.value(1), QStringLiteral("ball"));
        c.setCandidates(QStringLiteral("x"), QString(), { QStringLiteral("x"), QStringLiteral("xi") });
        rec.calls.clear();
        c.onPick(1, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("pick x") });
    }

    void wordAround()
    {
        int b = -1, a = -1;
        QCOMPARE(Pre::Controller::wordAround(QStringLiteral("say don"), QStringLiteral("'t go"), &b, &a),
                 QStringLiteral("don't"));
        QCOMPARE(b, 3);
        QCOMPARE(a, 2);
        QCOMPARE(Pre::Controller::wordAround(QStringLiteral("'quote"), QStringLiteral("' x"), &b, &a),
                 QStringLiteral("quote"));
        QCOMPARE(Pre::Controller::wordAround(QStringLiteral("a "), QStringLiteral(" b"), &b, &a), QString());
        QCOMPARE(b, 0);
        QCOMPARE(a, 0);
        QCOMPARE(Pre::Controller::wordAround(QStringLiteral("caf\u00e9"), QString(), &b, &a), QStringLiteral("caf\u00e9"));
        QCOMPARE(Pre::Controller::wordAround(QStringLiteral("x-ray"), QString(), &b, &a), QString());
        QCOMPARE(Pre::Controller::wordAround(QStringLiteral("bell"), QStringLiteral("/x"), &b, &a), QString());
    }

    /*
     * The very next backspace after an autocorrection puts back what was
     * typed, with what finished the word; after a period it first takes the
     * period's space. Anything typed in between, and it is a backspace again.
     * With vibration on, a correction buzzes.
     */
    void backspaceUndoesACorrection()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        field.onKey = [&](const QString &k) {
            if ((k == QLatin1String(" ") || k == QLatin1String(".")) && field.text.endsWith(QStringLiteral("teh") + k)) {
                field.text.replace(field.text.size() - 4, 3, QStringLiteral("the"));
                c.corrected(QStringLiteral("teh"), QStringLiteral("the"));
            }
        };
        c.setBridge(field.bridge(rec));
        c.setPrefs(QJsonObject{ { QStringLiteral("vibrate"), true } });
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        field.set(QStringLiteral("I teh"));
        c.onText(QStringLiteral(" "));
        QCOMPARE(field.text, QStringLiteral("I the "));
        QVERIFY(rec.calls.contains(QStringLiteral("luna palm://com.palm.vibrate/vibrate {\"period\":0,\"duration\":45}")));
        c.onBackspace(false);
        QCOMPARE(field.text, QStringLiteral("I teh "));
        QCOMPARE(rec.calls.last(), QStringLiteral("replace 4 0 teh "));
        c.onBackspace(false);
        QCOMPARE(field.text, QStringLiteral("I teh"));

        // The letters page's backspace, down and up: the same, a letter at a time after.
        const auto tap = [&] { c.onBackspaceHeld(true); c.onBackspaceHeld(false, true); };
        field.set(QStringLiteral("I teh"));
        c.onText(QStringLiteral(" "));
        QCOMPARE(field.text, QStringLiteral("I the "));
        tap();
        QCOMPARE(field.text, QStringLiteral("I teh "));
        tap();
        QCOMPARE(field.text, QStringLiteral("I teh"));

        // An app that tells of the correction half a second late: still to be undone.
        qint64 clock = 10000;
        c.setClock([&] { return clock; });
        c.update();
        field.set(QStringLiteral("I teh"));
        c.onText(QStringLiteral(" "));
        clock += 2 * Pre::Controller::OWN_EDIT_MS;
        c.update();
        tap();
        QCOMPARE(field.text, QStringLiteral("I teh "));
        // But not once the owner has tapped elsewhere.
        field.set(QStringLiteral("I teh"));
        c.onText(QStringLiteral(" "));
        clock += 2 * Pre::Controller::OWN_EDIT_MS;
        field.cursor = 1;
        c.update();
        field.cursor = int(field.text.size());
        c.update();
        tap();
        QCOMPARE(field.text, QStringLiteral("I the"));

        // A period, and its own space.
        field.set(QStringLiteral("I teh"));
        c.onText(QStringLiteral("."));
        QCOMPARE(field.text, QStringLiteral("I the. "));
        c.onBackspace(false);
        QCOMPARE(field.text, QStringLiteral("I the."));
        c.onBackspace(false);
        QCOMPARE(field.text, QStringLiteral("I teh."));

        // Something typed in between.
        field.set(QStringLiteral("I teh"));
        c.onText(QStringLiteral(" "));
        c.onText(QStringLiteral("x"));
        c.onBackspace(false);
        c.onBackspace(false);
        QCOMPARE(field.text, QStringLiteral("I the"));
        // Or Return.
        field.set(QStringLiteral("I teh"));
        c.onText(QStringLiteral(" "));
        c.onEnter();
        c.onBackspace(false);
        QCOMPARE(field.text, QStringLiteral("I the "));
        // The text no longer ending in it (the application changed it).
        field.set(QStringLiteral("I teh"));
        c.onText(QStringLiteral(" "));
        field.set(QStringLiteral("I then "));
        c.onBackspace(false);
        QCOMPARE(field.text, QStringLiteral("I then"));
        // Part of a longer word: "atthe " was never this correction.
        field.set(QStringLiteral("I teh"));
        c.onText(QStringLiteral(" "));
        field.set(QStringLiteral("I atthe "));
        c.onBackspace(false);
        QCOMPARE(field.text, QStringLiteral("I atthe"));
    }

    /*
     * Something copied while the keys are up is offered in the bar straight
     * away; once pasted, not again, till something new is copied.
     */
    void pasteOfferedWhenCopied()
    {
        QClipboard *cb = QGuiApplication::clipboard();
        cb->clear();
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        c.setView(&view);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.startInput();
        QVERIFY(!view.pasteOffered());
        cb->setText(QStringLiteral("copied"));
        QTRY_VERIFY(view.pasteOffered());
        c.onPaste();
        QVERIFY(rec.calls.contains(QStringLiteral("commit copied")));
        QVERIFY(!view.pasteOffered());
        c.update();
        QVERIFY(!view.pasteOffered());
        cb->setText(QStringLiteral("again"));
        QTRY_VERIFY(view.pasteOffered());
        cb->clear();
    }

    void wordsAreAddedToLuneOSsDictionary()
    {
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        QVERIFY(c.canAdd(QStringLiteral("LuneOS")));
        QVERIFY(!c.canAdd(QString()));
        // Unknown: it can be added, not deleted.
        QVERIFY(!c.canRemove(QStringLiteral("LuneOS")));
        c.onAddWord(QStringLiteral("LuneOS"));
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("add LuneOS") });
        rec.unknown = false;
        QVERIFY(!c.canAdd(QStringLiteral("the")));
    }

    // --- Through the event handler to the editor ----------------------------------------------

    // EditorOptions: the first repeat after 350ms, then one every 120ms.
    void backspaceThroughTheEditor()
    {
        CountingEditor editor;
        Logic::EventHandler handler;
        QObject::connect(&handler, &Logic::EventHandler::keyPressed, &editor, &AbstractTextEditor::onKeyPressed);
        QObject::connect(&handler, &Logic::EventHandler::keyReleased, &editor, &AbstractTextEditor::onKeyReleased);
        Pre::Bridge b;
        b.press = [&](const QString &l, const QString &a) { handler.onKeyPressed(l, a); };
        b.release = [&](const QString &l, const QString &a) { handler.onKeyReleased(l, a); };
        b.cancelRepeat = [&] { editor.cancelRepeat(); };
        Pre::Controller c;
        c.setBridge(b);

        // A tap: one.
        c.onBackspaceHeld(true);
        c.onBackspaceHeld(false, true);
        QTest::qWait(600);
        QCOMPARE(editor.backspaces, 1);

        // Held: the editor repeats it, and stops when it comes up.
        c.onBackspaceHeld(true);
        QTest::qWait(700);
        QVERIFY2(editor.backspaces >= 3, qPrintable(QString::number(editor.backspaces)));
        c.onBackspaceHeld(false, true);
        const int up = editor.backspaces;
        QTest::qWait(600);
        QCOMPARE(editor.backspaces, up);

        // Taken away before it repeated: nothing.
        c.onBackspaceHeld(true);
        QTest::qWait(100);
        c.onBackspaceHeld(false, false);
        QTest::qWait(600);
        QCOMPARE(editor.backspaces, up);

        // Straight after a correction: a tap puts back what was typed and
        // deletes nothing; held on, it deletes till it comes up.
        QString text = QStringLiteral("the ");
        b.before = [&](int n) { return text.right(n); };
        b.replace = [&](int before, int, const QString &t) { text = text.chopped(before) + t; };
        c.setBridge(b);
        c.corrected(QStringLiteral("teh"), QStringLiteral("the"));
        c.onBackspaceHeld(true);
        c.onBackspaceHeld(false, true);
        QCOMPARE(text, QStringLiteral("teh "));
        QTest::qWait(600);
        QCOMPARE(editor.backspaces, up);
        text = QStringLiteral("the ");
        c.corrected(QStringLiteral("teh"), QStringLiteral("the"));
        c.onBackspaceHeld(true);
        QTest::qWait(700);
        QVERIFY(editor.backspaces > up);
        c.onBackspaceHeld(false, true);
        const int held = editor.backspaces;
        QTest::qWait(600);
        QCOMPARE(editor.backspaces, held);

        // Two taps through onBackspace (the emoji page's backspace): two.
        c.onBackspace(false);
        c.onBackspace(false);
        QCOMPARE(editor.backspaces, held + 2);
    }

    void barFollowsALanguageSwitch()
    {
        auto *words = new TwoWords;
        CountingEditor editor(words);
        words->setEnabled(true);
        editor.setPreeditEnabled(true);
        Logic::EventHandler handler;
        QObject::connect(&handler, &Logic::EventHandler::keyPressed, &editor, &AbstractTextEditor::onKeyPressed);
        QObject::connect(&handler, &Logic::EventHandler::keyReleased, &editor, &AbstractTextEditor::onKeyReleased);
        QStringList firsts;
        QObject::connect(&editor, &AbstractTextEditor::wordCandidatesChanged,
                         [&](const WordCandidateList &l) { firsts << (l.isEmpty() ? QString() : l.first().word()); });

        handler.onKeyPressed(QStringLiteral("p"), QString());
        handler.onKeyReleased(QStringLiteral("p"), QString());
        QCOMPARE(firsts.last(), QStringLiteral("pa"));

        // The word engine has the new language: the bar is asked again.
        words->first = QStringLiteral("po");
        editor.refreshCandidates();
        QCOMPARE(firsts.last(), QStringLiteral("po"));
        QCOMPARE(editor.text()->preedit(), QStringLiteral("p"));

        // Nothing typed: nothing stays up.
        handler.onKeyPressed(QString(), QStringLiteral("backspace"));
        handler.onKeyReleased(QString(), QStringLiteral("backspace"));
        editor.refreshCandidates();
        QCOMPARE(firsts.last(), QString());
    }

    void barEmptiesWhenTheWordIsBackspacedAway()
    {
        auto *words = new TwoWords;
        CountingEditor editor(words);
        words->setEnabled(true);
        editor.setPreeditEnabled(true);
        Logic::EventHandler handler;
        QObject::connect(&handler, &Logic::EventHandler::keyPressed, &editor, &AbstractTextEditor::onKeyPressed);
        QObject::connect(&handler, &Logic::EventHandler::keyReleased, &editor, &AbstractTextEditor::onKeyReleased);
        QList<int> sizes;
        QObject::connect(&editor, &AbstractTextEditor::wordCandidatesChanged,
                         [&](const WordCandidateList &l) { sizes << int(l.size()); });

        handler.onKeyPressed(QStringLiteral("p"), QString());
        handler.onKeyReleased(QStringLiteral("p"), QString());
        QCOMPARE(editor.text()->preedit(), QStringLiteral("p"));
        QVERIFY(!sizes.isEmpty());
        QCOMPARE(sizes.last(), 2);

        handler.onKeyPressed(QString(), QStringLiteral("backspace"));
        handler.onKeyReleased(QString(), QStringLiteral("backspace"));
        QCOMPARE(editor.text()->preedit(), QString());
        QCOMPARE(sizes.last(), 0);
    }

    // --- Swipe to type ----------------------------------------------------------------------------

    /*
     * A finger drawn through a word's keys, on a language's own keys, is that
     * word: Latin, Cyrillic, Hebrew and Arabic letters, and a letter with no
     * key of its own (ß, ê, a final ם, أ) on the key it is made from. The
     * other words are close calls on purpose: the same first and last letter,
     * as common.
     */
    void swipeSpellsWordsOnAnyKeys_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QStringList>("words");
        QTest::newRow("en") << "en" << QStringList{ "hello", "help", "hold", "keyboard", "people", "purple", "would", "world", "together", "the", "there" };
        QTest::newRow("de") << "de" << QStringList{ "straße", "strand", "stunde", "danke", "decke", "zeit", "zieht" };
        QTest::newRow("fr") << "fr" << QStringList{ "être", "entre", "merci", "maison", "matin" };
        QTest::newRow("ru") << "ru" << QStringList{ "привет", "пират", "спасибо", "свобода", "хорошо", "хотя" };
        QTest::newRow("uk") << "uk" << QStringList{ "дякую", "добре", "їжа", "людина" };
        QTest::newRow("he") << "he" << QStringList{ "שלום", "שמים", "תודה", "תורה", "ילד" };
        QTest::newRow("ar") << "ar" << QStringList{ "مرحبا", "مكتبة", "شكرا", "شجرة", "أنا", "كتاب" };
    }

    void swipeSpellsWordsOnAnyKeys()
    {
        QFETCH(QString, language);
        QFETCH(QStringList, words);
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(language), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.show(Pre::KeyboardView::Page::Letters);
        Pre::SwipeDecoder::Layout layout;
        QVERIFY(view.swipeLayout(layout));
        QVector<QPair<QString, int>> entries;
        for (const QString &w : words) entries.append({ w, 12 });
        Pre::SwipeDecoder decoder(entries);
        for (const QString &w : words) {
            const QVector<QPointF> path = swipePath(layout, w, 0, 1);
            QVERIFY2(!path.isEmpty(), qPrintable(w + QStringLiteral(": a letter with no key")));
            QVector<float> xs, ys;
            for (const QPointF &p : path) { xs << float(p.x()); ys << float(p.y()); }
            const QStringList found = decoder.decode(xs, ys, layout, 4);
            QVERIFY2(!found.isEmpty() && found.first() == w,
                     qPrintable(QStringLiteral("%1: %2").arg(w, found.join(QLatin1Char(' ')))));
        }
    }

    //! Words given twice count once, at the higher score; a word added later is swiped, one taken out is not.
    void swipeWordsAreAddedAndTakenOut()
    {
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        Pre::SwipeDecoder::Layout layout;
        QVERIFY(view.swipeLayout(layout));
        auto decode = [&](Pre::SwipeDecoder &d, const QString &w) {
            QVector<float> xs, ys;
            for (const QPointF &p : swipePath(layout, w, 0, 1)) { xs << float(p.x()); ys << float(p.y()); }
            return d.decode(xs, ys, layout, 4);
        };
        Pre::SwipeDecoder d({ { QStringLiteral("hello"), 6 }, { QStringLiteral("hello"), 20 }, { QStringLiteral("hullo"), 12 },
                              { QStringLiteral("x"), 20 }, { QStringLiteral("rare"), 2 }, { QStringLiteral("a1b"), 20 } });
        QCOMPARE(d.size(), 2);
        QCOMPARE(decode(d, QStringLiteral("hello")).value(0), QStringLiteral("hello"));
        QVERIFY(decode(d, QStringLiteral("luneos")).isEmpty() || !decode(d, QStringLiteral("luneos")).contains(QStringLiteral("luneos")));
        d.add(QStringLiteral("luneos"), 14);
        QCOMPARE(decode(d, QStringLiteral("luneos")).value(0), QStringLiteral("luneos"));
        d.remove(QStringLiteral("luneos"));
        QVERIFY(!decode(d, QStringLiteral("luneos")).contains(QStringLiteral("luneos")));
        // Only a learned word goes with remove(); forget() takes any.
        d.remove(QStringLiteral("hello"));
        QVERIFY(decode(d, QStringLiteral("hello")).contains(QStringLiteral("hello")));
        d.forget(QStringLiteral("hello"));
        QVERIFY(!decode(d, QStringLiteral("hello")).contains(QStringLiteral("hello")));
    }

    void swipeWordsComeFromTheWordEngine()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        writePresage(dir.filePath(QStringLiteral("lib/en/database_en.db")),
                     { { QStringLiteral("the"), 400 }, { QStringLiteral("hello"), 3 }, { QStringLiteral("—"), 50 } });
        writeFile(dir.filePath(QStringLiteral("dict/en_US.dic")),
                  "5\nhello/MS\nworld/S\tpo:noun\nParis/M\nNASA\nand\\/or/X\n");
        writeFile(dir.filePath(QStringLiteral("dict/en_US.aff")), "SET UTF-8\n");
        writeFile(dir.filePath(QStringLiteral("dict/nb.dic")), "0\n");

        const auto presage = Pre::SwipeWords::fromPresage(dir.filePath(QStringLiteral("lib/en/database_en.db")));
        QHash<QString, int> p(presage.begin(), presage.end());
        QCOMPARE(p.value(QStringLiteral("the")), 25);
        QVERIFY(p.value(QStringLiteral("hello")) > Pre::SwipeWords::HUNSPELL_SCORE);
        QVERIFY(p.value(QStringLiteral("hello")) < 25);

        QCOMPARE(Pre::SwipeWords::hunspellFile(QStringLiteral("en"), dir.filePath(QStringLiteral("dict"))),
                 dir.filePath(QStringLiteral("dict/en_US.dic")));
        // The country's spelling: British outside the US, when it is there.
        writeFile(dir.filePath(QStringLiteral("dict/en_GB.dic")), "1\ncolour\n");
        writeFile(dir.filePath(QStringLiteral("dict/en_AU.dic")), "1\ncolour\n");
        QCOMPARE(Pre::SwipeWords::hunspellFile(QStringLiteral("en"), dir.filePath(QStringLiteral("dict")),
                                               QStringLiteral("nl")),
                 dir.filePath(QStringLiteral("dict/en_GB.dic")));
        QCOMPARE(Pre::SwipeWords::hunspellFile(QStringLiteral("en"), dir.filePath(QStringLiteral("dict")),
                                               QStringLiteral("us")),
                 dir.filePath(QStringLiteral("dict/en_US.dic")));
        QCOMPARE(Pre::SwipeWords::hunspellFile(QStringLiteral("en"), dir.filePath(QStringLiteral("dict"))),
                 dir.filePath(QStringLiteral("dict/en_US.dic")));
        QFile::remove(dir.filePath(QStringLiteral("dict/en_GB.dic")));
        QFile::remove(dir.filePath(QStringLiteral("dict/en_AU.dic")));
        // Norwegian's keyboard is "no", its dictionary Bokmål's.
        QCOMPARE(Pre::SwipeWords::hunspellFile(QStringLiteral("no"), dir.filePath(QStringLiteral("dict"))),
                 dir.filePath(QStringLiteral("dict/nb.dic")));
        QCOMPARE(Pre::SwipeWords::hunspellFile(QStringLiteral("zh"), dir.filePath(QStringLiteral("dict"))), QString());

        const auto hun = Pre::SwipeWords::fromHunspell(dir.filePath(QStringLiteral("dict/en_US.dic")));
        QHash<QString, int> h(hun.begin(), hun.end());
        QCOMPARE(h.value(QStringLiteral("hello")), Pre::SwipeWords::HUNSPELL_SCORE);
        QCOMPARE(h.value(QStringLiteral("world")), Pre::SwipeWords::HUNSPELL_SCORE);
        QCOMPARE(h.value(QStringLiteral("Paris")), Pre::SwipeWords::HUNSPELL_NAME_SCORE);
        QVERIFY(!h.contains(QStringLiteral("NASA")));
        QVERIFY(h.contains(QStringLiteral("and/or")));
        QCOMPARE(h.size(), 4);

        // Both: presage's score wins where both have a word.
        const auto all = Pre::SwipeWords::load(QStringLiteral("en"), dir.filePath(QStringLiteral("lib")),
                                               dir.filePath(QStringLiteral("dict")));
        Pre::SwipeDecoder d(all);
        QCOMPARE(d.size(), 4);   // the, hello, world, Paris (not "—", "and/or")
        QVERIFY(Pre::SwipeWords::load(QStringLiteral("zh"), dir.filePath(QStringLiteral("lib")),
                                      dir.filePath(QStringLiteral("dict"))).isEmpty());
        QVERIFY(Pre::SwipeWords::presageScore(1, 1000) >= 10);
        QCOMPARE(Pre::SwipeWords::presageScore(0, 1000), 0);
    }

    /*
     * Through the controller: swiping is off till the language's words are in;
     * a swiped word stands as the word being typed with the other guesses
     * either side of it in the bar; space or the next swipe puts it in as it
     * is (not autocorrected), a guess from the bar in its place, and a word
     * the cursor is right after gets a space before it. Shift goes with it.
     */
    // The words swiped are spelled as the phone's country spells them, and a
    // change of country while they load leaves the latest country's words.
    void swipeWordsFollowTheCountry()
    {
        QTemporaryDir dir;
        writeFile(dir.filePath(QStringLiteral("dict/en_US.dic")), "2\ncolor\nhello\n");
        writeFile(dir.filePath(QStringLiteral("dict/en_GB.dic")), "2\ncolour\nhello\n");
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        c.setView(&view);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        Pre::SwipeDecoder::Layout layout;
        QVERIFY(view.swipeLayout(layout));
        const auto knows = [&](const QString &w) {
            const QSharedPointer<Pre::SwipeDecoder> d = c.swipeWords();
            if (!d) return false;
            QVector<float> xs, ys;
            for (const QPointF &p : swipePath(layout, w, 0, 1)) { xs << float(p.x()); ys << float(p.y()); }
            return d->decode(xs, ys, layout, 4).contains(w);
        };

        // No country yet: American. The country comes in while those load,
        // and the American words are dropped when they arrive: only the
        // British ones are ever taken in.
        QSignalSpy loaded(&c, &Pre::Controller::swipeWordsLoaded);
        c.setWordDirs(dir.filePath(QStringLiteral("lib")), dir.filePath(QStringLiteral("dict")));
        c.setCountry(QStringLiteral("NL"));
        QTRY_VERIFY_WITH_TIMEOUT(knows(QStringLiteral("colour")), 5000);
        QVERIFY(!knows(QStringLiteral("color")));
        QTest::qWait(300);
        QCOMPARE(loaded.count(), 1);
        QVERIFY(knows(QStringLiteral("colour")));
        QVERIFY(!knows(QStringLiteral("color")));

        // To the US and straight back out: the last country wins.
        c.setCountry(QStringLiteral("us"));
        c.setCountry(QStringLiteral("gb"));
        QTRY_VERIFY_WITH_TIMEOUT(knows(QStringLiteral("colour")), 5000);
        c.setCountry(QStringLiteral("us"));
        QTRY_VERIFY_WITH_TIMEOUT(knows(QStringLiteral("color")), 5000);
        QVERIFY(!knows(QStringLiteral("colour")));
        // The same country again, in other letters, keeps what is loaded.
        const QSharedPointer<Pre::SwipeDecoder> before = c.swipeWords();
        c.setCountry(QStringLiteral("US"));
        QCOMPARE(c.swipeWords(), before);
    }

    /*
     * A word deleted from the dictionary is not swiped either, also once the
     * words are loaded again from the dictionaries (the keyboard restarted,
     * or the language dropped out of the few kept), and when the deletion
     * comes in with the prefs after the words were loaded.
     */
    void deletedWordsAreNotSwiped()
    {
        QTemporaryDir dir;
        writePresage(dir.filePath(QStringLiteral("lib/en/database_en.db")),
                     { { QStringLiteral("hello"), 50 }, { QStringLiteral("hell"), 40 },
                       { QStringLiteral("world"), 50 }, { QStringLiteral("would"), 60 } });
        Recorder rec;
        Pre::Controller c;
        c.setBridge(rec.bridge());
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        c.setView(&view);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.setPrefs(Pre::Settings::withRemoved(QJsonObject(), QStringLiteral("en"), { QStringLiteral("Hello") }));
        Pre::SwipeDecoder::Layout layout;
        QVERIFY(view.swipeLayout(layout));
        const auto knows = [&](const QString &w) {
            const QSharedPointer<Pre::SwipeDecoder> d = c.swipeWords();
            if (!d) return false;
            QVector<float> xs, ys;
            for (const QPointF &p : swipePath(layout, w, 0, 1)) { xs << float(p.x()); ys << float(p.y()); }
            return d->decode(xs, ys, layout, 4).contains(w);
        };
        QSignalSpy loaded(&c, &Pre::Controller::swipeWordsLoaded);
        c.setWordDirs(dir.filePath(QStringLiteral("lib")), dir.filePath(QStringLiteral("dict")));
        QVERIFY(loaded.wait(5000));
        QVERIFY(knows(QStringLiteral("hell")));
        QVERIFY(!knows(QStringLiteral("hello")));
        // Deleted here: gone at once, and still gone once loaded again.
        c.onRemoveWord(QStringLiteral("world"));
        QVERIFY(!knows(QStringLiteral("world")));
        c.setPrefs(rec.saved);
        c.setWordDirs(dir.filePath(QStringLiteral("lib")), dir.filePath(QStringLiteral("dict")));
        QVERIFY(loaded.wait(5000));
        QVERIFY(knows(QStringLiteral("would")));
        QVERIFY(!knows(QStringLiteral("world")));
        QVERIFY(!knows(QStringLiteral("hello")));
        // Deleted elsewhere, the prefs coming in after the words.
        QVERIFY(knows(QStringLiteral("hell")));
        c.setPrefs(Pre::Settings::withRemoved(rec.saved, QStringLiteral("en"),
                                              { QStringLiteral("Hello"), QStringLiteral("world"), QStringLiteral("hell") }));
        QVERIFY(!knows(QStringLiteral("hell")));
        // Added again: swiped again.
        c.onAddWord(QStringLiteral("hell"));
        QVERIFY(knows(QStringLiteral("hell")));
    }

    void swipeThroughTheController()
    {
        QTemporaryDir dir;
        writePresage(dir.filePath(QStringLiteral("lib/en/database_en.db")),
                     { { QStringLiteral("hello"), 50 }, { QStringLiteral("hell"), 40 }, { QStringLiteral("hollo"), 2 },
                       { QStringLiteral("world"), 50 }, { QStringLiteral("would"), 60 }, { QStringLiteral("the"), 400 } });
        Recorder rec;
        Pre::Controller c;
        Pre::Bridge b = rec.bridge();
        bool atWordEnd = false;
        // As the editor does: what it is given to type comes back as the word being typed.
        b.setWord = [&](const QString &w) { rec.calls << QStringLiteral("set ") + w; c.setCandidates(w, QString(), { w }); };
        b.pick = [&](const QString &w) { rec.calls << QStringLiteral("pick ") + w; c.setCandidates(QString(), QString(), {}); };
        b.atWordEnd = [&] { return atWordEnd; };
        c.setBridge(b);
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        c.setView(&view);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        QVERIFY(!view.m_settings.swipe);
        QSignalSpy loaded(&c, &Pre::Controller::swipeWordsLoaded);
        c.setWordDirs(dir.filePath(QStringLiteral("lib")), dir.filePath(QStringLiteral("dict")));
        QVERIFY(loaded.wait(5000));
        QVERIFY(view.m_settings.swipe);

        Pre::SwipeDecoder::Layout layout;
        QVERIFY(view.swipeLayout(layout));
        auto swipe = [&](const QString &w, int caps) {
            QVector<float> xs, ys;
            for (const QPointF &p : swipePath(layout, w, 0, 1)) { xs << float(p.x()); ys << float(p.y()); }
            const int before = int(rec.calls.size());
            c.onSwipe(xs, ys, caps);
            // Worked out off the keyboard's thread: in once the word is set.
            QTRY_VERIFY(rec.calls.size() > before && rec.calls.last().startsWith(QStringLiteral("set ")));
        };
        swipe(QStringLiteral("hello"), Pre::KeyboardView::CAPS_FIRST);
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("set Hello") });
        QCOMPARE(view.m_words.value(1), QStringLiteral("Hello"));
        QVERIFY(view.m_words.contains(QStringLiteral("Hell")));
        // The next swipe: the first goes in as it was.
        rec.calls.clear();
        swipe(QStringLiteral("world"), Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("pick Hello"), QStringLiteral("set world") }));
        // Another guess from the bar takes its place.
        rec.calls.clear();
        const int other = view.m_words.indexOf(QStringLiteral("would"));
        QVERIFY(other == 0 || other == 2);
        c.onPick(other, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("pick would") });
        // Space after a swiped word: it, as it is.
        rec.calls.clear();
        swipe(QStringLiteral("the"), Pre::KeyboardView::CAPS_ALL);
        c.onText(QStringLiteral(" "));
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("set THE"), QStringLiteral("pick THE") }));
        // Right after a word: a space first.
        rec.calls.clear();
        atWordEnd = true;
        swipe(QStringLiteral("hello"), Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("press  |space"), QStringLiteral("release  |space"),
                                          QStringLiteral("set hello") }));
        // A word tapped out before a swipe goes in as space would put it.
        rec.calls.clear();
        atWordEnd = false;
        c.setCandidates(QStringLiteral("teh"), QStringLiteral("the"), { QStringLiteral("the") });
        swipe(QStringLiteral("world"), Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("press  |space"), QStringLiteral("release  |space"),
                                          QStringLiteral("set world") }));
        // Another language: the other guesses were the last one's, and go, with any for a swipe
        // still going on. The word swiped stays, and goes in as it was.
        swipe(QStringLiteral("hello"), Pre::KeyboardView::CAPS_NONE);
        QVERIFY(view.m_words.contains(QStringLiteral("hell")));
        c.m_live = QStringList{ QStringLiteral("hell"), QStringLiteral("hello") };
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("de"));
        QVERIFY(c.m_live.isEmpty());
        QCOMPARE(view.m_words, (QStringList{ QString(), QStringLiteral("hello"), QString() }));
        rec.calls.clear();
        c.onText(QStringLiteral(" "));
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("pick hello") });
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("en"));
        QVERIFY(view.m_settings.swipe);
        // Swiping turned off: off in the view too.
        c.setPrefs(QJsonObject{ { QStringLiteral("swipe"), false } });
        QVERIFY(!view.m_settings.swipe);
    }

    /*
     * After a swipe, with suggestions on, as the Android Pre Keyboard's 1.4.1:
     * the bar's left place holds the swipe's likeliest other word (Choose,
     * where it took Course), and tapping it swaps it in, the word it replaced
     * offered there in its turn; the middle and right hold the likeliest next
     * words after the swiped one, and tapping one types it after the swiped
     * word. No emoji then: the right is a word. Space still puts the swiped
     * word in as it was.
     */
    void swipeBarPredictsTheNextWord()
    {
        QTemporaryDir dir;
        writePresage(dir.filePath(QStringLiteral("lib/en/database_en.db")),
                     { { QStringLiteral("course"), 60 }, { QStringLiteral("choose"), 40 }, { QStringLiteral("chose"), 20 },
                       { QStringLiteral("the"), 400 } });
        Recorder rec;
        Pre::Controller c;
        Pre::Bridge b = rec.bridge();
        QString text = QStringLiteral("I ");
        QString preedit;
        QStringList askedWith;
        b.setWord = [&](const QString &w) { rec.calls << QStringLiteral("set ") + w; preedit = w; c.setCandidates(w, QString(), { w }); };
        b.pick = [&](const QString &w) {
            rec.calls << QStringLiteral("pick ") + w;
            text += w + QLatin1Char(' ');
            preedit.clear();
            c.setCandidates(QString(), QString(), {});
        };
        b.before = [&](int n) { return (text + preedit).right(n); };
        b.prose = [] { return true; };
        b.nextWords = [&](const QString &left) {
            askedWith << left;
            if (left.endsWith(QLatin1String("Course ")) || left.endsWith(QLatin1String("Choose ")))
                return QStringList{ QStringLiteral("the"), QStringLiteral("a"), QStringLiteral("to") };
            return QStringList{ QStringLiteral("think"), QStringLiteral("know") };
        };
        c.setBridge(b);
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        c.setView(&view);
        c.setPrefs(QJsonObject{ { QStringLiteral("emojiSuggestions"), true } });
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        QSignalSpy loaded(&c, &Pre::Controller::swipeWordsLoaded);
        c.setWordDirs(dir.filePath(QStringLiteral("lib")), dir.filePath(QStringLiteral("dict")));
        QVERIFY(loaded.wait(5000));
        Pre::SwipeDecoder::Layout layout;
        QVERIFY(view.swipeLayout(layout));
        QVector<float> xs, ys;
        for (const QPointF &p : swipePath(layout, QStringLiteral("course"), 0, 1)) { xs << float(p.x()); ys << float(p.y()); }
        c.onSwipe(xs, ys, Pre::KeyboardView::CAPS_FIRST);
        QTRY_VERIFY(!rec.calls.isEmpty());
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("set Course") });
        // The swiped word asked for as if it had gone in, and no emoji in the right place.
        QCOMPARE(askedWith.last(), QStringLiteral("I Course "));
        QCOMPARE(view.m_words, (QStringList{ QStringLiteral("Choose"), QStringLiteral("the"), QStringLiteral("a") }));
        QVERIFY(!view.m_barEmoji);
        // The left swaps: Choose in, Course offered back.
        rec.calls.clear();
        c.onPick(0, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, QStringList{ QStringLiteral("set Choose") });
        QCOMPARE(view.m_words, (QStringList{ QStringLiteral("Course"), QStringLiteral("the"), QStringLiteral("a") }));
        // A next word goes in after the swiped one.
        rec.calls.clear();
        c.onPick(1, Pre::KeyboardView::CAPS_NONE);
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("pick Choose"), QStringLiteral("pick the") }));
        QCOMPARE(text, QStringLiteral("I Choose the "));
        // Space after a swipe still puts it in as swiped.
        rec.calls.clear();
        xs.clear();
        ys.clear();
        for (const QPointF &p : swipePath(layout, QStringLiteral("course"), 0, 1)) { xs << float(p.x()); ys << float(p.y()); }
        c.onSwipe(xs, ys, Pre::KeyboardView::CAPS_NONE);
        QTRY_VERIFY(!rec.calls.isEmpty());
        c.onText(QStringLiteral(" "));
        QCOMPARE(rec.calls, (QStringList{ QStringLiteral("set course"), QStringLiteral("pick course") }));
        // With suggestions off there are no next words: the swipe's guesses either side, as before.
        rec.calls.clear();
        c.setKeyboardState(false, false, { QStringLiteral("en") }, QStringLiteral("en"));
        c.onSwipe(xs, ys, Pre::KeyboardView::CAPS_NONE);
        QTRY_VERIFY(!rec.calls.isEmpty());
        QCOMPARE(view.m_words.value(1), QStringLiteral("course"));
        QVERIFY(view.m_words.contains(QStringLiteral("choose")));
    }

    /*
     * The language plugins' own words (PRE_SWIPE_LIB, PRE_SWIPE_DICT; the
     * device's paths by default): common words swiped a little off their keys,
     * as a finger does, come out first nearly always. Prints how often.
     */
    void swipeOnTheLanguagesWords_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QStringList>("words");
        QTest::newRow("en") << "en" << QStringList{ "the", "and", "you", "that", "have", "with", "this", "from", "they", "would",
                                                    "there", "their", "what", "about", "which", "when", "make", "like", "time", "just",
                                                    "know", "people", "into", "year", "good", "some", "could", "them", "other", "than",
                                                    "then", "look", "only", "come", "over", "think", "also", "back", "after", "work",
                                                    "first", "well", "even", "want", "because", "these", "give", "most", "phone", "hello" };
        QTest::newRow("de") << "de" << QStringList{ "und", "nicht", "eine", "habe", "auch", "noch", "wenn", "schon", "heute", "morgen",
                                                    "danke", "bitte", "gut", "zeit", "haus", "kommen", "gehen", "wieder", "immer", "machen" };
        QTest::newRow("nl") << "nl" << QStringList{ "niet", "het", "een", "maar", "voor", "zijn", "hebben", "goed", "morgen", "dank",
                                                    "graag", "huis", "tijd", "komen", "gaan", "weer", "altijd", "maken", "vandaag", "werk" };
        QTest::newRow("ru") << "ru" << QStringList{ "что", "это", "как", "она", "только", "когда", "очень", "спасибо", "хорошо", "сегодня",
                                                    "завтра", "время", "дом", "работа", "человек", "знаю", "могу", "хочу", "тебя", "меня" };
        QTest::newRow("he") << "he" << QStringList{ "אני", "הוא", "היא", "לא", "של", "את", "מה", "זה", "שלום", "תודה",
                                                    "בית", "היום", "מחר", "אוהב", "רוצה", "יודע", "עכשיו", "טוב", "אתה", "אנחנו" };
    }

    void swipeOnTheLanguagesWords()
    {
        QFETCH(QString, language);
        QFETCH(QStringList, words);
        const QString lib = qEnvironmentVariable("PRE_SWIPE_LIB", QStringLiteral("/usr/share/maliit/plugins/org/luneos/lib"));
        const QString dict = qEnvironmentVariable("PRE_SWIPE_DICT", QStringLiteral("/usr/share/hunspell"));
        QElapsedTimer t;
        t.start();
        const auto entries = Pre::SwipeWords::load(language, lib, dict);
        if (entries.isEmpty()) QSKIP("No words: set PRE_SWIPE_LIB and PRE_SWIPE_DICT");
        Pre::SwipeDecoder decoder(entries);
        const qint64 loadMs = t.elapsed();
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(language), 1080, 1080, false, Pre::Settings::Height::Medium);
        Pre::SwipeDecoder::Layout layout;
        QVERIFY(view.swipeLayout(layout));
        int first = 0, inBar = 0, tries = 0;
        qint64 worst = 0;
        QStringList missed;
        for (const QString &w : words) {
            for (int seed = 1; seed <= 3; ++seed) {
                QVector<float> xs, ys;
                for (const QPointF &p : swipePath(layout, w, 0.15, quint32(seed))) { xs << float(p.x()); ys << float(p.y()); }
                t.restart();
                const QStringList found = decoder.decode(xs, ys, layout, 3);
                worst = std::max(worst, t.elapsed());
                ++tries;
                if (found.value(0) == w) ++first;
                else missed << QStringLiteral("%1→%2").arg(w, found.value(0));
                if (found.contains(w)) ++inBar;
            }
        }
        qInfo("%s: %d words, loaded in %lld ms; first %d/%d, in the bar %d/%d; slowest swipe %lld ms; missed %s",
              qPrintable(language), decoder.size(), loadMs, first, tries, inBar, tries, worst,
              qPrintable(missed.join(QLatin1Char(' '))));
        QVERIFY2(first * 100 >= tries * 75, "fewer than three in four swiped words came out first");
        QVERIFY2(inBar * 100 >= tries * 90, "fewer than nine in ten swiped words were in the bar");
    }

    // --- Printing ---------------------------------------------------------------------------------

    /*
     * In every language, on the letters and the symbols, at every height, on
     * every screen of screens(): the keys tile the keyboard, a row's letters
     * stand on one line, every letter and alternate is inside its key's face
     * and clear of the other, and the letters are as large as that allows.
     */
    /*
     * The devices come from luneos-components (see profilesFile()). Without
     * them only the sweep runs, which knows no real phone: say so rather than
     * pass on less.
     */
    void devicesAreKnown()
    {
        if (profilesFile().isEmpty())
            QSKIP("luneos-components not found: set LUNEOS_COMPONENTS to test on its devices' screens");
        int devices = 0;
        for (const Screen &sc : screens()) devices += sc.measured;
        QVERIFY2(devices > 0, qPrintable(profilesFile() + QStringLiteral(" gave no phones")));
    }

    /*
     * Small, Medium and Large are three heights on every screen, upright and
     * on its side: in landscape all three were held to one share of the
     * screen, so the choice did nothing there.
     */
    void heightsDiffer()
    {
        QStringList same;
        const Pre::Language en = Pre::Language::byId(QStringLiteral("en"));
        for (const Screen &sc : screens()) {
            qreal last = 0;
            for (auto height : { Pre::Settings::Height::Small, Pre::Settings::Height::Medium,
                                 Pre::Settings::Height::Large }) {
                Pre::KeyboardView view;
                showKeys(view, en, sc.shortSide, sc.width, sc.landscape, height);
                if (view.keysHeight() <= last + 1)
                    same << QStringLiteral("%1: height %2 is %3 px, not above %4")
                                .arg(sc.name).arg(int(height)).arg(view.keysHeight()).arg(last);
                last = view.keysHeight();
            }
        }
        for (const QString &s : same.mid(0, 20)) qWarning().noquote() << s;
        QVERIFY2(same.isEmpty(), qPrintable(QStringLiteral("%1 screens").arg(same.size())));
    }

    void keysFitEveryScreen_data()
    {
        QTest::addColumn<int>("shortSide");
        QTest::addColumn<int>("width");
        QTest::addColumn<bool>("landscape");
        for (const Screen &sc : screens())
            QTest::newRow(qPrintable(sc.name)) << sc.shortSide << sc.width << sc.landscape;
    }

    void keysFitEveryScreen()
    {
        QFETCH(int, shortSide);
        QFETCH(int, width);
        QFETCH(bool, landscape);
        QStringList wrong;
        for (auto height : { Pre::Settings::Height::Small, Pre::Settings::Height::Medium,
                             Pre::Settings::Height::Large }) {
            for (const Pre::Language &l : Pre::Language::all()) {
                Pre::KeyboardView view;
                showKeys(view, l, shortSide, width, landscape, height);
                for (auto page : { Pre::KeyboardView::Page::Letters, Pre::KeyboardView::Page::Symbols }) {
                    view.show(page);
                    const QString where = QStringLiteral("%1 %2, height %3: ")
                                              .arg(l.id, page == Pre::KeyboardView::Page::Letters
                                                             ? QStringLiteral("letters") : QStringLiteral("symbols"))
                                              .arg(int(height));
                    wrong << layoutProblems(view, where) << printingProblems(view, where) << centringProblems(view, where);
                }
            }
        }
        for (const QString &w : wrong.mid(0, 30)) qWarning().noquote() << w;
        QVERIFY2(wrong.isEmpty(), qPrintable(QStringLiteral("%1 problems").arg(wrong.size())));
    }

    /*
     * What laying a page's letters out costs the first time it is shown, on
     * the screen it takes longest on: Russian, twelve keys a row, on a Sargo.
     * Run on a device (or with -callgrind) to see what a phone pays when the
     * language or the page changes; after the first time it is cached.
     */
    void firstLayoutCost()
    {
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("ru")), 1080, 1080, false,
                 Pre::Settings::Height::Medium);
        QBENCHMARK {
            view.m_fits.clear();
            view.fitLetters();
        }
    }

    /*
     * The number row: the Sym page's digits above the letters, in the accent
     * colour with the same holds; the keyboard a row taller, and the Sym page
     * too, its digits on top and a row of arrows and signs below them. Every
     * other key of the page is as it was. With the digits hidden on the
     * letters, E R T, D F G, X C V and @ print no digit and the orange key
     * types nothing else on them, while the other alternates stay.
     */
    void numberRow()
    {
        const Pre::Language en = Pre::Language::byId(QStringLiteral("en"));
        const Pre::Rows &plain = Pre::Keymap::letters(en);
        const Pre::Rows &numbered = Pre::Keymap::letters(en, true);
        QCOMPARE(numbered.size(), 5);
        QCOMPARE(numbered.mid(1).size(), plain.size());
        for (int r = 0; r < plain.size(); ++r)
            for (int k = 0; k < plain[r].size(); ++k) QCOMPARE(numbered[r + 1][k].key, plain[r][k].key);
        const Pre::Rows &sym = Pre::Keymap::symbols(true);
        QCOMPARE(sym.size(), 5);
        QStringList top, symTop, arrows;
        for (const Pre::Slot &s : numbered[0]) { top << s.key->text; QVERIFY(s.key->accent); }
        for (const Pre::Slot &s : sym[0]) symTop << s.key->text;
        for (const Pre::Slot &s : sym[1]) arrows << s.key->text;
        QCOMPARE(top, QStringLiteral("1 2 3 4 5 6 7 8 9 0").split(QLatin1Char(' ')));
        QCOMPARE(symTop, top);
        QCOMPARE(arrows.join(QString()), QStringLiteral("←→↑↓↔✓✗★♥♪"));
        // Nothing on the arrow row is typed anywhere else on either page.
        QSet<QString> elsewhere;
        for (const Pre::Rows *page : { &numbered, &sym })
            for (int r = 0; r < page->size(); ++r)
                for (const Pre::Slot &s : (*page)[r])
                    if (!(page == &sym && r == 1))
                        for (const QString &t : QStringList{ s.key->text, s.key->alt } + s.key->extended) elsewhere << t;
        for (const Pre::Slot &s : sym[1])
            for (const QString &t : s.key->extended) QVERIFY2(!elsewhere.contains(t), qPrintable(t));

        Pre::KeyboardView view;
        showKeys(view, en, 1080, 1080, false, Pre::Settings::Height::Medium);
        const qreal fourRows = view.keysHeight();
        Pre::Settings s = view.settings();
        s.numberRow = true;
        view.applySettings(s);
        QCOMPARE(view.keysHeight(), fourRows + view.rowHeight());
        view.show(Pre::KeyboardView::Page::Symbols);
        QCOMPARE(view.keysHeight(), fourRows + view.rowHeight());
        view.show(Pre::KeyboardView::Page::Letters);
        const auto key = [&](const QString &text) -> const Pre::Key & {
            for (const auto &z : view.m_zones)
                if (z.slot.drawn && z.slot.key->text == text && !z.slot.key->accent) return *z.slot.key;
            return *view.m_zones.first().slot.key;
        };
        QCOMPARE(view.altText(key(QStringLiteral("e"))), QStringLiteral("1"));
        QStringList printed;
        for (const auto &z : view.m_zones) printed << view.capText(*z.slot.key) + view.altText(*z.slot.key);

        // Hidden: the digits, not the other alternates, and the letters stay put.
        QVector<QPair<qreal, qreal>> where;
        for (const auto &z : view.m_zones) where << qMakePair(z.letterPx, z.baseline);
        s.hideKeyDigits = true;
        view.applySettings(s);
        QCOMPARE(view.keysHeight(), fourRows + view.rowHeight());
        for (const QString &l : { "e", "r", "t", "d", "f", "g", "x", "c", "v", "@" }) {
            QVERIFY2(view.altText(key(l)).isEmpty(), qPrintable(l));
            view.m_alt = Pre::Alt::Once;
            QCOMPARE(view.output(key(l)), l);
            view.m_alt = Pre::Alt::Off;
        }
        QCOMPARE(view.altText(key(QStringLiteral("q"))), QStringLiteral("/"));
        QCOMPARE(view.altText(key(QStringLiteral("k"))), QStringLiteral(":"));
        view.m_alt = Pre::Alt::Once;
        QCOMPARE(view.output(key(QStringLiteral("k"))), QStringLiteral(":"));
        view.m_alt = Pre::Alt::Off;
        for (int k = 0; k < view.m_zones.size(); ++k) {
            const auto &z = view.m_zones[k];
            if (!z.slot.drawn || z.slot.key->kind != Pre::Kind::Char || z.slot.key->accent) continue;
            QVERIFY2(qMakePair(z.letterPx, z.baseline) == where[k],
                     qPrintable(z.slot.key->text));
        }
        QStringList problems = printingProblems(view, QStringLiteral("hidden digits: "));
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
        // Off with the number row: the digits are back, whatever the setting says.
        s.numberRow = false;
        view.applySettings(s);
        QCOMPARE(view.keysHeight(), fourRows);
        QCOMPARE(view.altText(key(QStringLiteral("e"))), QStringLiteral("1"));
        QCOMPARE(Pre::Settings::fromJson(s.toJson(QJsonObject())).numberRow, false);
        s.numberRow = true;
        QVERIFY(Pre::Settings::fromJson(s.toJson(QJsonObject())).numberRow);
        QVERIFY(Pre::Settings::fromJson(s.toJson(QJsonObject())).hideKeyDigits);
    }

    // The number row fits every phone, in every language, either way up, its digits hidden or not.
    void numberRowFitsEveryScreen()
    {
        QStringList wrong;
        for (const Screen &sc : screens()) {
            if (!sc.measured) continue;
            for (const Pre::Language &l : Pre::Language::all())
                for (bool hide : { false, true }) {
                    Pre::KeyboardView view;
                    showKeys(view, l, sc.shortSide, sc.width, sc.landscape, Pre::Settings::Height::Medium);
                    Pre::Settings s = view.settings();
                    s.numberRow = true;
                    s.hideKeyDigits = hide;
                    view.applySettings(s);
                    view.setHeight(view.headroom() + view.keysHeight());
                    for (auto page : { Pre::KeyboardView::Page::Letters, Pre::KeyboardView::Page::Symbols }) {
                        view.show(page);
                        const QString where = QStringLiteral("%1 %2 %3%4: ").arg(sc.name, l.id)
                                                  .arg(int(page)).arg(hide ? QStringLiteral(" hidden") : QString());
                        wrong << layoutProblems(view, where) << printingProblems(view, where) << centringProblems(view, where);
                    }
                }
        }
        for (const QString &w : wrong.mid(0, 30)) qWarning().noquote() << w;
        QVERIFY2(wrong.isEmpty(), qPrintable(QStringLiteral("%1 problems").arg(wrong.size())));
    }

    /*
     * The emoji page's strip, as the Android Pre Keyboard's 1.4.0 has it: two
     * thirds of a row high, ABC, the tabs and the search field on one centre
     * line, the tabs as wide as their labels, and the search field filling
     * the rest to as far from the right edge as ABC is from the left. Emoji
     * are sized from the row, so the number row's taller page shows more of
     * them, not bigger ones.
     */
    /*
     * As on Android: a row of letters keeps room under its line for g, j, p,
     * q and y's tails, shown or not, so the capitals sit where Android's do
     * (a capital Q's tail alone left them lower), and the period with its
     * microphone is printed left of centre, away from it, as I, K and M are.
     */
    void lettersAndPeriodAsAndroid()
    {
        for (const Screen &sc : screens()) {
            if (!sc.measured) continue;
            Pre::KeyboardView view;
            showKeys(view, Pre::Language::byId(QStringLiteral("en")), sc.shortSide, sc.width, sc.landscape,
                     Pre::Settings::Height::Medium);
            int e = -1, period = -1;
            for (int k = 0; k < view.m_zones.size(); ++k) {
                const QString t = view.m_zones[k].slot.key->text;
                if (t == QLatin1String("e")) e = k;
                if (t == QLatin1String(".")) period = k;
            }
            QVERIFY(e >= 0 && period >= 0);
            const Pre::KeyboardView::Zone &ez = view.m_zones[e];
            QFont f = view.m_bold;
            f.setPixelSize(std::max(1, int(ez.letterPx)));
            const QFontMetricsF fm(f);
            const QRectF local(0, 0, ez.rect.width(), ez.rect.height());
            const qreal floor = view.m_painter.capFace(local).bottom() - 1 * view.m_dp;
            QVERIFY2(ez.baseline + fm.tightBoundingRect(QStringLiteral("gjpqy")).bottom() <= floor + 0.5,
                     qPrintable(sc.name + QStringLiteral(": no room for a tail under E's line")));

            const Pre::KeyboardView::Zone &pz = view.m_zones[period];
            const QRectF box(0, 0, pz.rect.width(), pz.rect.height());
            QFont pf = view.m_bold;
            pf.setPixelSize(std::max(1, int(pz.letterPx)));
            const QFontMetricsF pm(pf);
            auto inkCentre = [&] {
                const QRectF ink = pm.tightBoundingRect(QStringLiteral("."));
                return view.letterAt(pz, box, pm).x() + (ink.left() + ink.right()) / 2;
            };
            QVERIFY2(std::abs(inkCentre() - box.center().x()) <= 1, qPrintable(sc.name + QStringLiteral(": no microphone, not centred")));
            view.setVoice(true, false, QString());
            QVERIFY2(inkCentre() < box.center().x() - box.width() * 0.04,
                     qPrintable(sc.name + QStringLiteral(": the period not left of its microphone")));
        }
    }

    /*
     * The emoji page drawn the size of the Android Pre Keyboard's 1.4.0: ABC
     * sized to its key, and emoji as tall as Android draws them for the same
     * text size (1.06 times it: Qt draws Noto Color Emoji smaller for its size,
     * a fifth smaller on a mako, so the same numbers gave smaller emoji). With
     * the device's fonts (FONTCONFIG_FILE, as for the shots); skipped without.
     */
    void emojiPageSizedAsAndroid()
    {
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 768, 768, false, Pre::Settings::Height::Medium);
        view.show(Pre::KeyboardView::Page::Emoji);
        const Pre::EmojiPanel &e = view.m_emoji;
        const QRectF abc = e.abcRect();
        QCOMPARE(e.abcTextSize(), std::min(abc.height() * 0.46, abc.width() * 0.3));

        if (!QFontDatabase::families().contains(QStringLiteral("Noto Color Emoji")))
            QSKIP("no Noto Color Emoji: set FONTCONFIG_FILE to the device's fonts");
        for (const qreal size : { 20.0, 47.6, 66.8 }) {
            QImage img(int(size * 3), int(size * 3), QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            {
                QPainter p(&img);
                p.setFont(Pre::EmojiPanel::emojiFont(size));
                p.drawText(img.rect(), Qt::AlignCenter, QStringLiteral("😀"));
            }
            int top = -1, bottom = -1;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x)
                    if (qAlpha(img.pixel(x, y)) > 32) { if (top < 0) top = y; bottom = y; break; }
            QVERIFY2(top >= 0, "nothing drawn");
            const qreal ink = bottom - top + 1;
            QVERIFY2(std::abs(ink - size * 71.0 / 67.0) <= std::max(2.0, size * 0.04),
                     qPrintable(QStringLiteral("😀 at %1: %2 px tall, Android %3").arg(size).arg(ink).arg(size * 71.0 / 67.0)));
        }
    }

    void emojiPageStrip()
    {
        for (bool klipy : { false, true }) {
            Pre::Klipy::instance().setKey(klipy ? QStringLiteral("test") : QString());
            for (const Screen &sc : screens()) {
                if (!sc.measured) continue;
                const QString where = sc.name + (klipy ? QStringLiteral(" (KLIPY): ") : QStringLiteral(": "));
                Pre::KeyboardView view;
                showKeys(view, Pre::Language::byId(QStringLiteral("en")), sc.shortSide, sc.width, sc.landscape,
                         Pre::Settings::Height::Medium);
                view.show(Pre::KeyboardView::Page::Emoji);
                const Pre::EmojiPanel &e = view.m_emoji;
                QCOMPARE(e.m_strip.height(), std::round(view.rowHeight() * 0.68));
                const qreal middle = e.m_strip.center().y();
                QVERIFY2(std::abs(e.abcRect().center().y() - middle) < 0.5, qPrintable(where));
                QCOMPARE(e.tabCount(), klipy ? 3 : 1);
                qreal right = e.abcRect().right();
                for (int i = 0; i < e.tabCount(); ++i) {
                    const QRectF r = e.topTab(i);
                    QVERIFY2(std::abs(r.center().y() - middle) < 0.5, qPrintable(where));
                    QVERIFY2(r.left() >= right, qPrintable(where + QStringLiteral("tab %1 overlaps").arg(i)));
                    right = r.right();
                }
                {
                    // The search field, after the last tab: "Search Emojis" even without KLIPY.
                    const QRectF s = e.searchRect();
                    QVERIFY2(std::abs(s.center().y() - middle) < 0.5, qPrintable(where));
                    QVERIFY2(s.left() >= right, qPrintable(where));
                    QVERIFY2(std::abs((e.m_strip.right() - s.right()) - (e.abcRect().left() - e.m_strip.left())) < 0.5,
                             qPrintable(where));
                    QVERIFY2(s.width() > e.m_strip.width() * 0.3, qPrintable(where + QStringLiteral("search too narrow")));
                }
                // The number row: the same emoji, more of them.
                const int cols = e.m_cols;
                const qreal cell = e.cellHeight(), grid = e.m_grid.height();
                Pre::Settings s = view.settings();
                s.numberRow = true;
                view.applySettings(s);
                view.setHeight(view.headroom() + view.keysHeight());
                view.show(Pre::KeyboardView::Page::Emoji);
                QCOMPARE(view.m_emoji.m_cols, cols);
                QCOMPARE(view.m_emoji.cellHeight(), cell);
                QVERIFY2(view.m_emoji.m_grid.height() > grid + view.rowHeight() - 2,
                         qPrintable(where + QStringLiteral("grid %1 then %2, row %3").arg(grid).arg(view.m_emoji.m_grid.height()).arg(view.rowHeight())));
            }
        }
        Pre::Klipy::instance().setKey(QString());
    }

    /*
     * Letters that follow Shift: small with it off, capitals with it on, and
     * in the same place at the same size either way, on every phone and in
     * every language, with nothing out of its key in either.
     */
    void followShiftKeepsPlace()
    {
        QStringList problems;
        for (const Screen &sc : screens()) {
            if (!sc.measured) continue;
            for (const Pre::Language &l : Pre::Language::all()) {
                Pre::KeyboardView view;
                Pre::Settings s;
                s.language = l;
                s.languages = { l };
                s.followShift = true;
                view.setDp(sc.shortSide / 411.43);
                view.setLandscape(sc.landscape);
                view.applySettings(s);
                view.setWidth(sc.width);
                view.setHeight(view.headroom() + view.keysHeight());
                const QString where = sc.name + QLatin1Char(' ') + l.id + QStringLiteral(": ");
                QVector<QPair<qreal, qreal>> off;
                for (const auto &z : view.m_zones) off << qMakePair(z.letterPx, z.baseline);
                bool small = false;
                for (const auto &z : view.m_zones)
                    if (z.slot.drawn && z.slot.key->kind == Pre::Kind::Char)
                        small = small || view.capText(*z.slot.key) != view.capText(*z.slot.key).toUpper();
                if (l.id != QLatin1String("ar") && l.id != QLatin1String("he") && l.id != QLatin1String("zh") && !small)
                    problems << where + QStringLiteral("no small letters with shift off");
                problems << printingProblems(view, where + QStringLiteral("shift off: "));
                // Laid out afresh with shift on, it must come out the same.
                view.m_shift = Pre::KeyboardView::Shift::Once;
                view.m_fits.clear();
                view.layoutKeys();
                for (int k = 0; k < view.m_zones.size(); ++k) {
                    const auto &z = view.m_zones[k];
                    if (!z.slot.drawn || z.slot.key->kind != Pre::Kind::Char) continue;
                    if (qMakePair(z.letterPx, z.baseline) != off[k])
                        problems << where + view.capText(*z.slot.key) + QStringLiteral(": moves with shift");
                    if (z.slot.drawn && z.slot.key->kind == Pre::Kind::Char
                        && view.capText(*z.slot.key) != z.slot.key->text.toUpper())
                        problems << where + view.capText(*z.slot.key) + QStringLiteral(": not a capital with shift on");
                }
                problems << printingProblems(view, where + QStringLiteral("shift on: "));
            }
        }
        if (!problems.isEmpty()) qWarning().noquote() << problems.mid(0, 40).join(QLatin1Char('\n'));
        QCOMPARE(problems.size(), 0);
    }

    /*
     * The letters page's alternates, the digits the orange key types among
     * them, are where the Pre prints them in every language: each on the key
     * over the middle of its column of the Pre's grid, once, even where a
     * language's own rows have more keys (Russian, Hungarian, Arabic). Each is
     * on the side of its key the Pre prints it on.
     */
    void alternatesStayInTheirColumns()
    {
        Pre::KeyboardView english;
        showKeys(english, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        QMap<QString, QPair<qreal, Pre::AltPos>> preAt;
        QMap<QString, int> preRow;
        for (const auto &z : english.m_zones)
            if (z.slot.drawn && z.slot.key->kind == Pre::Kind::Char && !z.slot.key->alt.isEmpty()) {
                preAt.insert(z.slot.key->alt, { z.rect.center().x(), z.slot.key->altPos });
                preRow.insert(z.slot.key->alt, int(z.rect.top()));
            }
        QCOMPARE(preAt.size(), 28);
        QStringList problems;
        int own = 0;
        for (const Pre::Language &l : Pre::Language::all()) {
            own += l.layout == Pre::Layout::Own;
            Pre::KeyboardView view;
            showKeys(view, l, 1080, 1080, false, Pre::Settings::Height::Medium);
            QMap<QString, int> seen;
            // Arabic writes ? and ; its own way (؟ ؛): the same alternates, as it prints them.
            QHash<QString, QString> plain;
            for (auto it = l.punctuation.cbegin(); it != l.punctuation.cend(); ++it) plain.insert(it.value(), it.key());
            for (const auto &z : view.m_zones) {
                if (!z.slot.drawn || z.slot.key->kind != Pre::Kind::Char || z.slot.key->alt.isEmpty()) continue;
                const QString a = plain.value(z.slot.key->alt, z.slot.key->alt);
                ++seen[a];
                if (!preAt.contains(a)) continue;
                const QString where = l.id + QStringLiteral(" ") + a + QStringLiteral(": ");
                if (int(z.rect.top()) != preRow.value(a)) problems << where + QStringLiteral("on another row");
                const qreal x = preAt.value(a).first;
                if (x < z.rect.left() || x >= z.rect.right())
                    problems << where + QStringLiteral("not over its column (%1 not in %2-%3)").arg(x).arg(z.rect.left()).arg(z.rect.right());
                if (z.slot.key->altPos != preAt.value(a).second) problems << where + QStringLiteral("on the other side");
            }
            for (auto it = preAt.cbegin(); it != preAt.cend(); ++it)
                if (seen.value(it.key()) != 1)
                    problems << l.id + QStringLiteral(" ") + it.key() + QStringLiteral(": printed %1 times").arg(seen.value(it.key()));
        }
        QVERIFY(own >= 12);
        if (!problems.isEmpty()) qWarning().noquote() << problems.mid(0, 40).join(QLatin1Char('\n'));
        QCOMPARE(problems.size(), 0);
    }

    void numberFields_data()
    {
        QTest::addColumn<QString>("allowed");
        QTest::addColumn<QStringList>("held");
        // InputMethod::digitsForContentType's.
        QTest::newRow("number") << QStringLiteral("0123456789+-.,")
                                << QStringList{ QStringLiteral("0"), QStringLiteral("+"), QStringLiteral("-"),
                                                QStringLiteral("."), QStringLiteral(",") };
        QTest::newRow("phone") << QStringLiteral("0123456789*#+")
                               << QStringList{ QStringLiteral("0"), QStringLiteral("*"), QStringLiteral("#"),
                                               QStringLiteral("+") };
    }

    /*
     * A number field, on every phone either way up and in every language: the
     * number pad, as on a phone's dial pad - 1 2 3, 4 5 6, 7 8 9, then
     * backspace, 0 and Return - its digits big and in the style's colour, and
     * what else the field takes held on the 0 whether Hold for More is on or
     * not. No bar, as the field takes no words. Leaving the field brings the
     * letters back as they were.
     */
    void numberFields()
    {
        QFETCH(QString, allowed);
        QFETCH(QStringList, held);
        QStringList problems;
        for (const Screen &sc : screens())
        for (const Pre::Language &l : Pre::Language::all()) {
            if (!sc.measured) continue;
            Pre::KeyboardView view;
            showKeys(view, l, sc.shortSide, sc.width, sc.landscape, Pre::Settings::Height::Medium);
            Pre::Settings s = view.settings();
            s.suggestions = true;
            view.applySettings(s);
            const qreal lettersHeight = view.keysHeight();
            qreal letters = 0;
            for (const auto &z : view.m_zones)
                if (z.slot.drawn && z.slot.key->kind == Pre::Kind::Char) letters = z.letterPx;
            view.setDigits(allowed);
            const QString where = sc.name + QLatin1Char(' ') + l.id + QStringLiteral(": ");
            if (view.m_page != Pre::KeyboardView::Page::Pad) { problems << where + QStringLiteral("no pad"); continue; }
            if (view.barShown()) problems << where + QStringLiteral("a bar over the pad");
            if (view.keysHeight() != view.rowHeight() * 4 + view.topBorder() + view.bottomPad())
                problems << where + QStringLiteral("not four rows high");
            if (view.keysHeight() >= lettersHeight) problems << where + QStringLiteral("not lower than the letters with their bar");
            QStringList faces;
            for (const auto &z : view.m_zones) {
                const Pre::Key &k = *z.slot.key;
                if (k.kind == Pre::Kind::Backspace) faces << QStringLiteral("<");
                else if (k.kind == Pre::Kind::Return) faces << QStringLiteral(">");
                else faces << view.capText(k);
                if (k.kind != Pre::Kind::Char) continue;
                if (view.output(k) != k.text) problems << where + k.text + QStringLiteral(": types ") + view.output(k);
                if (!k.accent) problems << where + k.text + QStringLiteral(": not in the style's colour");
                if (z.letterPx <= letters) problems << where + QStringLiteral("%1 px, not bigger than the letters' %2").arg(z.letterPx).arg(letters);
                if (k.text == QLatin1String("0")) {
                    if (k.extended != held) problems << where + QStringLiteral("0 holds ") + k.extended.join(QLatin1Char(' '));
                    if (!view.holds(k)) problems << where + QStringLiteral("the 0 does not hold with Hold for More off");
                } else if (view.holds(k)) {
                    problems << where + k.text + QStringLiteral(": holds something");
                }
            }
            if (faces.join(QString()) != QStringLiteral("123456789<0>"))
                problems << where + QStringLiteral("the pad is ") + faces.join(QString());
            problems << layoutProblems(view, where) << printingProblems(view, where) << centringProblems(view, where);
            // The three keys of a row are the same size.
            for (int r = 0; r < 4; ++r)
                if (view.m_zones[3 * r].rect.width() < view.m_zones[3 * r + 1].rect.width() - 1)
                    problems << where + QStringLiteral("row %1 uneven").arg(r);
            // A new field of the same kind starts on the pad again.
            view.reset();
            if (view.m_page != Pre::KeyboardView::Page::Pad) problems << where + QStringLiteral("reset left the pad");
            view.setDigits(QString());
            if (view.m_page != Pre::KeyboardView::Page::Letters) problems << where + QStringLiteral("the letters are not back");
            if (view.keysHeight() != lettersHeight) problems << where + QStringLiteral("the letters' height is not back");
            for (const auto &z : view.m_zones)
                if (z.slot.drawn && z.slot.key->kind == Pre::Kind::Char && view.capText(*z.slot.key).isEmpty())
                    problems << where + QStringLiteral("a key blank after the number field");
        }
        if (!problems.isEmpty()) qWarning().noquote() << problems.mid(0, 40).join(QLatin1Char('\n'));
        QCOMPARE(problems.size(), 0);
    }

    // The pad's 0 held: what else the field takes, and the one picked is typed.
    /*
     * Return held on the Sym page, where it carries the gear: Text Assist
     * opens, by the application manager's name MaliitServer may call, and the
     * keyboard goes. Nothing is typed when it lets go.
     */
    void symReturnHeldOpensTextAssist()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        c.setBridge(field.bridge(rec));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        view.show(Pre::KeyboardView::Page::Symbols);
        int ret = -1;
        for (int i = 0; i < view.m_zones.size(); ++i)
            if (view.m_zones[i].slot.key->kind == Pre::Kind::Return) ret = i;
        QVERIFY(ret >= 0);
        QCOMPARE(view.m_zones[ret].slot.key->corner, Pre::Corner::Gear);
        const QPointF at = view.m_zones[ret].rect.center();
        view.pointerDown(1, at.x(), at.y());
        view.onHold();
        view.pointerUp(1, at.x(), at.y());
        QVERIFY2(rec.calls.contains(QStringLiteral("hide")), qPrintable(rec.calls.join(QLatin1Char(','))));
        QVERIFY2(rec.calls.contains(QStringLiteral(
                     "luna palm://com.webos.service.applicationmanager/launch {\"id\":\"org.webosports.app.settings.textassist\"}")),
                 qPrintable(rec.calls.join(QLatin1Char(','))));
        QVERIFY(field.text.isEmpty());
    }

    void numberPadHold()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        c.setBridge(field.bridge(rec));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        c.setDigits(QStringLiteral("0123456789*#+"));
        QCOMPARE(view.m_page, Pre::KeyboardView::Page::Pad);
        int zero = -1;
        for (int i = 0; i < view.m_zones.size(); ++i)
            if (view.m_zones[i].slot.key->text == QLatin1String("0")) zero = i;
        QVERIFY(zero >= 0);
        const QPointF at = view.m_zones[zero].rect.center();
        view.pointerDown(1, at.x(), at.y());
        view.onHold();
        QCOMPARE(view.m_extended, (QStringList{ QStringLiteral("0"), QStringLiteral("*"), QStringLiteral("#"), QStringLiteral("+") }));
        const QPointF plus = view.cell(3, 4, view.m_extendedFrame).center();
        view.pointerMove(1, plus.x(), plus.y());
        view.pointerUp(1, plus.x(), plus.y());
        // A tap on a digit types it.
        const QPointF five = view.m_zones[4].rect.center();
        view.pointerDown(1, five.x(), five.y());
        view.pointerUp(1, five.x(), five.y());
        QCOMPARE(field.text, QStringLiteral("+5"));
    }

    /*
     * Every language's letters and symbols on the measured screens of
     * screens(), at Medium height: PRE_SHOTS=<dir> saves them as pictures, to
     * look at with the phone's fonts (FONTCONFIG_FILE pointing at a copy of
     * its /usr/share/fonts and /etc/fonts).
     */
    void shots()
    {
        const QString dir = qEnvironmentVariable("PRE_SHOTS");
        if (dir.isEmpty()) QSKIP("PRE_SHOTS is not set");
        QDir().mkpath(dir);
        for (const Screen &sc : screens()) {
            if (!sc.measured) continue;
            QString name = sc.name;
            name.replace(QLatin1Char(' '), QLatin1Char('-'));
            // The keys only; [whole] keeps the room above them, where popups and menus go.
            auto save = [&](Pre::KeyboardView &view, const QString &what, bool whole = false) {
                QImage img(int(view.width()), int(view.height()), QImage::Format_ARGB32_Premultiplied);
                img.fill(Qt::black);
                QPainter p(&img);
                view.paint(&p);
                p.end();
                const int top = whole ? 0 : int(view.height() - view.keysHeight());
                img.copy(0, top, img.width(), img.height() - top)
                    .save(QStringLiteral("%1/%2-%3.png").arg(dir, name, what));
            };
            for (const Pre::Language &l : Pre::Language::all()) {
                Pre::KeyboardView view;
                showKeys(view, l, sc.shortSide, sc.width, sc.landscape, Pre::Settings::Height::Medium);
                for (auto page : { Pre::KeyboardView::Page::Letters, Pre::KeyboardView::Page::Symbols }) {
                    view.show(page);
                    save(view, l.id + (page == Pre::KeyboardView::Page::Letters ? QStringLiteral("-abc") : QStringLiteral("-sym")));
                }
            }
            // The other looks, in English: letters following shift, the White
            // style with shift on, and number and phone fields.
            const Pre::Language en = Pre::Language::byId(QStringLiteral("en"));
            // The language menu: from the space bar held still, and from the globe on the Sym page.
            {
                Pre::KeyboardView menu;
                showKeys(menu, en, sc.shortSide, sc.width, sc.landscape, Pre::Settings::Height::Medium);
                Pre::Settings ms = menu.settings();
                ms.languages = { en, Pre::Language::byId(QStringLiteral("de")), Pre::Language::byId(QStringLiteral("fr")) };
                menu.applySettings(ms);
                for (int i = 0; i < menu.m_zones.size(); ++i)
                    if (menu.m_zones[i].slot.key->kind == Pre::Kind::Space) { menu.showMenu(i); break; }
                save(menu, QStringLiteral("en-languages-space"), true);
                menu.m_menu.clear();
                menu.show(Pre::KeyboardView::Page::Symbols);
                menu.showMenu();
                save(menu, QStringLiteral("en-languages-globe"), true);
            }
            // The three heights, letters and symbols.
            for (auto height : { Pre::Settings::Height::Small, Pre::Settings::Height::Large }) {
                Pre::KeyboardView sized;
                showKeys(sized, en, sc.shortSide, sc.width, sc.landscape, height);
                const QString h = height == Pre::Settings::Height::Small ? QStringLiteral("small")
                                                                         : QStringLiteral("large");
                for (auto page : { Pre::KeyboardView::Page::Letters, Pre::KeyboardView::Page::Symbols }) {
                    sized.show(page);
                    save(sized, QStringLiteral("en-height-%1-%2")
                                    .arg(h, page == Pre::KeyboardView::Page::Letters ? QStringLiteral("abc")
                                                                                    : QStringLiteral("sym")));
                }
            }
            Pre::KeyboardView view;
            showKeys(view, en, sc.shortSide, sc.width, sc.landscape, Pre::Settings::Height::Medium);
            Pre::Settings s = view.settings();
            s.followShift = true;
            view.applySettings(s);
            save(view, QStringLiteral("en-small"));
            s.followShift = false;
            s.style = Pre::Style::White;
            view.applySettings(s);
            save(view, QStringLiteral("en-white"));
            view.m_shift = Pre::KeyboardView::Shift::Once;
            save(view, QStringLiteral("en-white-shift"));
            view.m_shift = Pre::KeyboardView::Shift::Off;
            s.style = Pre::Style::Orange;
            // The number row, with the letters' digits and without, and the Sym page under it.
            s.numberRow = true;
            view.applySettings(s);
            view.setHeight(view.headroom() + view.keysHeight());
            save(view, QStringLiteral("en-numbers"));
            view.show(Pre::KeyboardView::Page::Symbols);
            save(view, QStringLiteral("en-numbers-sym"));
            view.show(Pre::KeyboardView::Page::Letters);
            s.hideKeyDigits = true;
            view.applySettings(s);
            save(view, QStringLiteral("en-numbers-plain"));
            s.numberRow = s.hideKeyDigits = false;
            view.applySettings(s);
            view.setHeight(view.headroom() + view.keysHeight());
            view.setDigits(QStringLiteral("0123456789+-.,"));
            save(view, QStringLiteral("en-number"));
            view.setDigits(QStringLiteral("0123456789*#+"));
            save(view, QStringLiteral("en-phone"));
            // The emoji page, with and without KLIPY's tabs and search.
            for (bool klipy : { false, true }) {
                Pre::Klipy::instance().setKey(klipy ? QStringLiteral("test") : QString());
                Pre::KeyboardView emoji;
                showKeys(emoji, en, sc.shortSide, sc.width, sc.landscape, Pre::Settings::Height::Medium);
                emoji.show(Pre::KeyboardView::Page::Emoji);
                if (klipy) emoji.m_emoji.select(Pre::EmojiPanel::Tab::Gif);
                save(emoji, klipy ? QStringLiteral("en-emoji-gif") : QStringLiteral("en-emoji"));
            }
            Pre::Klipy::instance().setKey(QString());
            // The bar: the next words before a word, and a word with its emoji.
            {
                Pre::KeyboardView bar;
                showKeys(bar, en, sc.shortSide, sc.width, sc.landscape, Pre::Settings::Height::Medium);
                Pre::Settings bs = bar.settings();
                bs.suggestions = true;
                bs.emojiSuggestions = true;
                bar.applySettings(bs);
                bar.setSuggestions({ QStringLiteral("don't"), QStringLiteral("think"), QStringLiteral("know") });
                save(bar, QStringLiteral("en-bar-next"));
                bar.setSuggestions({ QStringLiteral("pizzas"), QStringLiteral("pizza"), QStringLiteral("🍕") }, true);
                save(bar, QStringLiteral("en-bar-emoji"));
            }
        }
    }

    // --- Dictation ----------------------------------------------------------------------------

    /*
     * The period has its microphone only where dictation could start: with a
     * model for the language, in a field for prose that takes words, not a
     * number or a password.
     */
    void theMicrophoneOnlyWhereDictationCouldStart()
    {
        Recorder rec;
        Field field;
        bool prose = true;
        Pre::Bridge b = field.bridge(rec);
        b.prose = [&] { return prose; };
        Pre::Controller c;
        c.setBridge(b);
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("en"));
        const int period = periodZone(view);
        QVERIFY(period >= 0);
        QCOMPARE(view.m_zones[period].slot.key->corner, Pre::Corner::Mic);
        QVERIFY(!view.m_voiceMic); // no dictation at all

        auto *d = new FakeDictation;
        c.setDictation(d);
        QVERIFY(view.m_voiceMic);
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("de"));
        QVERIFY(!view.m_voiceMic); // no model for German
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("en"));
        QVERIFY(view.m_voiceMic);
        c.setDigits(QStringLiteral("0123456789"));
        QVERIFY(!view.m_voiceMic);
        c.setDigits(QString());
        QVERIFY(view.m_voiceMic);
        c.setWordsAllowed(false);
        QVERIFY(!view.m_voiceMic);
        c.setWordsAllowed(true);
        prose = false; // a URL, an address, a password
        c.startInput();
        QVERIFY(!view.m_voiceMic);
        prose = true;
        c.startInput();
        QVERIFY(view.m_voiceMic);
        // A model installed while the keyboard runs: the next field has it.
        d->models << QStringLiteral("de");
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("de"));
        QVERIFY(view.m_voiceMic);
    }

    /*
     * The period held listens, and types nothing; the bar says so, even with
     * suggestions and swiping off, and goes again when listening ends.
     * Without the microphone, holding the period is typing one.
     */
    void holdingThePeriodListens()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        c.setBridge(field.bridge(rec));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        c.setPrefs(QJsonObject{ { QStringLiteral("swipe"), false } });
        c.setKeyboardState(false, false, { QStringLiteral("en") }, QStringLiteral("en"));
        QCOMPARE(view.barHeight(), 0.0);
        const QPointF at = view.m_zones[periodZone(view)].rect.center();

        // No dictation: a period.
        QVERIFY(view.down(at.x(), at.y()));
        view.onHold();
        view.lift(true);
        QVERIFY(field.text.contains(QLatin1Char('.')));

        auto *d = new FakeDictation;
        c.setDictation(d);
        field.set(QString());
        rec.calls.clear();
        QVERIFY(view.down(at.x(), at.y()));
        QVERIFY(view.m_holdTimer.isActive());
        view.onHold();
        view.lift(true);
        QCOMPARE(d->calls, QStringList{ QStringLiteral("start en") });
        QVERIFY(field.text.isEmpty());
        QVERIFY(view.m_listening);
        QCOMPARE(view.m_voiceLine, QStringLiteral("Listening… tap here to stop"));
        QVERIFY(view.barHeight() > 0);

        d->end();
        QVERIFY(!view.m_listening);
        QVERIFY(view.m_voiceLine.isEmpty());
        QCOMPARE(view.barHeight(), 0.0);
        QVERIFY(view.m_voiceMic);
    }

    /*
     * The words heard so far show in the bar; each phrase goes in when it is
     * finished, after a space where it follows a word, with a capital where
     * one is due, and English's "i" as "I".
     */
    void dictatedWordsGoIn()
    {
        Recorder rec;
        Field field;
        Pre::Bridge b = field.bridge(rec);
        b.commit = [&](const QString &t) { rec.calls << QStringLiteral("commit ") + t; field.insert(t); };
        Pre::Controller c;
        c.setBridge(b);
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        auto *d = new FakeDictation;
        c.setDictation(d);

        rec.autoCaps = true;
        c.onVoice();
        d->hear(QStringLiteral("hello th"));
        QCOMPARE(view.m_voiceLine, QStringLiteral("hello th"));
        QVERIFY(field.text.isEmpty());
        d->say(QStringLiteral("hello there"));
        QCOMPARE(field.text, QStringLiteral("Hello there"));
        QCOMPARE(view.m_voiceLine, QStringLiteral("Listening… tap here to stop"));
        rec.autoCaps = false;
        d->say(QStringLiteral("i think i'm late"));
        QCOMPARE(field.text, QStringLiteral("Hello there I think I'm late"));
        d->end();

        // After an opening bracket, no space.
        field.set(QStringLiteral("("));
        c.onVoice();
        d->say(QStringLiteral("as planned"));
        QCOMPARE(field.text, QStringLiteral("(as planned"));
        d->end();
    }

    // Tapping the bar while listening stops it: what was being said still comes, then it ends.
    void tappingTheBarStopsListening()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        c.setBridge(field.bridge(rec));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        auto *d = new FakeDictation;
        c.setDictation(d);
        Pre::Settings s = view.settings();
        s.sound = true;
        view.applySettings(s);
        c.onVoice();
        const QPointF bar(view.width() / 2, view.keyboardTop() + view.barHeight() / 2);
        QVERIFY(view.barCell(bar.x(), bar.y()) >= 0);
        // It clicks like a key, though no word shows there.
        QSignalSpy click(&view, &Pre::KeyboardView::keyClick);
        QVERIFY(view.pointerDown(0, bar.x(), bar.y()));
        QCOMPARE(click.count(), 1);
        view.pointerUp(0, bar.x(), bar.y());
        QCOMPARE(d->calls, (QStringList{ QStringLiteral("start en"), QStringLiteral("stop") }));
        QVERIFY(view.m_listening);
        d->say(QStringLiteral("the end"));
        d->end();
        QVERIFY(rec.calls.contains(QStringLiteral("commit the end")));
        QVERIFY(!view.m_listening);
    }

    /*
     * A key while listening stops it at once: a letter, Return or a cursor
     * move keep the words heard so far, put in first; a backspace takes them
     * back; another field, or the keyboard going, drops them.
     */
    void aKeyEndsListening()
    {
        Recorder rec;
        Field field;
        Pre::Bridge b = field.bridge(rec);
        Pre::Controller c;
        c.setBridge(b);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        auto *d = new FakeDictation;
        c.setDictation(d);

        rec.autoCaps = true;
        c.onVoice();
        d->hear(QStringLiteral("good morning"));
        c.onText(QStringLiteral("x"));
        QCOMPARE(d->calls, (QStringList{ QStringLiteral("start en"), QStringLiteral("cancel") }));
        QCOMPARE(rec.calls.value(0), QStringLiteral("commit Good morning"));
        QCOMPARE(field.text, QStringLiteral("x"));
        QVERIFY(!d->on);

        rec.calls.clear();
        field.set(QStringLiteral("Kept"));
        c.onVoice();
        d->hear(QStringLiteral("oops"));
        c.onBackspace(false);
        QVERIFY(!d->on);
        QVERIFY(!rec.calls.join(QLatin1Char(',')).contains(QStringLiteral("commit")));
        QCOMPARE(field.text, QStringLiteral("Kept"));
        // Not listening, it is a backspace again.
        c.onBackspace(false);
        QCOMPARE(field.text, QStringLiteral("Kep"));
        field.set(QString());

        rec.calls.clear();
        c.onVoice();
        d->hear(QStringLiteral("secret"));
        c.startInput();
        QVERIFY(!d->on);
        QVERIFY(rec.calls.isEmpty());

        c.onVoice();
        d->hear(QStringLiteral("gone"));
        c.finishInput();
        QVERIFY(!d->on);
        QVERIFY(rec.calls.isEmpty());

        c.onVoice();
        d->hear(QStringLiteral("new line"));
        c.onEnter();
        QCOMPARE(rec.calls.value(0), QStringLiteral("commit New line"));
        QVERIFY(field.text.endsWith(QLatin1Char('\n')));
    }

    /*
     * Why listening stopped shows in the bar for a moment; tapping it listens
     * again. A language with no model says so, and doesn't listen.
     */
    void whyListeningStopped()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        c.setBridge(field.bridge(rec));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("en"));
        auto *d = new FakeDictation;
        c.setDictation(d);
        c.onVoice();
        d->end(QStringLiteral("Didn't catch that"));
        QCOMPARE(view.m_voiceLine, QStringLiteral("Didn't catch that"));
        const QPointF bar(view.width() / 2, view.keyboardTop() + view.barHeight() / 2);
        QVERIFY(view.pointerDown(0, bar.x(), bar.y()));
        view.pointerUp(0, bar.x(), bar.y());
        QCOMPARE(d->calls.last(), QStringLiteral("start en"));
        QVERIFY(view.m_listening);
        d->end(QStringLiteral("The microphone stopped"));
        QCOMPARE(view.m_voiceLine, QStringLiteral("The microphone stopped"));
        QTRY_VERIFY_WITH_TIMEOUT(view.m_voiceLine.isEmpty(), Pre::Controller::VOICE_PROBLEM_MS + 2000);

        d->calls.clear();
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("de"));
        c.onVoice();
        QVERIFY(d->calls.isEmpty());
        QCOMPARE(view.m_voiceLine, QStringLiteral("No speech model for Deutsch"));
    }

    /*
     * The backspace key while listening, pressed and lifted as a finger does:
     * the words heard so far go, and nothing of the text before them.
     */
    void theBackspaceKeyWhileListening()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        c.setBridge(field.bridge(rec));
        Pre::KeyboardView view;
        showKeys(view, Pre::Language::byId(QStringLiteral("en")), 1080, 1080, false, Pre::Settings::Height::Medium);
        view.setControllerObject(&c);
        c.setKeyboardState(true, false, { QStringLiteral("en") }, QStringLiteral("en"));
        auto *d = new FakeDictation;
        c.setDictation(d);
        int back = -1;
        for (int i = 0; i < view.m_zones.size(); ++i)
            if (view.m_zones[i].slot.key->kind == Pre::Kind::Backspace) back = i;
        QVERIFY(back >= 0);
        const QPointF at = view.m_zones[back].rect.center();

        field.set(QStringLiteral("zoek"));
        c.onVoice();
        d->hear(QStringLiteral("one zero"));
        QVERIFY(view.down(at.x(), at.y()));
        view.lift(true);
        QVERIFY(!d->on);
        QCOMPARE(field.text, QStringLiteral("zoek"));
        QVERIFY(!rec.calls.join(QLatin1Char(',')).contains(QStringLiteral("commit")));
        QVERIFY(view.m_voiceLine.isEmpty());

        // Not listening, the same key deletes.
        QVERIFY(view.down(at.x(), at.y()));
        view.lift(true);
        QCOMPARE(field.text, QStringLiteral("zoe"));

        // Held while listening: it stops listening, and doesn't repeat.
        c.onVoice();
        QVERIFY(view.down(at.x(), at.y()));
        QTest::qWait(700);
        view.lift(true);
        QVERIFY(!d->on);
        QCOMPARE(field.text, QStringLiteral("zoe"));
    }

    /*
     * With a physical keyboard there are no keys on screen, so no view: its
     * period starts dictation through the controller, and the candidate bar
     * shows what the controller says about it (voiceLine).
     */
    void dictationWithNoKeysOnScreen()
    {
        Recorder rec;
        Field field;
        bool prose = true;
        Pre::Bridge b = field.bridge(rec);
        b.prose = [&] { return prose; };
        b.commit = [&](const QString &t) { rec.calls << QStringLiteral("commit ") + t; field.insert(t); };
        Pre::Controller c;
        c.setBridge(b);
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("en"));
        QSignalSpy changed(&c, &Pre::Controller::voiceChanged);

        // No dictation, a field not for prose, no model for the language: it could not start.
        QVERIFY(!c.dictationReady());
        auto *d = new FakeDictation;
        c.setDictation(d);
        QVERIFY(c.dictationReady());
        // Another field, which says nothing else about itself.
        prose = false;
        QVERIFY(!c.dictationReady());
        prose = true;
        c.setDigits(QStringLiteral("0123456789"));
        QVERIFY(!c.dictationReady());
        c.setDigits(QString());
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("de"));
        QVERIFY(!c.dictationReady());
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("en"));
        QVERIFY(c.dictationReady());
        QCOMPARE(changed.count(), 0);
        QVERIFY(c.voiceLine().isEmpty());

        // Held: it listens, and says so.
        c.onVoice();
        QVERIFY(c.listening());
        QCOMPARE(c.voiceLine(), QStringLiteral("Listening… tap here to stop"));
        QCOMPARE(changed.count(), 1);
        QVERIFY2(!c.dictationReady(), "listening already");
        QCOMPARE(changed.count(), 1);

        // The words heard so far; a key keeps them, with the capital due.
        rec.autoCaps = true;
        d->hear(QStringLiteral("hello there"));
        QCOMPARE(c.voiceLine(), QStringLiteral("hello there"));
        QCOMPARE(changed.count(), 2);
        c.endDictation(true);
        QVERIFY(!c.listening());
        QCOMPARE(field.text, QStringLiteral("Hello there"));
        QVERIFY(c.voiceLine().isEmpty());
        QCOMPARE(changed.count(), 3);
        rec.autoCaps = false;

        // A backspace takes them back.
        c.onVoice();
        d->hear(QStringLiteral("never mind"));
        c.endDictation(false);
        QCOMPARE(field.text, QStringLiteral("Hello there"));
        QVERIFY(c.voiceLine().isEmpty());
        QVERIFY(!c.listening());
        // Not listening, nothing to end.
        const int before = changed.count();
        c.endDictation(true);
        QCOMPARE(changed.count(), before);
        QCOMPARE(field.text, QStringLiteral("Hello there"));

        // Why it stopped shows for a moment, and a tap on it tries again.
        c.onVoice();
        d->end(QStringLiteral("Didn't catch that"));
        QVERIFY(!c.listening());
        QCOMPARE(c.voiceLine(), QStringLiteral("Didn't catch that"));
        QTRY_VERIFY_WITH_TIMEOUT(c.voiceLine().isEmpty(), Pre::Controller::VOICE_PROBLEM_MS + 2000);

        // A tap while listening stops it, what was being said still to come.
        c.onVoice();
        d->calls.clear();
        c.onVoice();
        QCOMPARE(d->calls, QStringList{ QStringLiteral("stop") });
        d->say(QStringLiteral("done"));
        d->end();
        QCOMPARE(field.text, QStringLiteral("Hello there done"));
        QVERIFY(c.voiceLine().isEmpty());
    }

    // Changing language while listening stops it, keeping the words heard so far.
    void anotherLanguageEndsListening()
    {
        Recorder rec;
        Field field;
        Pre::Controller c;
        c.setBridge(field.bridge(rec));
        c.setKeyboardState(true, false, { QStringLiteral("en"), QStringLiteral("de") }, QStringLiteral("en"));
        auto *d = new FakeDictation;
        c.setDictation(d);
        c.onVoice();
        d->hear(QStringLiteral("before"));
        c.onLanguageFlick(1);
        QVERIFY(!d->on);
        QCOMPARE(rec.calls.value(0), QStringLiteral("commit before"));
        QCOMPARE(rec.calls.value(1), QStringLiteral("language de"));
    }

private:
    //! The period on the letters page.
    static int periodZone(const Pre::KeyboardView &view)
    {
        for (int i = 0; i < view.m_zones.size(); ++i)
            if (view.m_zones[i].slot.key->text == QLatin1String(".")) return i;
        return -1;
    }

    /*!
     * A finger's path through [word]'s keys on [layout]: straight from key to
     * key, a point every sixth of the way, each [noise] key widths off at
     * random (seeded with [seed]). Empty if a letter has no key.
     */
    static QVector<QPointF> swipePath(const Pre::SwipeDecoder::Layout &layout, const QString &word, double noise,
                                      quint32 seed)
    {
        static const QHash<QChar, QChar> finals = { { QChar(0x05DA), QChar(0x05DB) }, { QChar(0x05DD), QChar(0x05DE) },
                                                    { QChar(0x05DF), QChar(0x05E0) }, { QChar(0x05E3), QChar(0x05E4) },
                                                    { QChar(0x05E5), QChar(0x05E6) } };
        QVector<int> keys;
        for (QChar c : word.toLower()) {
            if (c.isMark()) continue;
            int k = int(layout.keys.indexOf(c));
            QString spelt = QString(c);
            if (k < 0) spelt = Pre::Language::fold(QString(finals.value(c, c)));
            for (QChar f : spelt) {
                k = int(layout.keys.indexOf(f));
                if (k < 0) return {};
                if (keys.isEmpty() || keys.last() != k) keys << k;
            }
        }
        QRandomGenerator rng(seed);
        auto gauss = [&] {
            const double u = std::max(1e-9, rng.generateDouble()), v = rng.generateDouble();
            return std::sqrt(-2 * std::log(u)) * std::cos(2 * M_PI * v);
        };
        const double sd = noise * layout.keyWidth;
        QVector<QPointF> out;
        auto at = [&](int k) { return QPointF(layout.x[k], layout.y[k]); };
        out << at(keys.first()) + QPointF(gauss() * sd, gauss() * sd);
        for (int i = 1; i < keys.size(); ++i) {
            const QPointF a = at(keys[i - 1]), b = at(keys[i]);
            for (int j = 1; j <= 6; ++j) out << a + (b - a) * (j / 6.0) + QPointF(gauss() * sd, gauss() * sd);
        }
        if (keys.size() == 1) out << out.first() + QPointF(1, 0);
        return out;
    }

    static void writeFile(const QString &path, const QByteArray &bytes)
    {
        QDir().mkpath(QFileInfo(path).path());
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(bytes);
    }

    //! A presage database with only its 1-grams, as text2ngram writes them.
    static void writePresage(const QString &path, const QList<QPair<QString, int>> &words)
    {
        QDir().mkpath(QFileInfo(path).path());
        sqlite3 *db = nullptr;
        QCOMPARE(sqlite3_open(path.toUtf8().constData(), &db), SQLITE_OK);
        QCOMPARE(sqlite3_exec(db, "CREATE TABLE _1_gram (word TEXT, count INTEGER, UNIQUE(word))",
                              nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_stmt *q = nullptr;
        QCOMPARE(sqlite3_prepare_v2(db, "INSERT INTO _1_gram VALUES (?, ?)", -1, &q, nullptr), SQLITE_OK);
        for (const auto &w : words) {
            const QByteArray word = w.first.toUtf8();
            sqlite3_bind_text(q, 1, word.constData(), int(word.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(q, 2, w.second);
            QCOMPARE(sqlite3_step(q), SQLITE_DONE);
            sqlite3_reset(q);
        }
        sqlite3_finalize(q);
        QCOMPARE(sqlite3_close(db), SQLITE_OK);
    }

    //! What is wrong with the printing on [view]'s keys now, each line starting [where].
    static QStringList printingProblems(const Pre::KeyboardView &view, const QString &where)
    {
        QStringList out;
        auto outline = [](const QString &s, const QFont &f, const QPointF &at) {
            QPainterPath path;
            path.addText(at, f, s);
            return path;
        };
        auto letters = [](const QString &s) {
            for (QChar ch : s) if (!ch.isLetter() && !ch.isMark()) return false;
            return !s.isEmpty();
        };
        QHash<qreal, qreal> lineOfRow;
        qreal px = -1;
        for (const auto &z : view.m_zones) {
            if (!z.slot.drawn || z.slot.key->kind != Pre::Kind::Char) continue;
            const Pre::Key &key = *z.slot.key;
            const QString s = view.capText(key);
            // A key with nothing on it (a number field's letters) has nothing to be out of place.
            if (s.isEmpty()) continue;
            if (px < 0) px = z.letterPx;
            if (z.letterPx != px) out << where + s + QStringLiteral(": a size of its own");
            if (letters(s)) {
                const qreal line = lineOfRow.value(z.rect.top(), z.baseline);
                lineOfRow.insert(z.rect.top(), line);
                if (z.baseline != line)
                    out << where + s + QStringLiteral(": on a line %1 px off its row's").arg(z.baseline - line);
            }
            QFont f = view.m_bold;
            f.setPixelSize(int(z.letterPx));
            const QFontMetricsF fm(f);
            const QPainterPath ink = outline(s, f, view.letterAt(z, z.rect, fm));
            const QPainterPath face = view.m_painter.capShape(z.rect);
            if (!face.contains(ink)) out << where + s + QStringLiteral(": out of its key");
            const QString a = view.altText(key);
            if (a.isEmpty()) continue;
            f.setPixelSize(int(z.letterPx * 0.7));
            const QFontMetricsF am(f);
            const QPainterPath alt = outline(a, f, view.altAt(z, z.rect, am));
            if (!face.contains(alt)) out << where + s + QStringLiteral(": its ") + a + QStringLiteral(" out of the key");
            if (alt.intersects(ink)) out << where + s + QStringLiteral(": into its ") + a;
        }
        // As large as fits: a pixel more and something would not.
        if (px >= 0 && px < view.letterSize()) {
            Pre::KeyboardView &v = const_cast<Pre::KeyboardView &>(view);
            if (v.placeLetters(px + 1))
                out << where + QStringLiteral("shrunk to %1 px where %2 fits").arg(px).arg(px + 1);
            v.fitLetters();
        }
        return out;
    }

    /*!
     * A screen the keys are laid out for: its short side, which sets dp
     * (Keyboard.qml: dp = short side / 411.43), and the keyboard's width, the
     * short side in portrait and the long one in landscape.
     */
    struct Screen
    {
        QString name;
        int shortSide;
        int width;
        bool landscape;
        //! A device's, from luneos-components, rather than one of the sweep's.
        bool measured;
    };

    /*!
     * The SettingsStub.js of luneos-components: the LuneOS devices its tests
     * pretend to be, with their screens. $LUNEOS_COMPONENTS names the
     * checkout; without it, one beside this one is looked for. Empty if there
     * is none.
     */
    static QString profilesFile()
    {
        const QString stub = QStringLiteral("/test/imports/LunaNext/Common/SettingsStub.js");
        QStringList dirs;
        if (qEnvironmentVariableIsSet("LUNEOS_COMPONENTS")) dirs << qEnvironmentVariable("LUNEOS_COMPONENTS");
        dirs << QStringLiteral(PLUGINS_DIR "/../../luneos-components");
        for (const QString &d : dirs)
            if (QFileInfo::exists(d + stub)) return QDir::cleanPath(d + stub);
        return QString();
    }

    /*!
     * The screens to lay the keys out for.
     *
     * First every phone in luneos-components' profiles (a tablet keeps the
     * LuneOS keys), each way up: the Pre Keyboard turns with the phone. Then a
     * sweep of short sides from 240 to 1440 px, in portrait and in landscape at
     * 4:3, 16:9 and 2:1, for the screens no profile has yet. The sweep steps
     * 120 px; PRE_SCREENS=full makes it 8, for the odd sizes and fractional dp
     * in between (minutes rather than seconds).
     */
    static QList<Screen> screens()
    {
        QList<Screen> out;
        const QString file = profilesFile();
        QFile f(file);
        if (!file.isEmpty() && f.open(QIODevice::ReadOnly)) {
            QString js = QString::fromUtf8(f.readAll());
            js.replace(QStringLiteral(".pragma library"), QString());
            QJSEngine engine;
            const QJSValue result = engine.evaluate(js, file);
            const QJSValue profiles = engine.globalObject().property(QStringLiteral("profiles"));
            if (result.isError() || !profiles.isObject())
                qWarning() << "Cannot read the profiles in" << file << result.toString();
            QJSValueIterator it(profiles);
            QSet<QString> seen;
            while (it.hasNext()) {
                it.next();
                const QJSValue p = it.value();
                if (p.property(QStringLiteral("tabletUi")).toBool()) continue;
                const int w = p.property(QStringLiteral("displayWidth")).toInt();
                const int h = p.property(QStringLiteral("displayHeight")).toInt();
                if (w <= 0 || h <= 0) continue;
                const int shortSide = std::min(w, h), longSide = std::max(w, h);
                for (bool landscape : { false, true }) {
                    const int width = landscape ? longSide : shortSide;
                    const QString key = QStringLiteral("%1x%2").arg(width).arg(landscape ? shortSide : longSide);
                    if (seen.contains(key)) continue;
                    seen.insert(key);
                    out << Screen{ QStringLiteral("%1 %2%3").arg(it.name(), key,
                                                             landscape ? QStringLiteral(" landscape") : QString()),
                                   shortSide, width, landscape, true };
                }
            }
        }
        const int step = qEnvironmentVariable("PRE_SCREENS") == QLatin1String("full") ? 8 : 120;
        for (int side = 240; side <= 1440; side += step) {
            out << Screen{ QStringLiteral("%1 portrait").arg(side), side, side, false, false };
            for (const auto &r : { std::make_pair(4, 3), std::make_pair(16, 9), std::make_pair(2, 1) })
                out << Screen{ QStringLiteral("%1 landscape %2:%3").arg(side).arg(r.first).arg(r.second),
                               side, side * r.first / r.second, true, false };
        }
        return out;
    }

    //! What is wrong with where [view]'s keys are, each line starting [where].
    static QStringList layoutProblems(const Pre::KeyboardView &view, const QString &where)
    {
        QStringList out;
        if (view.m_zones.isEmpty()) return { where + QStringLiteral("no keys") };
        const QRectF keys(0, view.height() - view.keysHeight(), view.width(), view.keysHeight());
        for (int i = 0; i < view.m_zones.size(); ++i) {
            const QRectF &r = view.m_zones[i].rect;
            const QString key = view.m_zones[i].slot.key->text + view.m_zones[i].slot.key->label;
            if (r.width() < 1 || r.height() < 1) out << where + key + QStringLiteral(": no room");
            if (!keys.adjusted(-0.5, -0.5, 0.5, 0.5).contains(r))
                out << where + key + QStringLiteral(": off the keyboard");
            for (int j = i + 1; j < view.m_zones.size(); ++j)
                if (r.intersected(view.m_zones[j].rect).width() > 0.5
                    && r.intersected(view.m_zones[j].rect).height() > 0.5)
                    out << where + key + QStringLiteral(": on top of another key");
            // In landscape the screen is twice as wide as ten keys of the
            // portrait shape: a key may be a little wider, not stretched. Its
            // share of its row, the row at most ten such keys, rounded to
            // whole pixels as the keys are (the number pad's three share it).
            qreal units = 0;
            for (const auto &z : view.m_zones)
                if (z.rect.top() == r.top()) units += z.slot.weight;
            if (view.m_zones[i].slot.key->kind == Pre::Kind::Char
                && r.width() > view.m_zones[i].slot.weight / units * std::round(10 * 1.35 * view.rowHeight()) + 1)
                out << where + key + QStringLiteral(": stretched, %1 wide in a row %2 tall")
                                         .arg(r.width()).arg(view.rowHeight());
        }
        // The keys in the middle, and a touch beside them goes to the key at
        // that end of its row.
        qreal left = view.width(), right = 0;
        for (const auto &z : view.m_zones) { left = std::min(left, z.rect.left()); right = std::max(right, z.rect.right()); }
        if (std::abs(left - (view.width() - right)) > 1)
            out << where + QStringLiteral("keys not in the middle: %1 px left of them, %2 right").arg(left).arg(view.width() - right);
        for (int i = 0; i < view.m_zones.size(); ++i) {
            const QRectF &r = view.m_zones[i].rect;
            const bool first = i == 0 || view.m_zones[i - 1].rect.top() != r.top();
            const bool last = i + 1 == view.m_zones.size() || view.m_zones[i + 1].rect.top() != r.top();
            if (first && view.zoneAt(0, r.center().y()) != i)
                out << where + QStringLiteral("a touch at the left edge misses the row's first key");
            if (last && view.zoneAt(view.width() - 0.5, r.center().y()) != i)
                out << where + QStringLiteral("a touch at the right edge misses the row's last key");
        }
        return out;
    }

    /*!
     * In a row without alternates (the Sym page, a number field's keypad) a
     * symbol's ink is centred on its key's face, so < > ~ { } and the digits
     * line up by their middles. A mark whose height is its meaning (. , ' ^)
     * keeps its place on the line.
     */
    static QStringList centringProblems(const Pre::KeyboardView &view, const QString &where)
    {
        QStringList out;
        for (int a = 0; a < view.m_zones.size();) {
            int b = a;
            while (b < view.m_zones.size() && view.m_zones[b].rect.top() == view.m_zones[a].rect.top()) ++b;
            bool alts = false;
            for (int k = a; k < b; ++k)
                if (view.m_zones[k].slot.drawn && view.m_zones[k].slot.key->kind == Pre::Kind::Char)
                    alts = alts || view.hasAlt(*view.m_zones[k].slot.key);
            for (int k = a; !alts && k < b; ++k) {
                const auto &z = view.m_zones[k];
                if (!z.slot.drawn || z.slot.key->kind != Pre::Kind::Char) continue;
                const QString t = view.capText(*z.slot.key);
                bool letters = !t.isEmpty();
                for (QChar c : t) letters = letters && (c.isLetter() || c.isMark());
                if (t.isEmpty() || letters || Pre::KeyboardView::placedMark(t)) continue;
                QFont f = view.m_bold;
                f.setPixelSize(std::max(1, int(z.letterPx)));
                const QRectF ink = QFontMetricsF(f).tightBoundingRect(t);
                const QRectF face = view.m_painter.capFace(QRectF(0, 0, z.rect.width(), z.rect.height()));
                const qreal off = z.baseline + (ink.top() + ink.bottom()) / 2 - face.center().y();
                if (std::abs(off) > 1)
                    out << where + t + QStringLiteral(": %1 px off the middle of its key").arg(off);
            }
            a = b;
        }
        return out;
    }

    //! [view] as a screen with [shortSide] shows it, [width] px wide, in [language], with [height] rows.
    static void showKeys(Pre::KeyboardView &view, const Pre::Language &language, int shortSide, int width,
                         bool landscape, Pre::Settings::Height height)
    {
        Pre::Settings s;
        s.language = language;
        s.languages = { language };
        s.height = height;
        view.setDp(shortSide / 411.43);
        view.setLandscape(landscape);
        view.applySettings(s);
        view.setWidth(width);
        view.setHeight(view.headroom() + view.keysHeight());
    }
};

QTEST_MAIN(TestPreKeyboard)

#include "ut_prekeyboard.moc"
