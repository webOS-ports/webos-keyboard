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

#include "wordcounts.h"

#include <QFileInfo>

#include <sqlite3.h>

#include <algorithm>
#include <cmath>

namespace MaliitKeyboard {
namespace Logic {
namespace WordCounts {

int score(qint64 count, qint64 max)
{
    if (count <= 0 || max <= 0) return 0;
    const double share = std::log2(double(count) + 1) / std::log2(double(std::max(count, max)) + 1);
    return std::min(25, 10 + int(std::lround(15 * share)));
}

QString presageFile(const QString &languageId, const QString &libDir)
{
    return QStringLiteral("%1/%2/database_%2.db").arg(libDir, languageId);
}

QHash<QString, int> fromPresage(const QString &dbFile)
{
    QHash<QString, int> out;
    if (!QFileInfo::exists(dbFile)) return out;
    // SQLite itself, read-only, as the Pre Keyboard's swipe words read it.
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(dbFile.toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        sqlite3_close(db);   // open hands back a handle even when it fails
        return out;
    }
    sqlite3_stmt *q = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT word, count FROM _1_gram", -1, &q, nullptr) == SQLITE_OK) {
        QHash<QString, qint64> counts;
        qint64 max = 0;
        while (sqlite3_step(q) == SQLITE_ROW) {
            const auto *word = reinterpret_cast<const char *>(sqlite3_column_text(q, 0));
            const int bytes = sqlite3_column_bytes(q, 0);
            const qint64 count = sqlite3_column_int64(q, 1);
            if (!word || bytes <= 0 || count <= 0) continue;
            const QString w = QString::fromUtf8(word, bytes).toLower();
            qint64 &c = counts[w];
            c += count;
            max = std::max(max, c);
        }
        out.reserve(counts.size());
        for (auto it = counts.cbegin(); it != counts.cend(); ++it) out.insert(it.key(), score(it.value(), max));
    }
    sqlite3_finalize(q);
    sqlite3_close(db);
    return out;
}

Pairs::~Pairs() { close(); }

void Pairs::close()
{
    sqlite3_finalize(m_query);
    sqlite3_close(m_db);
    m_query = nullptr;
    m_db = nullptr;
    m_known.clear();
}

void Pairs::open(const QString &dbFile)
{
    close();
    if (dbFile.isEmpty() || !QFileInfo::exists(dbFile)) return;
    // In presage's tables the word before is word_1, and the word itself word.
    if (sqlite3_open_v2(dbFile.toUtf8().constData(), &m_db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK
        || sqlite3_prepare_v2(m_db, "SELECT word FROM _2_gram WHERE word_1 = ?1 AND count > 1 "
                                    "ORDER BY count DESC, word LIMIT ?2", -1, &m_query, nullptr) != SQLITE_OK)
        close();
}

QStringList Pairs::following(const QString &word)
{
    if (!m_query || word.isEmpty()) return QStringList();
    const auto it = m_known.constFind(word);
    if (it != m_known.constEnd()) return it.value();
    QStringList out;
    const QByteArray w = word.toUtf8();
    sqlite3_bind_text(m_query, 1, w.constData(), int(w.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(m_query, 2, MOST);
    while (sqlite3_step(m_query) == SQLITE_ROW)
        out << QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(m_query, 0)));
    sqlite3_reset(m_query);
    // A split asks about every word it finds: enough for a long text, not for ever.
    if (m_known.size() >= 2000) m_known.clear();
    m_known.insert(word, out);
    return out;
}

} // namespace WordCounts
} // namespace Logic
} // namespace MaliitKeyboard
