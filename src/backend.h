#pragma once

#include "scriptaligner.h"

#include <QColor>
#include <QObject>
#include <QPoint>
#include <QProcess>
#include <QSize>
#include <QString>
#include <QVariantList>

class FilePicker;
class VoiceFollower;

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString script READ script NOTIFY scriptChanged)
    Q_PROPERTY(QString renderedHtml READ renderedHtml NOTIFY renderedHtmlChanged)
    Q_PROPERTY(QString filePath READ filePath NOTIFY filePathChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY filePathChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY dirtyChanged)
    Q_PROPERTY(int wordCount READ wordCount NOTIFY scriptChanged)
    Q_PROPERTY(int currentWordIndex READ currentWordIndex NOTIFY wordPositionChanged)
    Q_PROPERTY(int currentCharOffset READ currentCharOffset NOTIFY wordPositionChanged)
    Q_PROPERTY(bool wordTrackingActive READ wordTrackingActive NOTIFY wordTrackingChanged)
    Q_PROPERTY(bool sttReady READ sttReady NOTIFY sttReadyChanged)
    Q_PROPERTY(int estimatedSeconds READ estimatedSeconds NOTIFY estimatedSecondsChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(bool voiceFollow READ voiceFollow NOTIFY voiceFollowChanged)
    Q_PROPERTY(bool speaking READ speaking NOTIFY speakingChanged)
    Q_PROPERTY(double audioLevel READ audioLevel NOTIFY audioLevelChanged)
    Q_PROPERTY(double scrollFactor READ scrollFactor NOTIFY scrollFactorChanged)
    Q_PROPERTY(int liveWpm READ liveWpm NOTIFY liveWpmChanged)
    Q_PROPERTY(int wpm READ wpm NOTIFY wpmChanged)
    Q_PROPERTY(int fontSize READ fontSize NOTIFY fontSizeChanged)
    Q_PROPERTY(int marginLevel READ marginLevel NOTIFY marginLevelChanged)
    Q_PROPERTY(bool showGuide READ showGuide NOTIFY showGuideChanged)
    Q_PROPERTY(bool compactMode READ compactMode NOTIFY compactModeChanged)
    Q_PROPERTY(bool hyprlandManaged READ hyprlandManaged CONSTANT)
    Q_PROPERTY(double sensitivity READ sensitivity NOTIFY sensitivityChanged)
    Q_PROPERTY(QString audioSource READ audioSource NOTIFY audioSourceChanged)
    Q_PROPERTY(QVariantList audioSources READ audioSources NOTIFY audioSourcesChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    explicit Backend(FilePicker *picker = nullptr, const QString &settingsPath = QString(),
                     QObject *parent = nullptr);
    ~Backend() override;

    QString script() const { return m_script; }
    QString renderedHtml() const { return m_renderedHtml; }
    QString filePath() const { return m_filePath; }
    QString fileName() const;
    bool dirty() const { return m_script != m_savedScript; }
    int wordCount() const { return m_aligner.wordCount(); }
    int currentWordIndex() const { return m_aligner.currentWordIndex(); }
    int currentCharOffset() const { return m_aligner.currentCharOffset(); }
    bool wordTrackingActive() const;
    bool sttReady() const;
    int estimatedSeconds() const;
    bool playing() const { return m_playing; }
    bool voiceFollow() const { return m_voiceFollow; }
    bool speaking() const;
    double audioLevel() const;
    double scrollFactor() const;
    int liveWpm() const;
    int wpm() const { return m_wpm; }
    int fontSize() const { return m_fontSize; }
    int marginLevel() const { return m_marginLevel; }
    bool showGuide() const { return m_showGuide; }
    bool compactMode() const { return m_compactMode; }
    bool hyprlandManaged() const;
    double sensitivity() const;
    QString audioSource() const;
    QVariantList audioSources() const { return m_audioSources; }
    QString errorMessage() const { return m_errorMessage; }

    VoiceFollower *voiceFollower() const { return m_voiceFollower; }

    void setAccentColor(const QColor &color);
    void setMutedColor(const QColor &color);

    Q_INVOKABLE void feedTranscript(const QString &text, bool isFinal);

    Q_INVOKABLE void togglePlay();
    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void reset();

    Q_INVOKABLE void toggleVoiceFollow();
    Q_INVOKABLE void toggleGuide();
    Q_INVOKABLE void toggleCompactMode();
    Q_INVOKABLE void cycleMargins();

    Q_INVOKABLE void increaseWpm();
    Q_INVOKABLE void decreaseWpm();
    Q_INVOKABLE void increaseFontSize();
    Q_INVOKABLE void decreaseFontSize();
    Q_INVOKABLE void increaseSensitivity();
    Q_INVOKABLE void decreaseSensitivity();
    Q_INVOKABLE void setSensitivity(double value);
    Q_INVOKABLE void refreshAudioSources();
    Q_INVOKABLE void setAudioSource(const QString &sourceName);
    Q_INVOKABLE void setMicTestActive(bool active);

    Q_INVOKABLE void setScript(const QString &text);
    Q_INVOKABLE void newScript();
    Q_INVOKABLE void openFile();
    Q_INVOKABLE bool saveFile();
    Q_INVOKABLE void saveFileAs();
    Q_INVOKABLE bool loadFile(const QString &path);
    Q_INVOKABLE bool saveToPath(const QString &path);
    Q_INVOKABLE void clearError();

    static QString renderScriptHtml(const QString &script, const QColor &accentColor);
    static int countWords(const QString &script);

signals:
    void scriptChanged();
    void renderedHtmlChanged();
    void filePathChanged();
    void dirtyChanged();
    void wordPositionChanged();
    void wordTrackingChanged();
    void sttReadyChanged();
    void estimatedSecondsChanged();
    void playingChanged();
    void voiceFollowChanged();
    void speakingChanged();
    void audioLevelChanged();
    void scrollFactorChanged();
    void liveWpmChanged();
    void wpmChanged();
    void fontSizeChanged();
    void marginLevelChanged();
    void showGuideChanged();
    void compactModeChanged();
    void sensitivityChanged();
    void audioSourceChanged();
    void audioSourcesChanged();
    void errorMessageChanged();
    void resetRequested();

private:
    void setError(const QString &message);
    void updateRenderedHtml();
    void syncVoiceCapture();
    void applyHyprlandCompactMode(bool compact);
    void runHyprctlAsync(const QStringList &args);
    void loadSettings();
    void saveSettings() const;

    FilePicker *m_picker = nullptr;
    VoiceFollower *m_voiceFollower = nullptr;
    QProcess *m_sourceProbe = nullptr;
    QString m_settingsPath;
    QColor m_accentColor = QColor(QStringLiteral("#FFD60A"));
    QColor m_mutedColor = QColor(QStringLiteral("#787878"));

    QString m_hyprAddress;
    bool m_savedHyprFloating = false;
    QPoint m_savedHyprPos;
    QSize m_savedHyprSize;

    ScriptAligner m_aligner;
    QString m_script;
    QString m_savedScript;
    QString m_renderedHtml;
    QString m_filePath;

    bool m_playing = false;
    bool m_micTestActive = false;
    bool m_voiceFollow = true;
    int m_wpm = 140;
    int m_fontSize = 42;
    int m_marginLevel = 1;
    bool m_showGuide = true;
    bool m_compactMode = false;
    QVariantList m_audioSources;
    QString m_errorMessage;
};
