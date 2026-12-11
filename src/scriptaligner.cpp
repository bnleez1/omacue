#include "scriptaligner.h"

#include <QRegularExpression>
#include <algorithm>

namespace {

int editDistance(const QString &a, const QString &b) {
    const int n = a.size();
    const int m = b.size();
    if (std::abs(n - m) > 2)
        return 3;
    QVector<int> prev(m + 1), curr(m + 1);
    for (int j = 0; j <= m; ++j)
        prev[j] = j;
    for (int i = 1; i <= n; ++i) {
        curr[0] = i;
        for (int j = 1; j <= m; ++j) {
            const int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            curr[j] = std::min({prev[j] + 1, curr[j - 1] + 1, prev[j - 1] + cost});
        }
        std::swap(prev, curr);
    }
    return prev[m];
}

// Common short function words should not trigger a skip-ahead match on their
// own unless they are the very next expected word.
bool isShortFiller(const QString &w) {
    return w.size() <= 2
           || w == QStringLiteral("the")
           || w == QStringLiteral("and")
           || w == QStringLiteral("for")
           || w == QStringLiteral("you")
           || w == QStringLiteral("are");
}

QStringList tokenizeSpoken(const QString &text) {
    static const QRegularExpression wordRe(QStringLiteral("[\\p{L}\\p{N}']+"));
    QStringList out;
    for (auto it = wordRe.globalMatch(text); it.hasNext();) {
        const QString norm = ScriptAligner::normalizeWord(it.next().captured());
        if (!norm.isEmpty())
            out.append(norm);
    }
    return out;
}

} // namespace

void ScriptAligner::setScript(const QString &script) {
    m_script = script;
    m_wordIndex = 0;
    m_prevPartialWords.clear();
    rebuildTokens();
}

void ScriptAligner::reset() {
    m_wordIndex = 0;
    m_prevPartialWords.clear();
}

void ScriptAligner::setWordIndex(int index) {
    m_wordIndex = std::clamp(index, 0, static_cast<int>(m_words.size()));
    m_prevPartialWords.clear();
}

int ScriptAligner::currentCharOffset() const {
    if (m_words.isEmpty())
        return 0;
    const int idx = std::clamp(m_wordIndex, 0, static_cast<int>(m_words.size()) - 1);
    return m_words[idx].plainOffset;
}

QString ScriptAligner::normalizeWord(const QString &word) {
    QString out;
    out.reserve(word.size());
    for (const QChar c : word) {
        if (c.isLetterOrNumber())
            out.append(c.toLower());
    }
    return out;
}

bool ScriptAligner::wordsMatch(const QString &spoken, const QString &expected) {
    if (spoken.isEmpty() || expected.isEmpty())
        return false;
    if (spoken == expected)
        return true;
    // Allow minor STT variations (plurals, "cue"/"queue", 1-char typos) on longer words.
    if (spoken.size() >= 4 && expected.size() >= 4 && editDistance(spoken, expected) <= 1)
        return true;
    // Common teleprompter homophone for the app's own name in the sample script.
    if ((spoken == QStringLiteral("queue") || spoken == QStringLiteral("q")) && expected == QStringLiteral("cue"))
        return true;
    return false;
}

