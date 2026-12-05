#include "core/QuestionKnowledge.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cmath>

namespace Visnip::Question {

namespace {

constexpr qint64 kMaxKnowledgeFileBytes = 10LL * 1024 * 1024;
constexpr qsizetype kMaxChunkCharacters = 2600;
constexpr qsizetype kMinChunkCharacters = 4;
constexpr int kOutlineHeadingCount = 60;
constexpr int kMaxQueryTerms = 1500;

QString normalizedSearchText(const QString& source)
{
    QString text = source.toLower();
    text.replace(QRegularExpression(QStringLiteral("[\\s\\p{P}\\p{S}]+")),
                 QString());
    return text;
}

QStringList queryTerms(const QString& query)
{
    static const QSet<QString> ignored = {
        QStringLiteral("什么"), QStringLiteral("哪个"), QStringLiteral("哪些"),
        QStringLiteral("下列"), QStringLiteral("以下"), QStringLiteral("正确"),
        QStringLiteral("错误"), QStringLiteral("答案"), QStringLiteral("选择"),
        QStringLiteral("题目"), QStringLiteral("关于"), QStringLiteral("游戏"),
        QStringLiteral("逆水寒"), QStringLiteral("玩家"), QStringLiteral("请选择"),
    };

    QString tokenText = query.toLower();
    tokenText.replace(QRegularExpression(QStringLiteral("[\\s\\p{P}\\p{S}]+")),
                      QStringLiteral(" "));
    const QRegularExpression pattern(
        QStringLiteral("([\\p{Script=Han}]{2,}|[a-z0-9]{2,})"),
        QRegularExpression::CaseInsensitiveOption);
    QSet<QString> unique;
    for (const QRegularExpressionMatch& match :
         pattern.globalMatch(tokenText)) {
        const QString run = match.captured(1);
        if (run.front().isDigit()
            || (run.front().isLetter() && run.front().unicode() < 0x2E80)) {
            unique.insert(run);
            continue;
        }
        const qsizetype maxLength = qMin<qsizetype>(4, run.size());
        for (qsizetype length = 2; length <= maxLength; ++length) {
            for (qsizetype offset = 0; offset + length <= run.size(); ++offset) {
                const QString term = run.mid(offset, length);
                if (!ignored.contains(term)) {
                    unique.insert(term);
                }
            }
        }
    }
    QStringList terms = unique.values();
    std::sort(terms.begin(), terms.end(),
              [](const QString& left, const QString& right) {
                  if (left.size() != right.size()) {
                      return left.size() > right.size();
                  }
                  return left < right;
              });
    if (terms.size() > kMaxQueryTerms) {
        terms.resize(kMaxQueryTerms);
    }
    return terms;
}

void appendSplitChunks(QVector<KnowledgeChunk>* chunks,
                       const QString& heading,
                       const QString& source,
                       int* nextOrder)
{
    QString remaining = source.trimmed();
    int part = 1;
    while (remaining.size() > kMaxChunkCharacters) {
        qsizetype split = remaining.lastIndexOf(QStringLiteral("\n\n"),
                                                kMaxChunkCharacters);
        if (split < kMaxChunkCharacters / 2) {
            split = remaining.lastIndexOf(QLatin1Char('\n'),
                                          kMaxChunkCharacters);
        }
        if (split < kMaxChunkCharacters / 2) {
            split = kMaxChunkCharacters;
        }
        const QString suffix = QStringLiteral("（第 %1 部分）").arg(part++);
        chunks->append({heading + suffix, remaining.left(split).trimmed(),
                        (*nextOrder)++});
        remaining = remaining.mid(split).trimmed();
    }
    if (remaining.size() >= kMinChunkCharacters) {
        chunks->append({heading, remaining, (*nextOrder)++});
    }
}

} // namespace

MarkdownKnowledgeBase MarkdownKnowledgeBase::fromMarkdown(
    const QString& markdown)
{
    MarkdownKnowledgeBase base;
    base.characterCount_ = int(markdown.size());

    QString text = markdown;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    if (text.startsWith(QChar::ByteOrderMark)) {
        text.remove(0, 1);
    }

    const QRegularExpression headingPattern(
        QStringLiteral("^[ \\t]{0,3}(#{1,6})[ \\t]+(.+?)[ \\t]*#*[ \\t]*$"));
    std::array<QString, 7> headingStack;
    QString heading;
    QString body;
    int nextOrder = 0;
    bool inFence = false;

    const auto flush = [&]() {
        if (!body.trimmed().isEmpty()) {
            appendSplitChunks(&base.chunks_, heading, body, &nextOrder);
        }
        body.clear();
    };

    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QStringLiteral("```"))
            || trimmed.startsWith(QStringLiteral("~~~"))) {
            inFence = !inFence;
        }
        const QRegularExpressionMatch match =
            inFence ? QRegularExpressionMatch() : headingPattern.match(line);
        if (match.hasMatch()) {
            flush();
            const int level = int(match.captured(1).size());
            const QString title = match.captured(2).trimmed().left(240);
            headingStack[level] = title;
            for (int deeper = level + 1; deeper <= 6; ++deeper) {
                headingStack[deeper].clear();
            }
            QStringList parts;
            for (int depth = 1; depth <= level; ++depth) {
                if (!headingStack[depth].isEmpty()) {
                    parts.append(headingStack[depth]);
                }
            }
            heading = parts.join(QStringLiteral(" / "));
            if (base.title_.isEmpty() && level == 1) {
                base.title_ = title;
            }
        } else if (!heading.isEmpty() || !line.trimmed().isEmpty()) {
            body += line;
            body += QLatin1Char('\n');
        }
    }
    flush();

    if (base.title_.isEmpty() && !base.chunks_.isEmpty()) {
        base.title_ = base.chunks_.front().heading;
    }
    return base;
}

