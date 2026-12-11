#include "backend.h"

#include "portalfilepicker.h"
#include "voicefollower.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QVariantMap>
#include <algorithm>
#include <cmath>
#include <memory>

namespace {

constexpr int kMinWpm = 60;
constexpr int kMaxWpm = 260;
constexpr int kWpmStep = 10;

constexpr int kMinFontSize = 24;
constexpr int kMaxFontSize = 88;
constexpr int kFontSizeStep = 4;

QString defaultSampleScript() {
    return QStringLiteral(
        "# Welcome to OmaCue\n"
        "\n"
        "Press Space to start prompting. With Voice Follow enabled, OmaCue listens to your microphone and advances word by word as you speak — then pauses automatically when you pause.\n"
        "\n"
        "[PAUSE — TAKE A BREATH]\n"
        "\n"
        "## Keep your eyes on the lens\n"
        "\n"
        "Press C to switch into compact camera-line mode and snap this window right beneath your webcam. Use the reading guide line to keep your gaze steady and natural.\n"
        "\n"
        "## Quick controls\n"
        "\n"
        "Use + and - to tune your target pace, I to choose your microphone, E to edit this script, O to open a Markdown or text file, and ? anytime to see every keyboard shortcut.\n");
}

QString formatInlineMarkdown(const QString &escapedLine, const QString &accentHex) {
    QString out = escapedLine;

    static const QRegularExpression boldRe(QStringLiteral("\\*\\*([^*]+)\\*\\*"));
    out.replace(boldRe, QStringLiteral("<b>\\1</b>"));

    static const QRegularExpression italicRe(QStringLiteral("(?<!\\*)\\*([^*]+)\\*(?!\\*)"));
    out.replace(italicRe, QStringLiteral("<i>\\1</i>"));

    static const QRegularExpression cueRe(QStringLiteral("\\[([^\\]]+)\\]"));
    out.replace(cueRe, QStringLiteral("<span style=\"color: %1; font-weight: 600; font-size: 84%;\">[\\1]</span>")
                           .arg(accentHex));

    return out;
}

} // namespace

Backend::Backend(FilePicker *picker, const QString &settingsPath, QObject *parent)
    : QObject(parent),
      m_picker(picker ? picker : new PortalFilePicker(this)),
      m_voiceFollower(new VoiceFollower(this)),
      m_settingsPath(settingsPath) {
    if (m_picker->parent() == nullptr)
        m_picker->setParent(this);

    loadSettings();
    m_voiceFollower->setTargetWpm(m_wpm);

    m_script = defaultSampleScript();
    m_savedScript = m_script;
    m_aligner.setScript(m_script);
    updateRenderedHtml();

    connect(m_voiceFollower, &VoiceFollower::speakingChanged, this, &Backend::speakingChanged);
    connect(m_voiceFollower, &VoiceFollower::sttReadyChanged, this, &Backend::sttReadyChanged);
    connect(m_voiceFollower, &VoiceFollower::audioLevelChanged, this, &Backend::audioLevelChanged);
    connect(m_voiceFollower, &VoiceFollower::scrollFactorChanged, this, &Backend::scrollFactorChanged);
    connect(m_voiceFollower, &VoiceFollower::liveWpmChanged, this, &Backend::liveWpmChanged);
    connect(m_voiceFollower, &VoiceFollower::transcriptReceived, this, [this](const QString &text, bool isFinal) {
        if (m_playing && m_voiceFollow)
            feedTranscript(text, isFinal);
    });
    connect(m_voiceFollower, &VoiceFollower::sensitivityChanged, this, [this] {
        emit sensitivityChanged();
        saveSettings();
    });
    connect(m_voiceFollower, &VoiceFollower::errorOccurred, this, [this](const QString &message) {
        setError(message);
        if (m_playing && m_voiceFollow) {
            m_playing = false;
            emit playingChanged();
        }
    });

    connect(m_picker, &FilePicker::fileOpened, this, [this](const QString &path) {
        loadFile(path);
    });
    connect(m_picker, &FilePicker::fileSaved, this, [this](const QString &path) {
        saveToPath(path);
    });
    connect(m_picker, &FilePicker::failed, this, &Backend::setError);
}

Backend::~Backend() {
    m_voiceFollower->stop();
}

QString Backend::fileName() const {
    return m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).fileName();
}

