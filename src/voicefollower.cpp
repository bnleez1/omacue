#include "voicefollower.h"

#include <QFileInfo>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

constexpr int kFrameSamples = 320; // 20 ms at 16 kHz
constexpr int kFrameBytes = kFrameSamples * static_cast<int>(sizeof(int16_t));
constexpr int kFrameMs = 20;
constexpr int kHangoverMs = 560;

} // namespace

VoiceFollower::VoiceFollower(QObject *parent) : QObject(parent) {}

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

void VoiceFollower::setCaptureCommand(const QString &program, const QStringList &arguments) {
    m_program = program;
    m_arguments = arguments;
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
    m_noiseFloor = 0.004;
    m_hangoverMs = 0;
    m_stopping = false;

    m_process = new QProcess(this);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &VoiceFollower::handleReadyRead);
    connect(m_process, &QProcess::errorOccurred, this, &VoiceFollower::handleProcessError);
    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &VoiceFollower::handleProcessFinished);

    m_active = true;
    emit activeChanged();

    m_process->start(executable, m_arguments, QIODevice::ReadOnly);
}

void VoiceFollower::stop() {
    m_stopping = true;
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
    double sumSquares = 0.0;
    for (int i = 0; i < count; ++i) {
        const double normalized = static_cast<double>(samples[i]) / 32768.0;
        sumSquares += normalized * normalized;
    }
    const double rms = std::sqrt(sumSquares / static_cast<double>(count));

    const double baseThreshold = 0.006 + (1.0 - m_sensitivity) * 0.045;
    const double threshold = std::max(baseThreshold, m_noiseFloor * 2.2);

    if (rms < threshold * 1.1) {
        m_noiseFloor = std::clamp(m_noiseFloor * 0.97 + rms * 0.03, 0.001, 0.04);
    }

    const double targetLevel = std::clamp(rms * 6.5, 0.0, 1.0);
    const double levelAlpha = targetLevel > m_audioLevel ? 0.45 : 0.20;
    const double nextLevel = m_audioLevel + (targetLevel - m_audioLevel) * levelAlpha;

    bool nextSpeaking = m_speaking;
    double nextFactor = m_scrollFactor;

    if (rms >= threshold) {
        m_hangoverMs = kHangoverMs;
        nextSpeaking = true;
        nextFactor = std::min(1.0, m_scrollFactor + 0.35);
    } else if (m_hangoverMs > 0) {
        m_hangoverMs = std::max(0, m_hangoverMs - kFrameMs);
        nextSpeaking = true;
        nextFactor = std::min(1.0, m_scrollFactor + 0.20);
    } else {
        nextSpeaking = false;
        nextFactor = std::max(0.0, m_scrollFactor - 0.12);
    }

    if (std::abs(nextLevel - m_audioLevel) > 0.005) {
        m_audioLevel = nextLevel;
        emit audioLevelChanged();
    }
    if (nextSpeaking != m_speaking) {
        m_speaking = nextSpeaking;
        emit speakingChanged();
    }
    if (std::abs(nextFactor - m_scrollFactor) > 0.005 || (nextFactor == 0.0 && m_scrollFactor != 0.0)
        || (nextFactor == 1.0 && m_scrollFactor != 1.0)) {
        m_scrollFactor = nextFactor;
        emit scrollFactorChanged();
    }
}

void VoiceFollower::resetMetrics() {
    m_hangoverMs = 0;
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
}
