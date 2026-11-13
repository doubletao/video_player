#include "core/SubtitleProcessor.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTextStream>
#include <algorithm>

namespace media {

namespace {

// "HH:MM:SS,mmm" / "HH:MM:SS.mmm" / "H:MM:SS.cc" → ms；失败返回 -1
qint64 parseTimestamp(QString token)
{
    token = token.trimmed();
    static const QRegularExpression re(
        QStringLiteral(R"(^(\d+):(\d{1,2}):(\d{1,2})[.,](\d{1,3})$)"));
    const auto m = re.match(token);
    if (!m.hasMatch())
        return -1;
    const qint64 h = m.captured(1).toLongLong();
    const qint64 min = m.captured(2).toLongLong();
    const qint64 sec = m.captured(3).toLongLong();
    QString frac = m.captured(4);
    // ASS 为厘秒(2位)，SRT 为毫秒(3位)
    while (frac.size() < 3)
        frac += QLatin1Char('0');
    const qint64 ms = frac.left(3).toLongLong();
    return ((h * 60 + min) * 60 + sec) * 1000 + ms;
}

QString stripAssTags(QString text)
{
    // 去掉 {\...} 覆盖标签
    static const QRegularExpression tagRe(QStringLiteral(R"(\{[^}]*\})"));
    text.replace(tagRe, QString());
    text.replace(QStringLiteral("\\N"), QStringLiteral("\n"));
    text.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
    text.replace(QStringLiteral("\\h"), QStringLiteral(" "));
    return text.trimmed();
}

// SRT：序号 / 时间行 / 文本行，空行分隔
bool parseSrt(QTextStream &in, QVector<SubtitleCue> &out)
{
    QString line;
    while (!in.atEnd()) {
        line = in.readLine();
        if (line.trimmed().isEmpty())
            continue;
        // 跳过序号
        bool isNum = false;
        line.trimmed().toLongLong(&isNum);
        if (isNum && !in.atEnd()) {
            const QString timeLine = in.readLine();
            const QStringList parts = timeLine.split(QStringLiteral("-->"));
            if (parts.size() != 2)
                continue;
            const qint64 start = parseTimestamp(parts.at(0));
            const qint64 end = parseTimestamp(parts.at(1));
            if (start < 0 || end < 0)
                continue;
            QString text;
            while (!in.atEnd()) {
                const QString body = in.readLine();
                if (body.trimmed().isEmpty())
                    break;
                if (!text.isEmpty())
                    text += QLatin1Char('\n');
                text += body;
            }
            if (!text.isEmpty())
                out.append({start, end, text});
        }
    }
    return !out.isEmpty();
}

// ASS/SSA：[Events] 中 Dialogue 行
bool parseAss(QTextStream &in, QVector<SubtitleCue> &out)
{
    bool inEvents = false;
    int textField = 9; // 默认 Format 最后一列
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.startsWith(QLatin1Char('['))) {
            inEvents = line.startsWith(QStringLiteral("[Events"), Qt::CaseInsensitive);
            continue;
        }
        if (!inEvents)
            continue;
        if (line.startsWith(QStringLiteral("Format"), Qt::CaseInsensitive)) {
            const QStringList fields =
                line.mid(6).split(QLatin1Char(','), QString::SkipEmptyParts);
            for (int i = 0; i < fields.size(); ++i) {
                if (fields.at(i).trimmed().compare(QStringLiteral("Text"),
                                                   Qt::CaseInsensitive) == 0) {
                    textField = i;
                    break;
                }
            }
            continue;
        }
        if (!line.startsWith(QStringLiteral("Dialogue"), Qt::CaseInsensitive))
            continue;
        const QString payload = line.mid(8);
        // Format 字段含逗号，Text 可能含逗号：按 textField 切前 N 列，剩余归 Text
        QStringList cols;
        int start = 0;
        int commas = 0;
        for (int i = 0; i < payload.size(); ++i) {
            if (payload.at(i) == QLatin1Char(',')) {
                if (commas == textField) {
                    cols.append(payload.mid(start, i - start));
                    cols.append(payload.mid(i + 1));
                    commas = -2;
                    break;
                }
                cols.append(payload.mid(start, i - start));
                start = i + 1;
                ++commas;
            }
        }
        if (commas >= 0)
            cols.append(payload.mid(start));
        if (cols.size() < 4)
            continue;
        // Start/End 固定为第 1/2 列（Layer 之后）
        const qint64 startMs = parseTimestamp(cols.at(1));
        const qint64 endMs = parseTimestamp(cols.at(2));
        const QString text =
            stripAssTags(cols.size() > textField ? cols.at(textField) : cols.last());
        if (startMs >= 0 && endMs > startMs && !text.isEmpty())
            out.append({startMs, endMs, text});
    }
    return !out.isEmpty();
}

} // namespace

