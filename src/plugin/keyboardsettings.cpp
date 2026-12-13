/*
 * This file is part of Maliit Plugins
 *
 * Copyright (C) 2013 Canonical, Ltd.
 * Copyright (C) 2014 Simon Busch <morphis@gravedo.de>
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

#include "keyboardsettings.h"

#include <QDebug>
#include <QSettings>

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>

using namespace MaliitKeyboard;

const QLatin1String ACTIVE_LANGUAGE_KEY = QLatin1String("activeLanguage");
const QLatin1String ENABLED_LANGUAGES_KEY = QLatin1String("enabledLanguages");
const QLatin1String AUTO_CAPITALIZATION_KEY = QLatin1String("autoCapitalization");
const QLatin1String AUTO_CORRECTION_KEY = QLatin1String("autoCorrection");
const QLatin1String PREDICTIVE_TEXT_KEY = QLatin1String("predictiveText");
const QLatin1String SPELL_CHECKING_KEY = QLatin1String("spellChecking");
const QLatin1String KEY_PRESS_FEEDBACK_KEY = QLatin1String("keyPressFeedback");
//! A physical keyboard's Shift: one tap capitalises the next letter. On unless
//! the preference says false, so a store that predates the key keeps it.
const QLatin1String STICKY_SHIFT_KEY = QLatin1String("stickyShift");
const QLatin1String KEYBOARD_SIZE_KEY = QLatin1String("keyboardSize");
const QLatin1String KEYBOARD_LAYOUT_KEY = QLatin1String("keyboardLayout");
//! The Pre Keyboard's own object: what Text Assist shows for it, and the owner's words.
const QLatin1String PRE_KEY = QLatin1String("pre");

/*!
 * \brief KeyboardSettings::KeyboardSettings class to load the settings, and
 * listens on runtime to changes of them
 * \param parent
 */
KeyboardSettings::KeyboardSettings(QObject *parent) :
    QObject(parent),
    mServiceHandle(nullptr),
    mMainLoop(nullptr),
    mActiveLanguage("en"),
    mAutoCapitalization(false),
    mAutoCorrection(false),
    mPredictiveText(false),
    mSpellchecking(false),
    mKeyPressFeedback(false),
    mStickyShift(true),
    mKeyboardSize("M"),
    mKeyboardLayout("LuneOS")
{
    LSError error;
    LSErrorInit(&error);

    if (!LSRegister("org.maliit", &mServiceHandle, &error)) {
        qWarning("Failed to register service handle: %s", error.message);
        LSErrorFree(&error);
        return;
    }

    mMainLoop = g_main_loop_new(g_main_context_default(), TRUE);

    if (!LSGmainAttach(mServiceHandle, mMainLoop, &error)) {
        qWarning("Failed to attach to glib mainloop: %s", error.message);
        LSErrorFree(&error);
        return;
    }

    if (!LSCall(mServiceHandle, "palm://com.palm.lunabus/signal/registerServerStatus",
              "{\"serviceName\":\"com.palm.systemservice\"}",
              systemServiceStatusCallback, this, &mServerStatusToken, &error)) {
        qWarning("Failed when registering watch for com.palm.systemservice");
        LSErrorFree(&error);
        return;
    }

    g_message("Service setup successfully");
}

KeyboardSettings::~KeyboardSettings()
{
    if (mServiceHandle) {
        LSError error;
        LSErrorInit(&error);
        if (!LSUnregister(mServiceHandle, &error)) {
            qWarning("LSUnregister failed: %s", error.message);
            LSErrorFree(&error);
        }
        mServiceHandle = nullptr;
    }

    // After LSUnregister, so the handle is detached before the loop it was
    // attached to goes away.
    if (mMainLoop) {
        g_main_loop_unref(mMainLoop);
        mMainLoop = nullptr;
    }
}

