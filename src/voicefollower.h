#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>

// Listens to the default microphone asynchronously via parec and derives
// speaking state, a smoothed audio level, and a 0..1 scroll speed multiplier
// that follows speech and eases to a halt during pauses.
class VoiceFollower : public QObject {
    Q_OBJECT

public:
    explicit VoiceFollower(QObject *parent = nullptr);
    ~VoiceFollower() override;

    bool active() const { return m_active; }
    bool speaking() const { return m_speaking; }
    double audioLevel() const { return m_audioLevel; }
    double scrollFactor() const { return m_scrollFactor; }
    double sensitivity() const { return m_sensitivity; }

    void setSensitivity(double value);
    void setCaptureCommand(const QString &program, const QStringList &arguments);

    void start();
    void stop();

    // Feeds raw 16-bit signed little-endian mono PCM at 16 kHz. Exposed for
    // deterministic unit tests without requiring a live microphone.
    void processPcm(const QByteArray &pcm);

signals:
    void activeChanged();
    void speakingChanged();
    void audioLevelChanged();
    void scrollFactorChanged();
    void sensitivityChanged();
    void errorOccurred(const QString &message);

private slots:
    void handleReadyRead();
    void handleProcessError(QProcess::ProcessError error);
    void handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

private:
    void analyzeFrame(const int16_t *samples, int count);
    void resetMetrics();

    QProcess *m_process = nullptr;
    QString m_program = QStringLiteral("parec");
    QStringList m_arguments = {
        QStringLiteral("--raw"),
        QStringLiteral("--rate=16000"),
        QStringLiteral("--channels=1"),
        QStringLiteral("--format=s16le"),
        QStringLiteral("--latency-msec=40")
    };

    QByteArray m_buffer;
    bool m_active = false;
    bool m_stopping = false;
    bool m_speaking = false;
    double m_audioLevel = 0.0;
    double m_scrollFactor = 0.0;
    double m_sensitivity = 0.5;
    double m_noiseFloor = 0.004;
    int m_hangoverMs = 0;
};