MarkdownKnowledgeBase MarkdownKnowledgeBase::fromFile(
    const QString& path, QString* error)
{
    if (error) {
        error->clear();
    }
    const QFileInfo info(path);
    if (path.trimmed().isEmpty() || !info.isFile()) {
        if (error) {
            *error = QStringLiteral("资料文件不存在或不是普通文件：%1").arg(path);
        }
        return {};
    }
    if (info.size() > kMaxKnowledgeFileBytes) {
        if (error) {
            *error = QStringLiteral("资料文件超过 10 MB，请先精简后再导入。");
        }
        return {};
    }

    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("无法读取资料文件：%1").arg(file.errorString());
        }
        return {};
    }
    const QByteArray bytes = file.readAll();
    if (bytes.contains('\0')) {
        if (error) {
            *error = QStringLiteral("所选文件不是文本 Markdown。");
        }
        return {};
    }
    const QString markdown = QString::fromUtf8(bytes);
    const qsizetype invalid = markdown.count(QChar::ReplacementCharacter);
    if (invalid > qMax<qsizetype>(4, markdown.size() / 1000)) {
        if (error) {
            *error = QStringLiteral("资料不是有效的 UTF-8 Markdown，请转换编码后重试。");
        }
        return {};
    }

    MarkdownKnowledgeBase base = fromMarkdown(markdown);
    base.sourcePaths_.append(info.absoluteFilePath());
    if (base.chunks_.isEmpty()) {
        if (error) {
            *error = QStringLiteral("资料中没有可用于检索的正文。");
        }
        return {};
    }
    return base;
}

MarkdownKnowledgeBase MarkdownKnowledgeBase::fromFiles(
    const QStringList& paths, QString* error)
{
    if (error) {
        error->clear();
    }
    if (paths.isEmpty()) {
        if (error) {
            *error = QStringLiteral("没有配置本地资料文件。");
        }
        return {};
    }
    if (paths.size() > MarkdownKnowledgeBase::kMaxFiles) {
        if (error) {
            *error = QStringLiteral("本地资料最多添加 %1 个文件。")
                         .arg(MarkdownKnowledgeBase::kMaxFiles);
        }
        return {};
    }

    MarkdownKnowledgeBase combined;
    QSet<QString> seenPaths;
    QStringList documentTitles;
    int nextOrder = 0;
    for (const QString& rawPath : paths) {
        const QString path = QFileInfo(rawPath).absoluteFilePath();
        if (path.isEmpty() || seenPaths.contains(path)) {
            continue;
        }
        seenPaths.insert(path);

        QString fileError;
        const MarkdownKnowledgeBase document = fromFile(path, &fileError);
        if (document.isEmpty()) {
            if (error) {
                *error = fileError;
            }
            return {};
        }
        const QString documentTitle =
            document.title().isEmpty() ? QFileInfo(path).fileName() : document.title();
        documentTitles.append(documentTitle);
        combined.sourcePaths_.append(path);
        combined.characterCount_ += document.characterCount_;

        const bool qualifyHeading = paths.size() > 1;
        for (const KnowledgeChunk& chunk : document.chunks_) {
            QString localHeading = chunk.heading;
            const QString titlePrefix = documentTitle + QStringLiteral(" / ");
            if (localHeading.startsWith(titlePrefix)) {
                localHeading.remove(0, titlePrefix.size());
            } else if (localHeading == documentTitle) {
                localHeading = QStringLiteral("正文");
            }
            const QString heading = qualifyHeading
                ? QStringLiteral("《%1》 / %2").arg(documentTitle, localHeading)
                : chunk.heading;
            combined.chunks_.append({heading, chunk.text, nextOrder++});
        }
    }
    if (combined.chunks_.isEmpty()) {
        if (error) {
            *error = QStringLiteral("没有可用的本地资料文件。");
        }
        return {};
    }
    combined.title_ = combined.sourcePaths_.size() == 1
        ? documentTitles.front()
        : QStringLiteral("本地资料（%1 个文件）").arg(combined.sourcePaths_.size());
    return combined;
}