bool KeyboardSettings::systemServiceStatusCallback(LSHandle *handle, LSMessage *message, void *user_data)
{
    Q_UNUSED(handle);

    if (!message)
        return true;

    const char *payload = LSMessageGetPayload(message);
    if (!payload)
        return true;

    const QJsonDocument document = QJsonDocument::fromJson(QByteArray(payload));

    const QJsonObject root = document.object();
    if (!root.contains("connected") || !root.value("connected").isBool())
        return true;

    const bool connected = root.value("connected").toBool();
    if (!connected)
        return true;

    KeyboardSettings *settings = static_cast<KeyboardSettings*>(user_data);
    settings->preferenceServiceIsAvailable();

    return true;
}

void KeyboardSettings::preferenceServiceIsAvailable()
{
    LSError error;
    LSErrorInit(&error);

    g_message("preference service is available");

    if (!LSCall(mServiceHandle, "palm://com.palm.systemservice/getPreferences",
              "{\"subscribe\":true,\"keys\":[\"keyboard\"]}",
              preferencesChangedCallback, this, nullptr, &error)) {
        qWarning("Setting up subscription for keyboard preferences failed: %s", error.message);
        LSErrorFree(&error);
    }

    // The country, for which dictionary spells a language (en_GB or en_US).
    if (!LSCall(mServiceHandle, "palm://com.palm.systemservice/getPreferences",
              "{\"subscribe\":true,\"keys\":[\"region\",\"locale\"]}",
              countryChangedCallback, this, nullptr, &error)) {
        qWarning("Setting up subscription for the region failed: %s", error.message);
        LSErrorFree(&error);
    }
}

void KeyboardSettings::countryFrom(const QJsonObject &root, QString *region, QString *locale)
{
    const auto code = [](const QJsonValue &v) {
        return v.toObject().value(QStringLiteral("countryCode")).toString().trimmed().toLower();
    };
    if (root.value(QStringLiteral("region")).isObject())
        *region = code(root.value(QStringLiteral("region")));
    if (root.value(QStringLiteral("locale")).isObject())
        *locale = code(root.value(QStringLiteral("locale")));
}

QString KeyboardSettings::country() const
{
    return mRegionCountry.isEmpty() ? mLocaleCountry : mRegionCountry;
}

bool KeyboardSettings::countryChangedCallback(LSHandle *handle, LSMessage *message, void *user_data)
{
    Q_UNUSED(handle);

    if (!message)
        return true;
    const char *payload = LSMessageGetPayload(message);
    if (!payload)
        return true;

    KeyboardSettings *settings = static_cast<KeyboardSettings*>(user_data);
    const QString before = settings->country();
    countryFrom(QJsonDocument::fromJson(QByteArray(payload)).object(),
                &settings->mRegionCountry, &settings->mLocaleCountry);
    const QString now = settings->country();
    if (now != before) {
        g_message("country: %s", qPrintable(now));
        Q_EMIT settings->countryChanged(now);
    }
    return true;
}


bool KeyboardSettings::preferencesChangedCallback(LSHandle *handle, LSMessage *message, void *user_data)
{
    Q_UNUSED(handle);

    if (!message)
        return true;

    const char *payload = LSMessageGetPayload(message);
    if (!payload)
        return true;

    g_message("Got updated keyboard preferences from service:");
    g_message("%s", payload);

    const QByteArray data(payload);
    KeyboardSettings *settings = static_cast<KeyboardSettings*>(user_data);
    settings->preferencesChanged(data);

    return true;
}

