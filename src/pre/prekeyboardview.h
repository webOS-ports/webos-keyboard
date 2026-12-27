/*
 * This file is part of the LuneOS keyboard: the Pre Keyboard.
 *
 * Copyright (C) 2026 Alan Morford <alan-morford@users.noreply.github.com>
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

#ifndef PRE_KEYBOARDVIEW_H
#define PRE_KEYBOARDVIEW_H

#include "preemojipanel.h"
#include "preklipy.h"
#include "prekeymap.h"
#include "prepainter.h"
#include "presettings.h"
#include "preswipedecoder.h"

#include <QElapsedTimer>
#include <QFont>
#include <QHash>
#include <QFontMetricsF>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QStringList>
#include <QSet>
#include <QTimer>
#include <QVector>

class TestPreKeyboard;

namespace Pre {

class Controller;

/*!
 * The Palm Pre's keyboard as a Quick item, in one of two styles: Orange, with the
 * alternates and the orange key printed orange as on the Pre, or White, all
 * printing white.
 *
 * The item is taller than its keys by headroom, which is transparent: the key
 * preview and the press-and-hold balloon are drawn there. Only the keys are the
 * panel the application makes room for (keysRect); a popup up there is added to
 * the window's input mask while it shows (popupRect).
 */
class KeyboardView : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(QObject *controller READ controllerObject WRITE setControllerObject NOTIFY controllerChanged)
    //! Device pixels per dp: the screen's dpi / 160, as Android counts.
    Q_PROPERTY(qreal dp READ dp WRITE setDp NOTIFY dpChanged)
    //! The keys' height, the bar included: what the application makes room for.
    Q_PROPERTY(qreal keysHeight READ keysHeight NOTIFY geometryChanged)
    //! The room above the keys for popups.
    Q_PROPERTY(qreal headroom READ headroom NOTIFY geometryChanged)
    //! Where a popup is drawn now, in the item's coordinates; empty when there is none.
    Q_PROPERTY(QRectF popupRect READ popupRect NOTIFY popupRectChanged)
    Q_PROPERTY(bool landscape READ landscape WRITE setLandscape NOTIFY geometryChanged)

public:
    explicit KeyboardView(QQuickItem *parent = nullptr);
    ~KeyboardView() override;

    QObject *controllerObject() const;
    void setControllerObject(QObject *controller);
    qreal dp() const { return m_dp; }
    void setDp(qreal dp);
    bool landscape() const { return m_landscape; }
    void setLandscape(bool landscape);
    qreal keysHeight() const;
    qreal headroom() const;
    QRectF popupRect() const { return m_popupRect; }

    void paint(QPainter *painter) override;

    // What the controller tells the view.
    void applySettings(const Settings &s);
    const Settings &settings() const { return m_settings; }
    /*!
     * Three words, left to right; the middle one is the likeliest. "" leaves a
     * place empty. [emoji]: the right-hand one is an emoji for the middle word.
     */
    void setSuggestions(const QStringList &words, bool emoji = false);
    void setPasteOffered(bool offered);
    /*!
     * Dictation: the period shows its microphone ([mic]), lit while
     * [listening]; [line] across the whole bar, while there is one, says what
     * is being heard, or why listening stopped. Tapping it calls onVoice.
     */
    void setVoice(bool mic, bool listening, const QString &line);
    bool pasteOffered() const { return m_pasteOffered; }
    //! Swiping may happen here: switched on, and a field for words (not a password, say).
    void setWordsAllowed(bool allowed) { m_wordsAllowed = allowed; }
    /*!
     * The field takes only [allowed] (a number: digits, sign and separators; a
     * phone number: the dial characters), or anything when it is empty. The
     * letters then give way to the number pad: the digits, big, three across,
     * with what else the field takes held on the 0.
     */
    void setDigits(const QString &allowed);
    //! The language just changed: its name shows bright on the space bar, then fades.
    void flashLanguage();
    //! Opens the add-to-dictionary popup for [word] from outside the bar.
    void ask(const QString &word);
    //! The field has moved on: offer a capital where it wants one, unless shift was chosen by hand.
    void updateCaps();
    //! A new field: start from the letters, nothing held.
    void reset();
    //! The emoji page, or the symbols, from outside the keys (a physical keyboard's request).
    void showEmoji();
    void showSymbols();
    //! Where the letters are, for the swipe decoder; false when they aren't all laid out.
    bool swipeLayout(SwipeDecoder::Layout &out) const;
    //! The keyboard went down: the GIFs stop moving.
    void hidden();
    //! A word for a moment over the GIFs or stickers ("Sent as a link").
    void mediaSays(Klipy::Kind kind, const QString &s, int ms = 2500);

    static constexpr int CAPS_NONE = 0;
    static constexpr int CAPS_FIRST = 1;
    static constexpr int CAPS_ALL = 2;

