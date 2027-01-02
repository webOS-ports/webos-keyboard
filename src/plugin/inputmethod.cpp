/*
 * This file is part of Maliit Plugins
 *
 * Copyright (C) 2011 Nokia Corporation and/or its subsidiary(-ies). All rights reserved.
 *
 * Contact: Mohammad Anwari <Mohammad.Anwari@nokia.com>
 *
 * Redistribution and use in source and binary forms, with or without modification,
 * are permitted provided that the following conditions are met:
 *
 * Redistributions of source code must retain the above copyright notice, this list
 * of conditions and the following disclaimer.
 * Redistributions in binary form must reproduce the above copyright notice, this list
 * of conditions and the following disclaimer in the documentation and/or other materials
 * provided with the distribution.
 * Neither the name of Nokia Corporation nor the names of its contributors may be
 * used to endorse or promote products derived from this software without specific
 * prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
 * THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 */

#include "inputmethod.h"
#include "inputmethod_p.h"

#include "coreutils.h"

#include <QQuickItem>
#include "models/key.h"
#include "models/text.h"
#include "models/keyarea.h"
#include "models/wordribbon.h"
#include "models/wordcandidate.h"
#include "models/layout.h"
#include "keyboardlogging.h"

#include <QElapsedTimer>
#include <QRegularExpression>
#include <QTimer>
#include <algorithm>


#include "view/setup.h"

#include <maliit/plugins/subviewdescription.h>
#include <maliit/plugins/updateevent.h>
#include <maliit/namespace.h>

#include <QFile>
#include <QScreen>
#include <QGuiApplication>
#include <QApplication>
#include <QWidget>


class MImUpdateEvent;

using namespace MaliitKeyboard;

namespace {

Qt::ScreenOrientation rotationAngleToScreenOrientation(int angle)
{
    const bool portraitIsPrimary = QGuiApplication::primaryScreen()->primaryOrientation()
        == Qt::PortraitOrientation;

    switch (angle) {
        case 0:
            return portraitIsPrimary ? Qt::PortraitOrientation
                                     : Qt::LandscapeOrientation;
            break;
        case 90:
            return portraitIsPrimary ? Qt::InvertedLandscapeOrientation
                                     : Qt::PortraitOrientation;
            break;
        case 180:
            return portraitIsPrimary ? Qt::InvertedPortraitOrientation
                                     : Qt::InvertedLandscapeOrientation;
            break;
        case 270:
        default:
            return portraitIsPrimary ? Qt::LandscapeOrientation
                                     : Qt::InvertedPortraitOrientation;
            break;
    }
}

const QString g_maliit_keyboard_qml(LUNEOS_KEYBOARD_DATA_DIR "/Keyboard.qml");

//! A key held to change what the next one does, not one that does anything itself.
bool isModifierKey(Qt::Key key)
{
    switch (key) {
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
    case Qt::Key_Meta:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R:
    case Qt::Key_CapsLock:
        return true;
    default:
        return false;
    }
}

Key overrideToKey(const SharedOverride &override)
{
    Key key;

    key.rLabel() = override->label();
    key.setIcon(override->icon().toUtf8());
    // TODO: hightlighted and enabled information are not available in
    // Key. Should we just really create a KeyOverride model?

    return key;
}

} // unnamed namespace

InputMethod::InputMethod(MAbstractInputMethodHost *host)
    : MAbstractInputMethod(host)
    , d_ptr(new InputMethodPrivate(this, host))
{
    Q_D(InputMethod);

    // FIXME: Reconnect feedback instance.
    Setup::connectAll(&d->event_handler, &d->editor);
    connect(&d->editor,  SIGNAL(autoCapsActivated()), this, SIGNAL(activateAutocaps()));
    // A held backspace let go: the word at the cursor is looked up once, for
    // what is left (updateSpellingSuggestions() waited).
    connect(&d->editor, &AbstractTextEditor::deletingChanged, this, [this](bool deleting) {
        Q_D(InputMethod);

        if (deleting)
            return;
        QString text;
        int position;
        const bool ok = d->host->surroundingText(text, position);
        updateSpellingSuggestions(ok ? text : QString(), ok ? position : -1);
    });
    connect(&d->editor, &AbstractTextEditor::autoCorrected, this,
            [this](const QString &original, const QString &corrected, const QString &left) {
        Q_D(InputMethod);

        d->autoCorrectedOriginal = original;
        d->autoCorrectedWord = corrected;
        d->autoCorrectedLeft = left.right(kAutoCorrectedContext);
    });

    connect(this, SIGNAL(contentTypeChanged(TextContentType)), this, SLOT(setContentType(TextContentType)));
	connect(this, SIGNAL(keyboardSizeChanged(QString)), this, SLOT(setKeyboardSize(QString)));
    connect(this, SIGNAL(keyboardLayoutChanged(QString)), this, SLOT(setKeyboardLayout(QString)));
    connect(this, SIGNAL(activeLanguageChanged(QString)), d->editor.wordEngine(), SLOT(onLanguageChanged(QString)));
    // After the word engine has its new language: the bar was the old one's.
    connect(this, SIGNAL(activeLanguageChanged(QString)), &d->editor, SLOT(refreshCandidates()));
    connect(d->m_geometry, SIGNAL(visibleRectChanged()), this, SLOT(onVisibleRectChanged()));
    connect(d->m_geometry, SIGNAL(popoverRectChanged()), this, SLOT(updateWindowMask()));

    // Hardware T9 multi-tap inactivity timer: when it fires, the character
    // currently being cycled is committed and the next keypress starts anew.
    d->t9Timer = new QTimer(this);
    d->t9Timer->setSingleShot(true);
    d->t9Timer->setInterval(1500); // multi-tap commit window: academic (MacKenzie) 1.5s; Android uses 2s
    connect(d->t9Timer, SIGNAL(timeout()), this, SLOT(finalizeT9()));
    // How long a keypad key is held before it types its digit. A choice, not
    // a measurement: well past a tap, which was down for 98-122ms where it
    // was timed (3ac01e51), and short enough not to feel like waiting.
    d->t9HoldTimer = new QTimer(this);
    d->t9HoldTimer->setSingleShot(true);
    d->t9HoldTimer->setInterval(500);
    connect(d->t9HoldTimer, SIGNAL(timeout()), this, SLOT(holdT9()));

    // The keyboard the profile matched names its own layout, and the framework
    // reports it onward as PalmSystem.deviceInfo.keyboardType. Connected rather
    // than read once: a keyboard can arrive after this constructor has run, and
    // on a detachable one it can also leave.
    connect(&d->hardwareKeyboard, &HardwareKeyboard::profileChanged,
            this, &InputMethod::onHardwareProfileChanged);
    onHardwareProfileChanged();

    // Caps Lock is shown in the status bar, which is the shell's; see
    // onHardwareLevelChanged().
    connect(&d->hardwareKeyboard, &HardwareKeyboard::levelChanged,
            this, &InputMethod::onHardwareLevelChanged);

    // A physical keyboard's period held long enough listens, as the Pre
    // Keyboard's own does; see processKeyEvent().
    connect(&d->periodHold, &PeriodHold::held, this, [d] {
        qCInfo(lcKeys, "period held: dictating");
        d->pre.hapticLongPress();
        d->pre.onVoice();
    });
    // With the keys hidden, the candidate bar is where listening shows; it has
    // to be up for that whether the word engine is on or not.
    connect(&d->pre, &Pre::Controller::voiceChanged, this, [this, d] {
        const bool shown = !d->pre.voiceLine().isEmpty();
        if (shown == d->panel.voice()) return;
        d->panel.setVoice(shown);
        applyPanelVisibility();
    });

    d->registerFeedbackSetting();
    d->registerAutoCorrectSetting();
    d->registerAutoCapsSetting();
    d->registerStickyShiftSetting();
    d->registerWordEngineSetting();
    d->registerCountry();
    d->registerActiveLanguage();
    d->registerEnabledLanguages();
    d->registerKeyboardSize();
    d->setUpPreKeyboard();
    d->registerKeyboardLayout();
	
    //fire signal so all listeners know what active language is
    Q_EMIT activeLanguageChanged(d->activeLanguage);
	
    //fire signal so all listeners know what keyboard size is
    Q_EMIT keyboardSizeChanged(d->keyboardSize);

    //fire signal so all listeners know what keyboard layout is
    Q_EMIT keyboardLayoutChanged(d->keyboardLayout);

    // Setting layout orientation depends on word engine and hide word ribbon
    // settings to be initialized first:
    d->setLayoutOrientation(d->appsCurrentOrientation);

    d->view->setSource(QUrl::fromLocalFile(g_maliit_keyboard_qml));
    syncPanelWindowToScreen();

    /*
     * The mask follows the window's size, at once.
     *
     * The compositor takes the panel's rectangle from the mask, and scales it
     * by the window it is on. When the window changes size - the shell turned
     * between portrait and landscape, often while the panel was hidden behind
     * an application that does not turn - the mask still held the rectangle
     * for the old size until QML had laid out again, and the next show sent
     * that to the application scaled into the new one: on a sargo, landscape's
     * 2220x552 strip at 353 became 1080x1247 at 798 in portrait, and Memos
     * shrank to make room for a keyboard twice the real one's height and did
     * not grow back. So the strip is put back on the bottom of the window as
     * soon as the window changes, and QML corrects its height a moment later.
     */
    connect(d->view, &QWindow::widthChanged, this, [this](int) { maskPanelStrip(); });
    connect(d->view, &QWindow::heightChanged, this, [this](int) { maskPanelStrip(); });

    // The panel window has to keep following the screen, not just start on it.
    // See syncPanelWindowToScreen() for what goes wrong when it does not.
    if (QScreen *screen = qGuiApp->primaryScreen()) {
        connect(screen, &QScreen::geometryChanged,
                this, [this](const QRect &) { syncPanelWindowToScreen(); });
    }
}

InputMethod::~InputMethod()
{}

/*! \brief Put the panel window back on the whole screen if it has drifted off.
 *
 * The keyboard is drawn into a strip along the bottom of the window and the
 * rest is masked away (maskPanelStrip()), so the window is the screen's size,
 * or the strip the shell gives it between its status bar and gesture area -
 * not the keyboard's. The shell stretches the window across that strip, so a
 * window put back to the screen from it was drawn squeezed:
 * panelWindowKeepsGeometry() says which sizes are kept.
 *
 * It was set once, at construction, and then left alone - which is wrong,
 * because it is not ours alone to decide. The webos shell integration resizes
 * a client window when the compositor configures it, and on a device whose
 * usable height changes - a status bar appearing, a notch inset being applied,
 * an output mode settling after startup - the panel window is resized with it
 * and nothing ever puts it back. Measured on a sargo: the height walked 2220
 * to 2145 to 2045 and stayed there, and of 219 attempts to show the panel the
 * 162 made at 2045 never became exposed while every one made at 2145 or 2220
 * did. On a phone with no hardware keyboard that is the keyboard simply not
 * appearing, with nothing in the state machine to explain it - panelWanted()
 * says yes, the window is told to show, and nothing arrives.
 *
 * So it is re-asserted before every show rather than trusted to have survived.
 * Cheap, and it cannot be got wrong by a configure we did not expect. (The
 * shell's own strip is kept since the mask follows the window's size: see
 * panelWindowKeepsGeometry().)
 */
void InputMethod::syncPanelWindowToScreen()
{
    Q_D(InputMethod);

    const QScreen *screen = qGuiApp->primaryScreen();

    if (!screen)
        return;

    const QRect want = screen->geometry();

    // The screen itself, or the shell's landscape strip: see
    // panelWindowKeepsGeometry() for why the second is not the shrinking this
    // guards against.
    if (panelWindowKeepsGeometry(d->view->geometry(), want))
        return;

    qCInfo(lcHwKeyboard, "panel window: geometry %dx%d -> %dx%d (screen)",
           d->view->width(), d->view->height(), want.width(), want.height());

    d->view->setGeometry(want);
}

