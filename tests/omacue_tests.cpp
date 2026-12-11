#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QtTest>

#include "backend.h"
#include "filepicker.h"
#include "scriptaligner.h"
#include "theme.h"
#include "translator.h"
#include "voicefollower.h"

#include <cmath>
#include <cstdint>

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class FakeFilePicker : public FilePicker {
    Q_OBJECT
public:
    explicit FakeFilePicker(QObject *parent = nullptr) : FilePicker(parent) {}
    QString nextOpenPath;
    QString nextSavePath;
    void openFile(const QString &) override {
        if (!nextOpenPath.isEmpty())
            emit fileOpened(nextOpenPath);
        else
            emit canceled();
    }
    void saveFile(const QString &, const QString &) override {
        if (!nextSavePath.isEmpty())
            emit fileSaved(nextSavePath);
        else
            emit canceled();
    }
};

QByteArray makePcmFrames(int frameCount, double amplitude) {
    constexpr int kFrameSamples = 320;
    QByteArray pcm(frameCount * kFrameSamples * static_cast<int>(sizeof(int16_t)), Qt::Uninitialized);
    auto *out = reinterpret_cast<int16_t *>(pcm.data());
    for (int i = 0; i < frameCount * kFrameSamples; ++i) {
        const double sample = amplitude * std::sin(2.0 * M_PI * 220.0 * i / 16000.0);
        out[i] = static_cast<int16_t>(std::clamp(sample, -1.0, 1.0) * 32767.0);
    }
    return pcm;
}

class OmaCueTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void scriptWordCountAndHtmlRendering() {
        QCOMPARE(Backend::countWords("Hello world [PAUSE] from **Cue**!"), 4);
        QCOMPARE(Backend::countWords("[SMILE]"), 0);

