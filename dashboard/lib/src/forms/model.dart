// JSON Schema -> form model, as plain data and pure functions (unit tested
// without widgets). The hub validates every config for real; the checks here
// only give quick feedback while typing.
//
// Supported: objects (nested), booleans, numbers/integers with bounds,
// strings (pattern, length), enums and consts, arrays of any of these, local
// $refs ("#/$defs/..."), defaults, titles, descriptions and readOnly.
// Anything else (oneOf/anyOf/allOf, tuple arrays, ...) is edited as raw JSON.

import 'dart:convert';

import '../api/types.dart';

typedef Path = List<Object>; // String keys and int indexes

sealed class FormNode {
  FormNode({required this.title, this.description, this.defaultValue, this.readOnly = false});
  final String title;
  final String? description;
  final Object? defaultValue;
  final bool readOnly;
}

class FieldEntry {
  const FieldEntry(this.key, this.required, this.node);
  final String key;
  final bool required;
  final FormNode node;
}

class ObjectNode extends FormNode {
  ObjectNode({
    required super.title,
    super.description,
    super.defaultValue,
    super.readOnly,
    required this.fields,
    required this.open,
  });
  final List<FieldEntry> fields;
  final bool open; // extra keys allowed (kept as they are when editing)
}

class BooleanNode extends FormNode {
  BooleanNode({required super.title, super.description, super.defaultValue, super.readOnly});
}

class NumberNode extends FormNode {
  NumberNode({
    required super.title,
    super.description,
    super.defaultValue,
    super.readOnly,
    required this.integer,
    this.minimum,
    this.maximum,
    this.exclusiveMinimum,
    this.exclusiveMaximum,
    this.multipleOf,
  });
  final bool integer;
  final num? minimum;
  final num? maximum;
  final num? exclusiveMinimum;
  final num? exclusiveMaximum;
  final num? multipleOf;
}

class StringNode extends FormNode {
  StringNode({
    required super.title,
    super.description,
    super.defaultValue,
    super.readOnly,
    this.minLength,
    this.maxLength,
    this.pattern,
  });
  final int? minLength;
  final int? maxLength;
  final String? pattern;
}

class EnumNode extends FormNode {
  EnumNode({required super.title, super.description, super.defaultValue, super.readOnly, required this.options});
  final List<Object?> options;
}

class ArrayNode extends FormNode {
  ArrayNode({
    required super.title,
    super.description,
    super.defaultValue,
    super.readOnly,
    required this.items,
    this.minItems,
    this.maxItems,
  });
  final FormNode items;
  final int? minItems;
  final int? maxItems;
}

class JsonNode extends FormNode {
  JsonNode({required super.title, super.description, super.defaultValue, super.readOnly, required this.schema});
  final Json schema;
}

class Issue {
  const Issue(this.path, this.message);
  final String path; // JSON Pointer, as the hub reports it ('' is the root)
  final String message;

  @override
  bool operator ==(Object other) => other is Issue && other.path == path && other.message == message;

  @override
  int get hashCode => Object.hash(path, message);

  @override
  String toString() => '$path: $message';
}

final _units = RegExp(r'^(.*) (hz|ms|s|m|mm|deg|rad|px|fps)$', caseSensitive: false);

String humanize(String key) {
  final words = key
      .replaceAll(RegExp(r'[_-]+'), ' ')
      .replaceAllMapped(RegExp(r'([a-z])([A-Z])'), (m) => '${m[1]} ${m[2]!.toLowerCase()}')
      .trim();
  if (words.isEmpty) return key;
  // Units written as a suffix (rate_hz, radius_m) read better in parentheses.
  final unit = _units.firstMatch(words);
  final base = unit == null ? words : '${unit[1]} (${unit[2]})';
  return base[0].toUpperCase() + base.substring(1);
}

String pointer(Path path) => path.map((p) => '/${p.toString().replaceAll('~', '~0').replaceAll('/', '~1')}').join();

Json? _resolve(Json schema, Json root, Set<String> seen) {
  var current = schema;
  while (current[r'$ref'] is String) {
    final ref = current[r'$ref'] as String;
    if (!ref.startsWith('#/') || seen.contains(ref)) return null;
    seen.add(ref);
    Object? target = root;
    for (final raw in ref.substring(2).split('/')) {
      final part = raw.replaceAll('~1', '/').replaceAll('~0', '~');
      target = target is Map ? target[part] : null;
    }
    if (target is! Map) return null;
    // Sibling keywords (title, description, default) win over the target's.
    current = {...target.cast<String, Object?>(), ...current}..remove(r'$ref');
  }
  return current;
}

String? _type(Json s) {
  final t = s['type'];
  if (t is List) {
    final nonNull = t.where((x) => x != 'null').toList();
    return nonNull.length == 1 ? nonNull.first as String? : null;
  }
  if (t is String) return t;
  if (s['properties'] is Map) return 'object';
  if (s['items'] is Map) return 'array';
  return null;
}

