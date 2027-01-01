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

#include "wordengine.h"
#include "correction.h"
#include "wordcounts.h"

#include <utility>
#include "logic/abstractlanguagefeatures.h"

namespace MaliitKeyboard {
namespace Logic {

namespace {

//! Stand-in for a real plugin's features when no language plugin could be
//! loaded. WordEngine::languageFeature()'s callers dereference the result
//! unconditionally, so it has to return something rather than a null.
class NoLanguageFeatures
    : public AbstractLanguageFeatures
{
public:
    bool activateAutoCaps(const QString &preedit) const override
    {
        Q_UNUSED(preedit)
        return false;
    }

    QString appendixForReplacedPreedit(const QString &preedit) const override
    {
        Q_UNUSED(preedit)
        return QString();
    }
};

void appendToCandidates(WordCandidateList *candidates,
                        WordCandidate::Source source,
                        const QString &candidate,
                        bool is_preedit_capitalized)
{
    if (!candidates) {
        return;
    }

    QString changed_candidate(candidate);

    if (!changed_candidate.isEmpty() && is_preedit_capitalized) {
        changed_candidate[0] = changed_candidate.at(0).toUpper();
    }

    const WordCandidate word_candidate(source, changed_candidate);

    if (!candidates->contains(word_candidate)) {
        candidates->append(word_candidate);
    }
}

} // namespace

#define DEFAULT_PLUGIN "libenglishplugin.so"

//! \class WordEngine
//! \brief Provides error correction (based on Hunspell) and word
//! prediction (based on Presage).

class WordEnginePrivate
{
public:

    bool use_predictive_text;

    //! The "Spell checking" setting: a word spelt wrong is marked and offered
    //! to be added (marksMisspellings()).
    bool use_spell_checker;
    //! The "Autocorrect" setting: what space puts in for a word spelt wrong.
    bool use_auto_correct;

    //! Hunspell is loaded for either: autocorrect needs to know a word is
    //! wrong, and what for, as much as marking it does.
    bool checkerWanted() const { return use_spell_checker || use_auto_correct; }
    //! Whether the plugin's checker is loaded and can say a word is wrong.
    bool checking() const { return checkerWanted() && languagePlugin && languagePlugin->spellCheckerEnabled(); }

    LanguagePluginInterface* languagePlugin;

    QPluginLoader pluginLoader;

    explicit WordEnginePrivate();

