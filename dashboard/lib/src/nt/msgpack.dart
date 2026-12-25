// MessagePack, as much as NT4 uses: nil, booleans, integers, floats,
// strings, binary, arrays and maps. Decoding reads a sequence of values
// (an NT4 binary frame holds several).

import 'dart:convert';
import 'dart:typed_data';

class MsgpackReader {
  MsgpackReader(Uint8List bytes) : _data = ByteData.sublistView(bytes), _bytes = bytes;

  final ByteData _data;
  final Uint8List _bytes;
  int _offset = 0;

  bool get done => _offset >= _bytes.length;

  void _need(int n) {
    if (_offset + n > _bytes.length) {
      throw const FormatException('msgpack: truncated');
    }
  }

  int _u8() {
    _need(1);
    return _data.getUint8(_offset++);
  }

  int _read(int n, int Function(int) get) {
    _need(n);
    final v = get(_offset);
    _offset += n;
    return v;
  }

  Uint8List _take(int n) {
    _need(n);
    final out = Uint8List.sublistView(_bytes, _offset, _offset + n);
    _offset += n;
    return out;
  }

  Object? read() {
    final b = _u8();
    if (b <= 0x7f) return b;
    if (b >= 0xe0) return b - 0x100;
    if (b >= 0xa0 && b <= 0xbf) return utf8.decode(_take(b & 0x1f), allowMalformed: true);
    if (b >= 0x90 && b <= 0x9f) return _array(b & 0x0f);
    if (b >= 0x80 && b <= 0x8f) return _map(b & 0x0f);
    switch (b) {
      case 0xc0:
        return null;
      case 0xc2:
        return false;
      case 0xc3:
        return true;
      case 0xc4:
        return Uint8List.fromList(_take(_u8()));
      case 0xc5:
        return Uint8List.fromList(_take(_read(2, (o) => _data.getUint16(o))));
      case 0xc6:
        return Uint8List.fromList(_take(_read(4, (o) => _data.getUint32(o))));
      case 0xca:
        _need(4);
        final f = _data.getFloat32(_offset);
        _offset += 4;
        return f;
      case 0xcb:
        _need(8);
        final d = _data.getFloat64(_offset);
        _offset += 8;
        return d;
      case 0xcc:
        return _u8();
      case 0xcd:
        return _read(2, (o) => _data.getUint16(o));
      case 0xce:
        return _read(4, (o) => _data.getUint32(o));
      case 0xcf:
        return _read(8, (o) => _data.getUint64(o));
      case 0xd0:
        return _read(1, (o) => _data.getInt8(o));
      case 0xd1:
        return _read(2, (o) => _data.getInt16(o));
      case 0xd2:
        return _read(4, (o) => _data.getInt32(o));
      case 0xd3:
        return _read(8, (o) => _data.getInt64(o));
      case 0xd9:
        return utf8.decode(_take(_u8()), allowMalformed: true);
      case 0xda:
        return utf8.decode(_take(_read(2, (o) => _data.getUint16(o))), allowMalformed: true);
      case 0xdb:
        return utf8.decode(_take(_read(4, (o) => _data.getUint32(o))), allowMalformed: true);
      case 0xdc:
        return _array(_read(2, (o) => _data.getUint16(o)));
      case 0xdd:
        return _array(_read(4, (o) => _data.getUint32(o)));
      case 0xde:
        return _map(_read(2, (o) => _data.getUint16(o)));
      case 0xdf:
        return _map(_read(4, (o) => _data.getUint32(o)));
      default:
        throw FormatException('msgpack: unsupported type 0x${b.toRadixString(16)}');
    }
  }

  List<Object?> _array(int n) => [for (var i = 0; i < n; i++) read()];

  Map<Object?, Object?> _map(int n) => {for (var i = 0; i < n; i++) read(): read()};
}

List<Object?> decodeAll(Uint8List bytes) {
  final reader = MsgpackReader(bytes);
  return [for (; !reader.done;) reader.read()];
}

// Encoding, for the NT4 time-sync message and for tests.
Uint8List encode(Object? value) {
  final out = BytesBuilder(copy: false);
  void put(Object? v) {
    final b = ByteData(9);
    if (v == null) {
      out.addByte(0xc0);
    } else if (v is bool) {
      out.addByte(v ? 0xc3 : 0xc2);
    } else if (v is int) {
      if (v >= 0 && v <= 0x7f) {
        out.addByte(v);
      } else if (v < 0 && v >= -32) {
        out.addByte(v + 0x100);
      } else {
        b.setUint8(0, 0xd3);
        b.setInt64(1, v);
        out.add(b.buffer.asUint8List(0, 9));
      }
    } else if (v is double) {
      b.setUint8(0, 0xcb);
      b.setFloat64(1, v);
      out.add(b.buffer.asUint8List(0, 9));
    } else if (v is String) {
      final s = utf8.encode(v);
      b.setUint8(0, 0xdb);
      b.setUint32(1, s.length);
      out
        ..add(b.buffer.asUint8List(0, 5))
        ..add(s);
    } else if (v is Uint8List) {
      b.setUint8(0, 0xc6);
      b.setUint32(1, v.length);
      out
        ..add(b.buffer.asUint8List(0, 5))
        ..add(v);
    } else if (v is List) {
      b.setUint8(0, 0xdd);
      b.setUint32(1, v.length);
      out.add(b.buffer.asUint8List(0, 5));
      v.forEach(put);
    } else if (v is Map) {
      b.setUint8(0, 0xdf);
      b.setUint32(1, v.length);
      out.add(b.buffer.asUint8List(0, 5));
      v.forEach((k, x) {
        put(k);
        put(x);
      });
    } else {
      throw ArgumentError('msgpack: cannot encode ${v.runtimeType}');
    }
  }

  put(value);
  return out.takeBytes();
}
