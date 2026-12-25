import 'package:material_ui/material_ui.dart';

import '../api/types.dart';
import '../state/hub_connection.dart';
import 'schema_editor.dart';

// The shared field config (schemas/field-config.schema.json). Its version is
// managed here: a save sends the current version + 1, as the hub requires.
class FieldScreen extends StatelessWidget {
  const FieldScreen({super.key, required this.connection});
  final HubConnection connection;

  @override
  Widget build(BuildContext context) => SchemaEditor(
    connection: connection,
    remoteVersions: connection.fieldChanges,
    hiddenKeys: const {'version'},
    savedMessage: 'Field config saved',
    load: () async {
      final (schema, field) = await both(connection.api.fieldSchema(), connection.api.field());
      return Loaded(schema, field, asInt(field['version']) ?? 0);
    },
    save: (draft, basedOn) async {
      final saved = await connection.api.putField({...draft, 'version': basedOn + 1});
      return (saved, asInt(saved['version']) ?? basedOn + 1);
    },
  );
}