bool Backend::wordTrackingActive() const {
    return m_voiceFollow && m_voiceFollower->sttAvailable();
}

bool Backend::sttReady() const {
    return m_voiceFollower->sttReady();
}

int Backend::estimatedSeconds() const {
    const int words = m_aligner.wordCount();
    if (words <= 0 || m_wpm <= 0)
        return 0;
    return std::max(1, static_cast<int>(std::round(static_cast<double>(words) * 60.0 / m_wpm)));
}

bool Backend::speaking() const {
    return m_voiceFollower->speaking();
}

double Backend::audioLevel() const {
    return m_voiceFollower->audioLevel();
}

double Backend::scrollFactor() const {
    return m_voiceFollow ? m_voiceFollower->scrollFactor() : 1.0;
}

int Backend::liveWpm() const {
    return m_voiceFollow ? m_voiceFollower->liveWpm() : 0;
}

double Backend::sensitivity() const {
    return m_voiceFollower->sensitivity();
}

QString Backend::audioSource() const {
    return m_voiceFollower->audioSource();
}

bool Backend::hyprlandManaged() const {
    return !qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE")
           && QGuiApplication::platformName() != QStringLiteral("offscreen");
}

void Backend::setAccentColor(const QColor &color) {
    if (!color.isValid() || m_accentColor == color)
        return;
    m_accentColor = color;
    updateRenderedHtml();
}

void Backend::setMutedColor(const QColor &color) {
    if (!color.isValid() || m_mutedColor == color)
        return;
    m_mutedColor = color;
    updateRenderedHtml();
}

void Backend::feedTranscript(const QString &text, bool isFinal) {
    if (m_aligner.feedTranscript(text, isFinal)) {
        updateRenderedHtml();
        emit wordPositionChanged();
        if (m_aligner.atEnd() && m_playing)
            pause();
    }
}

void Backend::togglePlay() {
    if (m_playing)
        pause();
    else
        play();
}

void Backend::play() {
    if (m_playing)
        return;
    clearError();
    m_playing = true;
    emit playingChanged();
    syncVoiceCapture();
}

void Backend::pause() {
    if (!m_playing)
        return;
    m_playing = false;
    emit playingChanged();
    syncVoiceCapture();
}

void Backend::reset() {
    pause();
    m_aligner.reset();
    updateRenderedHtml();
    emit wordPositionChanged();
    emit resetRequested();
}

void Backend::toggleVoiceFollow() {
    m_voiceFollow = !m_voiceFollow;
    updateRenderedHtml();
    emit voiceFollowChanged();
    emit wordTrackingChanged();
    emit scrollFactorChanged();
    saveSettings();
    syncVoiceCapture();
}

void Backend::toggleGuide() {
    m_showGuide = !m_showGuide;
    emit showGuideChanged();
    saveSettings();
}

void Backend::toggleCompactMode() {
    m_compactMode = !m_compactMode;
    emit compactModeChanged();
    applyHyprlandCompactMode(m_compactMode);
}

void Backend::cycleMargins() {
    m_marginLevel = (m_marginLevel + 1) % 3;
    emit marginLevelChanged();
    saveSettings();
}

void Backend::increaseWpm() {
    const int next = std::min(kMaxWpm, m_wpm + kWpmStep);
    if (next == m_wpm)
        return;
    m_wpm = next;
    m_voiceFollower->setTargetWpm(m_wpm);
    emit wpmChanged();
    emit estimatedSecondsChanged();
    saveSettings();
}

void Backend::decreaseWpm() {
    const int next = std::max(kMinWpm, m_wpm - kWpmStep);
    if (next == m_wpm)
        return;
    m_wpm = next;
    m_voiceFollower->setTargetWpm(m_wpm);
    emit wpmChanged();
    emit estimatedSecondsChanged();
    saveSettings();
}

void Backend::increaseFontSize() {
    const int next = std::min(kMaxFontSize, m_fontSize + kFontSizeStep);
    if (next == m_fontSize)
        return;
    m_fontSize = next;
    emit fontSizeChanged();
    saveSettings();
}

void Backend::decreaseFontSize() {
    const int next = std::max(kMinFontSize, m_fontSize - kFontSizeStep);
    if (next == m_fontSize)
        return;
    m_fontSize = next;
    emit fontSizeChanged();
    saveSettings();
}

void Backend::increaseSensitivity() {
    m_voiceFollower->setSensitivity(m_voiceFollower->sensitivity() + 0.1);
}

