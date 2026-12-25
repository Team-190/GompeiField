// Draws a FormNode tree as Material inputs. Every input is keyed
// 'field:<JSON Pointer>' so tests (and the hub's 422 paths) can find it.

import 'dart:convert';

import 'package:material_ui/material_ui.dart';

import 'model.dart';

class SchemaForm extends StatelessWidget {
  const SchemaForm({
    super.key,
    required this.node,
    required this.value,
    required this.onChanged,
    this.issues = const {},
    this.enabled = true,
    this.hiddenKeys = const {},
  });

  final FormNode node;
  final Object? value;
  final ValueChanged<Object?> onChanged;
  final Map<String, List<String>> issues; // by JSON Pointer
  final bool enabled;
  final Set<String> hiddenKeys; // top-level keys not to show (kept as they are)

  @override
  Widget build(BuildContext context) => _Editor(form: this, node: node, path: const [], value: value, root: true);

  void _set(Path path, Object? next) => onChanged(setAt(value, path, next));
}

class _Editor extends StatelessWidget {
  const _Editor({
    required this.form,
    required this.node,
    required this.path,
    required this.value,
    this.root = false,
    this.onRemove,
  });

  final SchemaForm form;
  final FormNode node;
  final Path path;
  final Object? value;
  final bool root;
  final VoidCallback? onRemove;

  String get _ptr => pointer(path);
  String? get _error => form.issues[_ptr]?.join('\n');
  bool get _enabled => form.enabled && !node.readOnly;

  Widget _removeButton() =>
      IconButton(tooltip: 'Remove', icon: const Icon(Icons.close, size: 18), onPressed: _enabled ? onRemove : null);

  @override
  Widget build(BuildContext context) {
    final n = node;
    switch (n) {
      case ObjectNode():
        final obj = value is Map ? value! as Map : const <String, Object?>{};
        final children = <Widget>[
          for (final f in n.fields)
            if (!(root && form.hiddenKeys.contains(f.key)))
              if (obj.containsKey(f.key))
                Padding(
                  padding: const EdgeInsets.only(bottom: 12),
                  child: _Editor(
                    form: form,
                    node: f.node,
                    path: [...path, f.key],
                    value: obj[f.key],
                    onRemove: f.required ? null : () => form._set([...path, f.key], remove),
                  ),
                )
              else
                Padding(
                  padding: const EdgeInsets.only(bottom: 12),
                  child: Align(
                    alignment: Alignment.centerLeft,
                    child: TextButton.icon(
                      key: ValueKey('add:${pointer([...path, f.key])}'),
                      icon: const Icon(Icons.add, size: 18),
                      label: Text(f.required ? '${f.node.title} (required)' : f.node.title),
                      onPressed: _enabled ? () => form._set([...path, f.key], initialValue(f.node)) : null,
                    ),
                  ),
                ),
        ];
        if (_error != null) {
          children.add(Text(_error!, style: TextStyle(color: Theme.of(context).colorScheme.error)));
        }
        if (root) return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: children);
        return _Group(
          title: n.title,
          description: n.description,
          trailing: onRemove == null ? null : _removeButton(),
          children: children,
        );
      case BooleanNode():
        return Row(
          children: [
            Expanded(
              child: SwitchListTile(
                key: ValueKey('field:$_ptr'),
                contentPadding: EdgeInsets.zero,
                title: Text(n.title),
                subtitle: _subtitle(context, n.description, _error),
                value: value == true,
                onChanged: _enabled ? (v) => form._set(path, v) : null,
              ),
            ),
            if (onRemove != null) _removeButton(),
          ],
        );
      case NumberNode():
        return _NumberField(key: ValueKey('field:$_ptr'), editor: this, node: n);
      case StringNode():
        return _TextInput(
          key: ValueKey('field:$_ptr'),
          editor: this,
          text: value is String ? value! as String : '',
          onText: (t) => form._set(path, t),
        );
      case EnumNode():
        final options = n.options;
        final current = options.indexWhere((o) => jsonEncode(o) == jsonEncode(value));
        return Row(
          children: [
            Expanded(
              child: DropdownButtonFormField<int>(
                key: ValueKey('field:$_ptr'),
                initialValue: current < 0 ? null : current,
                decoration: _decoration(n.title, n.description, _error),
                items: [
                  for (var i = 0; i < options.length; i++)
                    DropdownMenuItem(
                      value: i,
                      child: Text(options[i] is String ? options[i]! as String : jsonEncode(options[i])),
                    ),
                ],
                onChanged: _enabled ? (i) => i == null ? null : form._set(path, options[i]) : null,
              ),
            ),
            if (onRemove != null) _removeButton(),
          ],
        );
      case ArrayNode():
        final list = value is List ? value! as List : const <Object?>[];
        final full = n.maxItems != null && list.length >= n.maxItems!;
        return _Group(
          title: n.title,
          description: n.description,
          trailing: onRemove == null ? null : _removeButton(),
          children: [
            for (var i = 0; i < list.length; i++)
              Padding(
                padding: const EdgeInsets.only(bottom: 8),
                child: _Editor(
                  form: form,
                  node: n.items,
                  path: [...path, i],
                  value: list[i],
                  onRemove: () => form._set([...path, i], remove),
                ),
              ),
            if (_error != null) Text(_error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
            Align(
              alignment: Alignment.centerLeft,
              child: TextButton.icon(
                key: ValueKey('append:$_ptr'),
                icon: const Icon(Icons.add, size: 18),
                label: const Text('Add'),
                onPressed: _enabled && !full ? () => form._set([...path, list.length], initialValue(n.items)) : null,
              ),
            ),
          ],
        );
      case JsonNode():
        return _JsonField(key: ValueKey('field:$_ptr'), editor: this);
    }
  }
}

