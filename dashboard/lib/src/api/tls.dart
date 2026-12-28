// Pinning the hub's certificate (decision D4). The hub's certificate is
// self-signed, so the app trusts no CA for it: every connection calls back
// here, and only the pinned SHA-256 fingerprint is accepted.

import 'dart:async';
import 'dart:io';

import 'package:crypto/crypto.dart';

// "AB:CD:...", the form the hub prints (GET /api/v1/hub, mDNS `fp`,
// `gompeifieldd tls-fingerprint`).
String fingerprintOf(List<int> der) =>
    sha256.convert(der).bytes.map((b) => b.toRadixString(16).padLeft(2, '0').toUpperCase()).join(':');

String normalizeFingerprint(String text) {
  final hex = text.replaceAll(RegExp(r'[^0-9a-fA-F]'), '').toUpperCase();
  final pairs = [for (var i = 0; i + 1 < hex.length; i += 2) hex.substring(i, i + 2)];
  return pairs.join(':');
}

bool isFingerprint(String text) => RegExp(r'^([0-9A-F]{2}:){31}[0-9A-F]{2}$').hasMatch(text);

// Every TLS connection to a hub goes through one of these.
class PinnedTls {
  PinnedTls(this.pin);

  final String? pin;
  // The fingerprint last refused, so the app can say the certificate changed.
  String? lastRejected;

  SecurityContext get context => SecurityContext(withTrustedRoots: false);

  bool accept(X509Certificate cert) {
    final seen = fingerprintOf(cert.der);
    if (pin != null && seen == pin) {
      return true;
    }
    lastRejected = seen;
    return false;
  }

  HttpClient httpClient() {
    final client = HttpClient(context: context)
      ..connectionTimeout = const Duration(seconds: 5)
      ..idleTimeout = const Duration(seconds: 15);
    client.badCertificateCallback = (cert, host, port) => accept(cert);
    return client;
  }
}

// Reads a hub's certificate fingerprint without trusting it, for the
// "do you trust this hub?" step.
Future<String> fetchFingerprint(String host, int port, {Duration timeout = const Duration(seconds: 5)}) async {
  X509Certificate? seen;
  final socket = await SecureSocket.connect(
    host,
    port,
    context: SecurityContext(withTrustedRoots: false),
    timeout: timeout,
    onBadCertificate: (cert) {
      seen = cert;
      return true;
    },
  );
  final cert = seen ?? socket.peerCertificate; // coverage:ignore-line all are bad without trusted roots
  socket.destroy();
  if (cert == null) {
    // coverage:ignore-line a TLS server always sends one
    throw const TlsException('the hub sent no certificate');
  }
  return fingerprintOf(cert.der);
}
