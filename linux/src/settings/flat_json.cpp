// Copyright (c) Files Community. Licensed under the MIT License.

#include "settings/flat_json.h"

#include <QJsonDocument>
#include <QJsonValue>
#include <QLocale>

#include <cmath>
#include <cstring>

namespace files::settings {

namespace {

// ---------------------------------------------------------------------------
// Scanner: validates JSON and reports the end offset of each value.
// ---------------------------------------------------------------------------

struct Scanner {
    const char *data;
    qint64 size;
    FlatJsonError error;

    bool fail(FlatJsonErrorKind kind, qint64 at, const char *message)
    {
        if (!error.isError()) {
            error.kind = kind;
            error.offset = at;
            error.message = QString::fromLatin1(message);
        }
        return false;
    }

    qint64 skipWs(qint64 pos) const
    {
        while (pos < size) {
            const char c = data[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
                ++pos;
            else
                break;
        }
        return pos;
    }

    static bool isHex(char c)
    {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    }

    // On entry pos is at the opening quote; on success *end is after the
    // closing quote.
    bool scanString(qint64 pos, qint64 *end)
    {
        ++pos;
        while (pos < size) {
            const unsigned char c = static_cast<unsigned char>(data[pos]);
            if (c == '"') {
                *end = pos + 1;
                return true;
            }
            if (c < 0x20)
                return fail(FlatJsonErrorKind::Syntax, pos, "unescaped control character in string");
            if (c == '\\') {
                if (pos + 1 >= size)
                    return fail(FlatJsonErrorKind::Syntax, pos, "truncated escape sequence");
                const char e = data[pos + 1];
                switch (e) {
                case '"': case '\\': case '/': case 'b': case 'f': case 'n': case 'r': case 't':
                    pos += 2;
                    continue;
                case 'u':
                    if (pos + 5 >= size || !isHex(data[pos + 2]) || !isHex(data[pos + 3])
                        || !isHex(data[pos + 4]) || !isHex(data[pos + 5]))
                        return fail(FlatJsonErrorKind::Syntax, pos, "invalid \\u escape");
                    pos += 6;
                    continue;
                default:
                    return fail(FlatJsonErrorKind::Syntax, pos, "invalid escape character");
                }
            }
            ++pos;
        }
        return fail(FlatJsonErrorKind::Syntax, size, "unterminated string");
    }

    bool scanNumber(qint64 pos, qint64 *end)
    {
        const qint64 start = pos;
        if (pos < size && data[pos] == '-')
            ++pos;
        if (pos >= size)
            return fail(FlatJsonErrorKind::Syntax, pos, "truncated number");
        if (data[pos] == '0') {
            ++pos;
        } else if (data[pos] >= '1' && data[pos] <= '9') {
            while (pos < size && data[pos] >= '0' && data[pos] <= '9')
                ++pos;
        } else {
            return fail(FlatJsonErrorKind::Syntax, pos, "invalid number");
        }
        if (pos < size && data[pos] == '.') {
            ++pos;
            if (pos >= size || data[pos] < '0' || data[pos] > '9')
                return fail(FlatJsonErrorKind::Syntax, pos, "invalid fraction");
            while (pos < size && data[pos] >= '0' && data[pos] <= '9')
                ++pos;
        }
        if (pos < size && (data[pos] == 'e' || data[pos] == 'E')) {
            ++pos;
            if (pos < size && (data[pos] == '+' || data[pos] == '-'))
                ++pos;
            if (pos >= size || data[pos] < '0' || data[pos] > '9')
                return fail(FlatJsonErrorKind::Syntax, pos, "invalid exponent");
            while (pos < size && data[pos] >= '0' && data[pos] <= '9')
                ++pos;
        }
        Q_UNUSED(start);
        *end = pos;
        return true;
    }

    bool scanLiteral(qint64 pos, const char *literal, qint64 *end)
    {
        const qint64 length = static_cast<qint64>(std::strlen(literal));
        if (pos + length > size || std::memcmp(data + pos, literal, static_cast<size_t>(length)) != 0)
            return fail(FlatJsonErrorKind::Syntax, pos, "invalid literal");
        *end = pos + length;
        return true;
    }

    // pos at the first byte of a value (no leading whitespace).
    bool scanValue(qint64 pos, int depth, qint64 *end, JsonKind *kind)
    {
        if (pos >= size)
            return fail(FlatJsonErrorKind::Syntax, pos, "unexpected end of input");
        if (depth > FlatJsonObject::kMaxDepth)
            return fail(FlatJsonErrorKind::TooDeep, pos, "nesting too deep");
        const char c = data[pos];
        switch (c) {
        case '"':
            *kind = JsonKind::String;
            return scanString(pos, end);
        case '{':
            *kind = JsonKind::Object;
            return scanObject(pos, depth, end);
        case '[':
            *kind = JsonKind::Array;
            return scanArray(pos, depth, end);
        case 't':
            *kind = JsonKind::Bool;
            return scanLiteral(pos, "true", end);
        case 'f':
            *kind = JsonKind::Bool;
            return scanLiteral(pos, "false", end);
        case 'n':
            *kind = JsonKind::Null;
            return scanLiteral(pos, "null", end);
        default:
            if (c == '-' || (c >= '0' && c <= '9')) {
                *kind = JsonKind::Number;
                return scanNumber(pos, end);
            }
            return fail(FlatJsonErrorKind::Syntax, pos, "unexpected character");
        }
    }

    bool scanArray(qint64 pos, int depth, qint64 *end)
    {
        pos = skipWs(pos + 1);
        if (pos < size && data[pos] == ']') {
            *end = pos + 1;
            return true;
        }
        for (;;) {
            qint64 valueEnd = 0;
            JsonKind kind = JsonKind::Null;
            if (!scanValue(pos, depth + 1, &valueEnd, &kind))
                return false;
            pos = skipWs(valueEnd);
            if (pos >= size)
                return fail(FlatJsonErrorKind::Syntax, pos, "unterminated array");
            if (data[pos] == ',') {
                pos = skipWs(pos + 1);
                continue;
            }
            if (data[pos] == ']') {
                *end = pos + 1;
                return true;
            }
            return fail(FlatJsonErrorKind::Syntax, pos, "expected ',' or ']'");
        }
    }

    // Reports each member to `onMember` (null when only validating).
    bool scanObject(qint64 pos, int depth, qint64 *end,
                    QVector<JsonMember> *members = nullptr)
    {
        pos = skipWs(pos + 1);
        if (pos < size && data[pos] == '}') {
            *end = pos + 1;
            return true;
        }
        for (;;) {
            if (pos >= size || data[pos] != '"')
                return fail(FlatJsonErrorKind::Syntax, pos, "expected string key");
            qint64 keyEnd = 0;
            if (!scanString(pos, &keyEnd))
                return false;
            const QByteArray rawKey(data + pos, static_cast<int>(keyEnd - pos));
            pos = skipWs(keyEnd);
            if (pos >= size || data[pos] != ':')
                return fail(FlatJsonErrorKind::Syntax, pos, "expected ':'");
            pos = skipWs(pos + 1);
            qint64 valueEnd = 0;
            JsonKind kind = JsonKind::Null;
            if (!scanValue(pos, depth + 1, &valueEnd, &kind))
                return false;
            if (members) {
                JsonMember member;
                member.key = decodeKey(rawKey);
                member.rawKey = rawKey;
                member.value.kind = kind;
                member.value.raw = QByteArray(data + pos, static_cast<int>(valueEnd - pos));
                members->append(member);
            }
            pos = skipWs(valueEnd);
            if (pos >= size)
                return fail(FlatJsonErrorKind::Syntax, pos, "unterminated object");
            if (data[pos] == ',') {
                pos = skipWs(pos + 1);
                continue;
            }
            if (data[pos] == '}') {
                *end = pos + 1;
                return true;
            }
            return fail(FlatJsonErrorKind::Syntax, pos, "expected ',' or '}'");
        }
    }

    static QString decodeKey(const QByteArray &rawString)
    {
        // rawString already validated: quoted, escapes well-formed.
        QString out;
        out.reserve(rawString.size());
        const QByteArray body = rawString.mid(1, rawString.size() - 2);
        QByteArray utf8Run;
        auto flushRun = [&]() {
            if (!utf8Run.isEmpty()) {
                out += QString::fromUtf8(utf8Run);
                utf8Run.clear();
            }
        };
        for (int i = 0; i < body.size(); ++i) {
            const char c = body[i];
            if (c != '\\') {
                utf8Run.append(c);
                continue;
            }
            flushRun();
            const char e = body[++i];
            switch (e) {
            case '"': out += QLatin1Char('"'); break;
            case '\\': out += QLatin1Char('\\'); break;
            case '/': out += QLatin1Char('/'); break;
            case 'b': out += QLatin1Char('\b'); break;
            case 'f': out += QLatin1Char('\f'); break;
            case 'n': out += QLatin1Char('\n'); break;
            case 'r': out += QLatin1Char('\r'); break;
            case 't': out += QLatin1Char('\t'); break;
            case 'u': {
                const ushort unit = static_cast<ushort>(body.mid(i + 1, 4).toUShort(nullptr, 16));
                out += QChar(unit); // surrogate halves combine naturally in UTF-16
                i += 4;
                break;
            }
            default: break; // unreachable after validation
            }
        }
        flushRun();
        return out;
    }
};

QByteArray trimmedJsonWhitespace(const QByteArray &bytes)
{
    int begin = 0;
    int end = bytes.size();
    auto isWs = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (begin < end && isWs(bytes[begin]))
        ++begin;
    while (end > begin && isWs(bytes[end - 1]))
        --end;
    return bytes.mid(begin, end - begin);
}

// Wrap a token in an array so QJsonDocument can decode it (it rejects
// scalar roots on some Qt versions).
QJsonValue decodeViaQt(const QByteArray &raw, bool *ok)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson("[" + raw + "]", &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray()
        || document.array().size() != 1) {
        *ok = false;
        return QJsonValue();
    }
    *ok = true;
    return document.array().at(0);
}

} // namespace

// ---------------------------------------------------------------------------
// JsonToken
// ---------------------------------------------------------------------------

std::optional<JsonToken> JsonToken::parse(const QByteArray &bytes)
{
    const QByteArray trimmed = trimmedJsonWhitespace(bytes);
    Scanner scanner{ trimmed.constData(), trimmed.size(), {} };
    qint64 end = 0;
    JsonKind kind = JsonKind::Null;
    if (!scanner.scanValue(0, 0, &end, &kind) || end != trimmed.size())
        return std::nullopt;
    JsonToken token;
    token.raw = trimmed;
    token.kind = kind;
    return token;
}

JsonToken JsonToken::null()
{
    return JsonToken{ QByteArrayLiteral("null"), JsonKind::Null };
}

JsonToken JsonToken::fromBool(bool value)
{
    return JsonToken{ value ? QByteArrayLiteral("true") : QByteArrayLiteral("false"), JsonKind::Bool };
}

JsonToken JsonToken::fromInt(qint64 value)
{
    return JsonToken{ QByteArray::number(value), JsonKind::Number };
}

JsonToken JsonToken::fromUInt(quint64 value)
{
    return JsonToken{ QByteArray::number(value), JsonKind::Number };
}

std::optional<JsonToken> JsonToken::fromDouble(double value)
{
    if (!std::isfinite(value))
        return std::nullopt;
    QByteArray text = QByteArray::number(value, 'g', QLocale::FloatingPointShortest);
    if (text == "-0")
        text = "-0.0"; // keep the sign visible as a double lexeme
    return JsonToken{ text, JsonKind::Number };
}

JsonToken JsonToken::fromString(const QString &value)
{
    return JsonToken{ encodeJsonString(value), JsonKind::String };
}

JsonToken JsonToken::fromArray(const QJsonArray &value)
{
    return JsonToken{ QJsonDocument(value).toJson(QJsonDocument::Compact), JsonKind::Array };
}

JsonToken JsonToken::fromObject(const QJsonObject &value)
{
    return JsonToken{ QJsonDocument(value).toJson(QJsonDocument::Compact), JsonKind::Object };
}

bool JsonToken::isIntegerLexeme() const
{
    if (kind != JsonKind::Number)
        return false;
    for (const char c : raw) {
        if (c == '.' || c == 'e' || c == 'E')
            return false;
    }
    return true;
}

bool JsonToken::toBool(bool *ok) const
{
    *ok = kind == JsonKind::Bool;
    return *ok && raw == "true";
}

qint64 JsonToken::toInt(bool *ok) const
{
    if (!isIntegerLexeme()) {
        *ok = false;
        return 0;
    }
    return raw.toLongLong(ok, 10);
}

quint64 JsonToken::toUInt(bool *ok) const
{
    if (!isIntegerLexeme() || raw.startsWith('-')) {
        *ok = false;
        return 0;
    }
    return raw.toULongLong(ok, 10);
}

double JsonToken::toDouble(bool *ok) const
{
    if (kind != JsonKind::Number) {
        *ok = false;
        return 0.0;
    }
    const double value = raw.toDouble(ok);
    if (*ok && !std::isfinite(value))
        *ok = false; // overflowed lexeme such as 1e999
    return value;
}

QString JsonToken::toString(bool *ok) const
{
    if (kind != JsonKind::String) {
        *ok = false;
        return QString();
    }
    const QJsonValue value = decodeViaQt(raw, ok);
    return *ok ? value.toString() : QString();
}

QJsonArray JsonToken::toArray(bool *ok) const
{
    if (kind != JsonKind::Array) {
        *ok = false;
        return QJsonArray();
    }
    const QJsonValue value = decodeViaQt(raw, ok);
    return *ok ? value.toArray() : QJsonArray();
}

QJsonObject JsonToken::toObject(bool *ok) const
{
    if (kind != JsonKind::Object) {
        *ok = false;
        return QJsonObject();
    }
    const QJsonValue value = decodeViaQt(raw, ok);
    return *ok ? value.toObject() : QJsonObject();
}

// ---------------------------------------------------------------------------
// FlatJsonObject
// ---------------------------------------------------------------------------

FlatJsonObject FlatJsonObject::parse(const QByteArray &text, FlatJsonError *error)
{
    FlatJsonObject object;
    FlatJsonError localError;
    FlatJsonError &err = error ? *error : localError;
    err = FlatJsonError();

    Scanner scanner{ text.constData(), text.size(), {} };
    qint64 pos = scanner.skipWs(0);
    if (pos >= text.size()) {
        err.kind = FlatJsonErrorKind::Syntax;
        err.offset = pos;
        err.message = QStringLiteral("empty document");
        return object;
    }
    if (text[static_cast<int>(pos)] != '{') {
        // Validate anyway so we can tell "valid JSON, wrong root" apart from
        // "garbage".
        qint64 end = 0;
        JsonKind kind = JsonKind::Null;
        if (scanner.scanValue(pos, 0, &end, &kind) && scanner.skipWs(end) == text.size()) {
            err.kind = FlatJsonErrorKind::NonObjectRoot;
            err.offset = pos;
            err.message = QStringLiteral("root value is not a JSON object");
        } else {
            err = scanner.error;
        }
        return object;
    }

    QVector<JsonMember> members;
    qint64 end = 0;
    if (!scanner.scanObject(pos, 0, &end, &members)) {
        err = scanner.error;
        return object;
    }
    if (scanner.skipWs(end) != text.size()) {
        err.kind = FlatJsonErrorKind::Syntax;
        err.offset = scanner.skipWs(end);
        err.message = QStringLiteral("trailing characters after root object");
        return object;
    }
    for (const JsonMember &member : members) {
        // Duplicate key: keep the first position, take the last value.
        const int existing = object.indexOf(member.key);
        if (existing >= 0)
            object.m_members[existing].value = member.value;
        else
            object.m_members.append(member);
    }
    return object;
}

QByteArray FlatJsonObject::serialize() const
{
    if (m_members.isEmpty())
        return QByteArrayLiteral("{}\n");
    QByteArray out;
    out.reserve(64 * m_members.size());
    out += "{\n";
    for (int i = 0; i < m_members.size(); ++i) {
        out += "  ";
        out += m_members[i].rawKey.isEmpty() ? encodeJsonString(m_members[i].key)
                                             : m_members[i].rawKey;
        out += ": ";
        out += m_members[i].value.raw;
        out += (i + 1 < m_members.size()) ? ",\n" : "\n";
    }
    out += "}\n";
    return out;
}

const JsonToken *FlatJsonObject::find(const QString &key) const
{
    const int index = indexOf(key);
    return index >= 0 ? &m_members[index].value : nullptr;
}

void FlatJsonObject::set(const QString &key, const JsonToken &value)
{
    const int index = indexOf(key);
    if (index >= 0)
        m_members[index].value = value;
    else
        m_members.append(JsonMember{ key, value, QByteArray() });
}

void FlatJsonObject::insertFront(const QString &key, const JsonToken &value)
{
    const int index = indexOf(key);
    QByteArray rawKey;
    if (index >= 0) {
        rawKey = m_members[index].rawKey;
        m_members.remove(index);
    }
    m_members.prepend(JsonMember{ key, value, rawKey });
}

bool FlatJsonObject::remove(const QString &key)
{
    const int index = indexOf(key);
    if (index < 0)
        return false;
    m_members.remove(index);
    return true;
}

bool FlatJsonObject::operator==(const FlatJsonObject &other) const
{
    if (m_members.size() != other.m_members.size())
        return false;
    for (int i = 0; i < m_members.size(); ++i) {
        if (m_members[i].key != other.m_members[i].key
            || m_members[i].value != other.m_members[i].value)
            return false;
    }
    return true;
}

int FlatJsonObject::indexOf(const QString &key) const
{
    for (int i = 0; i < m_members.size(); ++i) {
        if (m_members[i].key == key)
            return i;
    }
    return -1;
}

QByteArray encodeJsonString(const QString &value)
{
    QByteArray out;
    out.reserve(value.size() + 2);
    out += '"';
    const QByteArray utf8 = value.toUtf8();
    for (const char c : utf8) {
        const unsigned char u = static_cast<unsigned char>(c);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (u < 0x20) {
                static const char hex[] = "0123456789abcdef";
                out += "\\u00";
                out += hex[u >> 4];
                out += hex[u & 0x0f];
            } else {
                out += c;
            }
        }
    }
    out += '"';
    return out;
}

} // namespace files::settings
