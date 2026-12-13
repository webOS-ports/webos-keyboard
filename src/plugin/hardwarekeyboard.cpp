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

#include "hardwarekeyboard.h"
#include "keyboardlogging.h"

#include <linux/input.h>

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QStringList>
#include <QTextStream>

namespace MaliitKeyboard {

namespace {

//! The framework hands plugins the evdev scancode raised by this much; see
//! MInputContextWestonIMProtocolConnectionPrivate::processKeyEvent().
const quint32 g_evdev_offset = 8;

//! \brief Where profiles are looked for, most specific first.
//!
//! The environment variable exists so a profile can be tried on a running
//! device without reinstalling the package.
QStringList profileDirectories()
{
    QStringList dirs;

    const QByteArray override(qgetenv("LUNEOS_KEYBOARD_HW_LAYOUT_DIR"));
    if (!override.isEmpty()) {
        dirs.append(QString::fromLocal8Bit(override));
    }

    dirs.append(QString::fromLatin1(LUNEOS_KEYBOARD_DATA_DIR "/hwkeyboard"));

    return dirs;
}

int levelKey(HardwareKeyboardLevel level)
{
    return static_cast<int>(level);
}

HardwareKeyboardLevel levelFromName(const QString &name, bool *ok)
{
    *ok = true;

    if (name == QLatin1String("base"))
        return HardwareKeyboardLevel::Base;
    if (name == QLatin1String("shift"))
        return HardwareKeyboardLevel::Shift;
    if (name == QLatin1String("alt"))
        return HardwareKeyboardLevel::Alt;
    if (name == QLatin1String("sym"))
        return HardwareKeyboardLevel::Sym;

    *ok = false;
    return HardwareKeyboardLevel::Base;
}

QSet<quint32> readScanCodes(const QJsonArray &array)
{
    QSet<quint32> codes;

    for (const QJsonValueConstRef &value : array) {
        const int code = value.toInt(-1);
        if (code >= 0)
            codes.insert(static_cast<quint32>(code));
    }

    return codes;
}

HardwareKeyboardProfile readProfile(const QJsonObject &object,
                                    const QString &path)
{
    HardwareKeyboardProfile profile;

    profile.name = object.value("name").toString();
    if (profile.name.isEmpty()) {
        qWarning() << "hardware keyboard profile without a name, ignoring:" << path;
        return HardwareKeyboardProfile();
    }

    profile.description = object.value("description").toString();
    profile.layout = object.value("layout").toString().trimmed();
    profile.lockOnDoubleTap = object.value("lockOnDoubleTap").toBool(true);
    profile.altKeys = readScanCodes(object.value("altKeys").toArray());
    profile.symKeys = readScanCodes(object.value("symKeys").toArray());
    profile.shiftKeys = readScanCodes(object.value("shiftKeys").toArray());
    profile.emojiKeys = readScanCodes(object.value("emojiKeys").toArray());

    const QJsonObject match(object.value("match").toObject());
    profile.requiredKeys = readScanCodes(match.value("requireKeys").toArray());

    const QJsonArray names(match.value("inputDeviceNames").toArray());
    for (const QJsonValueConstRef &value : names) {
        const QString name(value.toString());
        if (!name.isEmpty())
            profile.inputDeviceNames.append(name);
    }

    const QJsonObject levels(object.value("levels").toObject());
    for (auto it = levels.constBegin(); it != levels.constEnd(); ++it) {
        bool known = false;
        const HardwareKeyboardLevel level(levelFromName(it.key(), &known));
        if (!known) {
            qWarning() << "hardware keyboard profile" << profile.name
                       << "has an unknown level" << it.key() << "-- ignoring it";
            continue;
        }

        QHash<quint32, QString> characters;
        const QJsonObject entries(it.value().toObject());
        for (auto entry = entries.constBegin(); entry != entries.constEnd(); ++entry) {
            bool valid = false;
            const uint code = entry.key().toUInt(&valid);
            const QString text(entry.value().toString());
            if (valid && !text.isEmpty())
                characters.insert(code, text);
        }

        if (!characters.isEmpty())
            profile.levels.insert(levelKey(level), characters);
    }

    return profile;
}

} // unnamed namespace

QString HardwareKeyboardProfile::lookup(HardwareKeyboardLevel level,
                                        quint32 scanCode) const
{
    const auto it = levels.constFind(levelKey(level));
    if (it == levels.constEnd())
        return QString();

    return it.value().value(scanCode);
}

HardwareKeyboard::HardwareKeyboard(QObject *parent)
    : QObject(parent)
    , m_activeProfile(-1)
    , m_alt()
    , m_sym()
{
    loadProfiles();
    selectProfile();
}

HardwareKeyboard::~HardwareKeyboard() = default;

void HardwareKeyboard::loadProfiles()
{
    const QStringList directories(profileDirectories());

    for (const QString &directory : directories) {
        QDir dir(directory);
        if (!dir.exists())
            continue;

        const QStringList files(dir.entryList(QStringList("*.json"),
                                              QDir::Files, QDir::Name));
        for (const QString &file : files) {
            const QString path(dir.filePath(file));

            QFile json(path);
            if (!json.open(QIODevice::ReadOnly)) {
                qWarning() << "cannot read the hardware keyboard profile" << path
                           << ":" << json.errorString();
                continue;
            }

            QJsonParseError error;
            const QJsonDocument document(QJsonDocument::fromJson(json.readAll(), &error));
            if (document.isNull()) {
                qWarning() << "cannot parse the hardware keyboard profile" << path
                           << ":" << error.errorString();
                continue;
            }

            const HardwareKeyboardProfile profile(readProfile(document.object(), path));
            if (profile.isValid())
                m_profiles.append(profile);
        }
    }
}

bool HardwareKeyboard::InputDevice::advertises(quint32 scanCode) const
{
    if (wordBits <= 0)
        return false;

    const int word = static_cast<int>(scanCode) / wordBits;
    const int bit = static_cast<int>(scanCode) % wordBits;

    if (word >= keyBits.size())
        return false;

    return (keyBits.at(word) >> bit) & 1;
}

//! Letter keys, not a name: the same rule the framework's own detection uses,
//! so the two layers cannot describe the hardware differently.
bool HardwareKeyboard::InputDevice::isKeyboard() const
{
    return advertises(KEY_A) && advertises(KEY_Q) && advertises(KEY_M);
}

bool HardwareKeyboard::InputDevice::repeats() const
{
    return (eventBits >> EV_REP) & 1;
}

bool HardwareKeyboard::InputDevice::builtIn() const
{
    // BlueZ puts every AVRCP remote on BUS_BLUETOOTH (profiles/audio/avctp.c),
    // and a uinput device whose creator names no bus is BUS_VIRTUAL.
    return bus != BUS_BLUETOOTH && bus != BUS_VIRTUAL;
}

//! \brief Every input device the kernel knows about, with its EV_KEY bitmask.
//!
//! /proc/bus/input/devices rather than the evdev nodes: it is world readable,
//! and maliit-server has no business needing a seat on /dev/input.
//!
//! The kernel prints a bitmap most significant word first. Whether it pads the
//! words is not something to rely on: an MP01 gives
//!
//!   B: KEY=1000000000007 ff9f207ac14057ff febeffdfffefffff fffffffffffffffe
//!
//! where every word happens to fill its width, while a Mindset gives
//!
//!   B: KEY=800 0 0 0 0 0 0 0 0 8 0 0 0 1c0000 0 0 ffc
//!
//! with nothing padded at all. Take the width from the longest word instead -
//! no word can need more digits than the machine's long has - and fall back to
//! this process's own long, which belongs to the same kernel, when every value
//! is small enough to be ambiguous.
QList<HardwareKeyboard::InputDevice> HardwareKeyboard::readInputDevices()
{
    QList<InputDevice> devices;

    // The override lets a /proc/bus/input/devices captured off a phone be
    // replayed anywhere, which is how a new profile's matching is checked
    // without the hardware in hand.
    QByteArray path(qgetenv("LUNEOS_KEYBOARD_HW_INPUT_DEVICES"));
    if (path.isEmpty())
        path = "/proc/bus/input/devices";

    QFile proc(QString::fromLocal8Bit(path));
    if (!proc.open(QIODevice::ReadOnly | QIODevice::Text))
        return devices;

    static const QRegularExpression id_line("^I: Bus=([0-9a-fA-F]+)");
    static const QRegularExpression name_line("^N: Name=\"(.*)\"$");
    static const QRegularExpression key_line("^B: KEY=(.*)$");
    static const QRegularExpression ev_line("^B: EV=([0-9a-fA-F]+)$");

    // The kernel prints a device's I: line before its N: line, and the name is
    // what starts a new entry here, so the bus waits until then.
    quint16 bus = 0;

    // Read the whole file up front rather than streaming it. procfs reports a
    // size of 0, and QFileDevice::atEnd() is size() == pos(), so it answers
    // true before a single line has been read -- a QTextStream loop guarded on
    // atEnd() silently sees no devices at all, and every profile then fails to
    // match on real hardware while matching fine against a captured copy.
    const QList<QByteArray> lines(proc.readAll().split('\n'));

    for (const QByteArray &raw : lines) {
        const QString line(QString::fromLocal8Bit(raw).trimmed());

        const QRegularExpressionMatch id(id_line.match(line));
        if (id.hasMatch()) {
            bus = quint16(id.captured(1).toUShort(nullptr, 16));
            continue;
        }

        const QRegularExpressionMatch name(name_line.match(line));
        if (name.hasMatch()) {
            InputDevice device;
            device.name = name.captured(1);
            device.bus = bus;
            bus = 0;
            devices.append(device);
            continue;
        }

        const QRegularExpressionMatch events(ev_line.match(line));
        if (events.hasMatch() && !devices.isEmpty()) {
            devices.last().eventBits = events.captured(1).toULongLong(nullptr, 16);
            continue;
        }

        const QRegularExpressionMatch keys(key_line.match(line));
        if (!keys.hasMatch() || devices.isEmpty())
            continue;

        const QStringList words(keys.captured(1).split(QLatin1Char(' '),
                                                       Qt::SkipEmptyParts));
        if (words.isEmpty())
            continue;

        InputDevice &device = devices.last();

        int widest = 0;
        for (const QString &word : words)
            widest = qMax(widest, word.size());

        device.wordBits = widest > 8 ? 64
                                     : int(sizeof(unsigned long) * 8);

        // Least significant word first, so a scancode indexes straight into
        // the list.
        for (int i = words.size() - 1; i >= 0; --i)
            device.keyBits.append(words.at(i).toULongLong(nullptr, 16));
    }

    return devices;
}

void HardwareKeyboard::selectProfile()
{
    const int previous = m_activeProfile;
    m_activeProfile = -1;

    const QList<InputDevice> present(readInputDevices());

    // Read whatever the profile choice below turns out to be: a forced
    // profile, or none at all, does not change which keyboard is attached
    // or what its driver does with a held key.
    m_kernelRepeats = false;
    for (const InputDevice &device : present) {
        if (device.isKeyboard() && device.repeats())
            m_kernelRepeats = true;
    }
    qCInfo(lcHwKeyboard) << "a held key is repeated by"
                         << (m_kernelRepeats ? "the kernel" : "this plugin");

    //! Names of the attached keyboards, for the log when none of them matched.
    QStringList keyboards;

    const QByteArray requested(qgetenv("LUNEOS_KEYBOARD_HW_LAYOUT"));
    if (requested == "none") {
        // An explicit opt-out, for a device whose driver resolves the levels
        // itself or whose profile is being debugged.
        if (previous != m_activeProfile)
            Q_EMIT profileChanged();
        return;
    }

    if (!requested.isEmpty()) {
        const QString wanted(QString::fromLocal8Bit(requested));
        for (int i = 0; i < m_profiles.size(); ++i) {
            if (m_profiles.at(i).name == wanted) {
                m_activeProfile = i;
                break;
            }
        }
        if (m_activeProfile < 0) {
            qWarning() << "LUNEOS_KEYBOARD_HW_LAYOUT asks for the hardware keyboard"
                       << "profile" << wanted << "but no such profile is installed";
        }
    } else {
        // Of the profiles that match, the most specific wins: one that names
        // the keys it needs knows something about this keyboard that a
        // name-only profile does not.
        int best = -1;

        for (int i = 0; i < m_profiles.size(); ++i) {
            const HardwareKeyboardProfile &profile = m_profiles.at(i);

            if (best >= 0
                && profile.requiredKeys.size()
                    <= m_profiles.at(best).requiredKeys.size()) {
                continue;
            }

            for (const InputDevice &device : present) {
                if (!profile.inputDeviceNames.contains(device.name))
                    continue;

                bool has_all = true;
                for (quint32 key : profile.requiredKeys) {
                    if (!device.advertises(key)) {
                        has_all = false;
                        break;
                    }
                }

                if (has_all) {
                    best = i;
                    break;
                }
            }
        }

        // A telephone keypad reports the digits and none of the letters; a
        // keyboard reports both. Worked out here because this is where the
        // capability bitmaps are already in hand, and refreshed on every
        // rescan so a keypad that appears late is still found.
        //
        // Only a device that is part of the phone: a headset's AVRCP remote
        // reports the digits and no letters too (see hasTelephoneKeypad()).
        m_telephoneKeypad = false;
        for (const InputDevice &device : present) {
            const bool digits = device.advertises(KEY_2) && device.advertises(KEY_5)
                && device.advertises(KEY_9);
            const bool letters = device.advertises(KEY_A) || device.advertises(KEY_Q);

            if (!digits || letters)
                continue;

            if (!device.builtIn()) {
                qCInfo(lcHwKeyboard) << "not a telephone keypad:" << device.name
                                     << "is on bus" << Qt::hex << device.bus
                                     << "- not part of the phone";
                continue;
            }

            m_telephoneKeypad = true;
            qCInfo(lcHwKeyboard) << "telephone keypad:" << device.name;
        }

        for (const InputDevice &device : present) {
            qCInfo(lcHwKeyboard) << "input device present:" << device.name;

            // Which of them is a keyboard, for the log line below. The same rule
            // the framework's own detection uses - letter keys, not a name - so
            // the two layers cannot describe the hardware differently.
            if (device.isKeyboard()) {
                keyboards.append(device.name);
            }
        }
        qCInfo(lcHwKeyboard) << present.size() << "input devices,"
                              << m_profiles.size() << "profiles loaded";

        m_activeProfile = best;
    }

    if (m_activeProfile < 0) {
        // Said at some length because the bare version of this line reads as a
        // failure and is not one. A profile exists to resolve the Alt and Sym
        // levels printed on a key face, and only for keyboards whose driver
        // reports the plain scancode and leaves that resolution to userspace. The
        // Q25's bbqX0kbd driver resolves its own, so it has no profile and never
        // will - and everything here that a profile drives (the Alt and Sym
        // latches, ownsAltModifier(), the shift latch, telephone-keypad multi-tap)
        // is inert on it by design.
        //
        // Which also makes isPresent() a much narrower question than it sounds:
        // it is "did a profile match", not "is a keyboard attached". Gating
        // anything about keyboard presence on it is a mistake, and was one.
        if (keyboards.isEmpty()) {
            qCInfo(lcHwKeyboard) << "no hardware keyboard profile matched, and no"
                                 << "keyboard is attached to want one";
        } else {
            qCInfo(lcHwKeyboard) << "no hardware keyboard profile matched"
                                 << qPrintable(keyboards.join(QLatin1String(", ")))
                                 << "- its driver resolves any Alt and Sym levels"
                                 << "itself, so this plugin has none to resolve."
                                 << "Typing works; the Alt and Sym latches here do"
                                 << "not apply";
        }
    }

    if (m_activeProfile >= 0) {
        qInfo() << "using the hardware keyboard profile"
                << m_profiles.at(m_activeProfile).name
                << "--" << m_profiles.at(m_activeProfile).description;
    }

    if (previous != m_activeProfile)
        Q_EMIT profileChanged();
}

bool HardwareKeyboard::isPresent() const
{
    return m_activeProfile >= 0;
}

QString HardwareKeyboard::profileName() const
{
    return isPresent() ? m_profiles.at(m_activeProfile).name : QString();
}

QString HardwareKeyboard::layout() const
{
    return isPresent() ? m_profiles.at(m_activeProfile).layout : QString();
}

QVariantMap HardwareKeyboard::keyFaceDigits() const
{
    QVariantMap digits;

    if (!isPresent())
        return digits;

    // The Alt level is where the digits are printed on a keyboard of this shape:
    // the number row is the top letter row's alternate. Only the entries that are
    // a single digit are offered - the same level also carries brackets, slashes
    // and punctuation, and none of that belongs in a PIN.
    const QHash<quint32, QString> alt(
        m_profiles.at(m_activeProfile).levels.value(levelKey(HardwareKeyboardLevel::Alt)));

    for (auto it = alt.constBegin(); it != alt.constEnd(); ++it) {
        if (it.value().size() != 1)
            continue;

        const QChar c(it.value().at(0));

        if (c.isDigit())
            digits.insert(QString::number(it.key()), it.value());
    }

    return digits;
}

bool HardwareKeyboard::isAltActive() const
{
    return m_alt.isActive();
}

bool HardwareKeyboard::isAltLocked() const
{
    return m_alt.state == LevelState::Locked;
}

bool HardwareKeyboard::isSymActive() const
{
    return m_sym.isActive();
}

bool HardwareKeyboard::isSymLocked() const
{
    return m_sym.state == LevelState::Locked;
}

bool HardwareKeyboard::isShiftLocked() const
{
    // The profile is asked as well as the state: a keyboard that has gone, or
    // one whose Shift this does not latch, has no lock to report.
    return isPresent()
        && !m_profiles.at(m_activeProfile).shiftKeys.isEmpty()
        && (m_shift.state == LevelState::Locked
            // Still locked while Shift is down over it: whether this press ends
            // the lock is only known at the release, and until then saying "no"
            // made the indicator blink at every symbol the Q25's driver wraps
            // in a Shift of its own.
            || (m_shift.state == LevelState::Held && m_shift.pendingUnlock));
}

bool HardwareKeyboard::hasTelephoneKeypad() const
{
    return m_telephoneKeypad;
}

bool HardwareKeyboard::kernelRepeats() const
{
    return m_kernelRepeats;
}

bool HardwareKeyboard::shiftLatchActive() const
{
    if (!isPresent())
        return false;

    if (m_profiles.at(m_activeProfile).shiftKeys.isEmpty())
        return false;

    // Held is Qt's business, not ours.
    return (m_stickyShift && m_shift.state == LevelState::Latched)
        || m_shift.state == LevelState::Locked;
}

void HardwareKeyboard::setStickyShift(bool sticky)
{
    if (sticky == m_stickyShift)
        return;

    m_stickyShift = sticky;

    // A latch already waiting was asked for under the other rule; a lock is
    // Caps Lock either way and stays.
    if (m_shift.state == LevelState::Latched)
        m_shift.state = LevelState::Off;

    Q_EMIT levelChanged();
}

bool HardwareKeyboard::stickyShift() const
{
    return m_stickyShift;
}

void HardwareKeyboard::consumeShiftLatch()
{
    consumeLevel(&m_shift);
    Q_EMIT levelChanged();
}

bool HardwareKeyboard::ownsAltModifier() const
{
    if (!isPresent())
        return false;

    const HardwareKeyboardProfile &profile = m_profiles.at(m_activeProfile);

    // Both the Alt and the Sym key of these keyboards sit on a scancode a
    // stock keymap reads as an Alt of some kind, so either being engaged
    // explains an Alt modifier we should not treat as a shortcut.
    return (!profile.altKeys.isEmpty() && m_alt.isActive())
        || (!profile.symKeys.isEmpty() && m_sym.isActive());
}

void HardwareKeyboard::rescan()
{
    selectProfile();
}

void HardwareKeyboard::setDigitsPreferred(const QString &characters)
{
    m_digitsPreferred = characters;
}

QString HardwareKeyboard::digitsPreferred() const
{
    return m_digitsPreferred;
}

QString HardwareKeyboard::preferredDigit(quint32 scanCode) const
{
    if (m_digitsPreferred.isEmpty() || !isPresent())
        return QString();

    const QString mapped(m_profiles.at(m_activeProfile)
                             .lookup(HardwareKeyboardLevel::Alt, scanCode));

    // One character, and one the field will have. The length test is what
    // keeps a multi-character legend out: those are not digits, and half of
    // one is worse than none.
    if (mapped.size() != 1 || !m_digitsPreferred.contains(mapped))
        return QString();

    return mapped;
}

void HardwareKeyboard::reset()
{
    const bool was_active = m_alt.isActive() || m_sym.isActive()
        || m_shift.isActive();

    m_alt = LevelKeyState();
    m_sym = LevelKeyState();
    m_shift = LevelKeyState();
    m_pressedKeys.clear();

    if (was_active)
        Q_EMIT levelChanged();
}


const char *HardwareKeyboard::levelStateName(LevelState state)
{
    switch (state) {
    case LevelState::Off:     return "off";
    case LevelState::Held:    return "held";
    case LevelState::Latched: return "latched";
    case LevelState::Locked:  return "locked";
    }
    return "?";
}

void HardwareKeyboard::handleLevelKeyPress(LevelKeyState *level)
{
    switch (level->state) {
    case LevelState::Held:
        // Autorepeat while the key is down; nothing to do.
        return;

    case LevelState::Latched:
        level->pendingLock = m_profiles.at(m_activeProfile).lockOnDoubleTap;
        level->pendingUnlock = false;
        break;

    case LevelState::Locked:
        level->pendingLock = false;
        level->pendingUnlock = true;
        break;

    case LevelState::Off:
        level->pendingLock = false;
        level->pendingUnlock = false;
        break;
    }

    const LevelState was = level->state;
    level->state = LevelState::Held;
    level->usedWhileHeld = false;

    qCInfo(lcHwKeyboard, "level key down: %s -> held (pendingLock=%d pendingUnlock=%d)",
           levelStateName(was), int(level->pendingLock), int(level->pendingUnlock));
}

void HardwareKeyboard::handleLevelKeyRelease(LevelKeyState *level)
{
    if (level->state != LevelState::Held)
        return;

    if (level->usedWhileHeld && level->pendingUnlock) {
        // Held down over a key while locked: that was a chord, not the tap
        // that ends a lock. The Q25's driver does exactly this on its own, a
        // Shift around every symbol that needs one.
        level->state = LevelState::Locked;
    } else if (level->usedWhileHeld || level->pendingUnlock) {
        // Held down over one or more keys, or a third tap: back to normal.
        level->state = LevelState::Off;
    } else if (level->pendingLock) {
        level->state = LevelState::Locked;
    } else {
        // A tap on its own: the level applies to the next key only.
        level->state = LevelState::Latched;
    }

    qCInfo(lcHwKeyboard, "level key up: -> %s (usedWhileHeld=%d pendingLock=%d pendingUnlock=%d)",
           levelStateName(level->state), int(level->usedWhileHeld),
           int(level->pendingLock), int(level->pendingUnlock));

    level->pendingLock = false;
    level->pendingUnlock = false;
    level->usedWhileHeld = false;
}

void HardwareKeyboard::consumeLevel(LevelKeyState *level)
{
    switch (level->state) {
    case LevelState::Held:
        level->usedWhileHeld = true;
        break;

    case LevelState::Latched:
        level->state = LevelState::Off;
        break;

    case LevelState::Locked:
    case LevelState::Off:
        break;
    }
}

HardwareKeyboardLevel HardwareKeyboard::activeLevel(Qt::KeyboardModifiers modifiers) const
{
    if (m_sym.isActive())
        return HardwareKeyboardLevel::Sym;

    if (m_alt.isActive())
        return HardwareKeyboardLevel::Alt;

    if ((modifiers & Qt::ShiftModifier) || m_shift.isActive())
        return HardwareKeyboardLevel::Shift;

    return HardwareKeyboardLevel::Base;
}

HardwareKeyboard::Result HardwareKeyboard::handleKey(QEvent::Type type,
                                                     quint32 nativeScanCode,
                                                     Qt::KeyboardModifiers modifiers,
                                                     QString *text)
{
    // No rescan here any more: whether a keyboard is attached is the framework's
    // to notice, and it tells us through InputMethod::setState(), which calls
    // rescan(). Re-reading /proc from the keystroke path meant a device with no
    // matching profile did it every two seconds forever.
    if (!isPresent())
        return NotHandled;

    if (nativeScanCode < g_evdev_offset)
        return NotHandled;

    const HardwareKeyboardProfile &profile = m_profiles.at(m_activeProfile);
    const quint32 code = nativeScanCode - g_evdev_offset;

    if (profile.shiftKeys.contains(code)) {
        // Deliberately NotHandled rather than Consumed: the application still
        // needs the key, because holding Shift is Qt's ShiftModifier doing the
        // work and swallowing it here would cost us capitals altogether. All
        // this adds is the latch a tap leaves behind.
        if (type == QEvent::KeyPress)
            handleLevelKeyPress(&m_shift);
        else if (type == QEvent::KeyRelease)
            handleLevelKeyRelease(&m_shift);

        Q_EMIT levelChanged();
        return NotHandled;
    }

    // Any other key going down while Shift is held makes it a chord: the
    // release that follows is not a tap, and must leave no latch (and after a
    // second capital, no lock) behind. Nothing else tells us, because a held
    // Shift is Qt's modifier at work and no latch of ours is spent on the way.
    if (type == QEvent::KeyPress && m_shift.state == LevelState::Held)
        m_shift.usedWhileHeld = true;

    // Without Sticky Shift a single tap is only the first half of Caps Lock,
    // and it lapses with the next key: nobody spends it, because it capitalises
    // nothing (see shiftLatchActive()).
    if (type == QEvent::KeyPress && !m_stickyShift && m_shift.state == LevelState::Latched) {
        m_shift.state = LevelState::Off;
        Q_EMIT levelChanged();
    }

    /*
     * Not a character at any level, so it is taken here - press and release
     * together. Letting the release through on its own would hand the
     * application half an event for a key it has no idea about.
     */
    if (profile.emojiKeys.contains(code)) {
        if (type == QEvent::KeyPress)
            qCInfo(lcHwKeyboard, "code %u asks for the emoji panel", code);

        return type == QEvent::KeyPress ? EmojiPanel : Consumed;
    }

    if (profile.altKeys.contains(code) || profile.symKeys.contains(code)) {
        LevelKeyState *const level = profile.altKeys.contains(code) ? &m_alt : &m_sym;

        if (type == QEvent::KeyPress)
            handleLevelKeyPress(level);
        else if (type == QEvent::KeyRelease)
            handleLevelKeyRelease(level);

        Q_EMIT levelChanged();
        return Consumed;
    }

    if (type == QEvent::KeyRelease) {
        // Answer the release with whatever the press decided, so a level that
        // was latched and is now spent cannot turn one keystroke into two
        // different characters.
        const auto pressed = m_pressedKeys.constFind(code);
        if (pressed == m_pressedKeys.constEnd())
            return NotHandled;

        *text = pressed.value();
        m_pressedKeys.erase(pressed);
        return Text;
    }

    if (type != QEvent::KeyPress)
        return NotHandled;

    const HardwareKeyboardLevel level(activeLevel(modifiers));

    /*
     * A numeric field takes the digit off the key face without the chord.
     *
     * Only at the base level: a user who is holding Shift or has latched Alt
     * has said what they want, and this is for the user who has said nothing.
     * Nothing is consumed and no latch is spent, because none was engaged --
     * this is a plain key press answered with a different character.
     */
    if (level == HardwareKeyboardLevel::Base) {
        const QString digit(preferredDigit(code));
        if (!digit.isEmpty()) {
            qCInfo(lcHwKeyboard, "code %u -> '%s' (numeric field)",
                   code, qPrintable(digit));
            m_pressedKeys.insert(code, digit);
            *text = digit;
            return Text;
        }
    }

    const QString mapped(profile.lookup(level, code));

    qCInfo(lcHwKeyboard, "code %u at level %d -> '%s' (alt=%s sym=%s)",
           code, int(level), qPrintable(mapped),
           levelStateName(m_alt.state), levelStateName(m_sym.state));

    // An alternate level that has nothing on this key -- Backspace or Return,
    // typically -- still spends the latch, but the key itself carries on to
    // the application unchanged rather than disappearing.
    if (mapped.isEmpty()) {
        if (level == HardwareKeyboardLevel::Alt || level == HardwareKeyboardLevel::Sym) {
            consumeLevel(&m_sym);
            consumeLevel(&m_alt);
            Q_EMIT levelChanged();
        }
        return NotHandled;
    }

    if (level == HardwareKeyboardLevel::Alt || level == HardwareKeyboardLevel::Sym) {
        consumeLevel(&m_sym);
        consumeLevel(&m_alt);
        Q_EMIT levelChanged();
    }

    m_pressedKeys.insert(code, mapped);
    *text = mapped;
    return Text;
}

} // namespace MaliitKeyboard
