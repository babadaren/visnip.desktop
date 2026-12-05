#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace Visnip::Question {

struct KnowledgeChunk {
    QString heading;
    QString text;
    int order = 0;
};

struct KnowledgeSelection {
    QVector<KnowledgeChunk> chunks;
    QString query;
    int bestScore = 0;

    bool isEmpty() const { return chunks.isEmpty(); }
};

// A local Markdown document split at headings and paragraph boundaries. The
// document remains an evidence source: retrieval never invents a chunk when
// the recognized question has no lexical overlap with it.
class MarkdownKnowledgeBase {
public:
    static constexpr int kMaxFiles = 32;

    static MarkdownKnowledgeBase fromMarkdown(const QString& markdown);
    static MarkdownKnowledgeBase fromFile(const QString& path, QString* error = nullptr);
    static MarkdownKnowledgeBase fromFiles(const QStringList& paths,
                                           QString* error = nullptr);

    bool isEmpty() const { return chunks_.isEmpty(); }
    const QString& title() const { return title_; }
    const QStringList& sourcePaths() const { return sourcePaths_; }
    const QVector<KnowledgeChunk>& chunks() const { return chunks_; }
    int characterCount() const { return characterCount_; }

    QString outline(int maxHeadings = 60) const;
    KnowledgeSelection retrieve(const QString& query,
                                qsizetype maxCharacters = 12000,
                                int maxChunks = 10) const;

private:
    QString title_;
    QStringList sourcePaths_;
    QVector<KnowledgeChunk> chunks_;
    int characterCount_ = 0;
};

struct KnowledgeContext {
    QString documentTitle;
    QString outline;
    QString excerpts;
    bool excerptsAvailable = false;
};

// A newline-separated, reading-order query assembled from local OCR. Kept here
// so the retrieval contract can be tested without loading an OCR runtime.
QString readingOrderQuery(const QStringList& lines,
                          qsizetype maxCharacters = 5000);

} // namespace Visnip::Question