InputDecoration _decoration(String title, String? description, String? error) => InputDecoration(
  labelText: title,
  helperText: description,
  helperMaxLines: 3,
  errorText: error,
  errorMaxLines: 3,
  border: const OutlineInputBorder(),
);

Widget? _subtitle(BuildContext context, String? description, String? error) {
  if (error != null) return Text(error, style: TextStyle(color: Theme.of(context).colorScheme.error));
  return description == null ? null : Text(description);
}

class _Group extends StatelessWidget {
  const _Group({required this.title, this.description, this.trailing, required this.children});
  final String title;
  final String? description;
  final Widget? trailing;
  final List<Widget> children;

  @override
  Widget build(BuildContext context) => Card.outlined(
    margin: EdgeInsets.zero,
    child: Padding(
      padding: const EdgeInsets.fromLTRB(16, 8, 8, 8),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Expanded(child: Text(title, style: Theme.of(context).textTheme.titleSmall)),
              ?trailing,
            ],
          ),
          if (description != null) Text(description!, style: Theme.of(context).textTheme.bodySmall),
          const SizedBox(height: 8),
          ...children,
        ],
      ),
    ),
  );
}

// A text input that keeps what was typed while the form value catches up,
// and takes the form value when it changes from elsewhere.
class _TextInput extends StatefulWidget {
  const _TextInput({
    super.key,
    required this.editor,
    required this.text,
    required this.onText,
    this.localError,
    this.keyboard,
    this.multiline = false,
  });
  final _Editor editor;
  final String text;
  final ValueChanged<String> onText;
  final String? localError;
  final TextInputType? keyboard;
  final bool multiline;

  @override
  State<_TextInput> createState() => _TextInputState();
}

class _TextInputState extends State<_TextInput> {
  late final TextEditingController _controller = TextEditingController(text: widget.text);

  @override
  void didUpdateWidget(_TextInput old) {
    super.didUpdateWidget(old);
    if (widget.text != old.text && widget.text != _controller.text) {
      _controller.text = widget.text;
    }
  }

  @override
  void dispose() {
    _controller.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final e = widget.editor;
    return Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Expanded(
          child: TextField(
            controller: _controller,
            enabled: e._enabled,
            keyboardType: widget.keyboard,
            maxLines: widget.multiline ? 8 : 1,
            minLines: widget.multiline ? 3 : 1,
            style: widget.multiline ? const TextStyle(fontFamily: 'monospace') : null,
            decoration: _decoration(e.node.title, e.node.description, widget.localError ?? e._error),
            onChanged: widget.onText,
          ),
        ),
        if (e.onRemove != null) e._removeButton(),
      ],
    );
  }
}

class _NumberField extends StatefulWidget {
  const _NumberField({super.key, required this.editor, required this.node});
  final _Editor editor;
  final NumberNode node;

  @override
  State<_NumberField> createState() => _NumberFieldState();
}

class _NumberFieldState extends State<_NumberField> {
  String? _localError;
  late String _text = _show(widget.editor.value);

  static String _show(Object? v) =>
      v is num ? (v is double && v == v.roundToDouble() ? v.toStringAsFixed(1) : '$v') : '';

  @override
  void didUpdateWidget(_NumberField old) {
    super.didUpdateWidget(old);
    final parsed = parseNumber(widget.node, _text).value;
    if (widget.editor.value != parsed && widget.editor.value is num) {
      _text = _show(widget.editor.value);
      _localError = null;
    }
  }

  @override
  Widget build(BuildContext context) => _TextInput(
    editor: widget.editor,
    text: _text,
    localError: _localError,
    keyboard: TextInputType.numberWithOptions(decimal: !widget.node.integer, signed: true),
    onText: (t) {
      _text = t;
      final parsed = parseNumber(widget.node, t);
      setState(() => _localError = parsed.error);
      if (parsed.value != null) widget.editor.form._set(widget.editor.path, parsed.value);
    },
  );
}

class _JsonField extends StatefulWidget {
  const _JsonField({super.key, required this.editor});
  final _Editor editor;

  @override
  State<_JsonField> createState() => _JsonFieldState();
}

class _JsonFieldState extends State<_JsonField> {
  String? _localError;
  late String _text = prettyValue(widget.editor.value);

  static String prettyValue(Object? v) => const JsonEncoder.withIndent('  ').convert(v);

  @override
  Widget build(BuildContext context) => _TextInput(
    editor: widget.editor,
    text: _text,
    multiline: true,
    localError: _localError,
    onText: (t) {
      _text = t;
      try {
        final v = jsonDecode(t);
        setState(() => _localError = null);
        widget.editor.form._set(widget.editor.path, v);
      } on FormatException {
        setState(() => _localError = 'Not valid JSON');
      }
    },
  );
}