Q_SIGNALS:
    void controllerChanged();
    void dpChanged();
    void geometryChanged();
    void popupRectChanged();
    //! A key went down and the owner wants a click: QML plays it.
    void keyClick();

protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void touchEvent(QTouchEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void touchUngrabEvent() override;
    void mouseUngrabEvent() override;

private:
    friend class ::TestPreKeyboard;

    enum class Shift { Off, Once, Lock };
    enum class Page { Letters, Symbols, Emoji, Pad };

    /*!
     * A key and where it is. A character key also has its printing worked out
     * with the rest of its page (fitLetters): the letter's size, and its
     * baseline as a distance down from the key's top.
     */
    struct Zone { Slot slot; QRectF rect; qreal letterPx = 0; qreal baseline = 0; };

    // Sizes
    qreal rowHeight() const;
    qreal topBorder() const;
    qreal bottomPad() const;
    bool barShown() const;
    qreal barHeight() const;
    qreal cellH() const;
    qreal popupPad() const;
    qreal keyboardTop() const;
    qreal keysWidth() const;
    int keyRows() const;
    static bool placedMark(const QString &s);
    qreal keysLeft() const;
    QRectF rowRect(int i) const;
    void layoutKeys();
    const Rows &rows() const;
    void show(Page p);
    void showPage(Page p);

    // Drawing
    void drawKey(QPainter &p, const Zone &z);
    void cornerIcon(QPainter &p, Corner corner, const QRectF &r);
    bool holds(const Key &key) const;
    void holdDot(QPainter &p, const Key &key, const QRectF &r);
    void drawLanguageFlash(QPainter &p, const QRectF &box);
    void functionLabel(QPainter &p, const QString &s, const QRectF &box);
    qreal letterSize() const;
    qreal inset(const QRectF &r) const;
    QString capText(const Key &key) const;
    QString altText(const Key &key) const;
    bool hasAlt(const Key &key) const;
    QStringList faces(const Key &key) const;
    void fitLetters();
    bool placeLetters(qreal px);
    QPointF letterAt(const Zone &z, const QRectF &box, const QFontMetricsF &fm) const;
    QPointF letterAt(const Zone &z, const QRectF &box, const QFontMetricsF &fm, const QString &s) const;
    QPointF altAt(const Zone &z, const QRectF &box, const QFontMetricsF &fm) const;
    void drawCap(QPainter &p, const Zone &z, const QRectF &box);
    void centred(QPainter &p, const QString &s, const QRectF &r);
    qreal fitted(const QString &s, qreal size, qreal room) const;
    QString output(const Key &key) const;
    void drawPreview(QPainter &p);
    void bubble(QPainter &p, const QRectF &r);
    void drawExtended(QPainter &p);
    void drawBar(QPainter &p, const QRectF &r);
    void drawAsk(QPainter &p);
    void drawMenu(QPainter &p);
    void drawTrail(QPainter &p);
    void updatePopupRect();
    void drawSearch(QPainter &p, const QRectF &r);
    QRectF searchBack(const QRectF &bar) const;

    // Searching KLIPY: the letters type into a search field drawn in the bar.
    void startSearch(EmojiPanel::Tab tab, const QString &query);
    void endSearch(bool go);
    //! Typed text: into the search while there is one, else the application.
    void send(const QString &s);
    void sendBackspace(bool word);
    //! A change that may show or hide the bar: the keys move, and the application is told.
    void barChange(const std::function<void()> &change);

    // Press and hold
    QStringList extendedFor(const Key &key) const;
    qreal cellW() const;
    static int perLine(int n) { return n > 6 ? (n + 1) / 2 : n; }
    void showExtended(const Zone &z);
    QRectF cell(int i, int count, const QRectF &frame) const;
    int extendedAt(qreal x, qreal y) const;
    void startCursor(qreal x, qreal y);
    void moveCursor(qreal x, qreal y);

    // The globe's menu: the languages checked. Over [anchor]'s key (the globe's when -1).
    void showMenu(int anchor = -1);
    int menuAt(qreal x, qreal y) const;
    QRectF menuRow(int i) const;

    // Touch
    int zoneAt(qreal x, qreal y) const;
    int barCell(qreal x, qreal y) const;
    bool pointerDown(int id, qreal x, qreal y);
    void pointerMove(int id, qreal x, qreal y);
    void pointerUp(int id, qreal x, qreal y);
    void pointerCancel();
    bool down(qreal x, qreal y);
    void move(qreal x, qreal y);
    bool flickedLanguage(qreal x, qreal y);
    void lift(bool up);
    void commit();
    void type(const QString &s, bool usedAlt);
    void press(int zone);
    void onHold();
    void onRepeat();
    void onBarHold();
    void stopRepeat(bool lifted = false);
    void keyFeedback();
    bool canSwipe(const Zone &z) const;
    void addSwipePoint(qreal x, qreal y);
    int capsNow() const;
    QString withShift(const QString &w) const;
    qreal swipeStart() const { return width() / 10 * 0.6; }
    bool askTouch(int phase, qreal x, qreal y);
    bool menuTouch(int phase, qreal x, qreal y);
    static qint64 now();

    QPointer<Controller> m_controller;
    qreal m_dp = 2;
    bool m_landscape = false;
    Settings m_settings;
    Painter m_painter;
    EmojiPanel m_emoji;
    QFont m_bold;

    Shift m_shift = Shift::Off;
    bool m_autoShift = false;
    Alt m_alt = Alt::Off;
    qint64 m_lastAltTap;
    Page m_page = Page::Letters;

    QVector<Zone> m_zones;
    //! How far in from their corners this page's alternates are printed (placeLetters).
    qreal m_altStep = 0;
    //! The pages laid out so far (fitLetters), by language, page and size.
    struct Fit { qreal px = 0; qreal altStep = 0; QVector<qreal> baselines; };
    QHash<QString, Fit> m_fits;
    int m_pressed = -1;
    int m_preview = -1;

    // Press and hold: accents.
    QStringList m_extended;
    QRectF m_extendedFrame;
    int m_extendedIndex = 0;

    // Press and hold: space moves the cursor; held still and let go, the languages.
    bool m_cursorMode = false;
    bool m_cursorMoved = false;
    qreal m_cursorX = 0, m_cursorY = 0;

    // The suggestion bar.
    QStringList m_words = { QString(), QString(), QString() };
    int m_barPressed = -1;
    bool m_barEmoji = false;
    bool m_pasteOffered = false;
    bool m_wordsAllowed = true;
    // Dictation (setVoice).
    bool m_voiceMic = false;
    bool m_listening = false;
    QString m_voiceLine;
    //! What the field takes, when it takes only that (see setDigits).
    QString m_digits;
    qint64 m_flashAt;

    // A search for GIFs or stickers being typed (m_searching), and what is typed.
    bool m_searching = false;
    EmojiPanel::Tab m_searchTab = EmojiPanel::Tab::Gif;
    QString m_searchText;

    // Holding a word in the bar: add it to the dictionary, or delete one it has.
    QString m_asking;
    bool m_askingRemove = false;
    QRectF m_askBox, m_askYes, m_askNo;
    bool m_askDown = false;
    int m_askPressed = 0;

    // The globe's menu.
    QStringList m_menu;
    QRectF m_menuFrame;
    //! The menu's rows per column, and a column's width.
    int m_menuRows = 1;
    qreal m_menuColW = 0;
    int m_menuPressed = -1;
    bool m_menuDown = false;

    // Swipe to type.
    QVector<float> m_swipeX, m_swipeY;
    bool m_swipeMaybe = false;
    bool m_swiping = false;
    qint64 m_lastLive = 0;

    // Touch.
    int m_finger = -1;
    //! The fingers on the view, to know a press sent twice by.
    QSet<int> m_fingersDown;
    bool m_spent = false;
    bool m_held = false;
    qreal m_downX = 0, m_downY = 0;
    int m_repeats = 0;
    bool m_deleting = false;
    QTimer m_holdTimer;
    QTimer m_repeatTimer;
    QTimer m_barHoldTimer;
    QTimer m_frameTimer;
    QRectF m_popupRect;
};

} // namespace Pre

#endif // PRE_KEYBOARDVIEW_H
