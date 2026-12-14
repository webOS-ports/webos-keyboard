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

} // namespace WordCounts
} // namespace Logic
} // namespace MaliitKeyboard
