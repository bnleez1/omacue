#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

// Listens to a microphone asynchronously via parec, detects speech vs pauses,
// estimates real-time spoken pace (WPM) from syllable-nucleus onsets, and
// outputs a dynamic scrollFactor so Cue advances at the speaker's actual pace
// and pauses whenever they stop talking.
class VoiceFollower : public QObject {
    Q_OBJECT

public:
    explicit VoiceFollower(QObject *parent = nullptr);
    ~VoiceFollower() override;

    bool active() const { return m_active; }
    bool speaking() const { return m_speaking; }
    bool sttAvailable() const;
    bool sttReady() const { return m_sttReady; }
    double audioLevel() const { return m_audioLevel; }
    double scrollFactor() const { return m_scrollFactor; }
    int liveWpm() const { return m_liveWpm; }
    int targetWpm() const { return m_targetWpm; }
    double sensitivity() const { return m_sensitivity; }
    QString audioSource() const { return m_audioSource; }

    void setSensitivity(double value);
    void setTargetWpm(int wpm);
    void setAudioSource(const QString &sourceName);
    void setCaptureCommand(const QString &program, const QStringList &arguments);

    void start();
    void stop();

    // Feeds raw 16-bit signed little-endian mono PCM at 16 kHz. Exposed for
    // deterministic unit tests without requiring a live microphone.
    void processPcm(const QByteArray &pcm);

signals:
    void activeChanged();
    void speakingChanged();
    void sttReadyChanged();
    void audioLevelChanged();
    void scrollFactorChanged();
    void liveWpmChanged();
    void sensitivityChanged();
    void transcriptReceived(const QString &text, bool isFinal);
    void errorOccurred(const QString &message);

private slots:
    void handleReadyRead();
    void handleSttReadyRead();
    void handleProcessError(QProcess::ProcessError error);
    void handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

private:
    void startStt();
    void stopStt();
    QString sttPythonPath() const;
    QString sttScriptPath() const;
    QString sttModelPath() const;
    void analyzeFrame(const int16_t *samples, int count);
    void updateLivePaceFromSyllables();
    void resetMetrics();

    QProcess *m_process = nullptr;
    QProcess *m_sttProcess = nullptr;
    QByteArray m_sttStdoutBuffer;
    bool m_sttReady = false;
    QTimer m_noAudioTimer;
    bool m_receivedAudio = false;

    QString m_program = QStringLiteral("parec");
    QStringList m_arguments = {
        QStringLiteral("--raw"),
        QStringLiteral("--rate=16000"),
        QStringLiteral("--channels=1"),
        QStringLiteral("--format=s16le"),
        QStringLiteral("--latency-msec=40")
    };
    QString m_audioSource;

    QByteArray m_buffer;
    bool m_active = false;
    bool m_stopping = false;
    bool m_speaking = false;
    double m_audioLevel = 0.0;
    double m_scrollFactor = 0.0;
    double m_sensitivity = 0.65;
    int m_targetWpm = 140;
    int m_liveWpm = 0;

    // Speech envelope & syllable-rate state.
    double m_prevSample = 0.0;
    double m_prevHighPass = 0.0;
    double m_noiseFloor = 0.002;
    double m_fastEnv = 0.0;
    double m_slowEnv = 0.0;
    double m_peakEnv = 0.0;
    bool m_inSyllablePeak = false;
    int m_hangoverMs = 0;
    qint64 m_streamMs = 0;
    qint64 m_lastSyllableMs = -1000;
    double m_smoothedWpm = 140.0;
    QVector<qint64> m_syllableTimesMs;
};
