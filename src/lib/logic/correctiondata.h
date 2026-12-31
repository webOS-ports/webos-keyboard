/*
 * This file is part of the LuneOS keyboard.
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

#ifndef MALIIT_KEYBOARD_CORRECTIONDATA_H
#define MALIIT_KEYBOARD_CORRECTIONDATA_H

#include <QHash>
#include <QSet>
#include <QString>

class QIODevice;

namespace MaliitKeyboard {
namespace Logic {

/*!
 * What a language writes with an apostrophe, for Correction to put in when it
 * is typed without: "dont" is "don't", "cest" "c'est". Read from
 * <directory>/<language>.tsv (data/correction, installed beside the Pre
 * Keyboard's data), which tools/build_correction.py makes from Tatoeba's
 * sentences; see that tool for what is in it and plugins/CORPORA.md for its
 * licence. A language without a file has none of this, and nothing else of
 * Correction changes for it.
 */
class CorrectionData
{
public:
    enum Rule {
        Always,   //!< Whatever it follows ("dont").
        Unless,   //!< Unless it follows one of Form::before ("lets", but "he lets").
        After     //!< Only after one of Form::before ("ill" after "think").
    };

    struct Form {
        //! As it is written, in its own capitals ("I'm").
        QString written;
        //! How common, on Correction::Dictionary::score's scale.
        int score = 0;
        Rule rule = Always;
        //! The words before that Rule goes by, as Correction::contextOf() has them.
        QSet<QString> before;
    };

    /*!
     * The data of language [family] ("en"), read when first asked for; empty
     * when it has no file. Good until setDirectory() is called.
     */
    static const CorrectionData &of(const QString &family);
    //! Where the files are from here on, forgetting what was read. For the tests.
    static void setDirectory(const QString &directory);
    static QString directory();

    //! What is in the file's text [in]; a line that is not as it should be is skipped.
    static CorrectionData parse(QIODevice &in);

    bool isEmpty() const { return m_forms.isEmpty(); }
    //! By what is typed for them, lower case and without the apostrophe.
    const QHash<QString, Form> &forms() const { return m_forms; }
    //! The form typed as [bare] (lower case), or none.
    const Form *form(const QString &bare) const;
    /*!
     * What [bare] (lower case) is meant to be after [context], empty when it
     * is itself: an Always word whatever the context, an Unless word but after
     * its words, an After word only after its own. An empty [context] is not
     * knowing what it follows.
     */
    QString meant(const QString &bare, const QString &context) const;
    //! How common [written] is (any case); 0 for a word that is not in the file.
    int score(const QString &written) const;

private:
    QHash<QString, Form> m_forms;
    QHash<QString, int> m_scores;
};

} // namespace Logic
} // namespace MaliitKeyboard

#endif // MALIIT_KEYBOARD_CORRECTIONDATA_H