//! \brief Told by the framework that a field wants the panel.
//!
//! Whether anything appears is applyPanelVisibility()'s decision, because with a
//! physical keyboard attached this is no longer the same question.
void InputMethod::show()
{
    Q_D(InputMethod);

    d->panel.setFocused(true);

    if (d->pre.active())
        d->pre.startInput();

    // After what is already queued. A field that refuses the panel says so
    // right behind the activation that brought us here, and showing the window
    // takes long enough on a slow device to be seen before that is read.
    QTimer::singleShot(0, this, &InputMethod::applyPanelVisibility);
}

void InputMethod::hide()
{
    Q_D(InputMethod);

    // Here as well as in closeOskWindow(), which does nothing when the window
    // is already down.
    d->editor.cancelRepeat();
    d->panel.setFocused(false);
    // Listening started from a physical keyboard needs no Pre Keyboard to be
    // active; what it heard has nowhere to go now.
    d->periodHold.reset();
    d->pre.endDictation(false);
    if (d->pre.active())
        d->pre.finishInput();
    applyPanelVisibility();
}

bool InputMethod::hardwareKeyboardActive() const
{
    Q_D(const InputMethod);

    return d->panel.hardware();
}

bool InputMethod::keysCollapsed() const
{
    Q_D(const InputMethod);

    return d->panel.keysHidden();
}

void InputMethod::commitEmoji(const QString &emoji)
{
    Q_D(InputMethod);

    // Whatever word was being typed is finished first, so the emoji does not
    // join it and get carried off by the next correction.
    d->editor.commit();

    // Straight to the application, through the host: the editor's own commit
    // path is private to it, and there is nothing here to correct or predict.
    inputMethodHost()->sendCommitString(emoji);
}

void InputMethod::collapseKeys()
{
    Q_D(InputMethod);

    if (releaseForcedOnScreenKeyboard())
        return;

    d->panel.collapseKeys();

    Q_EMIT keysCollapsedChanged();
    applyPanelVisibility();
}

//! \brief Hands a dismissal to the framework when the keys are only up because
//!        something forced them there, and says whether it did.
//!
//! With a physical keyboard attached the keys are on screen for exactly one
//! reason: the on-screen keyboard has been forced on, by the shell's system menu
//! or by an earlier call to this. Putting them away is therefore not a state of
//! this plugin's own - it is that force being released, and it has to be released
//! where it lives. Recording it here instead left two switches for one thing: the
//! menu's toggle went on reading "on" with nothing on screen, so bringing the
//! keys back took two taps, off and on again, rather than one.
//!
//! Without a physical keyboard there is nothing to force and nothing to release,
//! and a dismissal is this plugin's own business until the next field takes
//! focus - so the caller carries on with its own flags.
bool InputMethod::releaseForcedOnScreenKeyboard()
{
    Q_D(InputMethod);

    // Deliberately not gated on HardwareKeyboard::isPresent(): that asks whether
    // a layout profile matched, which is a different and much narrower question.
    // Of the keyboards this runs on only the ones whose Alt and Sym levels have
    // to be resolved here have a profile - the Q25's driver resolves its own, so
    // it has none and never will, and gating on it left this doing nothing at all
    // on the one device it was written for.

    // Already the hardware keyboard's turn, so the keys are not on screen and
    // there is nothing to put away. Handled rather than left to fall through,
    // because falling through would dismiss the candidate bar along with keys
    // that were never there.
    if (d->panel.hardware())
        return true;

    // Comes straight back as setState(Hardware) - synchronously, through
    // setActiveHandlers() - which clears the dismissal flags, drops the keys and
    // leaves the candidate bar. So there is nothing to apply here, and whether
    // the input source moved is also the answer to whether the force was what
    // held the keys up.
    inputMethodHost()->setOnScreenKeyboardForced(false);

    // It was not: there is no physical keyboard, or there is one the framework
    // has no handler for, and either way the keys are on screen because they are
    // the only input method there is. Putting them away is then this plugin's own
    // business after all.
    return d->panel.hardware();
}

//! \brief Brings the keys back to a panel that is down to its candidate bar.
//!
//! The counterpart of collapseKeys(), and the reason the bar keeps a gesture of
//! its own: reaching the shell's toggle means opening the system menu, which
//! takes input focus off the field being typed in - and with no field wanting
//! input there is nothing for the panel to come back for. The bar is already on
//! screen and already has focus, so asking here costs nothing and cannot fail
//! that way.
void InputMethod::expandKeys()
{
    Q_D(InputMethod);

    d->panel.expandKeys();

    // With a hardware keyboard as the input source the keys are only ever on
    // screen because they were asked for, so this is the same request the system
    // menu's toggle makes and it goes to the same switch. Comes back as
    // setState(OnScreen), which applies it - nothing to do here.
    if (d->panel.hardware()) {
        inputMethodHost()->setOnScreenKeyboardForced(true);
        return;
    }

    Q_EMIT keysCollapsedChanged();
    applyPanelVisibility();
}

//! \brief Puts the panel on screen, or takes it off, from what is wanted now.
//!
//! Three things decide it: whether a field has focus at all, whether a physical
//! keyboard is the active input source, and whether the word engine has anything
//! to offer.
//!
//! With a physical keyboard the keys are not drawn - the QML collapses them away
//! on hardwareKeyboardActive - and what is left is the candidate bar. That is
//! worth keeping: word completion and autocorrect are as useful typed on a Titan
//! as tapped on glass, and on a keypad running T9 the candidate list is the only
//! place the word being built is offered whole. It is also where LunaSysMgr put
//! it - keyboard-efigs carried CandidateBar as a thing separate from the
//! keyboard for exactly this reason.
//!
//! Refusing the panel here rather than letting the framework deactivate the
//! input method is deliberate, and it is the distinction LunaSysMgr drew too:
//! with a hardware keyboard attached its IMEController::hideIME() hid the panel
//! and left the field focused, where without one it removed input focus outright.
//! This plugin has to stay active and keep its keyboard grab, because the grab is
//! what routes physical keys through here - which is what resolves the Alt and
//! Sym levels, runs T9 multi-tap on a keypad, and feeds word prediction.
//!
//! When the word engine is off as well there is nothing left to show and the
//! panel goes away entirely. Deliberately away rather than collapsed to nothing:
//! the compositor falls back to its own default panel height when the keyboard
//! surface reports none (KeyboardView.qml), so a zero-height panel would come out
//! full height and blank.
void InputMethod::applyPanelVisibility()
{
    Q_D(InputMethod);

    // With the keys hidden the panel is just the candidate bar, which is only
    // worth putting up if there is one.
    const bool wanted = d->panel.panelWanted();

    // Said out loud because there is no other way to tell from outside what was
    // decided or why: the panel simply is or is not there, and the three inputs
    // that settle it are all invisible. Diagnosing this on a device otherwise
    // means rebuilding with logging in it, which is exactly what it cost the
    // first time.
    qCInfo(lcHwKeyboard,
           "panel: %s (focus=%d hardware=%d wordEngine=%d keysCollapsed=%d"
           " dismissed=%d oskAllowed=%d)",
           wanted ? "shown" : "hidden", int(d->panel.focused()),
           int(d->panel.hardware()), int(d->panel.wordEngine()),
           int(d->panel.keysCollapsed()), int(d->panel.dismissed()),
           int(d->panel.onScreenKeyboardAllowed()));

    if (!wanted) {
        d->closeOskWindow();
        return;
    }

    /*
     * Show the window, and notice if it is taken away again while we do.
     *
     * The framework force-hides the window of a plugin whose group it has not
     * activated yet, and it does that from inside setVisible() -- its
     * WindowGroup is connected to this window's own visibleChanged. What it
     * leaves behind is a window Qt believes is visible and a platform window
     * that is not on screen, and while those two disagree every setVisible(true)
     * is a no-op, so the panel can never come back.
     *
     * Taking the window down and putting it up again is what settles that, and
     * it has to be done only then. Exposure looks like the obvious test and is
     * not: a window that has just been shown is not exposed yet either, and on a
     * loaded device it stays that way long enough for the next call to tear down
     * a window that was about to appear - measured on a Motorola radon, where
     * the panel was taken down and restarted three times in the same second and
     * never mapped.
     */
    // Before the window is shown, because a window at a stale size is not shown
    // at all - see syncPanelWindowToScreen().
    syncPanelWindowToScreen();
    // And its mask on the window as it now is: the compositor reports it to the
    // application the moment the window maps, before QML has said anything.
    maskPanelStrip();

    d->showingPanel = true;
    d->view->setVisible(true);
    d->showingPanel = false;

    if (d->panelForcedHidden) {
        d->panelForcedHidden = false;
        qCInfo(lcHwKeyboard, "panel window: hidden from under us; taking it down and up");
        d->view->setVisible(false);
        d->view->setVisible(true);
    }

    const QQuickItem *root = d->view->rootObject();
    qCInfo(lcHwKeyboard, "panel window: visible=%d exposed=%d view=%dx%d root=%dx%d",
           int(d->view->isVisible()), int(d->view->isExposed()),
           d->view->width(), d->view->height(),
           root ? int(root->width()) : -1, root ? int(root->height()) : -1);

    // A window that is not really up must not be announced as up: shown is
    // change-gated, so claiming it now would make every later attempt a no-op
    // and Keyboard.qml would never re-run its transition.
    if (!d->view->isVisible()) {
        return;
    }

    d->m_geometry->setShown(true);

    // The surface the compositor reads the mask from is made here, and with a
    // physical keyboard nothing else will ever apply one to it.
    maskPanelStrip();
}

//! \brief Called by the framework when the application resets its input
//! context -- the focused field changed, its cursor moved, or its text was
//! changed behind our back.
//!
//! The application has dropped whatever preedit it was showing, so ours has
//! to go too. It is sent in full on every keystroke, so a preedit left over
//! from before the reset would come back attached to the next letter typed.
void InputMethod::reset()
{
    Q_D(InputMethod);

    if (!d->editor.text()->preedit().isEmpty())
        qCInfo(lcKeys, "preedit dropped: the application reset the input method");
    d->dropPreedit();
    d->autocapUndoLetter.clear();
}

void InputMethod::setPreedit(const QString &preedit,
                             int cursor_position)
{
    Q_UNUSED(cursor_position)
    Q_D(InputMethod);
    d->editor.replacePreedit(preedit);
}

