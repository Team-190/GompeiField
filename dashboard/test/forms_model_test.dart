import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/forms/model.dart';

// tools/hellofield/config.schema.json
const helloField = <String, Object?>{
  'type': 'object',
  'additionalProperties': false,
  'properties': {
    'publish_rate_hz': {'type': 'number', 'minimum': 1, 'maximum': 100, 'default': 10},
    'fake_pose_radius_m': {'type': 'number', 'minimum': 0, 'maximum': 8, 'default': 2},
  },
};

void main() {
  group('humanize', () {
    test('keys read as labels, units in parentheses', () {
      expect(humanize('publish_rate_hz'), 'Publish rate (hz)');
      expect(humanize('fake_pose_radius_m'), 'Fake pose radius (m)');
      expect(humanize('teamNumber'), 'Team number');
      expect(humanize('tag-layout'), 'Tag layout');
      expect(humanize('_'), '_');
    });
  });

  test('pointer escapes like RFC 6901', () {
    expect(pointer([]), '');
    expect(pointer(['a', 0, 'b']), '/a/0/b');
    expect(pointer(['a/b', 'c~d']), '/a~1b/c~0d');
  });

  group('buildForm', () {
    test('an object of numbers', () {
      final node = buildForm(helloField) as ObjectNode;
      expect(node.open, isFalse);
      expect(node.fields.map((f) => f.key), ['publish_rate_hz', 'fake_pose_radius_m']);
      final rate = node.fields.first.node as NumberNode;
      expect(rate.title, 'Publish rate (hz)');
      expect((rate.minimum, rate.maximum, rate.integer, rate.defaultValue), (1, 100, false, 10));
    });

    test('kinds, required, refs, enums and the raw-JSON fallback', () {
      final node = buildForm({
        'type': 'object',
        'required': ['season'],
        r'$defs': {
          'team': {'type': 'integer', 'minimum': 1, 'title': 'Team'},
        },
        'properties': {
          'season': {'type': 'integer'},
          'name': {'type': 'string', 'maxLength': 8, 'pattern': '^[a-z]+\$'},
          'enabled': {'type': 'boolean'},
          'phase': {
            'enum': ['auto', 'teleop'],
          },
          'fixed': {'const': 3},
          'teams': {
            'type': 'array',
            'items': {r'$ref': r'#/$defs/team'},
            'maxItems': 6,
          },
          'nested': {
            'type': 'object',
            'properties': {
              'x': {
                'type': ['number', 'null'],
              },
            },
          },
          'layout': {
            'oneOf': [
              {'type': 'object'},
              {'type': 'string'},
            ],
          },
          'missing': {r'$ref': r'#/$defs/nope'},
          'loop': {r'$ref': '#/properties/loop'},
          'readonly': {'type': 'string', 'readOnly': true},
        },
      }) as ObjectNode;
      FormNode field(String key) => node.fields.firstWhere((f) => f.key == key).node;
      expect(node.fields.firstWhere((f) => f.key == 'season').required, isTrue);
      expect(node.fields.firstWhere((f) => f.key == 'name').required, isFalse);
      expect(field('season'), isA<NumberNode>().having((n) => n.integer, 'integer', true));
      expect(field('name'), isA<StringNode>().having((n) => n.maxLength, 'maxLength', 8));
      expect(field('enabled'), isA<BooleanNode>());
      expect(field('phase'), isA<EnumNode>().having((n) => n.options, 'options', ['auto', 'teleop']));
      expect(field('fixed'), isA<EnumNode>().having((n) => n.options, 'options', [3]));
      final teams = field('teams') as ArrayNode;
      expect(teams.maxItems, 6);
      expect(teams.items, isA<NumberNode>().having((n) => n.title, 'title', 'Team'));
      expect((field('nested') as ObjectNode).fields.single.node, isA<NumberNode>());
      expect(field('layout'), isA<JsonNode>());
      expect(field('missing'), isA<JsonNode>());
      expect(field('loop'), isA<JsonNode>());
      expect(field('readonly').readOnly, isTrue);
    });
  });

  test('initialValue uses defaults, else empty values, with required keys', () {
    final node = buildForm({
      'type': 'object',
      'required': ['a', 'b'],
      'properties': {
        'a': {'type': 'integer', 'minimum': 3},
        'b': {'type': 'string'},
        'c': {'type': 'boolean'},
        'd': {'type': 'number', 'default': 1.5},
      },
    }) as ObjectNode;
    expect(initialValue(node), {'a': 3, 'b': ''});
    expect(initialValue(node.fields.last.node), 1.5);
  });

  test('setAt copies, sets and removes; getAt reads', () {
    final original = <String, Object?>{
      'a': {
        'b': [1, 2, 3],
      },
    };
    final changed = setAt(original, ['a', 'b', 1], 20);
    expect(changed, {
      'a': {
        'b': [1, 20, 3],
      },
    });
    expect(original, {
      'a': {
        'b': [1, 2, 3],
      },
    }, reason: 'not mutated');
    expect(setAt(changed, ['a', 'b', 0], remove), {
      'a': {
        'b': [20, 3],
      },
    });
    expect(setAt(changed, ['a'], remove), <String, Object?>{});
    expect(setAt(null, ['x', 'y'], true), {
      'x': {'y': true},
    });
    expect(getAt(changed, ['a', 'b', 2]), 3);
    expect(getAt(changed, ['a', 'z', 2]), isNull);
  });

  test('parseNumber', () {
    final number = NumberNode(title: 'n', integer: false);
    final integer = NumberNode(title: 'i', integer: true);
    expect(parseNumber(number, ' 2.5 ').value, 2.5);
    expect(parseNumber(number, '').error, 'Enter a number');
    expect(parseNumber(number, 'abc').error, 'Not a number');
    expect(parseNumber(integer, '4').value, 4);
    expect(parseNumber(integer, '4.0').value, 4);
    expect(parseNumber(integer, '4.5').error, 'Must be a whole number');
  });

  group('validate', () {
    final node = buildForm(helloField);

    test('accepts the default config', () {
      expect(validate(node, {'publish_rate_hz': 10, 'fake_pose_radius_m': 2}), isEmpty);
    });

    test('reports at the same paths the hub does', () {
      expect(validate(node, {'publish_rate_hz': 500, 'fake_pose_radius_m': -1, 'extra': 1}), [
        const Issue('/publish_rate_hz', 'Must be at most 100'),
        const Issue('/fake_pose_radius_m', 'Must be at least 0'),
        const Issue('/extra', 'Not allowed by the schema'),
      ]);
      expect(validate(node, 'nope'), [const Issue('', 'Must be an object')]);
    });

    test('every keyword the form supports', () {
      FormNode one(Map<String, Object?> schema) => buildForm(schema);
      expect(validate(one({'type': 'integer'}), 1.5), [const Issue('', 'Must be a whole number')]);
      expect(validate(one({'type': 'number', 'exclusiveMinimum': 0}), 0), [const Issue('', 'Must be more than 0')]);
      expect(validate(one({'type': 'number', 'exclusiveMaximum': 1}), 1), [const Issue('', 'Must be less than 1')]);
      expect(validate(one({'type': 'number', 'multipleOf': 0.5}), 0.75), [
        const Issue('', 'Must be a multiple of 0.5'),
      ]);
      expect(validate(one({'type': 'number', 'multipleOf': 0.1}), 0.3), isEmpty, reason: 'float slack');
      expect(validate(one({'type': 'string', 'minLength': 1}), ''), [const Issue('', 'Required')]);
      expect(validate(one({'type': 'string', 'maxLength': 2}), 'abc'), [const Issue('', 'At most 2 characters')]);
      expect(validate(one({'type': 'string', 'pattern': '^[a-z]+\$'}), 'A'), hasLength(1));
      expect(
        validate(one({'type': 'string', 'pattern': '('}), 'A'),
        isEmpty,
        reason: 'a bad pattern is the hub\'s call',
      );
      expect(validate(one({'type': 'boolean'}), 'yes'), [const Issue('', 'Must be true or false')]);
      expect(
        validate(
          one({
            'enum': ['a', 'b'],
          }),
          'c',
        ),
        [const Issue('', 'Must be one of "a", "b"')],
      );
      expect(
        validate(
          one({
            'type': 'array',
            'items': {'type': 'integer'},
            'minItems': 1,
            'maxItems': 2,
          }),
          [1, 'x', 3],
        ),
        [const Issue('', 'At most 2 items'), const Issue('/1', 'Must be a number')],
      );
      expect(
        validate(
          one({
            'type': 'object',
            'required': ['a'],
            'properties': {
              'a': {'type': 'string'},
            },
          }),
          <String, Object?>{},
        ),
        [const Issue('/a', 'Required')],
      );
      expect(
        validate(
          one({
            'oneOf': [
              {'type': 'string'},
            ],
          }),
          42,
        ),
        isEmpty,
      );
    });
  });

  test('issuesByPath groups hub and local issues together', () {
    final grouped = issuesByPath([const Issue('/a', 'one'), const Issue('', 'root'), const Issue('/a', 'two')]);
    expect(grouped, {
      '/a': ['one', 'two'],
      '': ['root'],
    });
  });

  test('schemas that leave things out, and values of the wrong kind', () {
    expect(buildForm({r'$ref': 'https://elsewhere/schema'}), isA<JsonNode>());
    final node = buildForm({
      'properties': {
        'name': {'type': 'string'},
        'teams': {
          'items': {'type': 'integer'},
          'minItems': 2,
        },
      },
    });
    expect(node, isA<ObjectNode>());
    List<Object?> issues(Object? value) => [for (final i in validate(node, value)) '$i'];
    expect(issues({'name': 5, 'teams': 'x'}), ['/name: Must be text', '/teams: Must be a list']);
    expect(
      issues({
        'teams': [190],
      }),
      ['/teams: At least 2 items'],
    );
  });

  test('issues compare and print', () {
    const issue = Issue('/rate', 'too fast');
    expect(issue, Issue('/rate', ['too', 'fast'].join(' ')));
    expect(issue.hashCode, Issue('/rate', ['too', 'fast'].join(' ')).hashCode);
    expect('$issue', '/rate: too fast');
  });
}