num? _num(Object? v) => v is num ? v : null;
int? _int(Object? v) => v is int ? v : null;

FormNode buildForm(Json schema, {Json? root, String title = '', Set<String> seen = const {}}) {
  final r = root ?? schema;
  final mySeen = {...seen};
  final s = _resolve(schema, r, mySeen);
  final heading = asString(s?['title']) ?? title;
  final description = asString(s?['description']);
  final defaultValue = s?['default'];
  final readOnly = s?['readOnly'] == true;
  if (s == null) {
    return JsonNode(title: heading, schema: schema);
  }
  if (s.containsKey('oneOf') || s.containsKey('anyOf') || s.containsKey('allOf')) {
    return JsonNode(
      title: heading,
      description: description,
      defaultValue: defaultValue,
      readOnly: readOnly,
      schema: s,
    );
  }
  if (s.containsKey('const')) {
    return EnumNode(
      title: heading,
      description: description,
      defaultValue: defaultValue,
      readOnly: readOnly,
      options: [s['const']],
    );
  }
  if (s['enum'] case final List<Object?> options) {
    return EnumNode(
      title: heading,
      description: description,
      defaultValue: defaultValue,
      readOnly: readOnly,
      options: options,
    );
  }
  switch (_type(s)) {
    case 'object':
      final required = {for (final k in asList(s['required'])) k};
      return ObjectNode(
        title: heading,
        description: description,
        defaultValue: defaultValue,
        readOnly: readOnly,
        fields: [
          for (final MapEntry(:key, :value) in asJson(s['properties']).entries)
            FieldEntry(
              key,
              required.contains(key),
              buildForm(asJson(value), root: r, title: humanize(key), seen: mySeen),
            ),
        ],
        open: s['additionalProperties'] != false,
      );
    case 'boolean':
      return BooleanNode(title: heading, description: description, defaultValue: defaultValue, readOnly: readOnly);
    case 'integer' || 'number':
      return NumberNode(
        title: heading,
        description: description,
        defaultValue: defaultValue,
        readOnly: readOnly,
        integer: _type(s) == 'integer',
        minimum: _num(s['minimum']),
        maximum: _num(s['maximum']),
        exclusiveMinimum: _num(s['exclusiveMinimum']),
        exclusiveMaximum: _num(s['exclusiveMaximum']),
        multipleOf: _num(s['multipleOf']),
      );
    case 'string':
      return StringNode(
        title: heading,
        description: description,
        defaultValue: defaultValue,
        readOnly: readOnly,
        minLength: _int(s['minLength']),
        maxLength: _int(s['maxLength']),
        pattern: asString(s['pattern']),
      );
    case 'array' when s['items'] is Map:
      return ArrayNode(
        title: heading,
        description: description,
        defaultValue: defaultValue,
        readOnly: readOnly,
        items: buildForm(asJson(s['items']), root: r, title: 'Item', seen: mySeen),
        minItems: _int(s['minItems']),
        maxItems: _int(s['maxItems']),
      );
    default:
      return JsonNode(
        title: heading,
        description: description,
        defaultValue: defaultValue,
        readOnly: readOnly,
        schema: s,
      );
  }
}

Object? _clone(Object? v) => v == null ? null : jsonDecode(jsonEncode(v));

// A value for a new field or array item: the schema default, else empty.
Object? initialValue(FormNode node) {
  if (node.defaultValue != null) return _clone(node.defaultValue);
  return switch (node) {
    ObjectNode(:final fields) => <String, Object?>{
      for (final f in fields)
        if (f.required) f.key: initialValue(f.node),
    },
    BooleanNode() => false,
    NumberNode(:final minimum, :final integer) => minimum ?? (integer ? 0 : 0.0),
    StringNode() => '',
    EnumNode(:final options) => options.firstOrNull,
    ArrayNode() => <Object?>[],
    JsonNode() => null,
  };
}

Object? getAt(Object? value, Path path) {
  var current = value;
  for (final part in path) {
    if (part is int && current is List && part < current.length) {
      current = current[part];
    } else if (part is String && current is Map) {
      current = current[part];
    } else {
      return null;
    }
  }
  return current;
}

// Marks "remove this key/item" for setAt.
const Object remove = _Remove();

class _Remove {
  const _Remove();
}

