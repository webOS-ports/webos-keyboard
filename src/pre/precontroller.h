/*
 * This file is part of the LuneOS keyboard: the Pre Keyboard.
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

#ifndef PRE_CONTROLLER_H
#define PRE_CONTROLLER_H

#include "predictation.h"
#include "preemojiwords.h"
#include "preemoticons.h"
#include "presettings.h"
#include "preswipedecoder.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSharedPointer>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

class TestPreKeyboard;

namespace Pre {

class KeyboardView;

/*!
 * What the Pre Keyboard needs from LuneOS's keyboard. The Pre Keyboard is the
 * keys and the bar; the text goes through the same editor and word engine as
 * every LuneOS layout, so prediction, autocorrect, auto-capitals, the owner's
 * dictionary and the languages are theirs. The input method fills these in.
 */
struct Bridge
{
    //! A key, as a LuneOS key would send it to the event handler: press, then release.
    //! [action] is the event handler's ("space", "return", "backspace"); empty for text.
    std::function<void(const QString &label, const QString &action)> press;
    std::function<void(const QString &label, const QString &action)> release;
    //! A backspace held down was let go of without deleting (the touch was taken away).
    std::function<void()> cancelRepeat;
    //! A word from the bar: it replaces the one being typed, and goes in with a space after.
    std::function<void(const QString &word)> pick;
    //! A swiped word: it stands as the word being typed, in place of what was (none).
    std::function<void(const QString &word)> setWord;
    //! No word is being typed and the cursor is right after a letter: a swiped word would run into it.
    std::function<bool()> atWordEnd;
    //! Text put in as it is, after the word being typed: emoji, a paste, a link.
    std::function<void(const QString &text)> commit;
    //! The word being typed goes in as it is (no correction), and no word is being typed after.
    std::function<void()> finish;
    /*!
     * [before] characters before the cursor and [after] after it give way to
     * [text], as it is, the cursor after it. No word is being typed.
     */
    std::function<void(int before, int after, const QString &text)> replace;
    //! Where the cursor is in the field; -1 when the application doesn't say.
    std::function<int()> position;
    /*!
     * What else [word], at the cursor after [left], might be, likeliest first:
     * what was typed, for a word autocorrected; then the spelling checker's.
     */
    std::function<QStringList(const QString &word, const QString &left)> alternatives;
    //! The cursor moved by a key, extending the selection when [select].
    std::function<void(int dx, int dy, bool select)> cursor;
    //! Whether the next letter starts a sentence.
    std::function<bool()> autoCaps;
    //! The last [n] characters before the cursor, the word being typed included; and the next [n] after it.
    std::function<QString(int n)> before;
    std::function<QString(int n)> after;
    //! The field is for prose (free text, not hidden): a period brings its own space there.
    std::function<bool()> prose;
    /*!
     * The field takes suggestions: free text, nothing hidden, and the field
     * did not decline them - whether or not the word engine is on for it.
     * Asked of the field each time, not of what the input method last saw.
     */
    std::function<bool()> wordsWanted;
    //! The likeliest words to come after [left] (the text before the cursor, or that and a swiped word), best first.
    std::function<QStringList(const QString &left)> nextWords;
    //! Whether [word] could be added to the owner's dictionary: it is not known.
    std::function<bool(const QString &word)> canAdd;
    std::function<void(const QString &word)> addWord;
    //! Takes [word] out of the owner's dictionary, where it is one of theirs.
    std::function<void(const QString &word)> removeWord;
    //! Makes [id] the language typed in.
    std::function<void(const QString &id)> useLanguage;
    //! Calls a Luna method with no reply wanted (vibrate, launch).
    std::function<void(const QString &uri, const QString &payload)> luna;
    //! Writes the "pre" object back into the keyboard preference.
    std::function<void(const QJsonObject &pre)> savePrefs;
    //! Takes the keyboard down, as the keyboard's own choice (to open Text Assist).
    std::function<void()> hide;
    /*!
     * Puts the keys away and leaves the candidate bar: with a physical keyboard,
     * hands typing back to it (the on-screen keys were only up because asked for).
     */
    std::function<void()> collapse;
};