bool SubtitleProcessor::loadFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    QTextStream in(&file);
    // 去 BOM，按 UTF-8 读
    in.setAutoDetectUnicode(true);
    in.setCodec("UTF-8");

    const QString ext = QFileInfo(path).suffix().toLower();
    QVector<SubtitleCue> cues;
    bool ok = false;
    if (ext == QStringLiteral("srt"))
        ok = parseSrt(in, cues);
    else if (ext == QStringLiteral("ass") || ext == QStringLiteral("ssa"))
        ok = parseAss(in, cues);
    else {
        // 尝试 SRT 再 ASS
        ok = parseSrt(in, cues);
        if (!ok) {
            in.seek(0);
            ok = parseAss(in, cues);
        }
    }
    if (!ok)
        return false;
    std::stable_sort(cues.begin(), cues.end(),
                     [](const SubtitleCue &a, const SubtitleCue &b) {
                         return a.startMs < b.startMs;
                     });
    setExternalCues(std::move(cues));
    return true;
}

void SubtitleProcessor::clearExternal()
{
    std::lock_guard<std::mutex> lock(mutex_);
    external_.clear();
}

void SubtitleProcessor::clearEmbedded()
{
    std::lock_guard<std::mutex> lock(mutex_);
    embedded_.clear();
}

void SubtitleProcessor::clearAll()
{
    std::lock_guard<std::mutex> lock(mutex_);
    external_.clear();
    embedded_.clear();
}

void SubtitleProcessor::setExternalCues(QVector<SubtitleCue> cues)
{
    std::lock_guard<std::mutex> lock(mutex_);
    external_ = std::move(cues);
}

void SubtitleProcessor::appendEmbeddedCue(const SubtitleCue &cue)
{
    std::lock_guard<std::mutex> lock(mutex_);
    // 按 startMs 有序插入（内嵌大致顺序到达，尾部插入即可）
    if (embedded_.isEmpty() || embedded_.last().startMs <= cue.startMs) {
        embedded_.append(cue);
        return;
    }
    auto it = std::upper_bound(
        embedded_.begin(), embedded_.end(), cue,
        [](const SubtitleCue &c, const SubtitleCue &e) { return c.startMs < e.startMs; });
    embedded_.insert(it, cue);
}

QString SubtitleProcessor::queryList(const QVector<SubtitleCue> &cues, qint64 ms) const
{
    if (cues.isEmpty())
        return QString();
    // 二分：最后一个 startMs <= ms
    auto it = std::upper_bound(cues.begin(), cues.end(), ms,
                               [](qint64 t, const SubtitleCue &c) { return t < c.startMs; });
    if (it == cues.begin())
        return QString();
    --it;
    // 向前找覆盖 ms 的 cue（允许少量重叠）
    for (; it >= cues.begin(); --it) {
        if (ms < it->endMs && ms >= it->startMs)
            return it->text;
        if (it->startMs <= ms - 10000) // 超过 10s 未命中则停止
            break;
    }
    return QString();
}

QString SubtitleProcessor::textAt(qint64 ms) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    // 优先外挂；外挂为空时用内嵌
    if (!external_.isEmpty())
        return queryList(external_, ms);
    return queryList(embedded_, ms);
}

bool SubtitleProcessor::hasExternal() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return !external_.isEmpty();
}

bool SubtitleProcessor::hasEmbedded() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return !embedded_.isEmpty();
}

int SubtitleProcessor::externalCount() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return external_.size();
}

int SubtitleProcessor::embeddedCount() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return embedded_.size();
}

} // namespace media