//! \brief Handles a key coming from a physical keyboard.
//!
//! While an editor is focused the compositor hands every key to whoever holds
//! the input method's keyboard grab, so a hardware key never reaches the
//! application on its own -- this plugin has to deliver it. Text producing keys
//! are pushed through the same editor path the on-screen keyboard uses, which
//! keeps preedit, word prediction and auto-caps consistent between the two
//! keyboards. Everything else (arrows, Tab, Escape, function keys, shortcuts)
//! is handed back to the application untouched.
//!
//! On a device whose physical keyboard carries Alt and Sym levels, those are
//! resolved first by HardwareKeyboard, which needs the scancode -- by the time
//! a key has a Qt::Key and a text the legend printed on the key face is gone.
bool InputMethod::t9HandleKey(QEvent::Type keyType, Qt::Key keyCode, bool autoRepeat)
{
    Q_D(InputMethod);

    const QString cycle = T9Multitap::cycleFor(keyCode);

    // Auto-repeat is held-key repetition, not a deliberate tap, so it must not
    // advance the cycle. There is deliberately no burst de-bounce beyond that:
    // measured on this device one physical tap produces exactly one KeyPress
    // and one KeyRelease with autoRepeat clear, so there is nothing to
    // collapse, while the window that used to be here swallowed genuine taps
    // made less than ~180ms apart.
    if (keyType == QEvent::KeyPress && autoRepeat && !cycle.isEmpty())
        return true;

    // Only in text fields, a web page's password among them (see
    // multitapWanted()). Number/PhoneNumber fields (the dialer) must receive
    // raw digits, so leave those to the normal path.
    if (!multitapWanted(d->contentType == FreeTextContentType || d->contentType == EmailContentType,
                        d->contentType == CustomContentType, d->hiddenText)) {
        qCInfo(lcKeys, "t9: declined, contentType %d hidden %d takes raw digits",
                int(d->contentType), int(d->hiddenText));
        return false;
    }

    // * and # are the same in both kinds of T9.
    if (t9CommandKey(keyType, keyCode, autoRepeat))
        return true;

    // Predictive T9 has the keypad first where it types; what it leaves to
    // multi-tap (1's punctuation, or every key with it off) goes on below.
    {
        const int predictive = t9PredictiveKey(keyType, keyCode);
        if (predictive >= 0)
            return predictive == 1;
    }

    // Backspace while a character is being cycled cancels it outright rather
    // than committing then deleting. One that was committed as it was typed
    // (a hidden field) is in the text already, and the backspace itself, let
    // through, takes it out.
    if (keyCode == Qt::Key_Backspace && d->t9.cycling()) {
        if (d->t9Commits) {
            if (keyType == QEvent::KeyPress)
                d->resetT9();
            return false;
        }
        if (keyType == QEvent::KeyPress) {
            // Only the character being cycled: a word typed on the screen
            // before it stays.
            const QString before = d->t9Before;
            d->resetT9();
            if (before.isEmpty())
                d->editor.clearPreedit();
            else
                d->editor.replacePreedit(before);
        }
        return true;
    }

    if (cycle.isEmpty()) {
        // A non-keypad key ends the character being cycled, so it is committed
        // before the application sees the new key.
        if (d->t9.cycling() && keyType == QEvent::KeyPress)
            finalizeT9();
        return false;
    }

    // Act on the press; swallow the release. Let go before the hold timer
    // fired, it was a tap.
    if (keyType != QEvent::KeyPress) {
        d->t9HoldTimer->stop();
        return true;
    }

    // The same key within the window advances the character in place; any
    // other press fixes the one before it (if any) and starts anew. Fixed
    // before the new one is begun: committing can come straight back here as
    // update() or reset(), which end the cycle.
    const bool sameCharacter = d->t9.cycling() && d->t9.key() == keyCode && d->t9Timer->isActive();
    bool capital = false;
    if (!sameCharacter) {
        finalizeT9();
        d->t9Commits = d->hiddenText;
        // What is on the keys - German 2 has an ä - and, in an address field,
        // @ first on 0.
        d->t9.setLanguage(d->activeLanguage);
        d->t9.setEmail(d->contentType == EmailContentType);
        // A capital as a physical keyboard's letter gets one (see
        // processKeyEvent()): a Shift, spent here unless locked, or the start
        // of a sentence. Asked once, as the character begins; walking on to
        // the next letter of the key keeps it.
        capital = t9TakeCapital(d->editor.atAutoCapsPosition());
        // A word typed on the screen keys is in the preedit too: the character
        // goes on the end of it rather than in its place ("the", then 2-2, was
        // "b"), and the word goes in whole when the character is done.
        // Committing it here instead had the application's answer to that
        // commit come back mid-cycle and end it.
        d->t9Before = d->t9Commits ? QString() : d->editor.text()->preedit();
    }
    const T9Multitap::Step step = d->t9.press(keyCode, sameCharacter, capital);
    const QString character(step.character);
    qCInfo(lcKeys, "t9: '%s' (index %d of \"%s\")%s",
            d->hiddenText ? "*" : qPrintable(character), d->t9.index(), d->hiddenText ? "*" : qPrintable(cycle),
            d->t9Commits ? " committed" : "");

    if (d->t9Commits) {
        // A field that hides what is typed: never anything in the preedit.
        // The application draws a preedit as it is, so the letter being chosen
        // showed in the clear after the dots; and a letter left there is lost
        // when the field goes before the window closes (Open tapped straight
        // after the last one). Committed as it is typed, and the next press of
        // the key takes it back out and puts the next one in, so the field
        // masks it as it masks the rest.
        inputMethodHost()->sendCommitString(character, step.replacesPrevious ? -1 : 0,
                                            step.replacesPrevious ? 1 : 0);
    } else {
        d->editor.replacePreedit(d->t9Before + character);
    }
    d->t9Timer->start();
    d->t9HoldTimer->start();
    return true;
}

//! \brief The key of the last keypad press has been held: types its digit.
//!
//! The press already put up a letter, so that goes: the digit takes its
//! place, or, when the press had walked a cycle on, follows the letter the
//! press walked on from (2, then 2 held: "a2"). The digit is a character on
//! its own and is done at once - the next press starts a new one.
void InputMethod::holdT9()
{
    Q_D(InputMethod);

    // * or # held: Shift, or predictive T9 off and on. Its release then
    // does nothing more.
    const Qt::Key commandKey = d->t9CommandHeldKey;
    if (commandKey != Qt::Key_unknown) {
        d->t9CommandHeldKey = Qt::Key_unknown;
        if (commandKey == Qt::Key_Asterisk)
            t9CycleShift();
        else
            t9TogglePredictive();
        return;
    }

    // Predictive T9: the word the keys before the held one spell, if any,
    // and the digit after it, both done.
    const Qt::Key predictiveKey = d->t9PredictiveHoldKey;
    if (predictiveKey != Qt::Key_unknown) {
        d->t9PredictiveHoldKey = Qt::Key_unknown;
        const QString before = d->t9Before;
        QString word;
        if (predictiveKey == Qt::Key_0)
            word = d->t9Predictive.word(); // 0 is not part of the word
        else
            word = d->t9Predictive.hold();
        d->resetT9();
        const QString text = before + word + QChar(QLatin1Char(char('0' + (predictiveKey - Qt::Key_0))));
        qCInfo(lcKeys, "t9: held, '%s'", qPrintable(text));
        d->editor.replacePreedit(text);
        d->editor.commit();
        d->preeditCommitted(int(text.length()));
        return;
    }

    if (!d->t9.cycling())
        return;

    const bool committed = d->t9Commits;
    const QString before = d->t9Before;
    const T9Multitap::Hold held = d->t9.hold();
    if (held.digit.isNull())
        return;
    // Cleared before the editor is touched, as in finalizeT9(): committing
    // can come straight back here as update() or reset().
    d->resetT9();

    QString text;
    if (!held.previous.isNull())
        text += held.previous;
    text += held.digit;
    qCInfo(lcKeys, "t9: held, '%s'", d->hiddenText ? "*" : qPrintable(text));

    if (committed) {
        // The letter on screen is the last character committed: replace it.
        inputMethodHost()->sendCommitString(text, -1, 1);
    } else {
        d->editor.replacePreedit(before + text);
        d->editor.commit();
        d->preeditCommitted(int((before + text).length()));
    }
}

//! \brief * and # on the keypad.
//!
//! A telephone keypad has no Shift and no backspace, and these two keys are
//! all there is besides the digits, so each does one thing tapped and
//! another held. # tapped is backspace (t9Backspace()), held it switches
//! predictive T9 off and on (t9TogglePredictive()). * tapped offers the next
//! word for the keys typed so far, held it is Shift (t9CycleShift()); tapped
//! with no word to offer another for, it is Shift too. A tap acts on the
//! release, once it is known not to be a hold; a hold acts when holdT9()
//! fires, and its release does nothing more.
bool InputMethod::t9CommandKey(QEvent::Type keyType, Qt::Key keyCode, bool autoRepeat)
{
    Q_D(InputMethod);

    if (keyCode != Qt::Key_Asterisk && keyCode != Qt::Key_NumberSign)
        return false;

    if (keyType == QEvent::KeyPress) {
        if (!autoRepeat) {
            d->t9CommandHeldKey = keyCode;
            d->t9HoldTimer->start();
        }
        return true;
    }
    if (keyType != QEvent::KeyRelease || d->t9CommandHeldKey != keyCode)
        return true;

    d->t9CommandHeldKey = Qt::Key_unknown;
    d->t9HoldTimer->stop();

    if (keyCode == Qt::Key_NumberSign) {
        t9Backspace();
    } else if (d->t9Predictive.active() && d->t9Predictive.exactCount() > 1
               && d->editor.text()->preedit() == d->t9Before + d->t9Predictive.word()) {
        d->t9Predictive.next();
        showT9Word();
    } else {
        t9CycleShift();
    }
    return true;
}

void InputMethod::t9Backspace()
{
    Q_D(InputMethod);

    // The last key of the word being spelt, if the word is still ours.
    if (d->t9Predictive.active()
        && d->editor.text()->preedit() == d->t9Before + d->t9Predictive.word()) {
        if (d->t9Predictive.backspace()) {
            showT9Word();
            return;
        }
        const QString before = d->t9Before;
        d->resetT9();
        if (before.isEmpty())
            d->editor.clearPreedit();
        else
            d->editor.replacePreedit(before);
        Q_EMIT d->editor.wordCandidatesChanged(WordCandidateList());
        qCInfo(lcKeys, "t9: backspace, the word's last key");
        return;
    }

    // The letter being cycled, which is not in the text yet.
    if (d->t9.cycling() && !d->t9Commits) {
        const QString before = d->t9Before;
        d->resetT9();
        if (before.isEmpty())
            d->editor.clearPreedit();
        else
            d->editor.replacePreedit(before);
        qCInfo(lcKeys, "t9: backspace, the letter being cycled");
        return;
    }

    // Otherwise what the on-screen backspace would take: the preedit's last
    // character, or the one before the cursor. A letter a hidden field took
    // as it was typed is among those.
    d->resetT9();
    qCInfo(lcKeys, "t9: backspace");
    Key backspace;
    backspace.setAction(Key::ActionBackspace);
    d->editor.onKeyPressed(backspace);
    d->editor.onKeyReleased(backspace);
}

void InputMethod::t9CycleShift()
{
    Q_D(InputMethod);

    // The letter being cycled keeps the case it has; Shift is for the next.
    finalizeT9();
    switch (d->t9Shift) {
    case InputMethodPrivate::T9Shift::Off:
        d->t9Shift = InputMethodPrivate::T9Shift::Once;
        break;
    case InputMethodPrivate::T9Shift::Once:
        d->t9Shift = InputMethodPrivate::T9Shift::Locked;
        break;
    case InputMethodPrivate::T9Shift::Locked:
        d->t9Shift = InputMethodPrivate::T9Shift::Off;
        break;
    }
    qCInfo(lcKeys, "t9: shift %s",
           d->t9Shift == InputMethodPrivate::T9Shift::Once ? "for the next letter"
           : d->t9Shift == InputMethodPrivate::T9Shift::Locked ? "locked" : "off");
}

void InputMethod::t9TogglePredictive()
{
    Q_D(InputMethod);

    const bool wasOff = d->t9PredictiveOff;
    d->t9PredictiveOff = false;
    const bool possible = t9PredictiveWanted();
    d->t9PredictiveOff = wasOff;
    if (!possible) {
        qCInfo(lcKeys, "t9: no predictive T9 in this field");
        return;
    }

    if (d->t9Predictive.active()) {
        const int length = int(d->editor.text()->preedit().length());
        d->resetT9();
        d->editor.commit();
        d->preeditCommitted(length);
    }
    finalizeT9();
    d->t9PredictiveOff = !d->t9PredictiveOff;
    qCInfo(lcKeys, "t9: predictive %s", d->t9PredictiveOff ? "off" : "on");
}