    QString currentPlugin;
    //! The plugin's folder ("en"), whose presage database has its word counts.
    QString currentFolder;
    //! How common the plugin's words are (WordCounts), for autocorrect: read
    //! once a language's plugin is loaded, empty without its database.
    QHash<QString, int> counts;
    //! And which of them follow which.
    WordCounts::Pairs pairs;
    QString countsFolder;
    void loadCounts()
    {
        if (countsFolder == currentFolder) return;
        countsFolder = currentFolder;
        const QString file = currentFolder.isEmpty() ? QString() : WordCounts::presageFile(currentFolder);
        counts = file.isEmpty() ? QHash<QString, int>() : WordCounts::fromPresage(file);
        pairs.open(file);
    }
    //! The language typed in ("en"), for what space corrects a word to (Correction).
    QString language;
    //! The phone's country ("nl"), for which of a language's dictionaries spells it.
    QString country;
    //! Hands the plugin its dictionary: the language, and where it is typed.
    void setSpellCheckerLanguage()
    {
        if (!languagePlugin || language.isEmpty())
            return;
        const QString spelled = country.isEmpty() ? language : language + QLatin1Char('_') + country;
        if (languagePlugin->setSpellCheckerLanguage(spelled))
            languagePlugin->setSpellCheckerEnabled(checkerWanted());
    }
    void loadPlugin(const QString& pluginName, const QString& subfolder="en")
    {
        if (pluginName == currentPlugin)
            return;

        // unload() destroys the instance and unmaps the library, so anything
        // still pointing into it dangles from here on. Drop it before the new
        // load can fail and leave us holding the old, freed plugin.
        pluginLoader.unload();
        languagePlugin = nullptr;
        currentPlugin.clear();
        currentFolder.clear();

        // to avoid hickups in libpresage, libpinyin
        QLocale::setDefault(QLocale::c());
        (void)setlocale(LC_NUMERIC, "C");

        const QDir pluginsDir("/usr/share/maliit/plugins/org/luneos/lib/"+subfolder);

        pluginLoader.setFileName(pluginsDir.absoluteFilePath(pluginName));
        QObject *plugin = pluginLoader.instance();

        if (plugin) {
            languagePlugin = qobject_cast<LanguagePluginInterface *>(plugin);
            if (!languagePlugin) {
                qCritical() << "wordengine.cpp - loading plugin failed: " + pluginName;

                // fallback
                if (pluginName != DEFAULT_PLUGIN)
                    loadPlugin(DEFAULT_PLUGIN);
            } else {
                qDebug() << "wordengine.cpp plugin" << pluginName << "loaded";
                currentPlugin = pluginName;
                currentFolder = subfolder;
            }
        } else {
            // Same fallback as the failed-cast case above: without it, a
            // language whose plugin is missing would leave us with none at
            // all rather than dropping back to English.
            qCritical() << "wordengine.cpp - loading plugin failed: " + pluginName;

            if (pluginName != DEFAULT_PLUGIN)
                loadPlugin(DEFAULT_PLUGIN);
        }
    }
};

WordEnginePrivate::WordEnginePrivate()
    : use_predictive_text(false)
    , use_spell_checker(false)
    , use_auto_correct(false)
    , languagePlugin(nullptr)
{
    loadPlugin(DEFAULT_PLUGIN);
}


//! \brief Constructor.
//! \param parent The owner of this instance. Can be 0, in case QObject
//!               ownership is not required.
WordEngine::WordEngine(QObject *parent)
    : AbstractWordEngine(parent)
    , d_ptr(new WordEnginePrivate)
{}

//! \brief Destructor.
WordEngine::~WordEngine()
{}

//! \brief WordEngine::isEnabled returns if the word engine is functional and enabled
//! \return
bool WordEngine::isEnabled() const
{
    Q_D(const WordEngine);
    return (AbstractWordEngine::isEnabled() &&
            (d->use_predictive_text ||
             (d->languagePlugin && d->languagePlugin->spellCheckerEnabled())));
}

void WordEngine::setWordPredictionEnabled(bool enabled)
{
    Q_D(WordEngine);

    // Don't allow to enable word engine if no backends are available:
    if (!d->languagePlugin && enabled) {
        qWarning() << __PRETTY_FUNCTION__
                   << "No backend available, cannot enable word engine!";
        enabled = false;
    }

    if (enabled == d->use_predictive_text)
        return;

    const bool totalEnabled = isEnabled();

    d->use_predictive_text = enabled;

    if(totalEnabled != isEnabled())
        Q_EMIT enabledChanged(isEnabled());
}

//! \brief WordEngine::setSpellcheckerEnabled follows the "Spell checking"
//! setting: whether a word spelt wrong is marked and offered to be added. The
//! checker itself stays loaded while autocorrect is on (setAutoCorrectEnabled).
void WordEngine::setSpellcheckerEnabled(bool enabled)
{
    Q_D(WordEngine);
    const bool totalEnabled = isEnabled();

    d->use_spell_checker = enabled;

    if (d->languagePlugin)
        d->languagePlugin->setSpellCheckerEnabled(d->checkerWanted());
    if(totalEnabled != isEnabled())
        Q_EMIT enabledChanged(isEnabled());
}

//! \brief WordEngine::setAutoCorrectEnabled follows the "Autocorrect" setting,
//! which needs the checker loaded as much as spell checking does: without it no
//! word is wrong, so none is corrected, and no word of the owner's is saved.
void WordEngine::setAutoCorrectEnabled(bool enabled)
{
    Q_D(WordEngine);
    const bool totalEnabled = isEnabled();

    d->use_auto_correct = enabled;

    if (d->languagePlugin)
        d->languagePlugin->setSpellCheckerEnabled(d->checkerWanted());
    if(totalEnabled != isEnabled())
        Q_EMIT enabledChanged(isEnabled());
}

bool WordEngine::marksMisspellings() const
{
    Q_D(const WordEngine);
    return d->use_spell_checker && d->checking();
}

bool WordEngine::isMisspelled(const QString &word)
{
    Q_D(WordEngine);

    // Both settings off is nothing to be marked or corrected, not a reason to
    // call everything wrong. Whether it is shown is marksMisspellings().
    if (!d->checking())
        return false;
    return isBlocked(word) || !d->languagePlugin->spell(word);
}

QStringList WordEngine::spellingSuggestions(const QString &word, int limit)
{
    Q_D(WordEngine);

    if (!d->checking())
        return QStringList();

    QStringList out;
    // Asked for a few more, as a deleted word among them is dropped.
    for (const QString &w : d->languagePlugin->spellCheckerSuggest(word, limit < 0 ? limit : limit + 3))
        if (!isBlocked(w) && (limit < 0 || out.size() < limit)) out << w;
    return out;
}

void WordEngine::onWordCandidateSelected(QString word)
{
    Q_D(WordEngine);

    if (d->languagePlugin)
        d->languagePlugin->wordCandidateSelected(std::move(word));
}

WordCandidateList WordEngine::fetchCandidates(Model::Text *text)
{
    Q_D(WordEngine);

    WordCandidateList candidates;
    const QString &preedit(text->preedit());
    const bool is_preedit_capitalized(!preedit.isEmpty() && preedit.at(0).isUpper());
    QStringList predictions;

    if (d->use_predictive_text && d->languagePlugin) {

        d->languagePlugin->parse(text->surroundingLeft(), preedit);
        const QStringList suggestions = d->languagePlugin->getWordCandidates();
        predictions = suggestions;

        Q_FOREACH(const QString &suggestion, suggestions) {
            appendToCandidates(&candidates, WordCandidate::SourcePrediction, suggestion, is_preedit_capitalized);
        }
    }

    // spell checking; a word the owner deleted is spelt wrong, to be corrected
    const bool correct_spelling(!isBlocked(preedit)
                                && (d->languagePlugin ? d->languagePlugin->spell(preedit) : true));

    // A word the owner deleted is wrong without a plugin too, with nothing to suggest.
    if (candidates.isEmpty() && !correct_spelling && d->languagePlugin) {
        Q_FOREACH(const QString &correction, d->languagePlugin->spellCheckerSuggest(preedit, 5)) {
            appendToCandidates(&candidates, WordCandidate::SourceSpellChecking, correction, is_preedit_capitalized);
        }
    }

    // Marked wrong only with spell checking on: autocorrect alone corrects it
    // quietly, as space goes.
    text->setPreeditFace(candidates.isEmpty() ? (correct_spelling || !d->use_spell_checker
                                                     ? Model::Text::PreeditDefault
                                                     : Model::Text::PreeditNoCandidates)
                                              : Model::Text::PreeditActive);

    /*
     * What space puts in: the word as typed when the dictionary knows it, else
     * its best correction (see Correction), not presage's first guess, which
     * only goes by the letters typed so far ("hund" was "hundert"). Asked
     * whatever presage and the checker said: the language's own corrections
     * ("cant" -> "can't", "i" -> "I") are of words a dictionary knows.
     */
    QString primary = candidates.isEmpty() ? QString() : candidates.first().label();
    if (d->languagePlugin) {
        QHash<QString, QStringList> asked;
        Correction::Dictionary dictionary;
        dictionary.spell = [this, d](const QString &w) { return !isBlocked(w) && d->languagePlugin->spell(w); };
        dictionary.suggest = [this, d, &asked](const QString &w) {
            const auto it = asked.constFind(w);
            if (it != asked.constEnd()) return it.value();
            QStringList out;
            for (const QString &s : d->languagePlugin->spellCheckerSuggest(w, 8))
                if (!isBlocked(s)) out << s;
            asked.insert(w, out);
            return out;
        };
        dictionary.owned = [d](const QString &w) {
            return d->languagePlugin->spellCheckerUserWords().contains(w, Qt::CaseInsensitive);
        };
        // Ranked by how common, the Android Pre Keyboard's way, when the language has counts.
        if (!d->counts.isEmpty()) {
            dictionary.score = [d](const QString &w) { return d->counts.value(w); };
            dictionary.following = [d](const QString &w) { return d->pairs.following(w); };
            const QString family = d->language.left(2).toLower();
            if (family == QLatin1String("de"))
                dictionary.rows = { QStringLiteral("qwertzuiop"), QStringLiteral("asdfghjkl"), QStringLiteral("yxcvbnm") };
            else if (family == QLatin1String("fr"))
                dictionary.rows = { QStringLiteral("azertyuiop"), QStringLiteral("qsdfghjkl"), QStringLiteral("wxcvbnm") };
        }
        const QString chosen = Correction::choose(preedit, d->language, dictionary, predictions,
                                                  Correction::contextOf(text->surroundingLeft()));
        // A word the dictionary knows, that presage has nothing for and the
        // language nothing to change in, is left without a candidate, as before.
        if (!candidates.isEmpty() || !correct_spelling || chosen != preedit)
            primary = chosen;
        // In the list, first, as it will go in.
        if (!primary.isEmpty()) {
            candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                            [&primary](const WordCandidate &c) { return c.word() == primary; }),
                             candidates.end());
            candidates.prepend(WordCandidate(primary == preedit ? WordCandidate::SourcePrediction
                                                                : WordCandidate::SourceSpellChecking,
                                             primary));
        }
    }
    text->setPrimaryCandidate(primary);


