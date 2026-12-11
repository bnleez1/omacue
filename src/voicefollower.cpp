#include "voicefollower.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

constexpr int kFrameSamples = 320; // 20 ms at 16 kHz
constexpr int kFrameBytes = kFrameSamples * static_cast<int>(sizeof(int16_t));
constexpr int kFrameMs = 20;
constexpr int kHangoverMs = 380;
constexpr int kMinSyllableGapMs = 110;
constexpr int kSyllableWindowMs = 2500;
constexpr double kSyllablesPerWord = 1.55;
constexpr double kMinSpokenWpm = 60.0;
constexpr double kMaxSpokenWpm = 260.0;

} // namespace

VoiceFollower::VoiceFollower(QObject *parent) : QObject(parent) {
    m_noAudioTimer.setSingleShot(true);
    m_noAudioTimer.setInterval(2500);
    connect(&m_noAudioTimer, &QTimer::timeout, this, [this] {
        if (m_active && !m_receivedAudio) {
            stop();
            emit errorOccurred(tr("No audio received from the selected microphone. Choose another input in Mic settings."));
        }
    });
}

VoiceFollower::~VoiceFollower() {
    stop();
}

void VoiceFollower::setSensitivity(double value) {
    const double clamped = std::clamp(value, 0.1, 0.9);
    if (qFuzzyCompare(m_sensitivity, clamped))
        return;
    m_sensitivity = clamped;
    emit sensitivityChanged();
}

void VoiceFollower::setTargetWpm(int wpm) {
    m_targetWpm = std::clamp(wpm, 60, 260);
    if (!m_speaking)
        m_smoothedWpm = static_cast<double>(m_targetWpm);
}

void VoiceFollower::setAudioSource(const QString &sourceName) {
    if (m_audioSource == sourceName)
        return;
    m_audioSource = sourceName;
    if (m_active) {
        stop();
        start();
    }
}

void VoiceFollower::setCaptureCommand(const QString &program, const QStringList &arguments) {
    m_program = program;
    m_arguments = arguments;
}

QString VoiceFollower::sttPythonPath() const {
    return QDir::homePath() + QStringLiteral("/.local/share/omacue/stt/venv/bin/python");
}

QString VoiceFollower::sttModelPath() const {
    return QDir::homePath() + QStringLiteral("/.local/share/omacue/stt/model");
}

QString VoiceFollower::sttScriptPath() const {
    const QString installed = QDir::homePath() + QStringLiteral("/.local/share/omacue/omacue-stt");
    if (QFileInfo::exists(installed))
        return installed;
    const QString systemInstalled = QStringLiteral("/usr/share/omacue/omacue-stt");
    if (QFileInfo::exists(systemInstalled))
        return systemInstalled;
    const QString beside = QCoreApplication::applicationDirPath() + QStringLiteral("/../share/omacue-stt");
    if (QFileInfo::exists(beside))
        return QFileInfo(beside).canonicalFilePath();
    return installed;
}

bool VoiceFollower::sttAvailable() const {
    return QFileInfo(sttPythonPath()).isExecutable()
           && QFileInfo::exists(sttScriptPath())
           && QFileInfo(sttModelPath()).isDir();
}

void VoiceFollower::startStt() {
    stopStt();
    if (!sttAvailable())
        return;

    m_sttStdoutBuffer.clear();
    m_sttProcess = new QProcess(this);
    connect(m_sttProcess, &QProcess::readyReadStandardOutput, this, &VoiceFollower::handleSttReadyRead);
    connect(m_sttProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int, QProcess::ExitStatus) {
        if (m_sttReady) {
            m_sttReady = false;
            emit sttReadyChanged();
        }
    });
    m_sttProcess->start(sttPythonPath(), {sttScriptPath(), sttModelPath()}, QIODevice::ReadWrite);
}

