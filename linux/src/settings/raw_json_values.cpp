// Copyright (c) Files Community. Licensed under the MIT License.

#include "settings/raw_json_values.h"

#include <QByteArray>

namespace files::settings::raw_json {
namespace {

bool isJsonWhitespace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

int skipWhitespace(const QByteArray &bytes, int pos)
{
    while (pos < bytes.size() && isJsonWhitespace(bytes.at(pos)))
        ++pos;
    return pos;
}

} // namespace

QVector<JsonToken> arrayElements(const JsonToken &array, bool *ok)
{
    *ok = false;
    QVector<JsonToken> result;
    const std::optional<JsonToken> validated = JsonToken::parse(array.raw);
    if (!validated || validated->kind != JsonKind::Array)
        return result;

    const QByteArray &bytes = validated->raw;
    int pos = skipWhitespace(bytes, 1);
    if (pos < bytes.size() && bytes.at(pos) == ']') {
        *ok = pos == bytes.size() - 1;
        return result;
    }

    while (pos < bytes.size()) {
        const int start = pos;
        int depth = 0;
        bool inString = false;
        bool escaped = false;
        int delimiter = -1;
        while (pos < bytes.size()) {
            const char c = bytes.at(pos);
            if (inString) {
                if (escaped) {
                    escaped = false;
                } else if (c == '\\') {
                    escaped = true;
                } else if (c == '"') {
                    inString = false;
                }
                ++pos;
                continue;
            }
            if (c == '"') {
                inString = true;
                ++pos;
                continue;
            }
            if (c == '{' || c == '[') {
                ++depth;
                ++pos;
                continue;
            }
            if (c == '}' || c == ']') {
                if (depth == 0) {
                    if (c == ']') {
                        delimiter = pos;
                        break;
                    }
                    return result;
                }
                --depth;
                ++pos;
                continue;
            }
            if (c == ',' && depth == 0) {
                delimiter = pos;
                break;
            }
            ++pos;
        }
        if (delimiter < start)
            return result;

        const QByteArray rawElement = bytes.mid(start, delimiter - start).trimmed();
        const std::optional<JsonToken> token = JsonToken::parse(rawElement);
        if (!token)
            return result;
        result.append(*token);

        const char separator = bytes.at(delimiter);
        pos = skipWhitespace(bytes, delimiter + 1);
        if (separator == ']') {
            if (delimiter != bytes.size() - 1 || pos != bytes.size())
                return QVector<JsonToken>();
            *ok = true;
            return result;
        }
        if (pos >= bytes.size() || bytes.at(pos) == ']')
            return QVector<JsonToken>(); // the whole-array validator should already exclude a trailing comma
    }
    return QVector<JsonToken>();
}

JsonToken makeArrayToken(const QVector<JsonToken> &elements)
{
    QByteArray raw("[");
    for (int i = 0; i < elements.size(); ++i) {
        if (i != 0)
            raw += ',';
        raw += elements.at(i).raw;
    }
    raw += ']';
    const std::optional<JsonToken> token = JsonToken::parse(raw);
    return token ? *token : JsonToken{ QByteArrayLiteral("[]"), JsonKind::Array };
}

FlatJsonObject objectValue(const JsonToken &object, bool *ok)
{
    if (ok)
        *ok = false;
    if (object.kind != JsonKind::Object)
        return FlatJsonObject();
    FlatJsonError error;
    FlatJsonObject result = FlatJsonObject::parse(object.raw, &error);
    if (ok)
        *ok = !error.isError();
    return result;
}

JsonToken makeObjectToken(const FlatJsonObject &object)
{
    const std::optional<JsonToken> token = JsonToken::parse(object.serialize());
    return token ? *token : JsonToken{ QByteArrayLiteral("{}"), JsonKind::Object };
}

QStringList stringArray(const JsonToken &array, bool *ok)
{
    bool arrayOk = false;
    const QVector<JsonToken> elements = arrayElements(array, &arrayOk);
    QStringList result;
    if (!arrayOk) {
        *ok = false;
        return result;
    }
    for (const JsonToken &element : elements) {
        bool stringOk = false;
        const QString value = element.toString(&stringOk);
        if (!stringOk) {
            *ok = false;
            return QStringList();
        }
        result.append(value);
    }
    *ok = true;
    return result;
}

JsonToken makeStringArrayToken(const QStringList &values)
{
    QVector<JsonToken> elements;
    elements.reserve(values.size());
    for (const QString &value : values)
        elements.append(JsonToken::fromString(value));
    return makeArrayToken(elements);
}

} // namespace files::settings::raw_json