    return candidates;
}

void WordEngine::addToUserDictionary(const QString &word)
{
    Q_D(WordEngine);
    if (d->languagePlugin)
        d->languagePlugin->addToSpellCheckerUserWordList(word);
}

void WordEngine::removeFromUserDictionary(const QString &word)
{
    Q_D(WordEngine);
    if (d->languagePlugin)
        d->languagePlugin->removeFromSpellCheckerUserWordList(word);
}

//! Presage, asked with the text before the cursor and nothing typed of the next word.
QStringList WordEngine::predictNext(const QString &left)
{
    Q_D(WordEngine);
    if (!d->use_predictive_text || !d->languagePlugin)
        return QStringList();
    d->languagePlugin->parse(left, QString());
    // Presage's words are its lower-case tokens: English's "i" is "I", "dont" "don't".
    QStringList out;
    for (const QString &w : d->languagePlugin->getWordCandidates()) {
        const QString english = Correction::english(w, d->language);
        out << (english.isEmpty() ? w : english);
    }
    return out;
}

QStringList WordEngine::userWords()
{
    Q_D(WordEngine);
    return d->languagePlugin && d->checkerWanted() ? d->languagePlugin->spellCheckerUserWords() : QStringList();
}

void WordEngine::onLanguageChanged(const QString &languageId)
{
    Q_D(WordEngine);
    d->language = languageId;

    if (languageId == "ar")
        d->loadPlugin("libarabicplugin.so", "ar");
    else if (languageId == "cs")
        d->loadPlugin("libczechplugin.so", "cs");
    else if (languageId == "da")
        d->loadPlugin("libdanishplugin.so", "da");
    else if (languageId == "de")
        d->loadPlugin("libgermanplugin.so", "de");
    else if (languageId == "en")
        d->loadPlugin("libenglishplugin.so", "en");
    else if (languageId == "es")
        d->loadPlugin("libspanishplugin.so", "es");
    else if (languageId == "fi")
        d->loadPlugin("libfinnishplugin.so", "fi");
    else if (languageId == "fr")
        d->loadPlugin("libfrenchplugin.so", "fr");
    else if (languageId == "he")
        d->loadPlugin("libhebrewplugin.so", "he");
    else if (languageId == "hu")
        d->loadPlugin("libhungarianplugin.so", "hu");
    else if (languageId == "it")
        d->loadPlugin("libitalianplugin.so", "it");
    else if (languageId == "nl")
        d->loadPlugin("libdutchplugin.so", "nl");
    else if (languageId == "no")
        d->loadPlugin("libnorwegianplugin.so", "no");
    else if (languageId == "pl")
        d->loadPlugin("libpolishplugin.so", "pl");
    else if (languageId == "pt")
        d->loadPlugin("libportugueseplugin.so", "pt");
    else if (languageId == "ru")
        d->loadPlugin("librussianplugin.so", "ru");
    else if (languageId == "sv")
        d->loadPlugin("libswedishplugin.so", "sv");
    else if (languageId == "uk")
        d->loadPlugin("libukrainianplugin.so", "uk");
    else if (languageId == "zh")
        d->loadPlugin("libpinyinplugin.so", "zh");
    else
        d->loadPlugin(DEFAULT_PLUGIN);

    d->setSpellCheckerLanguage();
    d->loadCounts();
}

//! \brief The phone's country (an ISO 3166 code, "nl"): English is spelled the
//! American or the British way by it, and a language that has a dictionary for
//! the country (de_CH, pt_BR) is spelled with that one.
void WordEngine::setCountry(const QString &country)
{
    Q_D(WordEngine);
    const QString cc = country.toLower();
    if (cc == d->country)
        return;
    d->country = cc;
    d->setSpellCheckerLanguage();
}

void WordEngine::useLanguagePlugin(LanguagePluginInterface *plugin)
{
    Q_D(WordEngine);
    d->pluginLoader.unload();
    d->currentPlugin.clear();
    d->languagePlugin = plugin;
    if (plugin)
        plugin->setSpellCheckerEnabled(d->checkerWanted());
    d->setSpellCheckerLanguage();
}

AbstractLanguageFeatures* WordEngine::languageFeature()
{
    Q_D(WordEngine);

    if (!d->languagePlugin) {
        static NoLanguageFeatures no_features;
        return &no_features;
    }

    return d->languagePlugin->languageFeature();
}

}} // namespace Logic, MaliitKeyboard