void VoiceFollower::stopStt() {
    if (m_sttProcess) {
        m_sttProcess->disconnect(this);
        if (m_sttProcess->state() != QProcess::NotRunning) {
            m_sttProcess->closeWriteChannel();
            if (!m_sttProcess->waitForFinished(150)) {
                m_sttProcess->terminate();
                if (!m_sttProcess->waitForFinished(150)) {
                    m_sttProcess->kill();
                    m_sttProcess->waitForFinished(150);
                }
            }
        }
        m_sttProcess->deleteLater();
        m_sttProcess = nullptr;
    }
    m_sttStdoutBuffer.clear();
    if (m_sttReady) {
        m_sttReady = false;
        emit sttReadyChanged();
    }
}

void VoiceFollower::handleSttReadyRead() {
    if (!m_sttProcess)
        return;
    m_sttStdoutBuffer.append(m_sttProcess->readAllStandardOutput());
    while (true) {
        const qsizetype nl = m_sttStdoutBuffer.indexOf('\n');
        if (nl < 0)
            break;
        const QByteArray line = m_sttStdoutBuffer.left(nl).trimmed();
        m_sttStdoutBuffer.remove(0, nl + 1);
        if (line.isEmpty())
            continue;
        const QJsonObject obj = QJsonDocument::fromJson(line).object();
        if (obj.value(QStringLiteral("ready")).toBool()) {
            if (!m_sttReady) {
                m_sttReady = true;
                emit sttReadyChanged();
            }
        } else if (obj.contains(QStringLiteral("final"))) {
            const QString text = obj.value(QStringLiteral("final")).toString();
            if (!text.isEmpty())
                emit transcriptReceived(text, true);
        } else if (obj.contains(QStringLiteral("partial"))) {
            const QString text = obj.value(QStringLiteral("partial")).toString();
            if (!text.isEmpty())
                emit transcriptReceived(text, false);
        }
    }
}

void VoiceFollower::start() {
    if (m_active)
        return;

    const QString executable = m_program.contains('/')
                                   ? (QFileInfo(m_program).isExecutable() ? m_program : QString())
                                   : QStandardPaths::findExecutable(m_program);
    if (executable.isEmpty()) {
        emit errorOccurred(tr("Microphone capture requires %1 (pipewire-pulse).").arg(m_program));
        return;
    }

    m_buffer.clear();
    m_receivedAudio = false;
    m_prevSample = 0.0;
    m_prevHighPass = 0.0;
    m_noiseFloor = 0.002;
    m_fastEnv = 0.0;
    m_slowEnv = 0.0;
    m_peakEnv = 0.0;
    m_inSyllablePeak = false;
    m_hangoverMs = 0;
    m_streamMs = 0;
    m_lastSyllableMs = -1000;
    m_smoothedWpm = static_cast<double>(m_targetWpm);
    m_syllableTimesMs.clear();
    m_stopping = false;

    m_process = new QProcess(this);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &VoiceFollower::handleReadyRead);
    connect(m_process, &QProcess::errorOccurred, this, &VoiceFollower::handleProcessError);
    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &VoiceFollower::handleProcessFinished);

    QStringList args = m_arguments;
    if (!m_audioSource.isEmpty() && m_program == QStringLiteral("parec"))
        args << QStringLiteral("-d") << m_audioSource;

    m_active = true;
    emit activeChanged();

    startStt();
    m_process->start(executable, args, QIODevice::ReadOnly);
    m_noAudioTimer.start();
}

void VoiceFollower::stop() {
    m_stopping = true;
    m_noAudioTimer.stop();
    stopStt();
    if (m_process) {
        m_process->disconnect(this);
        if (m_process->state() != QProcess::NotRunning) {
            m_process->terminate();
            if (!m_process->waitForFinished(150)) {
                m_process->kill();
                m_process->waitForFinished(150);
            }
        }
        m_process->deleteLater();
        m_process = nullptr;
    }
    m_buffer.clear();

    if (m_active) {
        m_active = false;
        emit activeChanged();
    }
    resetMetrics();
    m_stopping = false;
}