void KeyboardSettings::preferencesChanged(const QByteArray &data)
{
    const QJsonDocument document = QJsonDocument::fromJson(data);

    const QJsonObject root = document.object();

    if (!root.contains("keyboard") || !root.value("keyboard").isObject())
        return;

    const QJsonObject keyboardPref = root.value("keyboard").toObject();

    if (keyboardPref.contains(ACTIVE_LANGUAGE_KEY) && keyboardPref.value(ACTIVE_LANGUAGE_KEY).isString()) {
        const QString value = keyboardPref.value(ACTIVE_LANGUAGE_KEY).toString();
        if (value != mActiveLanguage) {
            mActiveLanguage = value;
            Q_EMIT activeLanguageChanged(mActiveLanguage);
        }
    }

    if (keyboardPref.contains(ENABLED_LANGUAGES_KEY) && keyboardPref.value(ENABLED_LANGUAGES_KEY).isArray()) {
        const QJsonArray languages = keyboardPref.value(ENABLED_LANGUAGES_KEY).toArray();
        QStringList newLanguages;

        for (int n = 0; n < languages.size(); n++) {
            const QJsonValue value = languages.at(n);
            newLanguages.append(value.toString());
        }

        if (newLanguages != mEnabledLanguages) {
            mEnabledLanguages = newLanguages;
            Q_EMIT enabledLanguagesChanged(mEnabledLanguages);
        }
    }

    if (keyboardPref.contains(AUTO_CAPITALIZATION_KEY) && keyboardPref.value(AUTO_CAPITALIZATION_KEY).isBool()) {
        const bool value = keyboardPref.value(AUTO_CAPITALIZATION_KEY).toBool();
        if (value != mAutoCapitalization) {
            mAutoCapitalization = value;
            Q_EMIT autoCapitalizationChanged(mAutoCapitalization);
        }
    }

    if (keyboardPref.contains(AUTO_CORRECTION_KEY) && keyboardPref.value(AUTO_CORRECTION_KEY).isBool()) {
        const bool value = keyboardPref.value(AUTO_CORRECTION_KEY).toBool();
        if (value != mAutoCorrection) {
            mAutoCorrection = value;
            Q_EMIT autoCorrectionChanged(mAutoCorrection);
        }
    }

    if (keyboardPref.contains(PREDICTIVE_TEXT_KEY) && keyboardPref.value(PREDICTIVE_TEXT_KEY).isBool()) {
        const bool value = keyboardPref.value(PREDICTIVE_TEXT_KEY).toBool();
        if (value != mPredictiveText) {
            mPredictiveText = value;
            Q_EMIT predictiveTextChanged(mPredictiveText);
        }
    }

    if (keyboardPref.contains(SPELL_CHECKING_KEY) && keyboardPref.value(SPELL_CHECKING_KEY).isBool()) {
        const bool value = keyboardPref.value(SPELL_CHECKING_KEY).toBool();
        if (value != mSpellchecking) {
            mSpellchecking = value;
            Q_EMIT spellCheckingChanged(mSpellchecking);
        }
    }

    if (keyboardPref.contains(KEY_PRESS_FEEDBACK_KEY) && keyboardPref.value(KEY_PRESS_FEEDBACK_KEY).isBool()) {
        const bool value = keyboardPref.value(KEY_PRESS_FEEDBACK_KEY).toBool();
        if (value != mKeyPressFeedback) {
            mKeyPressFeedback = value;
            Q_EMIT keyPressFeedbackChanged(mKeyPressFeedback);
        }
    }
	
    {
        // Absent means on: taking the key away puts the default back.
        const bool value = stickyShiftFrom(keyboardPref);
        if (value != mStickyShift) {
            mStickyShift = value;
            Q_EMIT stickyShiftChanged(mStickyShift);
        }
    }

    if (keyboardPref.contains(KEYBOARD_SIZE_KEY) && keyboardPref.value(KEYBOARD_SIZE_KEY).isString()) {
        const QString value = keyboardPref.value(KEYBOARD_SIZE_KEY).toString();
        if (value != mKeyboardSize) {
            mKeyboardSize = value;
            Q_EMIT keyboardSizeChanged(mKeyboardSize);
        }
    }

    if (keyboardPref.contains(KEYBOARD_LAYOUT_KEY) && keyboardPref.value(KEYBOARD_LAYOUT_KEY).isString()) {
        const QString value = keyboardPref.value(KEYBOARD_LAYOUT_KEY).toString();
        if (value != mKeyboardLayout) {
            mKeyboardLayout = value;
            Q_EMIT keyboardLayoutChanged(mKeyboardLayout);
        }
    }

    if (keyboardPref.value(PRE_KEY).isObject()
            && keyboardPref.value(PRE_KEY) != mSavedKeyboardPrefs.value(PRE_KEY))
        Q_EMIT preChanged(keyboardPref.value(PRE_KEY).toObject());

    mSavedKeyboardPrefs = keyboardPref;
}