void Backend::decreaseSensitivity() {
    m_voiceFollower->setSensitivity(m_voiceFollower->sensitivity() - 0.1);
}

void Backend::setSensitivity(double value) {
    m_voiceFollower->setSensitivity(value);
}

void Backend::refreshAudioSources() {
    const QString pactl = QStandardPaths::findExecutable(QStringLiteral("pactl"));
    if (pactl.isEmpty())
        return;

    if (m_sourceProbe) {
        m_sourceProbe->disconnect(this);
        if (m_sourceProbe->state() != QProcess::NotRunning)
            m_sourceProbe->kill();
        m_sourceProbe->deleteLater();
        m_sourceProbe = nullptr;
    }

    m_sourceProbe = new QProcess(this);
    connect(m_sourceProbe, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int exitCode, QProcess::ExitStatus exitStatus) {
        if (!m_sourceProbe)
            return;
        const QString output = QString::fromUtf8(m_sourceProbe->readAllStandardOutput());
        m_sourceProbe->deleteLater();
        m_sourceProbe = nullptr;
        if (exitStatus != QProcess::NormalExit || exitCode != 0)
            return;

        QVariantList sources;
        QString currentName;
        QString currentDesc;
        auto flushEntry = [&] {
            if (!currentName.isEmpty() && !currentName.endsWith(QStringLiteral(".monitor"))) {
                QVariantMap entry;
                entry.insert(QStringLiteral("name"), currentName);
                entry.insert(QStringLiteral("description"),
                             currentDesc.isEmpty() ? currentName : currentDesc);
                sources.append(entry);
            }
            currentName.clear();
            currentDesc.clear();
        };

        for (const QString &line : output.split('\n')) {
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith(QStringLiteral("Source #"))) {
                flushEntry();
            } else if (trimmed.startsWith(QStringLiteral("Name:"))) {
                currentName = trimmed.mid(5).trimmed();
            } else if (trimmed.startsWith(QStringLiteral("Description:"))) {
                currentDesc = trimmed.mid(12).trimmed();
            }
        }
        flushEntry();

        m_audioSources = sources;
        emit audioSourcesChanged();
    });

    m_sourceProbe->start(pactl, {QStringLiteral("list"), QStringLiteral("sources")}, QIODevice::ReadOnly);
}

void Backend::setAudioSource(const QString &sourceName) {
    if (!m_voiceFollow) {
        m_voiceFollow = true;
        updateRenderedHtml();
        emit voiceFollowChanged();
        emit wordTrackingChanged();
        emit scrollFactorChanged();
    }
    if (m_voiceFollower->audioSource() == sourceName) {
        saveSettings();
        return;
    }
    clearError();
    m_voiceFollower->setAudioSource(sourceName);
    emit audioSourceChanged();
    saveSettings();
}

void Backend::setMicTestActive(bool active) {
    if (m_micTestActive == active)
        return;
    m_micTestActive = active;
    syncVoiceCapture();
}

void Backend::setScript(const QString &text) {
    if (m_script == text)
        return;
    const bool wasDirty = dirty();
    m_script = text;
    m_aligner.setScript(m_script);
    updateRenderedHtml();
    emit scriptChanged();
    emit wordPositionChanged();
    emit estimatedSecondsChanged();
    if (wasDirty != dirty())
        emit dirtyChanged();
}

void Backend::newScript() {
    pause();
    const bool wasDirty = dirty();
    const bool hadPath = !m_filePath.isEmpty();
    m_script.clear();
    m_savedScript.clear();
    m_filePath.clear();
    m_aligner.setScript(m_script);
    clearError();
    updateRenderedHtml();
    emit scriptChanged();
    emit wordPositionChanged();
    emit estimatedSecondsChanged();
    if (hadPath)
        emit filePathChanged();
    if (wasDirty != dirty())
        emit dirtyChanged();
    emit resetRequested();
}

void Backend::openFile() {
    clearError();
    m_picker->openFile(tr("Open script"));
}

bool Backend::saveFile() {
    clearError();
    if (m_filePath.isEmpty()) {
        saveFileAs();
        return false;
    }
    return saveToPath(m_filePath);
}

void Backend::saveFileAs() {
    clearError();
    const QString suggested = m_filePath.isEmpty() ? QStringLiteral("script.md") : fileName();
    m_picker->saveFile(tr("Save script"), suggested);
}