// A copy of `value` with `path` set to `next` (or removed, for [remove]).
Object? setAt(Object? value, Path path, Object? next) {
  if (path.isEmpty) return next;
  final head = path.first;
  final rest = path.sublist(1);
  if (head is int) {
    final list = value is List ? [...value] : <Object?>[];
    if (identical(next, remove) && rest.isEmpty) {
      if (head < list.length) list.removeAt(head);
    } else {
      while (list.length <= head) {
        list.add(null);
      }
      list[head] = setAt(list[head], rest, next);
    }
    return list;
  }
  final obj = value is Map ? {...value.cast<String, Object?>()} : <String, Object?>{};
  final key = head as String;
  if (identical(next, remove) && rest.isEmpty) {
    obj.remove(key);
  } else {
    obj[key] = setAt(obj[key], rest, next);
  }
  return obj;
}

// What was typed into a number field, as a number, or why it isn't one.
({num? value, String? error}) parseNumber(NumberNode node, String text) {
  final t = text.trim();
  if (t.isEmpty) return (value: null, error: 'Enter a number');
  final n = num.tryParse(t);
  if (n == null || !n.isFinite) return (value: null, error: 'Not a number');
  if (node.integer) {
    if (n != n.roundToDouble()) return (value: null, error: 'Must be a whole number');
    return (value: n.toInt(), error: null);
  }
  return (value: n, error: null);
}

String _show(Object? v) => jsonEncode(v);

String _fmt(num n) => n == n.roundToDouble() && n.abs() < 1e15 ? n.toInt().toString() : n.toString();

// Quick client-side checks, mirroring the keywords the form supports.
List<Issue> validate(FormNode node, Object? value, [Path path = const []]) {
  final at = pointer(path);
  switch (node) {
    case ObjectNode(:final fields, :final open):
      if (value is! Map) return [Issue(at, 'Must be an object')];
      final issues = <Issue>[];
      for (final f in fields) {
        if (!value.containsKey(f.key)) {
          if (f.required) issues.add(Issue(pointer([...path, f.key]), 'Required'));
          continue;
        }
        issues.addAll(validate(f.node, value[f.key], [...path, f.key]));
      }
      if (!open) {
        for (final key in value.keys) {
          if (!fields.any((f) => f.key == key)) {
            issues.add(Issue(pointer([...path, '$key']), 'Not allowed by the schema'));
          }
        }
      }
      return issues;
    case BooleanNode():
      return value is bool ? const [] : [Issue(at, 'Must be true or false')];
    case NumberNode():
      if (value is! num || !value.isFinite) return [Issue(at, 'Must be a number')];
      if (node.integer && value != value.roundToDouble()) return [Issue(at, 'Must be a whole number')];
      if (node.minimum case final min? when value < min) return [Issue(at, 'Must be at least ${_fmt(min)}')];
      if (node.maximum case final max? when value > max) return [Issue(at, 'Must be at most ${_fmt(max)}')];
      if (node.exclusiveMinimum case final min? when value <= min) return [Issue(at, 'Must be more than ${_fmt(min)}')];
      if (node.exclusiveMaximum case final max? when value >= max) return [Issue(at, 'Must be less than ${_fmt(max)}')];
      if (node.multipleOf case final m? when ((value / m) - (value / m).round()).abs() > 1e-9) {
        return [Issue(at, 'Must be a multiple of ${_fmt(m)}')];
      }
      return const [];
    case StringNode(:final minLength, :final maxLength, :final pattern):
      if (value is! String) return [Issue(at, 'Must be text')];
      final length = value.runes.length;
      if (minLength != null && length < minLength) {
        return [Issue(at, minLength == 1 ? 'Required' : 'At least $minLength characters')];
      }
      if (maxLength != null && length > maxLength) return [Issue(at, 'At most $maxLength characters')];
      if (pattern != null) {
        RegExp? re;
        try {
          re = RegExp(pattern, unicode: true);
        } on FormatException {
          re = null; // the hub's validator decides
        }
        if (re != null && !re.hasMatch(value)) return [Issue(at, "Doesn't match the expected format ($pattern)")];
      }
      return const [];
    case EnumNode(:final options):
      return options.any((o) => _show(o) == _show(value))
          ? const []
          : [Issue(at, 'Must be one of ${options.map(_show).join(', ')}')];
    case ArrayNode(:final items, :final minItems, :final maxItems):
      if (value is! List) return [Issue(at, 'Must be a list')];
      return [
        if (minItems != null && value.length < minItems) Issue(at, 'At least $minItems items'),
        if (maxItems != null && value.length > maxItems) Issue(at, 'At most $maxItems items'),
        for (var i = 0; i < value.length; i++) ...validate(items, value[i], [...path, i]),
      ];
    case JsonNode():
      return const [];
  }
}

// Issues grouped by JSON Pointer, for showing next to each field. The hub's
// paths (from a 422) and ours use the same form.
Map<String, List<String>> issuesByPath(Iterable<Issue> issues) {
  final out = <String, List<String>>{};
  for (final issue in issues) {
    (out[issue.path] ??= []).add(issue.message);
  }
  return out;
}