QJsonObject KeyboardSettings::pre() const
{
    return mSavedKeyboardPrefs.value(PRE_KEY).toObject();
}

void KeyboardSettings::savePre(const QJsonObject &pre)
{
    QJsonObject keyboardObj = mSavedKeyboardPrefs;
    keyboardObj.insert(PRE_KEY, pre);
    if (keyboardObj == mSavedKeyboardPrefs)
        return;
    // Remembered now, so the next save of the rest doesn't take it back out
    // before the preference service has echoed it.
    mSavedKeyboardPrefs = keyboardObj;

    QJsonObject prefObj;
    prefObj.insert("keyboard", keyboardObj);
    const QByteArray payload = QJsonDocument(prefObj).toJson(QJsonDocument::Compact);
    LSError error;
    LSErrorInit(&error);
    if (!LSCallOneReply(mServiceHandle, "palm://com.palm.systemservice/setPreferences",
                        payload.constData(), nullptr, this, nullptr, &error)) {
        qWarning("Failed to save the Pre Keyboard's preferences: %s", error.message);
        LSErrorFree(&error);
    }
}

void KeyboardSettings::call(const QString &uri, const QString &payload)
{
    LSError error;
    LSErrorInit(&error);
    if (!LSCallOneReply(mServiceHandle, uri.toUtf8().constData(), payload.toUtf8().constData(),
                        nullptr, this, nullptr, &error)) {
        qWarning("Failed to call %s: %s", qPrintable(uri), error.message);
        LSErrorFree(&error);
    }
}

/*!
 * \brief KeyboardSettings::activeLanguage returns currently active language
 * \return active language
 */

QString KeyboardSettings::activeLanguage() const
{
    return mActiveLanguage;
}


/*!
 * \brief KeyboardSettings::enabledLanguages returns a list of languages that are
 * active
 * \return
 */
QStringList KeyboardSettings::enabledLanguages() const
{
  return mEnabledLanguages;
}

bool KeyboardSettings::stickyShift() const
{
    return mStickyShift;
}

bool KeyboardSettings::stickyShiftFrom(const QJsonObject &keyboardPref)
{
    // Only a false turns it off. Anything else - no key, or a value that is
    // not a boolean - is the default.
    const QJsonValue value(keyboardPref.value(STICKY_SHIFT_KEY));
    return !(value.isBool() && !value.toBool());
}

/*!
 * \brief KeyboardSettings::autoCapitalization returns true id the first letter
 * of each sentence should be capitalized
 * \return
 */
bool KeyboardSettings::autoCapitalization() const
{
  return mAutoCapitalization;
}

/*!
 * \brief KeyboardSettings::autoCorrection returns true if the current word should
 * be corrected with first suggestion when hitting space
 * \return
 */
bool KeyboardSettings::autoCorrection() const
{
  return mAutoCorrection;
}

/*!
 * \brief KeyboardSettings::predictiveText returns true, if potential words in the
 * word ribbon should be suggested
 * \return
 */
bool KeyboardSettings::predictiveText() const
{
  return mPredictiveText;
}

/*!
 * \brief KeyboardSettings::spellchecking returns true if spellchecking should be used
 * \return
 */
bool KeyboardSettings::spellchecking() const
{
  return mSpellchecking;
}

/*!
 * \brief KeyboardSettings::keyPressFeedback returns true if feedback is enabled
 * when the user presses a keyboad key
 * \return
 */
bool KeyboardSettings::keyPressFeedback() const
{
  return mKeyPressFeedback;
}

/*!
 * \brief KeyboardSettings::keyboardSize returns current keyboard size
 * \return keyboard size
 */