bool InputMethod::t9TakeCapital(bool atSentenceStart, bool *allCapitals)
{
    Q_D(InputMethod);

    bool capital = atSentenceStart;
    // A physical keyboard's Shift, on a phone that has both.
    if (d->hardwareKeyboard.shiftLatchActive()) {
        d->hardwareKeyboard.consumeShiftLatch();
        capital = true;
    }
    if (allCapitals)
        *allCapitals = d->t9Shift == InputMethodPrivate::T9Shift::Locked;
    if (d->t9Shift != InputMethodPrivate::T9Shift::Off)
        capital = true;
    if (d->t9Shift == InputMethodPrivate::T9Shift::Once)
        d->t9Shift = InputMethodPrivate::T9Shift::Off;
    return capital;
}

bool InputMethod::t9PredictiveWanted()
{
    Q_D(InputMethod);

    // Free text only: an address is spelt, not predicted, and a password
    // must not end up on the candidate bar.
    if (d->t9PredictiveOff || d->contentType != FreeTextContentType || d->hiddenText)
        return false;

    QString language = d->activeLanguage;
    const int cut = int(language.indexOf(QRegularExpression(QStringLiteral("[_-]"))));
    if (cut > 0)
        language = language.left(cut);
    language = language.toLower();
    if (language != d->t9DictionaryLanguage) {
        d->t9DictionaryLanguage = language;
        const QString path = QStringLiteral(LUNEOS_KEYBOARD_DATA_DIR "/t9/%1.t9").arg(language);
        QElapsedTimer timer;
        timer.start();
        const bool loaded = d->t9Dictionary.load(path);
        qCInfo(lcKeys, "t9: word list %s: %s, %d words, %lldms", qPrintable(path),
               loaded ? "loaded" : "none", d->t9Dictionary.size(), (long long)timer.elapsed());
        d->t9Predictive.setDictionary(&d->t9Dictionary);
        d->t9Predictive.setLanguage(language);
    }
    return !d->t9Dictionary.isEmpty();
}

void InputMethod::showT9Word()
{
    Q_D(InputMethod);

    const QString text = d->t9Before + d->t9Predictive.word();
    d->editor.replacePreedit(text);
    // What the on-screen space commits: the word offered, not a correction
    // the spell checker would make of it.
    d->editor.text()->setPrimaryCandidate(text);

    WordCandidateList candidates;
    const QStringList words = d->t9Predictive.candidates();
    for (const QString &word : words)
        candidates << WordCandidate(WordCandidate::SourcePrediction, d->t9Before + word);
    Q_EMIT d->editor.wordCandidatesChanged(candidates);

    qCInfo(lcKeys, "t9: %s -> '%s' (%d words, %d longer)", d->t9Predictive.sequence().constData(),
           qPrintable(d->t9Predictive.word()), d->t9Predictive.exactCount(),
           int(words.size()) - d->t9Predictive.exactCount());
}

//! \brief Predictive T9's handling of a keypad key; see t9PredictiveKey's
//! return values in inputmethod.h.
//!
//! 2-9 spell the word, shown in the preedit as the most used word those
//! keys type, the others on the bar. 0 puts it in with a space after it, on
//! the release, so that holding 0 can be the digit instead. 1 puts it in as
//! it is and leaves the key to multi-tap, whose 1 is punctuation. A
//! keyboard's backspace takes the last key back (on the keypad that is #,
//! see t9CommandKey()). Any other key puts the word in as it is. Holding a
//! key types its digit after the word the keys before it spell (holdT9()).
int InputMethod::t9PredictiveKey(QEvent::Type keyType, Qt::Key keyCode)
{
    Q_D(InputMethod);

    const bool press = keyType == QEvent::KeyPress;

    if (!t9PredictiveWanted())
        return -1;

    // The word may have been changed behind our back: an on-screen key typed
    // into it, a word picked off the bar, the field reset. Then it is not
    // ours to go on with; the next key starts a new one.
    if (d->t9Predictive.active()
        && d->editor.text()->preedit() != d->t9Before + d->t9Predictive.word()) {
        qCInfo(lcKeys, "t9: the word changed under us; starting anew");
        d->t9Predictive.reset();
        d->t9Before.clear();
    }

    const bool digit = keyCode >= Qt::Key_0 && keyCode <= Qt::Key_9;

    if (!press) {
        // 0 is space on its release, if it was not held for its digit.
        if (keyCode == Qt::Key_0 && d->t9PredictiveHoldKey == Qt::Key_0) {
            d->t9HoldTimer->stop();
            d->t9PredictiveHoldKey = Qt::Key_unknown;
            if (d->t9Predictive.active()) {
                const QString text = d->t9Before + d->t9Predictive.word();
                d->resetT9();
                qCInfo(lcKeys, "t9: '%s' and a space", qPrintable(text));
                // The word as chosen: the language's appendix (a space) after it.
                d->editor.replaceAndCommitPreedit(text);
                d->preeditCommitted(-1);
            } else {
                Key space;
                space.setAction(Key::ActionSpace);
                d->editor.onKeyPressed(space);
                d->editor.onKeyReleased(space);
            }
            return 1;
        }
        if (digit && keyCode != Qt::Key_1) {
            d->t9HoldTimer->stop();
            d->t9PredictiveHoldKey = Qt::Key_unknown;
            return 1;
        }
        if (keyCode == Qt::Key_Backspace && d->t9Predictive.active())
            return 1;
        return -1;
    }

    if (keyCode >= Qt::Key_2 && keyCode <= Qt::Key_9) {
        // A punctuation mark being cycled on 1 is done.
        finalizeT9();
        if (!d->t9Predictive.active()) {
            // A word typed on the screen keys stays in front, as in multi-tap.
            d->t9Before = d->editor.text()->preedit();
            bool allCapitals = false;
            const bool capital = t9TakeCapital(d->t9Before.isEmpty() && d->editor.atAutoCapsPosition(),
                                               &allCapitals);
            d->t9Predictive.begin(capital, allCapitals);
        }
        d->t9Predictive.press(int(keyCode - Qt::Key_0));
        showT9Word();
        d->t9PredictiveHoldKey = keyCode;
        d->t9HoldTimer->start();
        return 1;
    }

    if (keyCode == Qt::Key_0) {
        finalizeT9();
        d->t9PredictiveHoldKey = Qt::Key_0;
        d->t9HoldTimer->start();
        return 1;
    }

    if (keyCode == Qt::Key_Backspace) {
        if (!d->t9Predictive.active())
            return -1;
        if (d->t9Predictive.backspace()) {
            showT9Word();
        } else {
            const QString before = d->t9Before;
            d->resetT9();
            if (before.isEmpty())
                d->editor.clearPreedit();
            else
                d->editor.replacePreedit(before);
        }
        return 1;
    }

    // 1, or a key off the keypad: the word goes in as it is, and the key
    // goes on - to multi-tap's punctuation, or to the application.
    d->t9PredictiveHoldKey = Qt::Key_unknown;
    if (d->t9Predictive.active()) {
        const QString text = d->t9Before + d->t9Predictive.word();
        qCInfo(lcKeys, "t9: '%s' as it is", qPrintable(text));
        d->resetT9();
        d->editor.commit();
        d->preeditCommitted(int(text.length()));
    }
    return -1;
}

//! \brief Commits the character currently being cycled, if any.
void InputMethod::finalizeT9()
{
    Q_D(InputMethod);

    if (!d->t9.cycling())
        return;

    const bool committed = d->t9Commits;

    // Drop the cycle state before touching the editor. Committing goes out
    // through the input-method host and can come straight back as update() or
    // reset(), and those call dropPreedit() -> resetT9(); clearing first keeps
    // that re-entrancy from finalising the same character twice.
    d->resetT9();

    // Committed when it was typed (a hidden field): it only stops changing.
    if (committed) {
        qCInfo(lcKeys, "t9: character done");
        return;
    }

    qCInfo(lcKeys, "t9: committing '%s'", qPrintable(d->editor.text()->preedit()));

    // The preedit already holds the character being cycled, so commit it as it
    // stands. Deliberately Editor::commit() and not replaceAndCommitPreedit():
    // that one is the "user picked a candidate" path and runs the preedit
    // through AbstractLanguageFeatures::appendixForReplacedPreedit(), which
    // returns " " for the western languages -- every multi-tap character came
    // out followed by a space and no word could be typed.
    d->editor.commit();
}