/*!
 * Connects the Pre Keyboard's view to LuneOS's keyboard (see Bridge), and keeps
 * the view in step with the owner's settings while it is on screen.
 */
class Controller : public QObject
{
    Q_OBJECT
    friend class ::TestPreKeyboard;
    //! The Pre Keyboard is the keyboard: set by Keyboard.qml on a phone; a tablet keeps LuneOS's own.
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    /*!
     * What the bar says about listening: "Listening...", the words heard so far,
     * or for a moment why it stopped; empty otherwise. For the candidate bar,
     * which is where it shows with a physical keyboard's period held.
     */
    Q_PROPERTY(QString voiceLine READ voiceLine NOTIFY voiceChanged)
    Q_PROPERTY(bool listening READ listening NOTIFY voiceChanged)

public:
    explicit Controller(QObject *parent = nullptr);
    ~Controller() override;

    // --- From the input method ---------------------------------------------------------

    //! What the keyboard does to the text goes through [bridge]; the controller notes when it did.
    void setBridge(const Bridge &bridge);
    //! Where emoji.txt is, and each language's emoji_words.txt (<dir>/<language>/).
    void setDataDir(const QString &dir) { m_dataDir = dir; }
    /*!
     * Speech to text for the period's microphone; the controller takes it.
     * Without one (or a model for the language) the period has no microphone.
     */
    void setDictation(Dictation *dictation);
    //! Where KLIPY keeps its state (its call count and customer id).
    void setStateDir(const QString &dir);
    /*!
     * Where the words to swipe are: the language plugins' presage databases
     * ([libDir]/<id>/database_<id>.db) and hunspell's dictionaries ([dictDir]).
     * Without them there is no swiping.
     */
    void setWordDirs(const QString &libDir, const QString &dictDir);
    //! The phone's country: which of a language's hunspell dictionaries is swiped (en_GB, en_US).
    void setCountry(const QString &country);
    //! The words swiped in the language typed in now; null till they are loaded.
    QSharedPointer<SwipeDecoder> swipeWords() const { return m_decoder; }

    bool active() const { return m_active; }
    void setActive(bool active);
    //! The "pre" object of the keyboard preference: the Pre Keyboard's look.
    void setPrefs(const QJsonObject &pre);
    //! LuneOS's keyboard size ("XS", "S", "M", "L"): the Pre Keyboard's height.
    void setKeyboardSize(const QString &size);
    //! LuneOS's keyboard settings the Pre Keyboard follows.
    void setKeyboardState(bool suggestions, bool sound, const QStringList &enabledLanguages,
                          const QString &activeLanguage);
    //! The word engine's candidates for the word being typed ([typed]); [primary] is what space would put in.
    void setCandidates(const QString &typed, const QString &primary, const QStringList &words);
    //! Whether the field takes words: the bar shows only for one that does.
    void setWordsAllowed(bool allowed);
    //! The field takes only these characters (a number, a phone number), or anything when empty.
    void setDigits(const QString &allowed);

    // --- Dictation from a physical keyboard ---------------------------------------------

    //! Whether dictation could start now: a model for the language, in a field for prose, not listening already.
    bool dictationReady();
    bool listening() const;
    QString voiceLine() const { return m_voiceLine; }
    /*!
     * A key, or another field, while listening: it stops at once, the words
     * heard so far put in when [keep].
     */
    void endDictation(bool keep);

    /*!
     * A page of the keys asked for while typing on a physical keyboard: the
     * emoji, from the candidate bar's emoji button; the symbols, from a key
     * such as the Q25's Sym, for what its keys do not print. The keys are not
     * on screen then, and the page comes up in their place when they are
     * brought back - not the letters. Its way back to the letters (ABC) goes
     * back to the physical keyboard instead, and shows the hide key.
     */
    Q_INVOKABLE void openEmojiFromHardware();
    /*!
     * The symbols page, as above. Asked again while it is up for a physical
     * keyboard, the keys go away again: Sym toggles it. False then, so the
     * caller does not bring the keys straight back.
     */
    Q_INVOKABLE bool openSymbolsFromHardware();
    //! The keys are up only for a physical keyboard's request (above).
    bool hardwareKeys() const { return m_hardwarePage != HardwarePage::None; }
    //! A way back to the letters was taken: true when that put the keys away instead.
    bool onBackToLetters();

