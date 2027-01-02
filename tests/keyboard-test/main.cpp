/*
 * Copyright (C) 2026 Herman van Hazendonk <github.com@herrie.org>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>
 */

/*
 * Desktop preview for the keyboard layouts.
 *
 * All the faking lives in Stubs.qml; this only promotes those objects to context
 * properties on the engine's root context, which is where the Maliit plugin puts
 * the real ones. That detail is the whole reason a plain .qmlproject run cannot
 * work: UI.qml is a singleton, so it is created in the root context and cannot see
 * objects declared with an id in keyboard-test.qml.
 *
 * Needs nothing but Qt Quick - no Maliit, no presage, no LunaNext.
 */

#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlComponent>
#include <QQuickView>
#include <QQuickItem>
#include <QCommandLineParser>
#include <QDebug>
#include <QImage>
#include <QMouseEvent>
#include <QTimer>

namespace {

const char *const kStubNames[] = {
    "maliit_input_method",
    "maliit_geometry",
    "maliit_event_handler",
    "maliit_word_engine",
    "maliit_wordribbon",
    "audioFeedback",
    "pre_keyboard",
};

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("luneos-keyboard-preview"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Desktop preview for the LuneOS keyboard layouts."));
    parser.addHelpOption();
    const QCommandLineOption grabOption(
        QStringList() << QStringLiteral("grab"),
        QStringLiteral("Render one frame to <file> and exit. Useful headless, with "
                       "-platform offscreen."),
        QStringLiteral("file"));
    parser.addOption(grabOption);
    const QCommandLineOption envOption(
        QStringLiteral("env"),
        QStringLiteral("Device profile index from SettingsStub.testEnvs: 0 mako, "
                       "1 a500, 2 gnexus, 3 grouper, 4 q25, 5 tenderloin (the "
                       "TouchPad, and the default), 6 tenderloin-portrait, "
                       "7 dense-tablet."),
        QStringLiteral("index"));
    parser.addOption(envOption);
    const QCommandLineOption sizeOption(
        QStringLiteral("size"), QStringLiteral("Keyboard size: XS, S, M or L."),
        QStringLiteral("size"));
    parser.addOption(sizeOption);
    const QCommandLineOption langOption(
        QStringLiteral("lang"), QStringLiteral("Active language, e.g. de or ru."),
        QStringLiteral("code"));
    parser.addOption(langOption);
    const QCommandLineOption layoutOption(
        QStringLiteral("layout"),
        QStringLiteral("Alternative layout, e.g. Dvorak or Thumb. Default LuneOS."),
        QStringLiteral("name"));
    parser.addOption(layoutOption);
    const QCommandLineOption contentOption(
        QStringLiteral("content"),
        QStringLiteral("Content type: 0 text, 1 number, 2 telephone, 3 email, 4 url."),
        QStringLiteral("n"));
    parser.addOption(contentOption);
    const QCommandLineOption languagesOption(
        QStringLiteral("languages"),
        QStringLiteral("Comma-separated enabled languages. More than one makes the "
                       "language key appear, which splits the symbol key."),
        QStringLiteral("list"));
    parser.addOption(languagesOption);
    const QCommandLineOption candidateOption(
        QStringLiteral("candidate"),
        QStringLiteral("Word for the space bar to show, as the reference paints the "
                       "auto-select candidate there."),
        QStringLiteral("word"));
    parser.addOption(candidateOption);
    const QCommandLineOption enterOption(
        QStringLiteral("enter-label"),
        QStringLiteral("Label the application asks for on Return, e.g. Go or Search."),
        QStringLiteral("text"));
    parser.addOption(enterOption);
    const QCommandLineOption holdOption(
        QStringLiteral("hold"),
        QStringLiteral("With --grab: press at <x,y> in the window and keep the "
                       "finger down while the frame is taken, so a key's "
                       "magnifier or its extended-keys popup is in the picture. "
                       "ms is how long the finger has been down by then, 1500 "
                       "unless given; under 350 catches the magnifier."),
        QStringLiteral("x,y[,ms]"));
    parser.addOption(holdOption);
    const QCommandLineOption tapOption(
        QStringLiteral("tap"),
        QStringLiteral("With --grab: tap at <x,y> in the window a second before "
                       "the frame is taken, to catch what a key opens."),
        QStringLiteral("x,y"));
    parser.addOption(tapOption);
    parser.process(app);

    const QString here = QStringLiteral(KEYBOARD_TEST_DIR);

    QQuickView view;
    view.engine()->addImportPath(here);
    view.engine()->addImportPath(here + QStringLiteral("/../../qml"));

    QQmlComponent stubs(view.engine(), QUrl::fromLocalFile(here + QStringLiteral("/Stubs.qml")));
    QObject *const stubRoot = stubs.create();
    if (!stubRoot) {
        qCritical().noquote() << "Stubs.qml failed to load:" << stubs.errorString();
        return 1;
    }
    stubRoot->setParent(&app); // outlive the view

    for (const char *name : kStubNames) {
        const QVariant value = stubRoot->property(name);
        if (!value.isValid()) {
            qCritical().noquote() << "Stubs.qml has no property named" << name;
            return 1;
        }
        view.engine()->rootContext()->setContextProperty(QLatin1String(name), value);
    }
    view.engine()->rootContext()->setContextProperty(QStringLiteral("stubs"), stubRoot);

    if (parser.isSet(envOption)) {
        stubRoot->setProperty("startEnv", parser.value(envOption).toInt());
        // And on the Settings singleton itself, before anything is loaded:
        // keyboard-test.qml only gets to set it once its children exist, and by
        // then the keyboard had picked its layout file for the default profile -
        // a tablet - so a phone-only layout such as "Pre (Orange)" was reported
        // missing and the stock one shown in its place.
        if (QObject *settings = view.engine()->singletonInstance<QObject *>(
                QStringLiteral("LunaNext.Common"), QStringLiteral("Settings")))
            settings->setProperty("currentTestEnv", parser.value(envOption).toInt());
    }

    QObject *const im = stubRoot->property("maliit_input_method").value<QObject *>();
    if (parser.isSet(sizeOption))
        im->setProperty("keyboardSize", parser.value(sizeOption));
    if (parser.isSet(langOption))
        im->setProperty("activeLanguage", parser.value(langOption));
    if (parser.isSet(layoutOption))
        im->setProperty("keyboardLayout", parser.value(layoutOption));
    if (parser.isSet(contentOption))
        im->setProperty("contentType", parser.value(contentOption).toInt());
    if (parser.isSet(candidateOption))
        im->setProperty("primaryCandidate", parser.value(candidateOption));
    if (parser.isSet(enterOption))
        im->setProperty("actionKeyLabel", parser.value(enterOption));
    if (parser.isSet(languagesOption))
        im->setProperty("enabledLanguages",
                        parser.value(languagesOption).split(QLatin1Char(',')));

    view.setResizeMode(QQuickView::SizeRootObjectToView);
    view.setSource(QUrl::fromLocalFile(here + QStringLiteral("/keyboard-test.qml")));

    // A preview for the record: set KEYBOARD_TEST_GRAB to a path and the window
    // is written there and the program exits, so the layout can be looked at
    // without a person driving it.
    const QByteArray grabTo = qgetenv("KEYBOARD_TEST_GRAB");
    if (!grabTo.isEmpty()) {
        QTimer::singleShot(2500, [&view, grabTo]() {
            const QImage img = view.grabWindow();
            if (!img.isNull())
                img.save(QString::fromLocal8Bit(grabTo));
            qApp->quit();
        });
    }
    if (!view.rootObject()) {
        qCritical() << "keyboard-test.qml failed to load";
        return 1;
    }

    view.setTitle(QStringLiteral("LuneOS keyboard preview"));
    const int wantedW = view.rootObject()->property("wantedWidth").toInt();
    const int wantedH = view.rootObject()->property("wantedHeight").toInt();
    view.resize(wantedW > 0 ? wantedW : 1024, wantedH > 0 ? wantedH : 800);
    view.show();

    if (parser.isSet(holdOption)) {
        const QStringList xy = parser.value(holdOption).split(QLatin1Char(','));
        const QPointF where(xy.value(0).toDouble(), xy.value(1).toDouble());
        // After the show transition, and long enough before the grab for the
        // hold timer (350ms, 750ms on the hide key) to have fired.
        QTimer::singleShot(1000, &view, [&view, where]() {
            QMouseEvent press(QEvent::MouseButtonPress, where, view.mapToGlobal(where),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&view, &press);
        });
    }

    if (parser.isSet(tapOption)) {
        const QStringList xy = parser.value(tapOption).split(QLatin1Char(','));
        const QPointF where(xy.value(0).toDouble(), xy.value(1).toDouble());
        QTimer::singleShot(500, &view, [&view, where]() {
            QMouseEvent press(QEvent::MouseButtonPress, where, view.mapToGlobal(where),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&view, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, where, view.mapToGlobal(where),
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&view, &release);
        });
    }

    if (parser.isSet(grabOption)) {
        const QString path = parser.value(grabOption);
        // Wait for the show transition in Keyboard.qml to finish: grabbing on the
        // second frame catches the keyboard still translated off the bottom.
        const int heldFor = parser.value(holdOption).section(QLatin1Char(','), 2, 2).toInt();
        QTimer::singleShot(parser.isSet(holdOption) ? 1000 + (heldFor > 0 ? heldFor : 1500) : 1500, &view, [&view, path]() {
            const QImage image = view.grabWindow();
            if (image.isNull() || !image.save(path))
                qCritical().noquote() << "could not write" << path;
            else
                qInfo().noquote() << "wrote" << path;
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