void InputMethod::processKeyEvent(QEvent::Type keyType, Qt::Key keyCode,
                                  Qt::KeyboardModifiers modifiers,
                                  const QString &text, bool autoRepeat, int count,
                                  quint32 nativeScanCode, quint32 nativeModifiers,
                                  unsigned long time)
{
    Q_D(InputMethod);

    // A release whose press went to the application instead - pressed while no
    // field had focus, the application focusing one on it - is not ours to act
    // on: on a keyboard that repeats it would type the key a second time.
    if (keyType == QEvent::KeyPress) {
        d->keyPairing.press(nativeScanCode);
    } else if (keyType == QEvent::KeyRelease && !d->keyPairing.release(nativeScanCode)) {
        qCInfo(lcKeys, "key release 0x%x without its press here (scancode=%u): dropped",
               d->hiddenText ? 0 : int(keyCode), d->hiddenText ? 0u : unsigned(nativeScanCode));
        return;
    }

    // A telephone keypad's star and pound reach us under XKB's names for
    // their keycodes; T9 knows them as * and #.
    if (d->hardwareKeyboard.hasTelephoneKeypad())
        keyCode = T9Multitap::keypadKey(keyCode, nativeScanCode);

    // Set on the release of a letter auto-caps capitalised; see autocapUndoLetter.
    QString autocapLetter;
    Key key;

    // Devices with a physical QWERTY print a second and sometimes a third
    // character on each key face, reached with Alt and Sym. The kernel reports
    // only the plain scancode for those, so resolve them before anything else
    // looks at the key.
    QString hardwareText;
    // Before handleKey(), which spends a latched level on any key the profile
    // does not map - Backspace among them.
    const bool altLevelActive = d->hardwareKeyboard.isAltActive();
    const HardwareKeyboard::Result hardwareResult =
        d->hardwareKeyboard.handleKey(keyType, nativeScanCode, modifiers,
                                      &hardwareText);

    if (hardwareResult == HardwareKeyboard::Consumed) {
        // An Alt or Sym key on its own: it selects a level, it is not input.
        return;
    }

    if (hardwareResult == HardwareKeyboard::EmojiPanel) {
        // On the press, so it opens under the finger rather than when the key
        // comes back up, and once rather than twice.
        if (keyType == QEvent::KeyPress)
            Q_EMIT emojiPanelRequested();

        return;
    }

    // Those same keys sit on the scancodes a stock keymap calls Alt and AltGr,
    // so while a profile owns them the Alt bit means "alternate character",
    // not "keyboard shortcut".
    Qt::KeyboardModifiers effectiveModifiers = modifiers;
    if (d->hardwareKeyboard.ownsAltModifier())
        effectiveModifiers &= ~Qt::AltModifier;

    const bool isShortcut = effectiveModifiers & (Qt::ControlModifier | Qt::AltModifier |
                                                  Qt::MetaModifier);

    // Not what was typed in a field that hides it: the journal is no place
    // for a password.
    qCInfo(lcKeys, "key %s 0x%x text='%s' repeat=%d scancode=%u mods=0x%x hw=%d->'%s' shortcut=%d shiftlatch=%d",
            keyType == QEvent::KeyPress ? "press" : "release",
            d->hiddenText ? 0 : int(keyCode), d->hiddenText ? "*" : qPrintable(text), int(autoRepeat),
            d->hiddenText ? 0u : unsigned(nativeScanCode), int(modifiers),
            int(hardwareResult), d->hiddenText ? "*" : qPrintable(hardwareText), int(isShortcut),
            int(d->hardwareKeyboard.shiftLatchActive()));

    // Hardware T9 numeric keypad -> letters (multi-tap) in text fields. Only
    // where there is a keypad to multi-tap on: a keyboard with a number row
    // wants 2 to be a 2, and without that test every digit on a QWERTY device
    // came out as a letter. Placed after the profile has had its say too, since
    // a key a profile already resolved to an alternate character is a QWERTY
    // level rather than a keypad digit, and a modifier makes this a shortcut.
    if (hardwareResult != HardwareKeyboard::Text && !isShortcut
        && d->hardwareKeyboard.hasTelephoneKeypad()
        && t9HandleKey(keyType, keyCode, autoRepeat))
        return;

    if (hardwareResult == HardwareKeyboard::Text) {
        if (hardwareText == QLatin1String(" ")) {
            key.setAction(Key::ActionSpace);
        } else {
            key.setAction(Key::ActionInsert);
            key.setLabel(hardwareText);
        }
    } else if (isShortcut) {
        key.setAction(Key::NumActions);
    } else switch (keyCode) {
    case Qt::Key_Backspace:
        // Alt+Backspace deletes the word before the cursor, as it does on the
        // keyboards that print an Alt level on their key faces. The Alt bit
        // itself was discounted above - a profile owns that key - so the level
        // state is what says Alt was down, and the editor already knows how to
        // delete a word and how to repeat it while the key is held.
        key.setAction(altLevelActive ? Key::ActionBackspaceWord
                                     : Key::ActionBackspace);
        break;

    case Qt::Key_Space:
        key.setAction(Key::ActionSpace);
        break;

    case Qt::Key_Return:
    case Qt::Key_Enter:
        key.setAction(Key::ActionReturn);
        break;

    default:
        if (text.size() == 1 && text.at(0).isPrint()) {
            key.setAction(Key::ActionInsert);

            // A tapped Shift is spent here rather than by the hardware layer.
            // The key itself is passed through so that holding it still gives
            // Qt's ShiftModifier, which means a tap leaves nothing behind for
            // the character that follows and the capital has to be applied
            // now. A profile that maps this key at its shift level has already
            // answered Text and never reaches this branch.
            //
            // The label is capitalised on both the press and the release, but
            // the latch is only spent on the release: AbstractTextEditor
            // appends the label in onKeyReleased(), so consuming it on the
            // press would leave the release - the event that actually inserts
            // the character - building a lowercase label from a latch that had
            // already gone.
            //
            // Auto-capitalisation is applied in the same place and for the same
            // reason: a letter from a physical keyboard never passes through a
            // Key the view shifted, so the view's auto-caps never sees it. The
            // rule is the editor's own, i.e. the language's, not a second copy
            // of it here. A latch still has to be spent; a capital that
            // auto-caps asked for has nothing to spend.
            QString label(text);
            const bool shiftLatched = d->hardwareKeyboard.shiftLatchActive();
            const bool atAutoCaps = d->editor.atAutoCapsPosition();
            if (shiftLatched || atAutoCaps) {
                label = text.toUpper();
                if (shiftLatched && keyType == QEvent::KeyRelease)
                    d->hardwareKeyboard.consumeShiftLatch();
            }

            key.setLabel(label);

            // A capital nobody asked for - not Shift, not a latch, only auto-caps -
            // can be taken back by the backspace that follows it; see below.
            if (keyType == QEvent::KeyRelease)
                autocapLetter = (atAutoCaps && !shiftLatched && label != text)
                                ? text : QString();
        } else {
            key.setAction(Key::NumActions);
        }
        break;
    }

    // A period held dictates, on any physical keyboard: kept back until it is
    // known whether it was held. And while listening a key stops it, as one
    // does on the Pre Keyboard: backspace takes back what was being said, any
    // other keeps it and goes on to do what it does, after it.
    {
        const bool period = key.action() == Key::ActionInsert && key.label() == QLatin1String(".");
        const PeriodHold::Verdict verdict = keyType == QEvent::KeyPress
            ? d->periodHold.press(nativeScanCode, period,
                                  period && !isShortcut && d->pre.dictationReady())
            : d->periodHold.release(nativeScanCode);
        if (verdict == PeriodHold::Swallow)
            return;
        if (verdict == PeriodHold::TypePeriod || verdict == PeriodHold::TypePeriodFirst) {
            Key dot;
            dot.setAction(Key::ActionInsert);
            dot.setLabel(QStringLiteral("."));
            d->autocapUndoLetter.clear();
            d->editor.onKeyPressed(dot);
            d->editor.onKeyReleased(dot);
            if (verdict == PeriodHold::TypePeriod)
                return;
        }
        if (keyType == QEvent::KeyPress && d->pre.listening() && !isModifierKey(keyCode)) {
            const bool takeBack = key.action() == Key::ActionBackspace
                || key.action() == Key::ActionBackspaceWord;
            d->pre.endDictation(!takeBack);
            if (takeBack) {
                d->periodHold.swallow(nativeScanCode);
                return;
            }
        }
    }

    if (key.action() == Key::NumActions) {
        // Not ours: cursor keys, Home/End, Delete, function keys, shortcuts.
        // Commit first -- otherwise the application moves its cursor away from
        // a preedit the editor still holds, and every later keystroke is
        // applied against a stale position.
        // A modifier on its own moves nothing: Shift for a capital in the middle
        // of a word ("LuneOS") finished "Lune" there, and the "OS" left held
        // came back alone after a send.
        if (keyType == QEvent::KeyPress && !isModifierKey(keyCode)) {
            d->editor.commit();
            d->autocapUndoLetter.clear();
        }

        // effectiveModifiers, not modifiers: on a device whose Alt key the
        // profile owns, the Alt bit means "alternate character" and was spent
        // here. Passing it on would have the framework hand the key to the
        // application as an Alt shortcut it never was.
        MAbstractInputMethod::processKeyEvent(keyType, keyCode, effectiveModifiers,
                                              text, autoRepeat, count, nativeScanCode,
                                              nativeModifiers, time);
        return;
    }

    // Who owns hold-to-repeat.
    //
    // The editor has its own: a key held on screen sends one press and one
    // release, so onKeyPressed() starts a timer and the timer does the repeating.
    // A key held on a physical keyboard is nothing like that - the kernel repeats
    // it, and what arrives is press, press, press, ..., release with no release in
    // between. Every one of those presses restarted the editor's timer, so it
    // never fired, and the single release at the end deleted one character. That
    // is what "holding backspace deletes one character" was.
    //
    // The two cannot both run either: the editor repeats after 350ms and the
    // Q25's kernel after 400ms, so letting the timer start as well would race it
    // and delete at two speeds at once.
    //
    // So with a physical keyboard that repeats, the kernel is the only source
    // of repeat, and each event it sends becomes exactly one complete action -
    // a press and a release together. The first press deliberately does
    // nothing: the action happens on release, which is where a tap has always
    // produced it, and starting the timer there is what has to be avoided.
    //
    // The cost is the editor's escalation from letters to whole words after
    // 1850ms of holding backspace, which lives in that timer. Alt+Backspace
    // deletes a word outright and is the way to ask for it on a keyboard that has
    // an Alt level printed on its keys.
    //
    // Not every physical keyboard repeats, though. The Titan's and the Titan
    // Pocket's aw9523 driver leave EV_REP off, so a held key there is one press
    // and one release, exactly like a key held on screen - and with the kernel
    // trusted to repeat it, holding backspace deleted one character. Those
    // keyboards get the editor's timer, as the on-screen keys do.
    const bool repeat_is_the_kernels = d->panel.hardware()
        && d->hardwareKeyboard.kernelRepeats();

    const bool plainBackspace = key.action() == Key::ActionBackspace;

    if (keyType == QEvent::KeyPress) {
        // Anything but a backspace, or a backspace held down until it repeats,
        // and the capital stays: the chance to take it back has passed.
        if (!plainBackspace || nativeScanCode == d->heldScanCode)
            d->autocapUndoLetter.clear();

        if (!repeat_is_the_kernels) {
            d->editor.onKeyPressed(key);
        } else if (nativeScanCode == d->heldScanCode) {
            // A press for a key that is already down: the kernel repeating it.
            d->editor.onKeyPressed(key);
            d->editor.onKeyReleased(key);
        }

        d->heldScanCode = nativeScanCode;
    } else if (keyType == QEvent::KeyRelease) {
        if (repeat_is_the_kernels)
            d->editor.onKeyPressed(key);

        d->editor.onKeyReleased(key);
        d->heldScanCode = 0;

        if (plainBackspace && !d->autocapUndoLetter.isEmpty()) {
            // The backspace has just removed the capital; put the letter back as
            // it was typed. Straight into the editor, so auto-caps - which still
            // holds at this position - does not capitalise it a second time.
            Key letter;
            letter.setAction(Key::ActionInsert);
            letter.setLabel(d->autocapUndoLetter);
            d->autocapUndoLetter.clear();
            d->editor.onKeyPressed(letter);
            d->editor.onKeyReleased(letter);
        } else {
            d->autocapUndoLetter = autocapLetter;
        }
    }
}

//! \brief Told which input sources this plugin is now serving.
//!
//! Maliit::Hardware means the framework has found a usable physical keyboard -
//! see MImHwKeyboardTracker - and Maliit::OnScreen means it has not. The two are
//! mutually exclusive, and a keyboard being plugged in or pulled off moves
//! between them while the session runs, so this is not a one-off at startup: a
//! detachable keyboard taken off mid-sentence has to bring the on-screen
//! keyboard back for the field that is focused right now.
//!
//! The framework calls this before it calls show(), so a switch to a hardware
//! keyboard cannot flash the panel up on its way to being told to keep it down.
void InputMethod::setState(const QSet<Maliit::HandlerState> &state)
{
    Q_D(InputMethod);

    // Not simply contains(Hardware): the framework treats OnScreen as mutually
    // exclusive with Hardware, and if both ever arrive together the on-screen
    // keyboard is the one that was asked for.
    const bool hardware = state.contains(Maliit::Hardware)
        && !state.contains(Maliit::OnScreen);

    if (d->panel.hardware() == hardware)
        return;

    d->panel.setHardware(hardware);

    qCInfo(lcHwKeyboard, "input source is now %s",
           hardware ? "a hardware keyboard" : "the on-screen keyboard");

    // Asking for the other input source is a fresh intent, so an earlier
    // dismissal does not survive it. Without this, dragging the keyboard away
    // and then using the shell's toggle did nothing at all: the dismissal still
    // said the panel was not wanted.
    // The QML collapses the keys away on this, leaving the candidate bar.
    Q_EMIT hardwareKeyboardActiveChanged();
    Q_EMIT keysCollapsedChanged();

    // The framework has just found a physical keyboard, which is the moment to
    // look for a profile for it: the device may have enumerated after
    // maliit-server started, or been plugged in a second ago. This replaces
    // HardwareKeyboard re-reading /proc from the keystroke path.
    if (hardware)
        d->hardwareKeyboard.rescan();

    // Whatever is on screen belongs to the source that was active a moment ago.
    // Both directions are handled here: going to a hardware keyboard drops the
    // keys, and coming back brings them straight to a field that still has
    // focus rather than waiting for the framework to call show() again.
    applyPanelVisibility();
}

void InputMethod::switchContext(Maliit::SwitchDirection direction,
                                bool animated)
{
    Q_UNUSED(direction)
    Q_UNUSED(animated)
}

QList<MAbstractInputMethod::MInputMethodSubView>
InputMethod::subViews(Maliit::HandlerState state) const
{
    Q_UNUSED(state)
    Q_D(const InputMethod);

    QList<MInputMethodSubView> views;

	MInputMethodSubView v;
	v.subViewId = d->activeLanguage;
	views.append(v);

    return views;
}

// called by settings change/language change
void InputMethod::setActiveSubView(const QString &id,
                                   Maliit::HandlerState state)
{
    Q_UNUSED(state)
    Q_UNUSED(id);

	setActiveLanguage(id);
}

