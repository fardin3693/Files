// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 5, slice 2 — raw-preserving flat JSON object document.
//
// Why not QJsonDocument: the settings contract (docs/OMARCHY-SETTINGS-
// INVENTORY.md §5.2, §5.4) requires that unknown keys and *raw values* survive
// a read/modify/write untouched, that a type-mismatched value keeps its
// original token until the user changes that key, and that unsigned 64-bit
// integers are representable. QJsonDocument normalizes every number to a
// double (losing integers above 2^53 and the `1.0` vs `1` lexeme), reorders
// nothing but re-serializes everything, and cannot hold an opaque token.
//
// This layer therefore validates the JSON text with its own scanner and keeps
// each top-level member as `{ decoded key, raw value bytes }`. Typed access
// decodes the raw token on demand. Nested arrays/objects are handed to Qt's
// QJsonArray/QJsonObject for *convenience access only* — their raw bytes are
// still what gets written back unless the caller replaces the member.
//
// Grammar: RFC 8259 JSON. The root must be an object for a settings store;
// duplicate keys keep the first member's position and the last member's value
// (matching the reference's Dictionary indexer, see inventory §1.2). Nesting
// is capped (kMaxDepth) so hostile input cannot exhaust the stack.

#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <optional>

namespace files::settings {

enum class JsonKind { Null, Bool, Number, String, Array, Object };

// One complete JSON value as its exact source bytes plus its syntactic kind.
struct JsonToken {
    QByteArray raw;
    JsonKind kind = JsonKind::Null;

    // Validate `bytes` as exactly one JSON value (surrounding whitespace
    // allowed and trimmed). std::nullopt if it is not valid JSON.
    static std::optional<JsonToken> parse(const QByteArray &bytes);

    static JsonToken null();
    static JsonToken fromBool(bool value);
    static JsonToken fromInt(qint64 value);
    static JsonToken fromUInt(quint64 value);
    // Non-finite doubles are not JSON; std::nullopt in that case.
    static std::optional<JsonToken> fromDouble(double value);
    static JsonToken fromString(const QString &value);
    static JsonToken fromArray(const QJsonArray &value);
    static JsonToken fromObject(const QJsonObject &value);

    // Typed decoding. `ok` is false (and the return value unspecified) when the
    // token's kind or range does not fit the requested type. An integer is a
    // Number whose lexeme has no fraction/exponent and fits the target range;
    // a double accepts any Number lexeme.
    bool toBool(bool *ok) const;
    qint64 toInt(bool *ok) const;
    quint64 toUInt(bool *ok) const;
    double toDouble(bool *ok) const;
    QString toString(bool *ok) const;
    QJsonArray toArray(bool *ok) const;
    QJsonObject toObject(bool *ok) const;

    bool isIntegerLexeme() const;
    bool operator==(const JsonToken &other) const { return kind == other.kind && raw == other.raw; }
    bool operator!=(const JsonToken &other) const { return !(*this == other); }
};

struct JsonMember {
    QString key;        // decoded member name (used for lookup)
    JsonToken value;
    QByteArray rawKey;  // the key's exact source literal when parsed; empty
                        // for members created in memory (then `key` is
                        // re-encoded on serialization)
};

enum class FlatJsonErrorKind {
    None,
    Syntax,         // malformed JSON (offset points at the failing byte)
    NonObjectRoot,  // valid JSON, but the root is not an object
    TooDeep         // nesting beyond kMaxDepth
};

struct FlatJsonError {
    FlatJsonErrorKind kind = FlatJsonErrorKind::None;
    qint64 offset = -1;
    QString message;

    bool isError() const { return kind != FlatJsonErrorKind::None; }
};

// An ordered flat JSON object whose member values are opaque tokens.
class FlatJsonObject {
public:
    static constexpr int kMaxDepth = 64;

    static FlatJsonObject parse(const QByteArray &text, FlatJsonError *error);

    // Pretty-printed UTF-8 (two-space indent, members in order, each raw
    // value verbatim, trailing newline). An empty object serializes as "{}\n".
    QByteArray serialize() const;

    const QVector<JsonMember> &members() const { return m_members; }
    int size() const { return m_members.size(); }
    bool isEmpty() const { return m_members.isEmpty(); }
    bool contains(const QString &key) const { return indexOf(key) >= 0; }
    const JsonToken *find(const QString &key) const;

    // set() keeps an existing member's position; a new member is appended.
    void set(const QString &key, const JsonToken &value);
    // insertFront() places/moves the member first (used for $schemaVersion).
    void insertFront(const QString &key, const JsonToken &value);
    bool remove(const QString &key);
    void clear() { m_members.clear(); }

    bool operator==(const FlatJsonObject &other) const;

private:
    int indexOf(const QString &key) const;
    QVector<JsonMember> m_members;
};

// Encode a QString as a JSON string literal (with quotes). Exposed for tests.
QByteArray encodeJsonString(const QString &value);

} // namespace files::settings