    //! A field took the focus, or the keyboard came up for one.
    void startInput();
    void finishInput();
    //! The application told the keyboard about its text or cursor, or a capital became due.
    void update();
    /*!
     * Space or punctuation put [fixed] in place of the [typed] word. The very
     * next backspace puts back what was typed; a tap on the word offers it.
     */
    void corrected(const QString &typed, const QString &fixed);

    void setView(KeyboardView *view);

    // --- From the view -----------------------------------------------------------------

    void onText(const QString &text);
    //! One backspace, typed: a tap, or a repeat while searching.
    void onBackspace(bool word);
    //! Backspace went down ([held]) or came up; [lifted] is false when the touch was taken away.
    void onBackspaceHeld(bool held, bool lifted = true);
    void onEnter();
    void onCursor(int dx, int dy, bool select);
    void onToggleStyle();
    void onToggleHold();
    bool wantsCaps();
    void onSwipe(const QVector<float> &xs, const QVector<float> &ys, int caps);
    void onSwipeProgress(const QVector<float> &xs, const QVector<float> &ys, int caps);
    //! The [i]th word in the bar was tapped; [caps] is shift as it was: the word goes in so.
    void onPick(int i, int caps);
    bool canAdd(const QString &word);
    void onAddWord(const QString &word);
    //! Whether [word] could be deleted: the dictionaries know it.
    bool canRemove(const QString &word);
    //! [word] is never offered or corrected to again in this language; Text Assist can put it back.
    void onRemoveWord(const QString &word);
    void onPaste();
    //! A GIF or sticker from KLIPY was tapped on the emoji page, found by searching for [query].
    void onMedia(int kind, const QString &link, const QString &slug, const QString &query);
    void onLanguageFlick(int step);
    void onUseLanguage(const QString &id);
    void onOpenSettings();
    /*!
     * The period held, or the bar tapped while it says something about
     * listening: dictation starts, or stops with what was being said put in.
     */
    Q_INVOKABLE void onVoice();
    void hapticKey();
    void hapticLongPress();
    QString emojiFile() const;
    QStringList recentEmoji() const;
    void addRecentEmoji(const QString &e);
    //! The emoji page's search: the emoji the bar offers for words, all of them, for [query].
    QStringList emojiSearch(const QString &query);

Q_SIGNALS:
    void activeChanged();
    void voiceChanged();
    //! The language's words to swipe are in (or it has none).
    void swipeWordsLoaded();

public:
    //! Where the time comes from, in ms: the tests set their own.
    void setClock(const std::function<qint64()> &clock) { m_clock = clock; }

    //! Two spaces at most this far apart (ms) after a word are a period.
    static constexpr qint64 DOUBLE_SPACE_MS = 1000;
    //! The cursor moving this long (ms) after the keyboard's last change to the text is the owner's doing.
    static constexpr qint64 OWN_EDIT_MS = 400;
    //! The buzz for a word autocorrected, with vibration on (ms): firmer than a key at Light or Firmer.
    static constexpr int CORRECTED_MS = 45;
    //! A long press buzzes this much longer (ms) than a key at the same strength.
    static constexpr int LONG_PRESS_EXTRA_MS = 25;
    //! Why listening stopped shows in the bar this long (ms).
    static constexpr int VOICE_PROBLEM_MS = 2500;

