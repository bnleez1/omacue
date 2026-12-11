#include "backend.h"

#include "portalfilepicker.h"
#include "voicefollower.h"

#include <QFile>
#include <QFileInfo>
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
        "# Welcome to Cue\n"
        "\n"
        "Press Space to start prompting. With Voice Follow enabled, Cue listens to your microphone and scrolls smoothly as you speak — then pauses automatically when you pause.\n"
        "\n"
        "[PAUSE — TAKE A BREATH]\n"
        "\n"
        "## Keep your eyes on the lens\n"
        "\n"
        "Press C to switch into compact webcam mode and place this window right beneath your camera. Use the reading guide line to keep your gaze steady and natural.\n"
        "\n"
        "## Quick controls\n"
        "\n"
        "Use + and - to tune your target pace, E to edit this script, O to open a Markdown or text file, and ? anytime to see every keyboard shortcut.\n");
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
    m_wordCount = countWords(m_script);
    updateRenderedHtml();

    connect(m_voiceFollower, &VoiceFollower::speakingChanged, this, &Backend::speakingChanged);
    connect(m_voiceFollower, &VoiceFollower::audioLevelChanged, this, &Backend::audioLevelChanged);
    connect(m_voiceFollower, &VoiceFollower::scrollFactorChanged, this, &Backend::scrollFactorChanged);
    connect(m_voiceFollower, &VoiceFollower::liveWpmChanged, this, &Backend::liveWpmChanged);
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

int Backend::estimatedSeconds() const {
    if (m_wordCount <= 0 || m_wpm <= 0)
        return 0;
    return std::max(1, static_cast<int>(std::round(static_cast<double>(m_wordCount) * 60.0 / m_wpm)));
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

void Backend::setAccentColor(const QColor &color) {
    if (!color.isValid() || m_accentColor == color)
        return;
    m_accentColor = color;
    updateRenderedHtml();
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
    emit resetRequested();
}

void Backend::toggleVoiceFollow() {
    m_voiceFollow = !m_voiceFollow;
    emit voiceFollowChanged();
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
    if (m_voiceFollower->audioSource() == sourceName)
        return;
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
    m_wordCount = countWords(m_script);
    updateRenderedHtml();
    emit scriptChanged();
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
    m_wordCount = 0;
    clearError();
    updateRenderedHtml();
    emit scriptChanged();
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
    m_wordCount = countWords(m_script);
    clearError();
    updateRenderedHtml();

    emit scriptChanged();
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
    const QString next = renderScriptHtml(m_script, m_accentColor);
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

void Backend::loadSettings() {
    std::unique_ptr<QSettings> settings = m_settingsPath.isEmpty()
                                              ? std::make_unique<QSettings>(QStringLiteral("omarchy"), QStringLiteral("cue"))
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
                                              ? std::make_unique<QSettings>(QStringLiteral("omarchy"), QStringLiteral("cue"))
                                              : std::make_unique<QSettings>(m_settingsPath, QSettings::IniFormat);
    settings->setValue(QStringLiteral("wpm"), m_wpm);
    settings->setValue(QStringLiteral("fontSize"), m_fontSize);
    settings->setValue(QStringLiteral("marginLevel"), m_marginLevel);
    settings->setValue(QStringLiteral("voiceFollow"), m_voiceFollow);
    settings->setValue(QStringLiteral("showGuide"), m_showGuide);
    settings->setValue(QStringLiteral("sensitivity"), m_voiceFollower->sensitivity());
    settings->setValue(QStringLiteral("audioSource"), m_voiceFollower->audioSource());
}