bool ScriptAligner::feedTranscript(const QString &transcript, bool isFinal) {
    if (m_words.isEmpty() || m_wordIndex >= m_words.size())
        return false;

    const QStringList spoken = tokenizeSpoken(transcript);
    if (spoken.isEmpty())
        return false;

    // Determine which words are newly spoken since the previous partial update.
    int commonPrefix = 0;
    while (commonPrefix < spoken.size() && commonPrefix < m_prevPartialWords.size()
           && spoken[commonPrefix] == m_prevPartialWords[commonPrefix]) {
        ++commonPrefix;
    }

    const int startTail = std::max(0, std::min(commonPrefix, static_cast<int>(spoken.size()) - 1));
    if (isFinal)
        m_prevPartialWords.clear();
    else
        m_prevPartialWords = spoken;

    const int startWordIndex = m_wordIndex;
    const int totalWords = m_words.size();

    for (int s = startTail; s < spoken.size() && m_wordIndex < totalWords; ++s) {
        const QString &curSpoken = spoken[s];
        const bool hasPrevSpoken = (s > 0);
        const QString prevSpoken = hasPrevSpoken ? spoken[s - 1] : QString();

        int matchedIdx = -1;

        // 1. Prefer a 2-word bigram match within a generous 16-word lookahead
        // so the aligner recovers cleanly even if the speaker skips a few words.
        if (hasPrevSpoken) {
            const int maxLook = std::min(totalWords - 1, m_wordIndex + 16);
            for (int j = m_wordIndex; j <= maxLook; ++j) {
                if (!wordsMatch(curSpoken, m_words[j].normalized))
                    continue;
                if ((j - 1 >= std::max(0, m_wordIndex - 1) && wordsMatch(prevSpoken, m_words[j - 1].normalized))
                    || (j - 2 >= std::max(0, m_wordIndex - 1) && wordsMatch(prevSpoken, m_words[j - 2].normalized))) {
                    matchedIdx = j;
                    break;
                }
            }
        }

        // 2. Otherwise allow a tight single-word match within the next 4 words.
        if (matchedIdx < 0) {
            const int tightLook = std::min(totalWords - 1, m_wordIndex + 4);
            for (int j = m_wordIndex; j <= tightLook; ++j) {
                if (!wordsMatch(curSpoken, m_words[j].normalized))
                    continue;
                if (j == m_wordIndex || !isShortFiller(curSpoken)) {
                    matchedIdx = j;
                    break;
                }
            }
        }

        if (matchedIdx >= 0)
            m_wordIndex = matchedIdx + 1;
    }

    return m_wordIndex != startWordIndex;
}

void ScriptAligner::rebuildTokens() {
    m_lines.clear();
    m_words.clear();

    const QStringList rawLines = m_script.split('\n');
    int plainPos = 0;

    static const QRegularExpression tokenRe(QStringLiteral("\\[[^\\]]+\\]|[\\p{L}\\p{N}']+"));

    for (int li = 0; li < rawLines.size(); ++li) {
        const QString trimmed = rawLines[li].trimmed();
        LineSpec spec;
        if (trimmed.isEmpty()) {
            spec.kind = LineSpec::Kind::Blank;
        } else if (trimmed == QStringLiteral("---") || trimmed == QStringLiteral("***")) {
            spec.kind = LineSpec::Kind::Rule;
        } else if (trimmed.startsWith(QStringLiteral("### "))) {
            spec.kind = LineSpec::Kind::Heading3;
            spec.content = trimmed.mid(4);
        } else if (trimmed.startsWith(QStringLiteral("## "))) {
            spec.kind = LineSpec::Kind::Heading2;
            spec.content = trimmed.mid(3);
        } else if (trimmed.startsWith(QStringLiteral("# "))) {
            spec.kind = LineSpec::Kind::Heading1;
            spec.content = trimmed.mid(2);
        } else {
            spec.kind = LineSpec::Kind::Body;
            spec.content = trimmed;
        }
        m_lines.append(spec);

        // Compute plain-text character positions matching QTextDocument's toPlainText().
        if (li > 0)
            ++plainPos; // paragraph break '\n'

        if (spec.kind == LineSpec::Kind::Blank) {
            plainPos += 1; // '\u00A0' (&nbsp;)
            continue;
        }
        if (spec.kind == LineSpec::Kind::Rule) {
            continue;
        }

        // Strip markdown emphasis markers (** and *) to match rendered plain text.
        QString plainLine = spec.content;
        static const QRegularExpression boldRe(QStringLiteral("\\*\\*([^*]+)\\*\\*"));
        plainLine.replace(boldRe, QStringLiteral("\\1"));
        static const QRegularExpression italicRe(QStringLiteral("(?<!\\*)\\*([^*]+)\\*(?!\\*)"));
        plainLine.replace(italicRe, QStringLiteral("\\1"));

        for (auto it = tokenRe.globalMatch(plainLine); it.hasNext();) {
            const auto match = it.next();
            const QString piece = match.captured();
            if (piece.startsWith('['))
                continue; // Stage cues like [PAUSE] are not spoken words.
            const QString norm = normalizeWord(piece);
            if (norm.isEmpty())
                continue;
            m_words.append({norm, plainPos + static_cast<int>(match.capturedStart()), static_cast<int>(piece.size())});
        }
        plainPos += plainLine.size();
    }
}