    /*!
     * The word the cursor is in or touching, in text ending in [before] and
     * going on with [after]: its parts either side of the cursor. Empty for
     * none, a number, or part of an address, a link or a #tag.
     */
    static QString wordAround(const QString &before, const QString &after, int *nBefore, int *nAfter);

private:
    /*!
     * The Pre's punctuation, between the keys and the editor: a double space
     * after a word is ". ", a period, comma, question or exclamation mark,
     * colon or semicolon brings its own space (which a space typed on top of
     * is absorbed by), and sentence punctuation typed after a space goes
     * against the word ("word ," is "word, "). A colon or semicolon may start
     * a text face instead (as Android's 1.4.3): when the next key carries one
     * on, the colon goes back where it was typed and its space goes, so "hi :)"
     * stays "hi :)"; a face's letter (":D") may as well start a word
     * ("Note : Do"), so that waits for what ends it. True when it typed [text]
     * itself; false leaves [text] to be typed as it is.
     */
    bool punctuate(const QString &text);
    //! onText(), but for what it keeps of the text after.
    void typeText(const QString &text);
    //! A character or a space, through the event handler, as a key of LuneOS's own.
    void key(const QString &text);
    void backspaceKey();
    //! Whether text ending in [before] wants a space after the punctuation (. , ? ! : ;) that ends it.
    static bool punctuationWantsSpace(const QString &before, const QString &after);
    //! The keyboard's own space ([m_autoTail]) is still the last thing typed.
    bool autoSpaced() const;
    //! A space typed after a word is the last thing typed; [digit]: after a number.
    bool spaceAfterWord(bool *digit = nullptr) const;
    /*!
     * A face's letter waited for what ends it ("hi: D"): it was a face, so its
     * colon goes against it ("hi :D"), unless a word goes on after the cursor.
     */
    void endFace();
    //! Nothing typed may become a text face any more.
    void forgetFace();
    //! The text face the cursor is just past (a space after it allowed), for the bar to offer its emoji.
    Emoticons::Face face() const;
    qint64 now() const;

    void applySettings();
    //! The settings as the view has them: swiping only once there are words to swipe.
    Settings shown() const;
    void loadWords();
    void wordsLoaded(const QString &id, const QSharedPointer<SwipeDecoder> &words);
    //! The words the owner deleted from [id]'s dictionary (Settings::removed()) taken out of [words].
    void forgetRemoved(const QString &id, const QSharedPointer<SwipeDecoder> &words) const;
    //! [word] as shift typed it.
    QString cased(const QString &word, int caps) const;
    //! A swipe's words, best first, as shift typed them ([caps]): they go in.
    void swiped(QStringList found, int caps);
    //! The guesses for a swipe still going on, if they are still the latest.
    void liveGuesses(quint64 generation, const QStringList &found);
    void showBar();
    //! With no word typed, after a space or at the start: the likeliest next words for the bar.
    QStringList nextWords();
    //! After a swipe: the likeliest words to come after the swiped one.
    QStringList nextAfterSwipe();
    //! The likeliest next words after [left], asked once for the same text.
    QStringList nextFor(const QString &left);
    //! With no word typed: what the word at the cursor might be, if it was tapped; else the next words.
    QStringList idleWords();
    //! The word at the cursor was tapped, or the cursor is inside it: what else it might be.
    QStringList wordFixes();
    /*!
     * Emoji suggestions with no word being typed: the word engine is off (no
     * prediction and no spelling checker), so letters go straight into the
     * field, in one that would take suggestions.
     */
    bool emojiWithoutWords() const;
    //! A backspace straight after an autocorrection: what was typed is put back. False if it wasn't.
    bool undoCorrection();
    void offerPaste();

    // Dictation.
    //! It could start here: a model for the language, in a field for prose.
    bool canDictate() const;
    //! The period's microphone, and what the bar says about listening, to the view.
    void showVoice();
    void dictationPartial(const QString &text);
    void dictationFinal(const QString &text);
    void dictationStopped(const QString &problem);
    void voiceProblem(const QString &problem);

    void writePrefs(const QJsonObject &pre);
    void vibrate(int ms);

    QPointer<KeyboardView> m_view;
    Bridge m_bridge;
    QString m_dataDir;
    bool m_active = false;
    QJsonObject m_prefs;
    Settings m_settings;
    bool m_wordsAllowed = true;
    QString m_digits;

    QString m_typed;
    QString m_primary;
    QStringList m_candidates;
    //! The next words, and the text before the cursor they were asked for.
    QStringList m_next;
    QString m_nextFor;
    QStringList m_bar = { QString(), QString(), QString() };
    bool m_deleting = false;
    //! The backspace held put back what was typed for a correction: let go, it deletes nothing.
    bool m_undone = false;
    QString m_clipDone;