void VoiceFollower::processPcm(const QByteArray &pcm) {
    if (pcm.isEmpty())
        return;

    if (!m_receivedAudio) {
        m_receivedAudio = true;
        m_noAudioTimer.stop();
    }

    if (m_sttProcess && m_sttProcess->state() == QProcess::Running)
        m_sttProcess->write(pcm);

    m_buffer.append(pcm);
    while (m_buffer.size() >= kFrameBytes) {
        const auto *samples = reinterpret_cast<const int16_t *>(m_buffer.constData());
        analyzeFrame(samples, kFrameSamples);
        m_buffer.remove(0, kFrameBytes);
    }
}

void VoiceFollower::handleReadyRead() {
    if (!m_process)
        return;
    processPcm(m_process->readAllStandardOutput());
}

void VoiceFollower::handleProcessError(QProcess::ProcessError) {
    if (m_stopping || !m_process)
        return;
    const QString detail = m_process->errorString();
    stop();
    emit errorOccurred(tr("Microphone error: %1").arg(detail));
}

void VoiceFollower::handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    if (m_stopping || !m_process)
        return;
    const QString stderrText = QString::fromUtf8(m_process->readAllStandardError()).trimmed();
    stop();
    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        const QString reason = stderrText.isEmpty()
                                   ? tr("Microphone capture stopped unexpectedly.")
                                   : tr("Microphone error: %1").arg(stderrText);
        emit errorOccurred(reason);
    }
}

void VoiceFollower::analyzeFrame(const int16_t *samples, int count) {
    // Simple 1st-order high-pass (~150 Hz at 16 kHz) rejects desk thumps and rumble.
    double sumSquares = 0.0;
    for (int i = 0; i < count; ++i) {
        const double x = static_cast<double>(samples[i]) / 32768.0;
        const double hp = 0.94 * (m_prevHighPass + x - m_prevSample);
        m_prevSample = x;
        m_prevHighPass = hp;
        sumSquares += hp * hp;
    }
    const double rms = std::sqrt(sumSquares / static_cast<double>(count));
    m_streamMs += kFrameMs;

    // Logarithmic sensitivity curve: handles both quiet studio XLR mics and webcams.
    const double baseThreshold = 0.002 * std::pow(20.0, 1.0 - m_sensitivity);
    const double threshold = std::max(baseThreshold, m_noiseFloor * 2.4);

    if (rms < threshold * 1.15) {
        m_noiseFloor = std::clamp(m_noiseFloor * 0.96 + rms * 0.04, 0.0005, 0.03);
    }

    // Track fast (~40 ms) and slow (~240 ms) speech energy envelopes for syllable onsets.
    m_fastEnv = m_fastEnv * 0.50 + rms * 0.50;
    m_slowEnv = m_slowEnv * 0.92 + rms * 0.08;

    const double targetLevel = std::clamp(rms * 10.0, 0.0, 1.0);
    const double levelAlpha = targetLevel > m_audioLevel ? 0.45 : 0.22;
    const double nextLevel = m_audioLevel + (targetLevel - m_audioLevel) * levelAlpha;

    bool nextSpeaking = m_speaking;
    double nextFactor = m_scrollFactor;
    int nextLiveWpm = m_liveWpm;

    if (rms >= threshold) {
        m_hangoverMs = kHangoverMs;
        nextSpeaking = true;

        // Syllable nucleus detection: rising peak above local slow envelope with dip hysteresis.
        if (!m_inSyllablePeak && m_fastEnv > std::max(threshold, m_slowEnv * 1.18)
            && (m_streamMs - m_lastSyllableMs) >= kMinSyllableGapMs) {
            m_inSyllablePeak = true;
            m_peakEnv = m_fastEnv;
            m_lastSyllableMs = m_streamMs;
            m_syllableTimesMs.append(m_streamMs);
            updateLivePaceFromSyllables();
        } else if (m_inSyllablePeak) {
            if (m_fastEnv > m_peakEnv)
                m_peakEnv = m_fastEnv;
            else if (m_fastEnv < m_peakEnv * 0.78)
                m_inSyllablePeak = false;
        }

        const double targetPaceFactor = std::clamp(m_smoothedWpm / std::max(60, m_targetWpm), 0.45, 1.85);
        nextFactor = m_scrollFactor + (targetPaceFactor - m_scrollFactor) * 0.35;
        nextLiveWpm = static_cast<int>(std::round(m_smoothedWpm));
    } else if (m_hangoverMs > 0) {
        m_hangoverMs = std::max(0, m_hangoverMs - kFrameMs);
        m_inSyllablePeak = false;
        nextSpeaking = true;
        const double targetPaceFactor = std::clamp(m_smoothedWpm / std::max(60, m_targetWpm), 0.45, 1.85);
        nextFactor = m_scrollFactor + (targetPaceFactor - m_scrollFactor) * 0.20;
        nextLiveWpm = static_cast<int>(std::round(m_smoothedWpm));
    } else {
        m_inSyllablePeak = false;
        nextSpeaking = false;
        nextFactor = std::max(0.0, m_scrollFactor - 0.14);
        nextLiveWpm = 0;
        // Drop stale syllable timestamps after a pause so resuming measures fresh pace.
        if (!m_syllableTimesMs.isEmpty() && (m_streamMs - m_syllableTimesMs.constLast()) > kSyllableWindowMs)
            m_syllableTimesMs.clear();
    }

    if (std::abs(nextLevel - m_audioLevel) > 0.005) {
        m_audioLevel = nextLevel;
        emit audioLevelChanged();
    }
    if (nextSpeaking != m_speaking) {
        m_speaking = nextSpeaking;
        emit speakingChanged();
    }
    if (std::abs(nextFactor - m_scrollFactor) > 0.005 || (nextFactor == 0.0 && m_scrollFactor != 0.0)) {
        m_scrollFactor = nextFactor;
        emit scrollFactorChanged();
    }
    if (nextLiveWpm != m_liveWpm) {
        m_liveWpm = nextLiveWpm;
        emit liveWpmChanged();
    }
}

