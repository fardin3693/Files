// Copyright (c) Files Community. Licensed under the MIT License.
//
// Small raw-preserving helpers for nested JSON values used by preference
// adapters. They deliberately operate on JsonToken/FlatJsonObject rather than
// QJsonDocument, so an unrelated edit does not normalize unknown member values.

#pragma once

#include "settings/flat_json.h"

#include <QStringList>
#include <QVector>

namespace files::settings::raw_json {

// Split one validated JSON array into exact value tokens. Surrounding array
// whitespace is not part of an element; every element's own token bytes are
// retained exactly.
QVector<JsonToken> arrayElements(const JsonToken &array, bool *ok);
JsonToken makeArrayToken(const QVector<JsonToken> &elements);

// Object values use the existing top-level raw-preserving object scanner.
FlatJsonObject objectValue(const JsonToken &object, bool *ok);
JsonToken makeObjectToken(const FlatJsonObject &object);

QStringList stringArray(const JsonToken &array, bool *ok);
JsonToken makeStringArrayToken(const QStringList &values);

} // namespace files::settings::raw_json