bool Backend::loadFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        setError(tr("Could not open %1: %2").arg(QFileInfo(path).fileName(), file.errorString()));
        return false;
    }

    pause();
    const bool wasDirty = dirty();
    m_script = QString::fromUtf8(file.readAll());
    m_savedScript = m_script;
    m_filePath = QFileInfo(path).absoluteFilePath();
    m_aligner.setScript(m_script);
    clearError();
    updateRenderedHtml();

    emit scriptChanged();
    emit wordPositionChanged();
    emit estimatedSecondsChanged();
    emit filePathChanged();
    if (wasDirty != dirty())
        emit dirtyChanged();
    emit resetRequested();
    return true;
}

bool Backend::saveToPath(const QString &path) {
    QSaveFile file(path);
    // Refuse to truncate in place when a temporary file cannot be created in
    // the destination folder.
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        setError(tr("Could not save %1: %2").arg(QFileInfo(path).fileName(), file.errorString()));
        return false;
    }

    const QByteArray bytes = m_script.toUtf8();
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        setError(tr("Could not save %1: %2").arg(QFileInfo(path).fileName(), file.errorString()));
        return false;
    }

    const bool wasDirty = dirty();
    const QString absPath = QFileInfo(path).absoluteFilePath();
    const bool pathChanged = (m_filePath != absPath);
    m_filePath = absPath;
    m_savedScript = m_script;
    clearError();

    if (pathChanged)
        emit filePathChanged();
    if (wasDirty != dirty())
        emit dirtyChanged();
    return true;
}

void Backend::clearError() {
    if (m_errorMessage.isEmpty())
        return;
    m_errorMessage.clear();
    emit errorMessageChanged();
}

QString Backend::renderScriptHtml(const QString &script, const QColor &accentColor) {
    const QString accentHex = accentColor.isValid() ? accentColor.name() : QStringLiteral("#FFD60A");
    const QStringList lines = script.split('\n');
    QString html;
    html.reserve(script.size() * 2);

    for (const QString &rawLine : lines) {
        const QString trimmed = rawLine.trimmed();
        if (trimmed.isEmpty()) {
            html += QStringLiteral("<p style=\"margin: 0 0 0.5em 0;\">&nbsp;</p>");
            continue;
        }
        if (trimmed == QStringLiteral("---") || trimmed == QStringLiteral("***")) {
            html += QStringLiteral("<hr/>");
            continue;
        }

        if (trimmed.startsWith(QStringLiteral("### "))) {
            const QString body = formatInlineMarkdown(trimmed.mid(4).toHtmlEscaped(), accentHex);
            html += QStringLiteral("<p style=\"font-size: 108%; font-weight: 600; color: %1; margin: 0.55em 0 0.25em 0;\">%2</p>")
                        .arg(accentHex, body);
        } else if (trimmed.startsWith(QStringLiteral("## "))) {
            const QString body = formatInlineMarkdown(trimmed.mid(3).toHtmlEscaped(), accentHex);
            html += QStringLiteral("<p style=\"font-size: 120%; font-weight: 700; color: %1; margin: 0.65em 0 0.3em 0;\">%2</p>")
                        .arg(accentHex, body);
        } else if (trimmed.startsWith(QStringLiteral("# "))) {
            const QString body = formatInlineMarkdown(trimmed.mid(2).toHtmlEscaped(), accentHex);
            html += QStringLiteral("<p style=\"font-size: 132%; font-weight: 700; color: %1; margin: 0.75em 0 0.35em 0;\">%2</p>")
                        .arg(accentHex, body);
        } else {
            const QString body = formatInlineMarkdown(trimmed.toHtmlEscaped(), accentHex);
            html += QStringLiteral("<p style=\"margin: 0 0 0.55em 0; line-height: 145%;\">%1</p>").arg(body);
        }
    }

    return html;
}

int Backend::countWords(const QString &script) {
    // Exclude square-bracket stage cues like [PAUSE] from spoken word count.
    QString spoken = script;
    static const QRegularExpression cueRe(QStringLiteral("\\[[^\\]]*\\]"));
    spoken.remove(cueRe);
    static const QRegularExpression wordRe(QStringLiteral("[\\p{L}\\p{N}']+"));
    int count = 0;
    for (auto it = wordRe.globalMatch(spoken); it.hasNext(); it.next())
        ++count;
    return count;
}

