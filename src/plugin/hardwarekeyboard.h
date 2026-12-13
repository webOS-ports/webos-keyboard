/*
 * This file is part of Maliit Plugins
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

#ifndef MALIIT_KEYBOARD_HARDWAREKEYBOARD_H
#define MALIIT_KEYBOARD_HARDWAREKEYBOARD_H

#include <QEvent>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace MaliitKeyboard {

//! \brief The alternate character levels a phone QWERTY keyboard offers.
//!
//! Names follow what the keys are labelled with on the devices themselves:
//! \c Alt is the level printed on the key faces, \c Sym the second one that
//! BlackBerry-style keyboards reach through a separate Sym key.
enum class HardwareKeyboardLevel {
    Base,
    Shift,
    Alt,
    Sym
};

//! \brief One device's physical keyboard description, keyed on evdev scancode.
//!
//! Loaded from JSON; see data/hwkeyboard/README.md for the format and for how
//! to produce one from a vendor's Android or xkb files.
struct HardwareKeyboardProfile
{
    QString name;
    QString description;
    /*! \brief The layout printed on the key faces: QWERTY, QWERTZ, AZERTY.
     *
     * Declared here and not in the device's adaptation because it is a fact about
     * the keyboard that is fitted, not about the phone: the BlackBerry KEY2 ships
     * in all three, and the three are told apart by the name its driver gives the
     * input device - stmpe_keypad, stmpe_qwertz_keypad, stmpe_azerty_keypad -
     * which is what this profile already matches on. One adaptation covers every
     * KEY2 and cannot know which keyboard is under it; this can.
     *
     * Reported onward as PalmSystem.deviceInfo.keyboardType. Empty is allowed and
     * means "not stated", which falls back to the device's own declaration.
     */
    QString layout;
    QStringList inputDeviceNames;
    //! evdev scancodes the input device must advertise for this profile to
    //! apply. Two keyboards can share a device name -- the Unihertz Titan and
    //! Titan Pocket are both "aw9523-key" -- and the key set is what their
    //! drivers actually differ in.
    QSet<quint32> requiredKeys;
    //! evdev scancodes that select the Alt level while held, latched or locked.
    QSet<quint32> altKeys;
    //! evdev scancodes that select the Sym level the same way.
    QSet<quint32> symKeys;
    /*! \brief evdev scancodes that open the on-screen emoji panel.
     *
     * For a keyboard that has a key to spare for it. The Q25's Sym tapped on
     * its own is the case this exists for: held with another key it picks the
     * symbol printed there, and alone it meant nothing, so its driver reports
     * KEY_EMOJI_PICKER for the tap.
     */
    QSet<quint32> emojiKeys;

    //! The Shift keys, when this keyboard wants them to latch on a tap and
    //! lock on a double tap the way Alt does. They are still handed on to the
    //! application, so holding one keeps working through Qt's own modifier.
    QSet<quint32> shiftKeys;
    bool lockOnDoubleTap = true;
    //! level -> (evdev scancode -> the text that key produces at that level).
    QHash<int, QHash<quint32, QString> > levels;

    bool isValid() const { return !name.isEmpty(); }
    QString lookup(HardwareKeyboardLevel level, quint32 scanCode) const;
};

//! \brief Resolves the special keys on a device's physical keyboard.
//!
//! Phones with a hardware QWERTY print a second and sometimes a third
//! character on each key face, reached with the Alt and Sym keys. The kernel
//! driver reports only the plain scancode for those keys, and the compositor's
//! keymap knows nothing about the legends, so the alternate characters have to
//! be resolved here -- where the scancode is still available and the text has
//! not been committed yet.
//!
//! The mapping is data, not code: one JSON profile per keyboard, selected by
//! matching the input device name the kernel driver registered, and where that
//! is not enough the set of keys the device advertises. On a device with no
//! matching profile this class does nothing at all and keys travel the path
//! they always did.
//!
//! Some keyboards need no profile because their driver already resolves the
//! levels in the kernel and reports the resulting keycode -- the Zinwa Q25's
//! bbqX0kbd is one. Those are supposed to find no match here.
class HardwareKeyboard
    : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(HardwareKeyboard)

    Q_PROPERTY(bool present READ isPresent NOTIFY profileChanged)
    Q_PROPERTY(QString profileName READ profileName NOTIFY profileChanged)
    Q_PROPERTY(bool altActive READ isAltActive NOTIFY levelChanged)
    Q_PROPERTY(bool altLocked READ isAltLocked NOTIFY levelChanged)
    Q_PROPERTY(bool symActive READ isSymActive NOTIFY levelChanged)
    Q_PROPERTY(bool symLocked READ isSymLocked NOTIFY levelChanged)
    Q_PROPERTY(bool shiftLocked READ isShiftLocked NOTIFY levelChanged)