        const QString html = Backend::renderScriptHtml("# Intro\nHello **bold** and *italic* [PAUSE] <tag>",
                                                       QColor("#FFD60A"));
        QVERIFY(html.contains("#ffd60a"));
        QVERIFY(html.contains("<b>bold</b>"));
        QVERIFY(html.contains("<i>italic</i>"));
        QVERIFY(html.contains("[PAUSE]"));
        QVERIFY(html.contains("&lt;tag&gt;"));
    }

    void scriptAlignerFollowsSpokenWordsAndIgnoresOffScript() {
        ScriptAligner aligner;
        aligner.setScript("# Welcome to Cue\n\nPress **Space** to start prompting.\n\n[PAUSE]\n\nKeep your eyes on the lens.");
        QCOMPARE(aligner.wordCount(), 14);
        QCOMPARE(aligner.currentWordIndex(), 0);

        // Speaking "welcome to queue" (homophone for Cue) advances past word 2 ("Cue").
        QVERIFY(aligner.feedTranscript("welcome to queue", false));
        QCOMPARE(aligner.currentWordIndex(), 3);

        // Off-script speech does not advance the prompt.
        QVERIFY(!aligner.feedTranscript("welcome to queue wait let me check my notes", false));
        QCOMPARE(aligner.currentWordIndex(), 3);

        // Speaking the next line advances right past "prompting".
        QVERIFY(aligner.feedTranscript("press space to start prompting", true));
        QCOMPARE(aligner.currentWordIndex(), 8);

        // Verify currentCharOffset points to "Keep" in the rendered QTextDocument.
        QTextDocument doc;
        doc.setHtml(aligner.renderHtml(QColor("#FFD60A"), QColor("#777777"), true));
        QCOMPARE(doc.toPlainText().mid(aligner.currentCharOffset(), 4), QString("Keep"));

        aligner.reset();
        QCOMPARE(aligner.currentWordIndex(), 0);
    }

    void voiceFollowerDetectsSpeechAndPauses() {
        VoiceFollower vf;
        vf.setTargetWpm(140);
        QVERIFY(!vf.speaking());
        QCOMPARE(vf.scrollFactor(), 0.0);

        // Silence keeps scrolling paused.
        vf.processPcm(makePcmFrames(10, 0.0005));
        QVERIFY(!vf.speaking());
        QCOMPARE(vf.scrollFactor(), 0.0);

        // Spoken audio activates speech and advances scrollFactor.
        vf.processPcm(makePcmFrames(8, 0.20));
        QVERIFY(vf.speaking());
        QVERIFY(vf.audioLevel() > 0.2);
        QVERIFY(vf.scrollFactor() > 0.7);
        QVERIFY(vf.liveWpm() > 0);

        // Short inter-word pause (< 380 ms hangover) keeps scrolling smoothly.
        vf.processPcm(makePcmFrames(8, 0.0005));
        QVERIFY(vf.speaking());
        QVERIFY(vf.scrollFactor() > 0.7);

        // Longer pause exhausts hangover and eases scrollFactor back to 0.
        vf.processPcm(makePcmFrames(35, 0.0005));
        QVERIFY(!vf.speaking());
        QCOMPARE(vf.scrollFactor(), 0.0);
        QCOMPARE(vf.liveWpm(), 0);
    }

    void voiceFollowerAdaptsToSpokenPace() {
        auto runSyllableTrain = [](int syllablePeriodFrames) {
            VoiceFollower vf;
            vf.setTargetWpm(140);
            // 10 syllables: 4 voiced frames (80 ms) followed by quiet dip frames.
            for (int s = 0; s < 10; ++s) {
                vf.processPcm(makePcmFrames(4, 0.18));
                vf.processPcm(makePcmFrames(std::max(2, syllablePeriodFrames - 4), 0.001));
            }
            vf.processPcm(makePcmFrames(4, 0.18));
            return std::pair<int, double>{vf.liveWpm(), vf.scrollFactor()};
        };

        // Slow speech: ~2.2 syllables/sec (22 frames = 440 ms per syllable)
        const auto [slowWpm, slowFactor] = runSyllableTrain(22);
        // Fast speech: ~5.5 syllables/sec (9 frames = 180 ms per syllable)
        const auto [fastWpm, fastFactor] = runSyllableTrain(9);

        QVERIFY2(fastWpm > slowWpm + 30,
                 qPrintable(QString("Expected fastWpm (%1) > slowWpm (%2) + 30").arg(fastWpm).arg(slowWpm)));
        QVERIFY2(fastFactor > slowFactor + 0.25,
                 qPrintable(QString("Expected fastFactor (%1) > slowFactor (%2) + 0.25").arg(fastFactor).arg(slowFactor)));
    }

    void voiceFollowerReportsMissingTool() {
        VoiceFollower vf;
        vf.setCaptureCommand("/nonexistent/cue-missing-parec", {});
        QSignalSpy errSpy(&vf, &VoiceFollower::errorOccurred);
        vf.start();
        QCOMPARE(errSpy.count(), 1);
        QVERIFY(!vf.active());
    }

    void backendFileLoadSaveAndDirtyState() {
        QTemporaryDir dir;
        auto *picker = new FakeFilePicker();
        Backend backend(picker, dir.filePath("settings.ini"));
        QVERIFY(!backend.dirty());

        const QString scriptPath = dir.filePath("talk.md");
        QVERIFY(write(scriptPath, "# Opening\nHello everyone from Cue."));
        QVERIFY(backend.loadFile(scriptPath));
        QCOMPARE(backend.fileName(), QString("talk.md"));
        QVERIFY(!backend.dirty());
        QCOMPARE(backend.wordCount(), 5);

        backend.setScript("# Opening\nHello everyone from Cue, edited.");
        QVERIFY(backend.dirty());

        // Reverting back to the saved text clears dirty.
        backend.setScript("# Opening\nHello everyone from Cue.");
        QVERIFY(!backend.dirty());

        // Saving atomically via FakeFilePicker updates path and clears dirty.
        backend.setScript("Updated script text");
        QVERIFY(backend.dirty());
        picker->nextSavePath = dir.filePath("saved.md");
        backend.saveFileAs();
        QCOMPARE(backend.fileName(), QString("saved.md"));
        QVERIFY(!backend.dirty());

        QFile saved(dir.filePath("saved.md"));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(saved.readAll()), QString("Updated script text"));
    }

    void backendPaceFontMarginsAndCompactMode() {
        QTemporaryDir dir;
        const QString settingsPath = dir.filePath("settings.ini");
        {
            Backend backend(new FakeFilePicker(), settingsPath);
            QCOMPARE(backend.wpm(), 140);
            backend.increaseWpm();
            QCOMPARE(backend.wpm(), 150);
            backend.decreaseWpm();
            backend.decreaseWpm();
            QCOMPARE(backend.wpm(), 130);

            const int startFont = backend.fontSize();
            backend.increaseFontSize();
            QCOMPARE(backend.fontSize(), startFont + 4);

            QCOMPARE(backend.marginLevel(), 1);
            backend.cycleMargins();
            QCOMPARE(backend.marginLevel(), 2);
            backend.cycleMargins();
            QCOMPARE(backend.marginLevel(), 0);

            QVERIFY(backend.voiceFollow());
            backend.toggleVoiceFollow();
            QVERIFY(!backend.voiceFollow());
            QCOMPARE(backend.scrollFactor(), 1.0);

            QVERIFY(!backend.compactMode());
            backend.toggleCompactMode();
            QVERIFY(backend.compactMode());
        }

        // Settings persist across instances.
        Backend reloaded(new FakeFilePicker(), settingsPath);
        QCOMPARE(reloaded.wpm(), 130);
        QCOMPARE(reloaded.marginLevel(), 0);
        QVERIFY(!reloaded.voiceFollow());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language, theme, and settings file so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(new FakeFilePicker(), dir.filePath("settings.ini"));
        backend.setAccentColor(theme.accent());
        // Use steady mode in the UI test so Space does not touch a real microphone.
        backend.toggleVoiceFollow();
        QVERIFY(!backend.voiceFollow());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *playButton = item(window->contentItem(), "playButton");
        QVERIFY(playButton);
        QCOMPARE(playButton->property("text").toString(), QString("Prompt"));
        // The caption reads on the accent: black on the fallback yellow.
        QCOMPARE(playButton->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(backend.playing());
        QCOMPARE(playButton->property("text").toString(), QString("Pause"));
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(!backend.playing());

        auto *wpmLabel = item(window->contentItem(), "wpmLabel");
        QVERIFY(wpmLabel);
        QTest::keyClick(window, '+');
        QCOMPARE(backend.wpm(), 150);
        QCOMPARE(wpmLabel->property("text").toString(), QString("150 WPM"));

        auto *guide = item(window->contentItem(), "readingGuide");
        QVERIFY(guide);
        QVERIFY(guide->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_G);
        QVERIFY(!guide->property("visible").toBool());

        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(backend.compactMode());
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(!backend.compactMode());

        // Switching to Edit mode disables single-key shortcuts so typing works.
        QTest::keyClick(window, Qt::Key_E);
        QCOMPARE(window->property("mode").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(window->property("mode").toInt(), 0);

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(OmaCueTests)
#include "omacue_tests.moc"