void Backend::setError(const QString &message) {
    if (m_errorMessage == message)
        return;
    m_errorMessage = message;
    emit errorMessageChanged();
}

void Backend::updateRenderedHtml() {
    const QString next = m_aligner.renderHtml(m_accentColor, m_mutedColor,
                                              m_voiceFollow && m_aligner.currentWordIndex() > 0);
    if (next == m_renderedHtml)
        return;
    m_renderedHtml = next;
    emit renderedHtmlChanged();
}

void Backend::syncVoiceCapture() {
    if ((m_playing && m_voiceFollow) || m_micTestActive)
        m_voiceFollower->start();
    else
        m_voiceFollower->stop();
}

void Backend::applyHyprlandCompactMode(bool compact) {
    if (!hyprlandManaged())
        return;

    const QString hyprctl = QStandardPaths::findExecutable(QStringLiteral("hyprctl"));
    if (hyprctl.isEmpty())
        return;

    if (!compact) {
        if (m_hyprAddress.isEmpty())
            return;
        const QString winRef = QStringLiteral("address:%1").arg(m_hyprAddress);
        if (!m_savedHyprFloating) {
            runHyprctlAsync({QStringLiteral("dispatch"),
                             QStringLiteral("hl.dsp.window.float({ window = \"%1\", action = \"unset\" })").arg(winRef)});
        } else if (m_savedHyprSize.isValid()) {
            const QString batch = QStringLiteral(
                "dispatch hl.dsp.window.resize({ window = \"%1\", x = %2, y = %3 }) ; "
                "dispatch hl.dsp.window.move({ window = \"%1\", x = %4, y = %5 })")
                .arg(winRef)
                .arg(m_savedHyprSize.width())
                .arg(m_savedHyprSize.height())
                .arg(m_savedHyprPos.x())
                .arg(m_savedHyprPos.y());
            runHyprctlAsync({QStringLiteral("--batch"), batch});
        }
        return;
    }

    // Query Hyprland for our own window (matched by PID) so we can float,
    // resize, and place it top-center beneath the webcam.
    auto *clientsProc = new QProcess(this);
    connect(clientsProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, clientsProc, hyprctl](int exitCode, QProcess::ExitStatus exitStatus) {
        const QByteArray raw = clientsProc->readAllStandardOutput();
        clientsProc->deleteLater();
        if (exitStatus != QProcess::NormalExit || exitCode != 0 || !m_compactMode)
            return;

        const qint64 myPid = QCoreApplication::applicationPid();
        const QJsonArray clients = QJsonDocument::fromJson(raw).array();
        QString addr;
        int monitorId = -1;
        for (const QJsonValue &val : clients) {
            const QJsonObject obj = val.toObject();
            if (obj.value(QStringLiteral("pid")).toInteger() == myPid) {
                addr = obj.value(QStringLiteral("address")).toString();
                m_savedHyprFloating = obj.value(QStringLiteral("floating")).toBool();
                const QJsonArray at = obj.value(QStringLiteral("at")).toArray();
                const QJsonArray sz = obj.value(QStringLiteral("size")).toArray();
                if (at.size() == 2)
                    m_savedHyprPos = QPoint(at[0].toInt(), at[1].toInt());
                if (sz.size() == 2)
                    m_savedHyprSize = QSize(sz[0].toInt(), sz[1].toInt());
                monitorId = obj.value(QStringLiteral("monitor")).toInt(-1);
                break;
            }
        }
        if (addr.isEmpty())
            return;
        m_hyprAddress = addr;

        auto *monProc = new QProcess(this);
        connect(monProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [this, monProc, addr, monitorId](int monCode, QProcess::ExitStatus monStatus) {
            const QByteArray monRaw = monProc->readAllStandardOutput();
            monProc->deleteLater();
            if (!m_compactMode)
                return;

            constexpr int kCompactW = 520;
            constexpr int kCompactH = 210;
            int targetX = -1;
            int targetY = -1;

            if (monStatus == QProcess::NormalExit && monCode == 0) {
                const QJsonArray monitors = QJsonDocument::fromJson(monRaw).array();
                for (const QJsonValue &val : monitors) {
                    const QJsonObject mon = val.toObject();
                    if (mon.value(QStringLiteral("id")).toInt(-2) == monitorId) {
                        const double scale = std::max(0.5, mon.value(QStringLiteral("scale")).toDouble(1.0));
                        const int logicalW = static_cast<int>(std::round(mon.value(QStringLiteral("width")).toInt(1920) / scale));
                        const int monX = mon.value(QStringLiteral("x")).toInt(0);
                        const int monY = mon.value(QStringLiteral("y")).toInt(0);
                        const QJsonArray reserved = mon.value(QStringLiteral("reserved")).toArray();
                        const int topReserved = reserved.size() >= 2 ? reserved[1].toInt(0) : 0;
                        targetX = monX + std::max(0, (logicalW - kCompactW) / 2);
                        targetY = monY + topReserved + 2;
                        break;
                    }
                }
            }

            const QString winRef = QStringLiteral("address:%1").arg(addr);
            QString batch = QStringLiteral(
                "dispatch hl.dsp.window.float({ window = \"%1\", action = \"set\" }) ; "
                "dispatch hl.dsp.window.resize({ window = \"%1\", x = %2, y = %3 })")
                .arg(winRef)
                .arg(kCompactW)
                .arg(kCompactH);
            if (targetX >= 0 && targetY >= 0) {
                batch += QStringLiteral(" ; dispatch hl.dsp.window.move({ window = \"%1\", x = %2, y = %3 })")
                             .arg(winRef)
                             .arg(targetX)
                             .arg(targetY);
            }
            batch += QStringLiteral(" ; dispatch hl.dsp.window.alter_zorder({ window = \"%1\", mode = \"top\" })")
                         .arg(winRef);
            runHyprctlAsync({QStringLiteral("--batch"), batch});
        });
        monProc->start(hyprctl, {QStringLiteral("-j"), QStringLiteral("monitors")}, QIODevice::ReadOnly);
    });
    clientsProc->start(hyprctl, {QStringLiteral("-j"), QStringLiteral("clients")}, QIODevice::ReadOnly);
}