    // Punctuation (see punctuate()).
    std::function<qint64()> m_clock;
    qint64 m_lastSpaceAt;
    //! The text the keyboard's own space ends (". "), while it is the last thing typed.
    QString m_autoTail;
    //! A space typed after a word is the last thing typed.
    bool m_spaceIsLast = false;
    //! A digit is, by the keyboard's own reckoning: an app may be slow to show it.
    bool m_digitIsLast = false;
    /*!
     * After a colon or semicolon that brought its space: what it was typed as
     * (" :" when it snapped from after the owner's space, ":" when not), and
     * whether any text face may follow or only one that can't start a phrase
     * (after a word, "note: (see)" is prose). See punctuate().
     */
    QString m_emote;
    bool m_emoteLoose = false;
    //! A face's letter typed after such a colon ("hi: D"), and what it becomes if the face ends there ("hi :D").
    QString m_emoteTyped;
    QString m_emoteFace;

    //! The bar's right-hand place holds an emoji for the middle word, not a word.
    bool m_barEmoji = false;
    //! The page a physical keyboard asked for; see openEmojiFromHardware().
    enum class HardwarePage { None, Symbols, Emoji };
    HardwarePage m_hardwarePage = HardwarePage::None;
    void showHardwarePage();
    void backToHardware();
    //! The page was for the field it was asked for in: with that left, the keys
    //! go, or the next field came up with them. Not at once, as a field can lose
    //! the focus and have it back in the same moment.
    QTimer m_leftField;
    //! With the word engine off (emojiWithoutWords()): the word in the field, ending at the
    //! cursor, the bar's emoji is for.
    QString m_bareWord;
    //! The bar's emoji is for the text face before the cursor, which it replaces.
    Emoticons::Face m_barFace;

    // Fixing words.
    //! When the keyboard last changed the text; and the cursor moved since by the owner's hand.
    qint64 m_ownEditAt;
    bool m_tapped = false;
    int m_position = -1;
    //! The last autocorrection, till anything but a backspace is typed.
    QString m_fixTyped;
    QString m_fixed;
    //! The word at the cursor the bar offers others for (its parts either side of the cursor).
    QString m_barWord;
    int m_barWordBefore = 0;
    int m_barWordAfter = 0;
    //! What it was asked about, and the answer.
    QString m_fixesFor;
    QStringList m_fixes;
    //! The emoji for words in [m_emojiFor], read the first time it is wanted.
    EmojiWords m_emojiWords;
    QString m_emojiFor;
    const EmojiWords &emojiWords();

    // Dictation.
    QPointer<Dictation> m_dictation;
    //! The words heard so far of what is being said.
    QString m_voicePartial;
    //! Why listening stopped, while the bar says so; when it began to.
    QString m_voiceProblem;
    qint64 m_voiceProblemAt = 0;
    //! Whether the period has its microphone, and for which field and language that was worked out.
    bool m_voiceMic = false;
    //! What voiceLine() says, and whether it was listening, as last told.
    QString m_voiceLine;
    bool m_voiceListening = false;
    QString m_voiceFor;

    // Swipe to type.
    QString m_libDir;
    QString m_dictDir;
    QString m_country;
    //! Each language's words, the last few used; and the one's typed in now.
    QHash<QString, QSharedPointer<SwipeDecoder>> m_decoders;
    QStringList m_decoderOrder;
    QSharedPointer<SwipeDecoder> m_decoder;
    QString m_loading;
    //! The swiped word standing as the word being typed, and the other guesses for it.
    QString m_swiped;
    QStringList m_swipeGuesses;
    /*!
     * The bar after a swipe holds the next words: its left place is the
     * swipe's other guess, to swap in, and the middle and right go after the
     * swiped word.
     */
    bool m_barAfterSwipe = false;
    //! The guesses while the finger is still moving.
    QStringList m_live;
    //! Which swipe the guesses being worked out are for: any newer one makes them moot.
    std::shared_ptr<std::atomic<quint64>> m_liveGeneration = std::make_shared<std::atomic<quint64>>(0);
    //! Loading and live guesses, one at a time, off the keyboard's thread. Last, so it goes first.
    QThreadPool m_pool;
};

} // namespace Pre

#endif // PRE_CONTROLLER_H