public:
    //! \brief What the caller should do with a key handleKey() was given.
    enum Result {
        //! Not ours: handle it exactly as it would have been handled without
        //! a profile.
        NotHandled,
        //! A level key, or a key this profile drops. Nothing reaches the
        //! application and nothing is inserted.
        Consumed,
        //! The key produces text other than what it reported. Insert the
        //! string handleKey() wrote out instead.
        Text,
        //! The key asks for the emoji panel. Nothing is inserted.
        EmojiPanel
    };

    explicit HardwareKeyboard(QObject *parent = nullptr);
    ~HardwareKeyboard() override;

    //! \brief Whether a profile matched this device's keyboard.
    bool isPresent() const;
    QString profileName() const;

    //! \brief The matched profile's key-face layout, or empty where none matched
    //!        or the profile does not state one.
    QString layout() const;

    /*! \brief The digits printed on the key faces, by evdev scancode.
     *
     * For the things that take digits without going through an input method at
     * all: the lock screen's PIN pad is the shell's own QML, running inside the
     * compositor, so nothing here ever sees its keys. It can be told what the key
     * faces say instead, and do the substitution itself.
     *
     * Keys are scancodes as strings, because this crosses a JSON boundary on its
     * way to the shell.
     */
    QVariantMap keyFaceDigits() const;

    bool isAltActive() const;
    bool isAltLocked() const;
    bool isSymActive() const;
    bool isSymLocked() const;
    //! Caps Lock: Shift tapped twice, on a keyboard whose profile names its
    //! Shift keys. Every letter is a capital until Shift is tapped again.
    bool isShiftLocked() const;

    //! \brief Resolves one key from the physical keyboard.
    //!
    //! \param type press or release; the level state only moves on a press, and
    //!        the text a press resolved to is replayed on the matching release
    //!        so a level that changes mid-keystroke cannot split it in two.
    //! \param nativeScanCode as the framework reports it, i.e. the evdev
    //!        scancode plus MInputContextWestonIMProtocolConnection's offset
    //!        of 8.
    //! \param modifiers the modifier state the compositor reported.
    //! \param text out: the string to insert, when the result is \c Text.
    Result handleKey(QEvent::Type type,
                     quint32 nativeScanCode,
                     Qt::KeyboardModifiers modifiers,
                     QString *text);

    //! True when some input device built into the phone looks like a telephone
    //! keypad: it reports the digits and none of the letters. Multi-tap only
    //! makes sense there - a keyboard with a number row wants 2 to be a 2.
    //!
    //! Built in, because a Bluetooth headset's remote reports the digits and no
    //! letters as well: BlueZ gives every AVRCP device a uinput keyboard with
    //! KEY_0 to KEY_9 on it. Counted as a keypad, it turned on multi-tap for
    //! the whole phone, and a Q25's Alt+E, which its driver sends as a 2, typed
    //! an "a" while the headphones were connected.
    bool hasTelephoneKeypad() const;

    //! True when an attached keyboard repeats a held key itself: it
    //! advertises EV_REP, so the kernel sends press after press until the
    //! release. Without it a held key is one press and one release however
    //! long it is held, and any repeating has to be done here. The Q25's
    //! driver repeats; the Titan's and Titan Pocket's aw9523 do not.
    bool kernelRepeats() const;

    //! \brief Whether an Alt modifier reported right now belongs to a level key.
    //!
    //! The compositor sets Qt::AltModifier for the Alt and Sym keys of these
    //! keyboards, because in a stock keymap those scancodes are Alt and AltGr.
    //! While a profile owns them that bit says "alternate character", not
    //! "keyboard shortcut", and the caller has to discount it.
    bool ownsAltModifier() const;

    //! True while a tap or double tap of a Shift key is waiting to be spent.
    //! Holding one does not count: Qt's own ShiftModifier covers that, and the
    //! character arrives already capitalised.
    bool shiftLatchActive() const;
    //! Spends a latched Shift. A lock survives it.
    void consumeShiftLatch();

    //! Whether one tap of Shift capitalises the next letter (Text Assist's
    //! Sticky Shift; on unless told otherwise). Off, a tap on its own does
    //! nothing to the letter that follows - but a second tap straight after it
    //! is still Caps Lock.
    void setStickyShift(bool sticky);
    bool stickyShift() const;

    //! \brief Forgets any latched level. Called when focus leaves a field.
    void reset();

    /*! \brief The characters a numeric field will take off the Alt level
     *         without the user holding Alt.
     *
     * A phone QWERTY prints the digits on its letter keys and reaches them
     * through Alt. That is the right bargain in prose, where the letters are
     * what you are there for, and the wrong one in a field that can only hold
     * a number: a dialer where every digit costs a chord is a dialer nobody
     * wants to use.
     *
     * So while a numeric field has focus, a key whose Alt legend is one of
     * these characters resolves to it at the base level. Anything else is left
     * exactly as it was -- a letter is still a letter, so a field that turns
     * out to accept one is not fighting us, and Alt still reaches the rest of
     * the legend the way it always did. Empty switches the whole thing off,
     * which is every other field.
     *
     * The caller decides what belongs in its field; see
     * InputMethod::digitsForContentType().
     */
    void setDigitsPreferred(const QString &characters);
    QString digitsPreferred() const;

    /*! \brief Looks for a matching profile again.
     *
     * The input device can enumerate long after maliit-server starts, and a USB
     * or Bluetooth keyboard arrives whenever it is plugged in. This used to be
     * chased by re-reading /proc/bus/input/devices from handleKey() every two
     * seconds of typing - which on a device with no matching profile, like the
     * Q25 whose driver resolves its own levels, ran for the life of the process
     * and never found anything.
     *
     * The framework now says when a physical keyboard appears: see
     * InputMethod::setState(). One rescan there beats polling on the keystroke
     * path.
     */
    void rescan();