void Backend::runHyprctlAsync(const QStringList &args) {
    const QString hyprctl = QStandardPaths::findExecutable(QStringLiteral("hyprctl"));
    if (hyprctl.isEmpty())
        return;
    auto *proc = new QProcess(this);
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            proc, &QObject::deleteLater);
    proc->start(hyprctl, args, QIODevice::ReadOnly);
}

void Backend::loadSettings() {
    std::unique_ptr<QSettings> settings = m_settingsPath.isEmpty()
                                              ? std::make_unique<QSettings>(QStringLiteral("omarchy"), QStringLiteral("omacue"))
                                              : std::make_unique<QSettings>(m_settingsPath, QSettings::IniFormat);
    m_wpm = std::clamp(settings->value(QStringLiteral("wpm"), m_wpm).toInt(), kMinWpm, kMaxWpm);
    m_fontSize = std::clamp(settings->value(QStringLiteral("fontSize"), m_fontSize).toInt(), kMinFontSize, kMaxFontSize);
    m_marginLevel = std::clamp(settings->value(QStringLiteral("marginLevel"), m_marginLevel).toInt(), 0, 2);
    m_voiceFollow = settings->value(QStringLiteral("voiceFollow"), m_voiceFollow).toBool();
    m_showGuide = settings->value(QStringLiteral("showGuide"), m_showGuide).toBool();
    m_voiceFollower->setSensitivity(settings->value(QStringLiteral("sensitivity"), 0.65).toDouble());
    m_voiceFollower->setAudioSource(settings->value(QStringLiteral("audioSource"), QString()).toString());
}

void Backend::saveSettings() const {
    std::unique_ptr<QSettings> settings = m_settingsPath.isEmpty()
                                              ? std::make_unique<QSettings>(QStringLiteral("omarchy"), QStringLiteral("omacue"))
                                              : std::make_unique<QSettings>(m_settingsPath, QSettings::IniFormat);
    settings->setValue(QStringLiteral("wpm"), m_wpm);
    settings->setValue(QStringLiteral("fontSize"), m_fontSize);
    settings->setValue(QStringLiteral("marginLevel"), m_marginLevel);
    settings->setValue(QStringLiteral("voiceFollow"), m_voiceFollow);
    settings->setValue(QStringLiteral("showGuide"), m_showGuide);
    settings->setValue(QStringLiteral("sensitivity"), m_voiceFollower->sensitivity());
    settings->setValue(QStringLiteral("audioSource"), m_voiceFollower->audioSource());
}
