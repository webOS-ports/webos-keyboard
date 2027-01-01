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

#include "correctiondata.h"

#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QStringList>

#include <algorithm>
#include <map>
#include <memory>

namespace MaliitKeyboard {
namespace Logic {
namespace {

//! The longest line taken: the longest there is has some hundreds of bytes.
constexpr qint64 MAX_LINE = 16 * 1024;
//! And the most words: French, with every elided noun, has some 1,200.
constexpr int MAX_FORMS = 20000;

struct Loaded {
    QMutex mutex;
    QString directory = QStringLiteral(LUNEOS_KEYBOARD_DATA_DIR "/correction");
    // Never taken out but by setDirectory(), so what of() hands out stays good.
    std::map<QString, std::unique_ptr<CorrectionData>> languages;
};

Loaded &loaded()
{
    static Loaded l;
    return l;
}

} // namespace

const CorrectionData &CorrectionData::of(const QString &family)
{
    Loaded &l = loaded();
    const QMutexLocker lock(&l.mutex);
    const auto it = l.languages.find(family);
    if (it != l.languages.end()) return *it->second;
    auto data = std::make_unique<CorrectionData>();
    // A language's two letters and nothing else: it names a file.
    const bool letters = family.size() == 2
                         && std::all_of(family.cbegin(), family.cend(),
                                        [](QChar c) { return c >= QLatin1Char('a') && c <= QLatin1Char('z'); });
    if (letters) {
        QFile file(l.directory + QLatin1Char('/') + family + QLatin1String(".tsv"));
        if (file.open(QIODevice::ReadOnly)) *data = parse(file);
    }
    return *l.languages.emplace(family, std::move(data)).first->second;
}

void CorrectionData::setDirectory(const QString &directory)
{
    Loaded &l = loaded();
    const QMutexLocker lock(&l.mutex);
    l.directory = directory;
    l.languages.clear();
}

QString CorrectionData::directory()
{
    Loaded &l = loaded();
    const QMutexLocker lock(&l.mutex);
    return l.directory;
}

CorrectionData CorrectionData::parse(QIODevice &in)
{
    CorrectionData data;
    while (!in.atEnd() && data.m_forms.size() < MAX_FORMS) {
        const QByteArray raw = in.readLine(MAX_LINE);
        if (raw.isEmpty()) break;
        // The rest of a line that was too long is no line of its own.
        if (!raw.endsWith('\n') && !in.atEnd()) {
            while (!in.atEnd() && !in.readLine(MAX_LINE).endsWith('\n')) {}
            continue;
        }
        if (raw.startsWith('#')) continue;
        const QStringList fields = QString::fromUtf8(raw).trimmed().split(QLatin1Char('\t'));
        if (fields.size() < 4 || fields.at(0).isEmpty() || fields.at(1).isEmpty()) continue;
        Form entry;
        entry.written = fields.at(1);
        bool number = false;
        entry.score = fields.at(2).toInt(&number);
        if (!number || entry.score < 0 || entry.score > 25) continue;
        const QString &rule = fields.at(3);
        if (rule == QLatin1String("always")) entry.rule = Always;
        else if (rule == QLatin1String("unless")) entry.rule = Unless;
        else if (rule == QLatin1String("after")) entry.rule = After;
        else continue;
        if (fields.size() > 4) {
            const QStringList before = fields.at(4).split(QLatin1Char(' '), Qt::SkipEmptyParts);
            entry.before = QSet<QString>(before.cbegin(), before.cend());
        }
        // With no word to go by there is no rule.
        if (entry.rule != Always && entry.before.isEmpty()) continue;
        data.m_scores.insert(entry.written.toLower(), entry.score);
        data.m_forms.insert(fields.at(0).toLower(), entry);
    }
    return data;
}

const CorrectionData::Form *CorrectionData::form(const QString &bare) const
{
    const auto it = m_forms.constFind(bare);
    return it == m_forms.constEnd() ? nullptr : &it.value();
}

QString CorrectionData::meant(const QString &bare, const QString &context) const
{
    const Form *f = form(bare);
    if (!f) return QString();
    switch (f->rule) {
    case Always: return f->written;
    case Unless: return f->before.contains(context) ? QString() : f->written;
    case After:  return f->before.contains(context) ? f->written : QString();
    }
    return QString();
}

int CorrectionData::score(const QString &written) const
{
    return m_scores.value(written.toLower());
}

} // namespace Logic
} // namespace MaliitKeyboard