QString InputMethod::activeSubView(Maliit::HandlerState state) const
{
    Q_UNUSED(state)
    Q_D(const InputMethod);

    return d->activeLanguage;
}

void InputMethod::handleFocusChange(bool focusIn)
{
    Q_D(InputMethod);

    // Whichever way focus went, a key still repeating was pressed for the
    // field that had it before.
    d->editor.cancelRepeat();

    if (focusIn) {
        // A different field is a fresh start; what the user dismissed belonged
        // to the one they left, and so did the last word it autocorrected.
        d->autoCorrectedWord.clear();
        d->autoCorrectedOriginal.clear();
        d->autoCorrectedLeft.clear();
        d->autocapUndoLetter.clear();
        // Nor is a word still being typed this field's: an application moving
        // from field to field may say only that the new one has the focus, and
        // the next key would send that word into it.
        d->dropPreedit();
        // The keypad's Shift was for the field left behind, as is a * or #
        // whose release that field will never see.
        d->t9Shift = InputMethodPrivate::T9Shift::Off;
        d->t9CommandHeldKey = Qt::Key_unknown;
        d->periodHold.reset();
        d->pre.endDictation(false);
        d->panel.setFocused(true);
        Q_EMIT keysCollapsedChanged();

        if (d->pre.active())
            d->pre.startInput();

        checkInitialAutocaps();
    } else {
        // Whatever was in the preedit belongs to the field we just left.
        d->dropPreedit();
        hide();
    }

    // A latched Alt or Sym, and any half-cycled T9 character, belonged to the
    // field we just left.
    d->hardwareKeyboard.reset();
    d->resetT9();

    // this is for hardware keyboard
    inputMethodHost()->setRedirectKeys(focusIn);

    publishTextFocus(focusIn);
}

//! \brief Publishes whether a text field has focus, for readers outside the
//!        compositor.
//!
//! kbdscroll - which turns a slide over a capacitive keyboard or a trackpad into
//! scrolling - deletes the word before the cursor on a right-to-left slide, but
//! only in a text field; anywhere else that slide is a sideways drag. Nothing in
//! the stack publishes "a field has focus" outside the compositor and its input
//! method, and a file is the cheapest thing a C daemon can look at. Writing it
//! is best effort: on a read-only /run, or with no such directory, there is
//! simply no reader.
void InputMethod::publishTextFocus(bool focusIn)
{
    static const QString path = qEnvironmentVariableIsSet("MALIIT_TEXT_FOCUS_FILE")
        ? qEnvironmentVariable("MALIIT_TEXT_FOCUS_FILE")
        : QStringLiteral("/run/maliit-text-focus");

    if (path.isEmpty())
        return;

    QFile flag(path);
    if (flag.open(QIODevice::WriteOnly | QIODevice::Truncate))
        flag.write(focusIn ? "1\n" : "0\n");
}

void InputMethod::handleAppOrientationChanged(int angle)
{
    Q_D(InputMethod);

    d->appsCurrentOrientation = rotationAngleToScreenOrientation(angle);
    d->setLayoutOrientation(d->appsCurrentOrientation);
}

//! \brief Adds \a word to the user dictionary, from the shell's "+" beside it.
void InputMethod::learnWord(const QString &word)
{
    Q_D(InputMethod);

    if (word.isEmpty())
        return;

    d->editor.wordEngine()->addToUserDictionary(word);

    // It is spelled correctly now, so what was reported for it no longer holds.
    update();
}

void InputMethod::handleClientChange()
{
    // Clients connect to Maliit on startup and disconnect at quit. This method is called
    // for both those events. It makes sense to hide the keyboard always on these events,
    // especially if the client crashes, so that the OSK is closed. Fixes bug lp:1267550
    // Note that clients request OSK to appear & disappear with focus events.
    hide();
}

bool InputMethod::imExtensionEvent(MImExtensionEvent *event)
{
    if (!event || event->type() != MImExtensionEvent::Update) {
        return false;
    }
    return true;
}

void InputMethod::onAutoCorrectSettingChanged()
{
    Q_D(InputMethod);
    d->editor.setAutoCorrectEnabled(d->m_settings.autoCorrection());
}

/*!
 * \brief InputMethod::updateAutoCaps enabled the use of auto capitalization
 * when the setting iss eto true, and the text area does not prevent to use it
 */
void InputMethod::updateAutoCaps()
{
    Q_D(InputMethod);
    bool enabled = d->m_settings.autoCapitalization();
    enabled &= d->contentType == FreeTextContentType;
    bool valid = true;
    bool autocap = d->host->autoCapitalizationEnabled(valid);

    // That "no" is ambiguous: auto-capitalisation is opt-in on the wire, so a
    // field that turned it off (Qt::ImhNoAutoUppercase) and a field that never
    // mentioned it send the same hint. A field that wants no capitals at all,
    // a terminal for one, says so positively with Qt::ImhPreferLowercase, and
    // that settles it before the fallback below gets a say.
    bool lowercaseValid = true;
    const bool lowercase = d->host->lowercasePreferred(lowercaseValid);

    // A password the page shows as it is typed is a text field to the browser,
    // which says it takes capitals as any other; that it is still a password
    // comes as hidden text.
    bool hiddenValid = false;
    const bool hidden = d->host->hiddenText(hiddenValid) && hiddenValid;

    if (lowercaseValid && lowercase) {
        qCInfo(lcKeys, "autocaps: field prefers lowercase -> off");
        autocap = false;
    }
    // A text field inside a web page reaches maliit with no auto-capitalisation
    // hint at all and the host then answers false, so taking that as a "no"
    // means auto-caps never works in the browser or in any Enyo or Mojo
    // application - which is most of what runs here. Where the host has no
    // opinion, decide from the field itself: free text (tested above) and not a
    // password. The user setting still gates all of it.
    else if (!autocap || hidden) {
        autocap = !hidden;
        qCInfo(lcKeys, "autocaps: host gave no hint (valid=%d) or hidden text; hidden=%d -> %d",
               int(valid), int(hidden), int(autocap));
    }
    enabled &= autocap;

    if (enabled != d->autocapsEnabled) {
        d->autocapsEnabled = enabled;
        d->editor.setAutoCapsEnabled(enabled);
    }
}

//! \brief InputMethod::onEnabledLanguageSettingsChanged
//! Updates the list of languages that can be used
void InputMethod::onEnabledLanguageSettingsChanged()
{
    Q_D(InputMethod);
    d->truncateEnabledLanguageLocales(d->m_settings.enabledLanguages());
    Q_EMIT enabledLanguagesChanged(d->enabledLanguages);
}
// todo remove
void InputMethod::setKeyOverrides(const QMap<QString, QSharedPointer<MKeyOverride> > &overrides)
{
    Q_D(InputMethod);

    for (OverridesIterator i(d->key_overrides.begin()), e(d->key_overrides.end()); i != e; ++i) {
        const SharedOverride &override(i.value());

        if (override) {
            disconnect(override.data(), SIGNAL(keyAttributesChanged(const QString &, const MKeyOverride::KeyOverrideAttributes)),
                       this,            SLOT(updateKey(const QString &, const MKeyOverride::KeyOverrideAttributes)));
        }
    }

    d->key_overrides.clear();
    QMap<QString, Key> overriden_keys;

    for (OverridesIterator i(overrides.begin()), e(overrides.end()); i != e; ++i) {
        const SharedOverride &override(i.value());

        if (override) {
            d->key_overrides.insert(i.key(), override);
            connect(override.data(), SIGNAL(keyAttributesChanged(const QString &, const MKeyOverride::KeyOverrideAttributes)),
                    this,            SLOT(updateKey(const QString &, const MKeyOverride::KeyOverrideAttributes)));
            overriden_keys.insert(i.key(), overrideToKey(override));
        }
    }

    const QMap<QString, Key>::const_iterator action(overriden_keys.constFind(
                                                        QLatin1String(CoreUtils::actionKeyId())));
    const QString label(action != overriden_keys.constEnd() ? action->label() : QString());

    if (label != d->actionKeyLabel) {
        d->actionKeyLabel = label;
        Q_EMIT actionKeyLabelChanged(d->actionKeyLabel);
    }
}
// todo remove
void InputMethod::updateKey(const QString &key_id,
                            const MKeyOverride::KeyOverrideAttributes changed_attributes)
{
    Q_D(InputMethod);

    Q_UNUSED(changed_attributes);

    const QMap<QString, SharedOverride>::iterator iter(d->key_overrides.find(key_id));

    if (iter != d->key_overrides.end()) {
        const Key &override_key(overrideToKey(iter.value()));
        Logic::KeyOverrides overrides_update;

        overrides_update.insert(key_id, override_key);

        if (key_id == QLatin1String(CoreUtils::actionKeyId())
            && override_key.label() != d->actionKeyLabel) {
            d->actionKeyLabel = override_key.label();
            Q_EMIT actionKeyLabelChanged(d->actionKeyLabel);
        }
    }
}

//! \brief Republishes the word that space would commit, for the space bar to show.
void InputMethod::onWordCandidatesChanged()
{
    Q_D(InputMethod);

    const QString candidate(d->editor.text() ? d->editor.text()->primaryCandidate()
                                             : QString());

    if (candidate != d->primaryCandidate) {
        d->primaryCandidate = candidate;
        Q_EMIT primaryCandidateChanged(d->primaryCandidate);
    }
}

//! \brief The word that pressing space would commit.
//!
//! drawKeyCap paints this on the space bar rather than leaving it blank:
//! "if (key == Qt::Key_Space) text = m_candidateBar.autoSelectCandidate()".
QString InputMethod::primaryCandidate() const
{
    Q_D(const InputMethod);
    return d->primaryCandidate;
}

//! \brief Label the application asked for on the Return key.
//!
//! Maliit delivers it as the "actionKey" override, which is the equivalent of the
//! reference's PalmIME::EditorState::enterKeyLabel. Empty means a plain "Enter".
QString InputMethod::actionKeyLabel() const
{
    Q_D(const InputMethod);
    return d->actionKeyLabel;
}

//! \brief Tells the framework what layout the attached keyboard has.
void InputMethod::onHardwareProfileChanged()
{
    Q_D(InputMethod);

    // Empty where no profile matched, which is not a failure - see
    // HardwareKeyboard::selectProfile(). The framework then falls back to what
    // the device declares for itself.
    inputMethodHost()->setHardwareKeyboardLayout(d->hardwareKeyboard.layout());

    // And what the key faces say, for the things that never reach a plugin: the
    // lock screen's PIN pad is the shell's own QML inside the compositor.
    inputMethodHost()->setHardwareKeyFaceDigits(d->hardwareKeyboard.keyFaceDigits());

    // A lock belongs to the keyboard it was tapped on.
    onHardwareLevelChanged();
}

//! rief Tells the framework whether the physical keyboard's Caps Lock is on.
//!
//! A physical keyboard has no Shift key on the screen to light up, so the
//! shell shows the lock in its status bar. The framework passes on a change
//! only, so being called for every level key costs nothing on the bus.
void InputMethod::onHardwareLevelChanged()
{
    Q_D(InputMethod);

    inputMethodHost()->setHardwareCapsLock(d->hardwareKeyboard.isShiftLocked());
}

void InputMethod::onKeyboardClosed()
{
    Q_D(InputMethod);

    // The user's dismissal, not the framework withdrawing its request - so it
    // is recorded as such rather than by clearing the focus flag, which would
    // read as "no field wants input" and leave nothing able to put the panel
    // back short of focusing another field. Unless a physical keyboard is what
    // the field will be typed on, in which case the dismissal belongs to the
    // framework's switch instead; see releaseForcedOnScreenKeyboard().
    if (!releaseForcedOnScreenKeyboard()) {
        d->panel.dismiss();
        applyPanelVisibility();
    }

    inputMethodHost()->notifyImInitiatedHiding();
}

