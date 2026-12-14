/*
 * This file is part of the LuneOS keyboard.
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

#ifndef MALIIT_KEYBOARD_WORDCOUNTS_H
#define MALIIT_KEYBOARD_WORDCOUNTS_H

#include <QHash>
#include <QString>

namespace MaliitKeyboard {
namespace Logic {

/*!
 * How common a language's words are, for autocorrect to weigh against the
 * slip that would have made the word typed (Correction rule 7): presage's
 * database for the language (database_<id>.db, built from the plugin's
 * corpus), each word it saw scored by how often, on the scale of the Pre
 * Keyboard's swipe words (Pre::SwipeWords): the commonest 25, the rarest 10.
 */
namespace WordCounts {

//! Lower-case word -> score, from the 1-grams of presage database [dbFile]; empty if it has none.
QHash<QString, int> fromPresage(const QString &dbFile);
//! The presage database of language plugin [languageId] under [libDir].
QString presageFile(const QString &languageId,
                    const QString &libDir = QStringLiteral("/usr/share/maliit/plugins/org/luneos/lib"));
//! The score for a word seen [count] times, the commonest [max] times.
int score(qint64 count, qint64 max);

} // namespace WordCounts
} // namespace Logic
} // namespace MaliitKeyboard

#endif // MALIIT_KEYBOARD_WORDCOUNTS_H
