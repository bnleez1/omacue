#pragma once

#include <QColor>
#include <QString>
#include <QStringList>
#include <QVector>

// Tokenizes a Markdown/plain script into spoken words, tracks the speaker's
// current word index from streaming speech-to-text transcripts, and renders
// rich HTML with spoken words subtly dimmed and exact QTextDocument character
// offsets for pixel-accurate scrolling.
class ScriptAligner {
public:
    struct WordToken {
        QString normalized;
        int plainOffset = 0;
        int length = 0;
    };

    void setScript(const QString &script);
    void reset();
    void setWordIndex(int index);

    // Feeds a streaming partial or final transcript from STT.
    // Returns true if currentWordIndex advanced.
    bool feedTranscript(const QString &transcript, bool isFinal);

    int wordCount() const { return m_words.size(); }
    int currentWordIndex() const { return m_wordIndex; }
    int currentCharOffset() const;
    bool atEnd() const { return !m_words.isEmpty() && m_wordIndex >= m_words.size(); }

    QString renderHtml(const QColor &accentColor, const QColor &mutedColor, bool highlightProgress) const;

    static QString normalizeWord(const QString &word);
    static bool wordsMatch(const QString &spoken, const QString &expected);

private:
    struct LineSpec {
        enum class Kind { Blank, Rule, Heading1, Heading2, Heading3, Body };
        Kind kind = Kind::Body;
        QString content;
    };

    void rebuildTokens();

    QString m_script;
    QVector<LineSpec> m_lines;
    QVector<WordToken> m_words;
    int m_wordIndex = 0;
    QStringList m_prevPartialWords;
};