QString MarkdownKnowledgeBase::outline(int maxHeadings) const
{
    const int limit = qBound(1, maxHeadings, kOutlineHeadingCount);
    QStringList lines;
    QString previous;
    for (const KnowledgeChunk& chunk : chunks_) {
        QString heading = chunk.heading;
        heading.remove(QRegularExpression(QStringLiteral("（第 \\d+ 部分）$")));
        if (heading == previous) {
            continue;
        }
        previous = heading;
        lines.append(QStringLiteral("- ") + heading);
        if (lines.size() >= limit) {
            break;
        }
    }
    return lines.join(QLatin1Char('\n'));
}

KnowledgeSelection MarkdownKnowledgeBase::retrieve(
    const QString& query, qsizetype maxCharacters, int maxChunks) const
{
    KnowledgeSelection selection;
    selection.query = query.trimmed();
    if (selection.query.isEmpty() || chunks_.isEmpty()) {
        return selection;
    }

    const QStringList terms = queryTerms(selection.query);
    if (terms.isEmpty()) {
        return selection;
    }

    QVector<QString> normalizedChunks;
    normalizedChunks.reserve(chunks_.size());
    QHash<QString, int> documentFrequency;
    for (const KnowledgeChunk& chunk : chunks_) {
        const QString normalized =
            normalizedSearchText(chunk.heading + QLatin1Char('\n') + chunk.text);
        normalizedChunks.append(normalized);
        for (const QString& term : terms) {
            if (normalized.contains(term)) {
                documentFrequency[term] += 1;
            }
        }
    }

    QVector<QString> normalizedLines;
    for (const QString& line : selection.query.split(QLatin1Char('\n'))) {
        const QString normalized = normalizedSearchText(line);
        if (normalized.size() >= 4) {
            normalizedLines.append(normalized);
        }
    }

    struct RankedChunk {
        int index = -1;
        double score = 0.0;
    };
    QVector<RankedChunk> ranked;
    ranked.reserve(chunks_.size());
    const double chunkCount = qMax(1, chunks_.size());
    for (int index = 0; index < chunks_.size(); ++index) {
        const KnowledgeChunk& chunk = chunks_.at(index);
        const QString& body = normalizedChunks.at(index);
        const QString title = normalizedSearchText(chunk.heading);
        double score = 0.0;
        int matchedTerms = 0;
        for (const QString& term : terms) {
            if (!body.contains(term)) {
                continue;
            }
            ++matchedTerms;
            const int df = documentFrequency.value(term, 1);
            const double inverseFrequency =
                std::log((chunkCount + 1.0) / (df + 1.0)) + 1.0;
            score += inverseFrequency * (1.0 + 0.12 * (term.size() - 2));
            if (title.contains(term)) {
                score += inverseFrequency * 2.4;
            }
        }
        for (const QString& line : normalizedLines) {
            if (body.contains(line)) {
                score += 12.0 + qMin<qsizetype>(12, line.size() / 8);
            }
        }
        if (matchedTerms > 0) {
            score += std::sqrt(double(matchedTerms));
            ranked.append({index, score});
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const RankedChunk& left, const RankedChunk& right) {
                         if (left.score != right.score) {
                             return left.score > right.score;
                         }
                         return left.index < right.index;
                     });

    if (ranked.isEmpty()) {
        return selection;
    }
    selection.bestScore = int(std::round(ranked.front().score));

    QSet<int> selected;
    qsizetype used = 0;
    const int chunkLimit = qBound(1, maxChunks, 20);
    const auto addChunk = [&](int index) {
        if (index < 0 || index >= chunks_.size() || selected.contains(index)) {
            return;
        }
        const KnowledgeChunk& chunk = chunks_.at(index);
        const qsizetype cost = chunk.heading.size() + chunk.text.size() + 32;
        if (!selection.chunks.isEmpty() && used + cost > maxCharacters) {
            return;
        }
        selected.insert(index);
        selection.chunks.append(chunk);
        used += cost;
    };

    for (const RankedChunk& entry : ranked) {
        if (selection.chunks.size() >= chunkLimit || used >= maxCharacters) {
            break;
        }
        addChunk(entry.index);
        // Neighbours preserve narrative context around a matching entity.
        if (selection.chunks.size() < chunkLimit) {
            addChunk(entry.index - 1);
        }
        if (selection.chunks.size() < chunkLimit) {
            addChunk(entry.index + 1);
        }
    }
    std::sort(selection.chunks.begin(), selection.chunks.end(),
              [](const KnowledgeChunk& left, const KnowledgeChunk& right) {
                  return left.order < right.order;
              });
    return selection;
}

QString readingOrderQuery(const QStringList& lines, qsizetype maxCharacters)
{
    QStringList accepted;
    qsizetype used = 0;
    for (const QString& raw : lines) {
        const QString line = raw.simplified();
        if (line.isEmpty()) {
            continue;
        }
        if (used + line.size() + 1 > maxCharacters) {
            break;
        }
        accepted.append(line);
        used += line.size() + 1;
    }
    return accepted.join(QLatin1Char('\n'));
}

} // namespace Visnip::Question