void InputMethod::onLayoutWidthChanged(int width)
{
    Q_UNUSED(width);
}

void InputMethod::onLayoutHeightChanged(int height)
{
    Q_UNUSED(height);
}

void InputMethod::deviceOrientationChanged(Qt::ScreenOrientation orientation)
{
    Q_UNUSED(orientation);
    Q_D(InputMethod);

    d->setLayoutOrientation(d->appsCurrentOrientation);
}

void InputMethod::update()
{
    Q_D(InputMethod);

    bool valid;

    bool emitPredictionEnabled = false;

    TextContentType newContentType = static_cast<TextContentType>( inputMethodHost()->contentType(valid) );
    if (!valid) {
        newContentType = FreeTextContentType;
    }

    bool predictionValid = false;
    const bool predictionAsked = inputMethodHost()->predictionEnabled(predictionValid);

    // A field that hides what is typed in it - a password, the key of a network,
    // anything flagged sensitive - gets no suggestions, whatever else it says.
    // The content type is not enough to go by: it is the purpose that decides it,
    // and a hidden field can arrive with the purpose of an ordinary one and the
    // hint alone to say otherwise. Letting the word engine see what is typed there
    // would also be putting it on the candidate bar, in plain sight.
    bool hiddenValid = false;
    const bool hiddenText = inputMethodHost()->hiddenText(hiddenValid) && hiddenValid;
    d->hiddenText = hiddenText;

    // The content type counts here as it does in updateWordEngine(): this said
    // yes to a number field and that no, so every update of one switched the
    // word engine on and off again, and with it the panel and any preedit.
    const bool newPredictionEnabled = predictionWanted(predictionAsked, predictionValid, hiddenText,
                                                       newContentType == FreeTextContentType);

    /*
     * A field with a keypad of its own gets everything but the keys. Settled
     * first, as what follows applies the panel and would put it up meanwhile.
     *
     * Asked for by the field and carried here on the content hint. It cannot be
     * decided where such things usually are -- the platform input context puts
     * the panel up by activating the text model, and not activating would leave
     * this plugin knowing nothing about the field at all, neither its content
     * type nor the physical keys it should be redirecting. So the field is
     * activated like any other and the panel is declined here instead, which is
     * where the panel actually is.
     */
    bool panelValid = false;
    const bool onScreenKeyboardAllowed = inputMethodHost()->onScreenKeyboardAllowed(panelValid);
    d->panel.setOnScreenKeyboardAllowed(!panelValid || onScreenKeyboardAllowed);

    if (d->panel.wordEngine() != newPredictionEnabled) {
        d->panel.setWordEngine(newPredictionEnabled);
        emitPredictionEnabled = true;
    }

    setContentType(newContentType);

    // Set here and not in setContentType(), which returns early when the type
    // has not changed: a field can be focused with the same content type the
    // last one had, and it would then be the only one on the device that still
    // wanted a chord for its digits.
    d->hardwareKeyboard.setDigitsPreferred(digitsForContentType(newContentType));
    // The Pre Keyboard shows a number field only the keys it takes, for the same reason.
    d->pre.setDigits(digitsForContentType(newContentType));

    // Declining the panel is this method's business; putting it up is not.
    //
    // update() is called from the framework's updateWidgetInformation(), which
    // runs on every focus change and runs *before* the client's show request
    // reaches showActivePlugins() - so before the framework has activated this
    // plugin's window group. A window shown in that gap is force-hidden again by
    // WindowGroup::onVisibleChanged ("An inactive plugin is misbehaving - tried
    // to show a window!"), and the panel is then wedged for the rest of the
    // session; see the window's visibleChanged connection, which is what stops
    // the wedge, and maliit-framework-webos, where the gap itself belongs.
    //
    // Nothing is lost by waiting: a field that will accept the panel gets one
    // from the show() the framework is about to call anyway. A panel already on
    // screen is another matter - there is no gap to fall into, and whatever
    // changed about the field still has to reach it.
    if (!d->panel.panelWanted() || d->view->isVisible()) {
        applyPanelVisibility();
    }

    if (emitPredictionEnabled) {
        updateWordEngine();
    }

    QString text;
    int position;
    const bool ok = d->host->surroundingText(text, position);
    if (ok) {
        // The application tells us where its cursor is, but never that it
        // moved it, and not every client sends an input context reset when
        // the user taps somewhere else in the field. While we hold a preedit
        // the cursor belongs inside it: clients that leave the preedit out of
        // the surrounding text they report keep the cursor at its start,
        // clients that count it in put the cursor at its end, and a backspace
        // walks back through it -- so anywhere in [anchor, anchor + length]
        // is us. Outside that span the application moved the cursor away from
        // text we still think we own, and the preedit has to go now: it is
        // sent in full on every keystroke, so keeping it would paste the word
        // typed here into wherever the cursor went.
        const int preeditLength = d->editor.text()->preedit().length();

        // Text the keypad committed in front of the preedit widens that span
        // until the application's cursor is seen past it (preeditCommitted()).
        const int committed = d->preeditCommittedLength;

        if (preeditLength < 1 || d->preeditCursorAnchor < 0) {
            d->preeditCursorAnchor = position;
            d->preeditCommittedLength = 0;
        } else if (position < d->preeditCursorAnchor
                   || position > d->preeditCursorAnchor + committed + preeditLength) {
            qCInfo(lcKeys, "preedit dropped: cursor %d outside [%d, %d]",
                   position, d->preeditCursorAnchor,
                   d->preeditCursorAnchor + committed + preeditLength);
            d->dropPreedit();
        } else if (committed > 0 && position >= d->preeditCursorAnchor + committed) {
            d->preeditCursorAnchor += committed;
            d->preeditCommittedLength = 0;
        }

        d->editor.text()->setSurrounding(text);
        d->editor.text()->setSurroundingOffset(position);
        d->editor.surroundingTextUpdated();
    }

    updateSpellingSuggestions(ok ? text : QString(), ok ? position : -1);

    updateAutoCaps();

    // The Pre Keyboard's bar follows the editor (preeditEnabled), as the word
    // ribbon does; here it only checks for a capital and offers a paste. Last,
    // once the text the application reported is in and the field's capitals are
    // settled: asked before, it went by the report before this one. That is an
    // empty field while the first word is being typed, so the second word was
    // given a capital, and nothing asked again to take it back.
    if (d->pre.active())
        d->pre.update();
}

namespace {

// What counts as part of a word when finding the one at the caret. The input
// method service finds the same word with the same rule, to apply a suggestion
// to it, and checks that it agrees before it does.
bool isWordCharacter(const QString &text, int index)
{
    const QChar c = text.at(index);

    if (c.isLetter())
        return true;

    // An apostrophe inside a word - don't, it's - and not one that quotes it.
    return (c == QLatin1Char('\'') || c == QChar(0x2019))
            && index > 0 && index + 1 < text.length()
            && text.at(index - 1).isLetter() && text.at(index + 1).isLetter();
}

} // namespace

//! \brief Tells the host which word the caret is in, if it is misspelled.
//!
//! Where the user taps a word, the shell offers what could replace it, as
//! legacy's spelling widget did. Nothing is said while a word is being typed -
//! the candidate bar is for that - nor in a field with no word engine, which is
//! also what hidden text and a field that opts out of suggestions are.
void InputMethod::updateSpellingSuggestions(const QString &text, int position)
{
    Q_D(InputMethod);

    QString misspelled;
    QStringList suggestions;
    bool canLearn = false;

    // Not while a held backspace repeats: every word it went through was
    // misspelled half way ("quic") and looked up for suggestions nobody saw.
    // deletingChanged() asks once it lets go.
    const bool wanted = position >= 0 && position <= text.length()
        && d->panel.wordEngine()
        && d->contentType == FreeTextContentType
        && d->editor.text()->preedit().isEmpty()
        && !d->editor.isDeleting();

    if (wanted) {
        int start = position;
        int end = position;

        while (start > 0 && isWordCharacter(text, start - 1))
            --start;
        while (end < text.length() && isWordCharacter(text, end))
            ++end;

        const QString word = text.mid(start, end - start);

        // Not a number, a code or a single letter: nothing to look up.
        const bool lookup = word.length() >= 2
            && std::none_of(word.constBegin(), word.constEnd(),
                            [](const QChar &c) { return c.isDigit(); });

        // The word the space key put in place of another, still where it was
        // put: what a tap on it offers is the word that was typed.
        const bool autoCorrected = !d->autoCorrectedWord.isEmpty()
            && word == d->autoCorrectedWord
            && text.left(start).endsWith(d->autoCorrectedLeft);

        if (autoCorrected) {
            misspelled = word;
            suggestions = QStringList(d->autoCorrectedOriginal);
        } else if (lookup && d->editor.wordEngine()->marksMisspellings()
                   && d->editor.wordEngine()->isMisspelled(word)) {
            misspelled = word;
            suggestions = d->editor.wordEngine()->spellingSuggestions(word, kMaxSpellingSuggestions);
            // A misspelling can be taught to the dictionary; a word the keyboard
            // itself put there above is not one the user mistyped.
            canLearn = true;
        }
    }

    // Said once per word, so the journal shows why a tapped word did or did not
    // get suggestions without a line for every update.
    {
        int start = position;
        int end = position;
        while (position >= 0 && start > 0 && start <= text.length()
               && isWordCharacter(text, start - 1))
            --start;
        while (position >= 0 && end < text.length() && isWordCharacter(text, end))
            ++end;
        const QString word = position >= 0 ? text.mid(start, end - start) : QString();

        if (word != d->lastLoggedSpellingWord) {
            d->lastLoggedSpellingWord = word;
            qCInfo(lcKeys, "spelling: word='%s' wanted=%d (pos=%d len=%d wordEngine=%d "
                           "freeText=%d preedit=%d) misspelled='%s' suggestions=%d learn=%d",
                   d->hiddenText ? "*" : qPrintable(word), int(wanted), position, int(text.length()),
                   int(d->panel.wordEngine()), int(d->contentType == FreeTextContentType),
                   int(d->editor.text()->preedit().length()), qPrintable(misspelled),
                   int(suggestions.size()), int(canLearn));
        }
    }

    inputMethodHost()->setSpellingSuggestions(misspelled, suggestions, canLearn);
}

void InputMethod::updateWordEngine()
{
    Q_D(InputMethod);

    if (d->contentType != FreeTextContentType)
        d->panel.setWordEngine(false);

    // Clears the preedit directly rather than through dropPreedit(), so the
    // T9 cycle that lived in it has to be dropped here too. Reached on every
    // content-type change, which is exactly when a half-cycled letter must not
    // survive into the next field.
    d->resetT9();
    d->editor.clearPreedit();
    d->editor.wordEngine()->setEnabled( d->panel.wordEngine() );

    // With a hardware keyboard the candidate bar is the whole panel, so the word
    // engine being switched off is the difference between a strip and nothing.
    applyPanelVisibility();
}

//! \brief InputMethod::contentType returns the type, of the input field, like free text, email, url
//! \return
InputMethod::TextContentType InputMethod::contentType()
{
    Q_D(const InputMethod);
    return d->contentType;
}

//! \brief InputMethod::setContentType sets the type, of the input field, like free text, email, url
//! \param contentType
QString InputMethod::digitsForContentType(TextContentType contentType)
{
    switch (contentType) {
    case PhoneNumberContentType:
        // The dial characters, which are more than the digits: GSM keeps * and
        // # for supplementary service codes -- *#31# and the like -- and a
        // number typed in international form starts with a +. A dialer that
        // could not reach those without a chord would have solved half the
        // problem.
        return QStringLiteral("0123456789*#+");
    case NumberContentType:
        // A plain number field: the digits, a sign and the two separators, so
        // a decimal or a negative is still typeable. Which of . and , is the
        // decimal point is the locale's business and not worth guessing at
        // here; both are on the key faces and neither is a letter.
        return QStringLiteral("0123456789+-.,");
    case FreeTextContentType:
    case EmailContentType:
    case UrlContentType:
    case CustomContentType:
        break;
    }

    // Everything else can hold prose, and prose is made of the letters these
    // keys are labelled with.
    return QString();
}