Q_SIGNALS:
    void profileChanged();
    void levelChanged();

private:
    //! How far a level key has got: nothing, physically down, latched for one
    //! key by a tap, or locked by a second tap.
    enum class LevelState {
        Off,
        Held,
        Latched,
        Locked
    };

    //! Names a LevelState for the log, so a tap, a hold and a double tap can
    //! be told apart by what they did to the latch.
    static const char *levelStateName(LevelState state);

    struct LevelKeyState {
        LevelState state = LevelState::Off;
        //! Set when a key was resolved at this level while it was held, so the
        //! release is understood as "done holding" rather than as a tap.
        bool usedWhileHeld = false;
        bool pendingLock = false;
        bool pendingUnlock = false;

        bool isActive() const { return state != LevelState::Off; }
    };

    //! One entry per input device, from /proc/bus/input/devices.
    struct InputDevice {
        QString name;
        //! The device's EV_KEY bitmask, one word per entry, least significant
        //! first, and the width in bits of each word.
        QList<quint64> keyBits;
        int wordBits = 0;
        //! The device's event types (B: EV=), one bit per EV_* type.
        quint64 eventBits = 0;
        //! The bus it is on (I: Bus=), a BUS_* value from linux/input.h.
        quint16 bus = 0;

        bool advertises(quint32 scanCode) const;
        //! Part of the phone, rather than paired with it or made by a program:
        //! not on Bluetooth, and not a uinput device.
        bool builtIn() const;
        bool isKeyboard() const;
        bool repeats() const;
    };

    //! \brief The Alt legend for this key, when a numeric field wants it.
    //!
    //! Empty unless setDigitsPreferred() named the character the Alt level
    //! puts on this key, so a key with no digit on its face is untouched.
    QString preferredDigit(quint32 scanCode) const;

    void loadProfiles();
    void selectProfile();
    static QList<InputDevice> readInputDevices();

    void handleLevelKeyPress(LevelKeyState *level);
    void handleLevelKeyRelease(LevelKeyState *level);
    //! Drops a latch, or notes the use of a held level, after a key was
    //! resolved at that level.
    void consumeLevel(LevelKeyState *level);

    HardwareKeyboardLevel activeLevel(Qt::KeyboardModifiers modifiers) const;

    QList<HardwareKeyboardProfile> m_profiles;
    //! Index into m_profiles, or -1 when this device has no physical keyboard
    //! we know about.
    int m_activeProfile;

    LevelKeyState m_alt;
    LevelKeyState m_sym;
    LevelKeyState m_shift;
    bool m_telephoneKeypad = false;
    bool m_kernelRepeats = false;
    bool m_stickyShift = true;

    //! What setDigitsPreferred() was last given: the characters the focused
    //! field will take off the Alt level unasked. Empty for an ordinary field.
    QString m_digitsPreferred;

    //! Scancodes currently down that we resolved to text, so the release can
    //! be answered with the same string the press produced.
    QHash<quint32, QString> m_pressedKeys;

};

} // namespace MaliitKeyboard

#endif // MALIIT_KEYBOARD_HARDWAREKEYBOARD_H
