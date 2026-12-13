/*
 * This file is part of Maliit Plugins
 *
 * Copyright (C) 2013 Canonical, Ltd.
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

#ifndef KEYBOARDSETTINGS_H
#define KEYBOARDSETTINGS_H

#include <QJsonObject>
#include <QObject>
#include <QStringList>

#include <luna-service2/lunaservice.h>
#include "inputmethod.h"

namespace MaliitKeyboard {

class KeyboardSettings : public QObject
{
    Q_OBJECT
public:
    explicit KeyboardSettings(QObject *parent = nullptr);
    ~KeyboardSettings() override;
    
    QString activeLanguage() const;
    QStringList enabledLanguages() const;
    bool autoCapitalization() const;
    bool autoCorrection() const;
    bool predictiveText() const;
    bool spellchecking() const;
    bool keyPressFeedback() const;
    //! Whether one tap of a physical keyboard's Shift capitalises the next
    //! letter. True until the preference says false.
    bool stickyShift() const;
    //! The same, read out of the "keyboard" preference object [keyboardPref].
    static bool stickyShiftFrom(const QJsonObject &keyboardPref);
    QString keyboardSize() const;
    QString keyboardLayout() const;
    //! The phone's country, lower case ("nl"): Regional Settings' region, else
    //! the locale's country; empty till the preference service has said.
    QString country() const;
    //! Reads the countries in the preference service's answer [root] into
    //! [region] and [locale]. An answer can hold only the key that changed;
    //! the other is left as it was.
    static void countryFrom(const QJsonObject &root, QString *region, QString *locale);

    static bool systemServiceStatusCallback(LSHandle *handle, LSMessage *message, void *user_data);
    static bool preferencesChangedCallback(LSHandle *handle, LSMessage *message, void *user_data);
    static bool countryChangedCallback(LSHandle *handle, LSMessage *message, void *user_data);

    void preferenceServiceIsAvailable();
    void preferencesChanged(const QByteArray &data);
    void savePreferences(InputMethod *q);

    //! The Pre Keyboard's object in the preference: its settings and the owner's words.
    QJsonObject pre() const;
    //! Writes [pre] back, the rest of the preference as it was.
    void savePre(const QJsonObject &pre);
    //! Calls a Luna method on the keyboard's own handle, no reply wanted.
    void call(const QString &uri, const QString &payload);

Q_SIGNALS:
    void activeLanguageChanged(QString);
    void enabledLanguagesChanged(QStringList);
    void autoCapitalizationChanged(bool);
    void autoCorrectionChanged(bool);
    void predictiveTextChanged(bool);
    void spellCheckingChanged(bool);
    void keyPressFeedbackChanged(bool);
    void stickyShiftChanged(bool);
    void keyboardSizeChanged(QString);
    void keyboardLayoutChanged(QString);
    void preChanged(const QJsonObject &pre);
    void countryChanged(QString);

private:
    LSHandle *mServiceHandle;
    GMainLoop *mMainLoop; //!< The loop the service handle is attached to.
    LSMessageToken mServerStatusToken;
    QStringList mEnabledLanguages;
    QString mActiveLanguage;
    bool mAutoCapitalization;
    bool mAutoCorrection;
    bool mPredictiveText;
    bool mSpellchecking;
    bool mKeyPressFeedback;
    bool mStickyShift;
    QString mKeyboardSize;
    QString mKeyboardLayout;
    QString mRegionCountry;
    QString mLocaleCountry;
    QJsonObject mSavedKeyboardPrefs;
};

} // namespace

#endif // KEYBOARDSETTINGS_H