void InputMethod::setContentType(TextContentType contentType)
{
    Q_D(InputMethod);

    if (contentType == d->contentType)
        return;

    setActiveLanguage(d->activeLanguage);

    d->contentType = contentType;
    Q_EMIT contentTypeChanged(contentType);

    updateWordEngine();
    updateAutoCaps();
}

//! \brief InputMethod::checkInitialAutocaps  Checks if the keyboard should be
//! set to uppercase, because the auto caps is enabled and the text is empty.
void InputMethod::checkInitialAutocaps()
{
    Q_D(InputMethod);
    update();

    if (d->autocapsEnabled) {
        QString text;
        int position;
        const bool ok = d->host->surroundingText(text, position);
        if (ok && text.isEmpty() && position == 0)
            Q_EMIT activateAutocaps();
    }
}

//! \brief InputMethod::enabledLanguages list of all languages that can be selected
const QStringList &InputMethod::enabledLanguages() const
{
    Q_D(const InputMethod);
    return d->enabledLanguages;
}

//! \brief InputMethod::activeLanguage returns the language that is currently
//! used by the keyboard
const QString &InputMethod::activeLanguage() const
{
    Q_D(const InputMethod);
    return d->activeLanguage;
}


//! \brief InputMethod::useAudioFeedback is true, when keys should play a audio
//! feedback when pressed
//! \return
bool InputMethod::useAudioFeedback() const
{
    Q_D(const InputMethod);
    return d->m_settings.keyPressFeedback();
}

//! \brief InputMethod::setActiveLanguage
//! Sets the currently active/used language
//! \param newLanguage id of the new language. For example "en" or "es"
//! FIXME check if the language is supported - if not use "en" as fallback
void InputMethod::setActiveLanguage(const QString &newLanguage)
{
    Q_D(InputMethod);

    if (newLanguage.length() != 2) {
        qWarning() << Q_FUNC_INFO << "newLanguage is not valid:" << newLanguage;
        return;
    }

    qDebug() << "in inputMethod.cpp setActiveLanguage() activeLanguage is:" << newLanguage;

    if (d->activeLanguage == newLanguage)
        return;

    d->activeLanguage = newLanguage;
    d->host->setLanguage(newLanguage);
    /// TODO: d->m_settings.setActiveLanguage(newLanguage);

    qDebug() << "in inputMethod.cpp setActiveLanguage() emitting activeLanguageChanged to" << d->activeLanguage;
    Q_EMIT activeLanguageChanged(d->activeLanguage);
}

const QString &InputMethod::keyboardSize() const
{
    Q_D(const InputMethod);
    return d->keyboardSize;
}

//! \brief InputMethod::setKeyboardSize
//! Sets the keyboard size
//! \param newKeyboardSize the new size. For example "XS", "S", "M" or "L"
//! FIXME check if the size is supported - if not use "M" as fallback
void InputMethod::setKeyboardSize(const QString &newKeyboardSize)
{
    Q_D(InputMethod);

    if (newKeyboardSize.length() != 2 && newKeyboardSize.length() != 1) {
        qWarning() << Q_FUNC_INFO << "newKeyboardSize is not valid:" << newKeyboardSize;
        return;
    }

    qDebug() << "in inputMethod.cpp setKeyboardSize() keyboardSize is:" << newKeyboardSize;

    if (d->keyboardSize == newKeyboardSize)
        return;

    d->keyboardSize = newKeyboardSize;
    
    qDebug() << "in inputMethod.cpp setKeyboardSize() emitting keyboardSizeChanged to" << d->keyboardSize;
    Q_EMIT keyboardSizeChanged(d->keyboardSize);
}

const QString &InputMethod::keyboardLayout() const
{
    Q_D(const InputMethod);
    return d->keyboardLayout;
}

//! \brief InputMethod::setKeyboardLayout
//! Sets the keyboard layout
//! \param newKeyboardLayout the new layout. For example "LuneOS", "Dvorak" or "Thumb"
//! FIXME check if the layout is supported - if not use "LuneOS" as fallback
void InputMethod::setKeyboardLayout(const QString &newKeyboardLayout)
{
    Q_D(InputMethod);

    qDebug() << "in inputMethod.cpp setKeyboardLayout() keyboardLayout is:" << newKeyboardLayout;

    if (d->keyboardLayout == newKeyboardLayout)
        return;

    d->keyboardLayout = newKeyboardLayout;

    qDebug() << "in inputMethod.cpp setKeyboardLayout() emitting keyboardLayoutChanged to" << d->keyboardLayout;
    Q_EMIT keyboardLayoutChanged(d->keyboardLayout);
}

/*!
 * \brief A mask that tells the compositor nothing is on screen.
 *
 * setMask() with an empty region does not mean "nothing": it removes the mask,
 * and an unmasked window is all of it. The compositor takes the largest
 * rectangle in the mask for the keyboard, so with the keys hidden behind a
 * physical keyboard and no candidate bar (a field with predictions off, a
 * terminal) the whole 720x608 panel window was reported to the application as
 * a keyboard covering it, and the application gave up its whole height.
 *
 * One pixel at the bottom edge instead: a rectangle no application will take
 * for a keyboard over its content.
 */
static QRegion nothingOnScreenMask(const QWindow *view)
{
    return QRegion(0, qMax(0, int(view->height()) - 1), 1, 1);
}

void InputMethod::updateWindowMask()
{
    Q_D(InputMethod);

    QRegion vkbMask(d->m_geometry->visibleRect().toRect());
    vkbMask += d->m_geometry->popoverRect().toRect();

    /*
     * Never an empty one, whatever is or is not on screen.
     *
     * setMask(QRegion()) removes the mask rather than meaning "nothing", and
     * the compositor then reads a null window mask off the surface, takes 0x0
     * as the panel rectangle, stops treating the surface as the active input
     * panel and hides it - see WaylandInputPanel::updateInputPanelRect(). The
     * panel never comes back from that: the window stays one Qt believes is
     * visible and the compositor has no mapped surface for, so every later
     * show is a no-op.
     *
     * The guard used to be "empty and the keys are hidden", which only ever
     * fires on a device with a physical keyboard. On a touch-only one -
     * measured on a sargo, where this is the whole of "the keyboard randomly
     * does not appear" - keysHidden() is false, so an empty rectangle went
     * straight to setMask() every time the panel's visible rect passed through
     * nothing on its way open or closed.
     *
     * So with the keys hidden it is still the one pixel that no application
     * will mistake for a keyboard, and otherwise the whole window - the same
     * choice maskPanelStrip() makes when the panel has no height yet, and for
     * the same reason: the compositor needs a rectangle before it will show
     * the panel, and the panel has to be shown before QML lays out and gives
     * it one.
     */
    if (vkbMask.isEmpty()) {
        vkbMask = d->panel.keysHidden()
            ? nothingOnScreenMask(d->view)
            : QRegion(0, 0, d->view->width(), d->view->height());
    }

    d->view->setMask(vkbMask);
}

//! \brief Masks the window to the strip the panel occupies at the bottom.
//!
//! The mask is not only what the panel is drawn through. The compositor reads it
//! off the surface and takes the largest rectangle in it as the area to resize
//! the application around - WaylandInputPanel::updateInputPanelRect() - and it
//! reports nothing to the application until it has one.
//!
//! updateWindowMask() alone only ever runs when the rectangle changes, and with a
//! physical keyboard attached it never does: the panel is the candidate bar, the
//! same size every time. So after the first surface the mask was never applied to
//! any later one, the compositor's rect stayed invalid, and the application was
//! never told to make room - the bar drew over whatever was at the bottom of it.
//! With the on-screen keyboard the height swings between the bar and the full
//! keyboard, the rectangle changes, and the mask is applied as a side effect,
//! which is why only this case was wrong.
//!
//! Anchored to the bottom of the view rather than taken from the panel's mapped
//! rectangle, because this runs before the panel has animated into place and that
//! rectangle is still where the panel was parked off the bottom of the screen.
//! Masking to there is a window that is visible and draws nothing.
void InputMethod::maskPanelStrip()
{
    Q_D(InputMethod);

    if (!d->view)
        return;

    const int height = d->m_geometry->visibleRect().toRect().height();

    /*
     * The whole window until the panel has a size of its own.
     *
     * Leaving it unmasked instead is a deadlock, because the mask is where the
     * compositor gets the panel's rectangle: it takes the largest rectangle in
     * the mask, reports nothing to the application until it has one, and leaves
     * the panel hidden -- so the QML never lays out, the rectangle stays empty,
     * and the panel is never shown to give it one. Measured on a Motorola
     * radon, which has no hardware keyboard: "mask QRegion(null) -> rect
     * QRect(0,0 0x0) state InputPanelHidden", over and over, with nothing on
     * screen. A device with a physical keyboard never sees it - there the panel
     * is the candidate bar, whose height QML knows before it has drawn
     * anything.
     *
     * Masking the window whole is only ever a moment: onVisibleRectChanged
     * narrows it to the strip the panel really occupies as soon as there is
     * one, and until then the panel draws where it draws regardless.
     */
    const QRect strip = height > 0
        ? QRect(0, qMax(0, int(d->view->height()) - height), d->view->width(), height)
        : QRect(0, 0, d->view->width(), d->view->height());

    /*
     * Except where there is nothing to lay out: the keys are hidden behind a
     * physical keyboard and the field wants no candidate bar either (a terminal
     * turns predictions off). Then the height stays 0 for good, and the whole
     * window would be reported as a keyboard covering the application.
     */
    if (height == 0 && d->panel.keysHidden() && d->m_geometry->popoverRect().isEmpty()) {
        d->view->setMask(nothingOnScreenMask(d->view));
        return;
    }

    d->view->setMask(QRegion(strip) + d->m_geometry->popoverRect().toRect());
}

void InputMethod::onVisibleRectChanged()
{
    reportPanelArea();
}

//! \brief Tells the application how much of the screen the panel is using.
//!
//! Called both when the rectangle moves and when the panel is put on screen,
//! because those are not the same event and only the first of them used to
//! report anything. The panel hiding always said so - closeOskWindow() calls
//! reportOSKInvisible() every time - but the panel appearing only said so if its
//! rectangle happened to have changed since last time, and once the geometry has
//! settled it never does. So an application was told to take its space back on
//! every hide and never told to give it up again, and the candidate bar drew over
//! whatever was at the bottom of it.
void InputMethod::reportPanelArea()
{
    announcePanelArea();

    // Only here: the rectangle has just moved, so it is the one the panel is
    // really at, and the mask can safely follow it.
    updateWindowMask();
}

//! \brief Tells the application how much of the screen the panel is using,
//!        without touching the window mask.
void InputMethod::announcePanelArea()
{
    Q_D(InputMethod);

    const QRect visibleRect = d->m_geometry->visibleRect().toRect();

    // At info, not debug: this is the number the application is resized around,
    // and when the panel and the application disagree about where the panel ends
    // there is no other way to tell which of them is wrong.
    qCInfo(lcHwKeyboard, "panel area: %dx%d+%d+%d (screen %dx%d)",
           visibleRect.width(), visibleRect.height(),
           visibleRect.x(), visibleRect.y(),
           d->view ? d->view->width() : -1,
           d->view ? d->view->height() : -1);

    inputMethodHost()->setScreenRegion(QRegion(visibleRect));
    inputMethodHost()->setInputMethodArea(visibleRect, d->view);

    d->applicationApiWrapper->reportOSKVisible(
                visibleRect.x(),
                visibleRect.y(),
                visibleRect.width(),
                visibleRect.height()
                );
}