QString ScriptAligner::renderHtml(const QColor &accentColor, const QColor &mutedColor, bool highlightProgress) const {
    const QString accentHex = accentColor.isValid() ? accentColor.name() : QStringLiteral("#FFD60A");
    const QString mutedHex = mutedColor.isValid() ? mutedColor.name() : QStringLiteral("#777777");

    QString html;
    html.reserve(m_script.size() * 3);

    int wordCursor = 0;
    static const QRegularExpression tokenRe(QStringLiteral("\\[[^\\]]+\\]|[\\p{L}\\p{N}']+"));

    auto renderLineBody = [&](const QString &content, bool isHeading) {
        // First strip markdown ** and * into plain text while tracking bold/italic spans?
        // Keep it simple and exact: strip ** and * the same way as rebuildTokens,
        // and wrap each spoken word according to wordCursor vs m_wordIndex.
        QString plainLine = content;
        static const QRegularExpression boldRe(QStringLiteral("\\*\\*([^*]+)\\*\\*"));
        plainLine.replace(boldRe, QStringLiteral("\\1"));
        static const QRegularExpression italicRe(QStringLiteral("(?<!\\*)\\*([^*]+)\\*(?!\\*)"));
        plainLine.replace(italicRe, QStringLiteral("\\1"));

        QString out;
        int pos = 0;
        for (auto it = tokenRe.globalMatch(plainLine); it.hasNext();) {
            const auto match = it.next();
            const int start = static_cast<int>(match.capturedStart());
            const int end = static_cast<int>(match.capturedEnd());
            if (start > pos)
                out += plainLine.mid(pos, start - pos).toHtmlEscaped();

            const QString piece = match.captured();
            if (piece.startsWith('[')) {
                out += QStringLiteral("<span style=\"color: %1; font-weight: 600; font-size: 84%;\">%2</span>")
                           .arg(accentHex, piece.toHtmlEscaped());
            } else {
                const QString norm = normalizeWord(piece);
                if (!norm.isEmpty()) {
                    const bool spoken = highlightProgress && (wordCursor < m_wordIndex);
                    const bool current = highlightProgress && (wordCursor == m_wordIndex);
                    if (spoken) {
                        out += QStringLiteral("<span style=\"color: %1;\">%2</span>")
                                   .arg(mutedHex, piece.toHtmlEscaped());
                    } else if (current && !isHeading) {
                        out += QStringLiteral("<span style=\"color: %1; font-weight: 700;\">%2</span>")
                                   .arg(accentHex, piece.toHtmlEscaped());
                    } else {
                        out += piece.toHtmlEscaped();
                    }
                    ++wordCursor;
                } else {
                    out += piece.toHtmlEscaped();
                }
            }
            pos = end;
        }
        if (pos < plainLine.size())
            out += plainLine.mid(pos).toHtmlEscaped();
        return out;
    };

    for (const LineSpec &spec : m_lines) {
        switch (spec.kind) {
        case LineSpec::Kind::Blank:
            html += QStringLiteral("<p style=\"margin: 0 0 0.5em 0;\">&nbsp;</p>");
            break;
        case LineSpec::Kind::Rule:
            html += QStringLiteral("<hr/>");
            break;
        case LineSpec::Kind::Heading1:
            html += QStringLiteral("<p style=\"font-size: 132%; font-weight: 700; color: %1; margin: 0.75em 0 0.35em 0;\">%2</p>")
                        .arg(accentHex, renderLineBody(spec.content, true));
            break;
        case LineSpec::Kind::Heading2:
            html += QStringLiteral("<p style=\"font-size: 120%; font-weight: 700; color: %1; margin: 0.65em 0 0.3em 0;\">%2</p>")
                        .arg(accentHex, renderLineBody(spec.content, true));
            break;
        case LineSpec::Kind::Heading3:
            html += QStringLiteral("<p style=\"font-size: 108%; font-weight: 600; color: %1; margin: 0.55em 0 0.25em 0;\">%2</p>")
                        .arg(accentHex, renderLineBody(spec.content, true));
            break;
        case LineSpec::Kind::Body:
            html += QStringLiteral("<p style=\"margin: 0 0 0.55em 0; line-height: 145%;\">%1</p>")
                        .arg(renderLineBody(spec.content, false));
            break;
        }
    }

    return html;
}