void VoiceFollower::updateLivePaceFromSyllables() {
    while (m_syllableTimesMs.size() > 1 && (m_streamMs - m_syllableTimesMs.constFirst()) > kSyllableWindowMs)
        m_syllableTimesMs.removeFirst();

    if (m_syllableTimesMs.size() < 2)
        return;

    // Average inter-syllable intervals within natural speech bounds (110..850 ms).
    double intervalSumSec = 0.0;
    int validIntervals = 0;
    for (int i = 1; i < m_syllableTimesMs.size(); ++i) {
        const double dtSec = static_cast<double>(m_syllableTimesMs[i] - m_syllableTimesMs[i - 1]) / 1000.0;
        if (dtSec >= 0.11 && dtSec <= 0.85) {
            intervalSumSec += dtSec;
            ++validIntervals;
        }
    }
    if (validIntervals == 0)
        return;

    const double meanIntervalSec = intervalSumSec / static_cast<double>(validIntervals);
    const double syllablesPerSec = 1.0 / meanIntervalSec;
    const double instantWpm = std::clamp(syllablesPerSec * 60.0 / kSyllablesPerWord, kMinSpokenWpm, kMaxSpokenWpm);
    m_smoothedWpm = m_smoothedWpm * 0.72 + instantWpm * 0.28;
}

void VoiceFollower::resetMetrics() {
    m_hangoverMs = 0;
    m_syllableTimesMs.clear();
    if (m_speaking) {
        m_speaking = false;
        emit speakingChanged();
    }
    if (m_audioLevel != 0.0) {
        m_audioLevel = 0.0;
        emit audioLevelChanged();
    }
    if (m_scrollFactor != 0.0) {
        m_scrollFactor = 0.0;
        emit scrollFactorChanged();
    }
    if (m_liveWpm != 0) {
        m_liveWpm = 0;
        emit liveWpmChanged();
    }
}