QString KeyboardSettings::keyboardSize() const
{
    return mKeyboardSize;
}

/*!
 * \brief KeyboardSettings::keyboardLayout returns current keyboard layout
 * \return keyboard layout
 */

QString KeyboardSettings::keyboardLayout() const
{
    return mKeyboardLayout;
}

void KeyboardSettings::savePreferences(InputMethod *q)
{
    // The whole object is written back, so whatever is in it besides what is set
    // here - the Pre Keyboard's look and recent emoji - goes back in as it was.
    QJsonObject keyboardObj = mSavedKeyboardPrefs;

    keyboardObj.insert(ACTIVE_LANGUAGE_KEY, QJsonValue(q->activeLanguage()));
    keyboardObj.insert(ENABLED_LANGUAGES_KEY, QJsonValue(QJsonArray::fromStringList(q->enabledLanguages())));
    keyboardObj.insert(AUTO_CAPITALIZATION_KEY, QJsonValue(mAutoCapitalization));
    keyboardObj.insert(AUTO_CORRECTION_KEY, QJsonValue(mAutoCorrection));
    keyboardObj.insert(PREDICTIVE_TEXT_KEY, QJsonValue(mPredictiveText));
    keyboardObj.insert(SPELL_CHECKING_KEY, QJsonValue(mSpellchecking));
    keyboardObj.insert(KEY_PRESS_FEEDBACK_KEY, QJsonValue(mKeyPressFeedback));
    keyboardObj.insert(KEYBOARD_SIZE_KEY, QJsonValue(q->keyboardSize()));
    keyboardObj.insert(KEYBOARD_LAYOUT_KEY, QJsonValue(q->keyboardLayout()));

    if (keyboardObj == mSavedKeyboardPrefs)
        return;
    // Remembered now, as savePre() does, so a save of the Pre Keyboard's object
    // before the preference service echoes this one does not put the old values back.
    mSavedKeyboardPrefs = keyboardObj;

    QJsonObject prefObj;
    prefObj.insert("keyboard", keyboardObj);

    QJsonDocument document;
    document.setObject(prefObj);
    const QString payload = document.toJson();
    LSError error;
    LSErrorInit(&error);
    if (!LSCallOneReply(mServiceHandle, "palm://com.palm.systemservice/setPreferences",
                        payload.toStdString().c_str(), nullptr, this, nullptr, &error)) {
        qWarning("Failed to save keyboard preferences: %s", error.message);
        LSErrorFree(&error);
    }
    return;
}

#if 0
/*!
 * \brief KeyboardSettings::settingUpdated slot to handle changes in the settings backend
 * A specialized signal is emitted for the affected setting
 * \param key
 */
void KeyboardSettings::settingUpdated(const QString &key)
{
    if (key == ACTIVE_LANGUAGE_KEY) {
        Q_EMIT activeLanguageChanged(activeLanguage());
        return;
    } else if (key == ENABLED_LANGUAGES_KEY) {
        Q_EMIT enabledLanguagesChanged(enabledLanguages());
        return;
    } else if (key == AUTO_CAPITALIZATION_KEY) {
        Q_EMIT autoCapitalizationChanged(autoCapitalization());
        return;
    } else if (key == AUTO_CORRECTION_KEY) {
        Q_EMIT autoCorrectionChanged(autoCorrection());
        return;
    } else if (key == PREDICTIVE_TEXT_KEY) {
        Q_EMIT predictiveTextChanged(predictiveText());
        return;
    } else if (key == SPELL_CHECKING_KEY) {
        Q_EMIT spellCheckingChanged(spellchecking());
        return;
    } else if (key == KEY_PRESS_FEEDBACK_KEY) {
        Q_EMIT keyPressFeedbackChanged(keyPressFeedback());
        return;
    } else if (key == KEYBOARD_SIZE_KEY) {
        Q_EMIT keyboardSizeChanged(keyboardSize());
        return;
    }
	

    qWarning() << Q_FUNC_INFO << "unknown settings key:" << key;
    return;
}
#endif
