// Finding hubs on the field network: they announce _gompeifield._tcp over
// mDNS with TXT keys version, api, nt_port, tls ("1"/"0") and fp (the
// certificate fingerprint).

import 'dart:async';
import 'dart:io';

import 'package:multicast_dns/multicast_dns.dart';

import 'client.dart';

class DiscoveredHub {
  const DiscoveredHub({required this.name, required this.endpoint, this.fingerprint, this.version});
  final String name;
  final HubEndpoint endpoint;
  final String? fingerprint;
  final String? version;
}

Map<String, String> parseTxt(String text) => {
  for (final line in text.split('\n'))
    if (line.contains('=')) line.substring(0, line.indexOf('=')): line.substring(line.indexOf('=') + 1),
};

// coverage:ignore-start opens the real network and tests stay off it
MDnsClient _networkClient() => MDnsClient(
  rawDatagramSocketFactory: (host, port, {reuseAddress = true, reusePort = false, ttl = 1}) =>
      RawDatagramSocket.bind(host, port, reuseAddress: true, reusePort: !Platform.isWindows, ttl: ttl),
);
// coverage:ignore-end

// One browse of the network, `timeout` long. Errors (no multicast, port
// 5353 unavailable) end it quietly: discovery is a convenience.
Stream<DiscoveredHub> discoverHubs({Duration timeout = const Duration(seconds: 3), MDnsClient? mdns}) async* {
  final client = mdns ?? _networkClient(); // coverage:ignore-line tests always pass one
  try {
    await client.start();
  } on Object {
    return;
  }
  final seen = <String>{};
  try {
    await for (final ptr in client.lookup<PtrResourceRecord>(
      ResourceRecordQuery.serverPointer('_gompeifield._tcp.local'),
      timeout: timeout,
    )) {
      await for (final srv in client.lookup<SrvResourceRecord>(
        ResourceRecordQuery.service(ptr.domainName),
        timeout: timeout,
      )) {
        final txt = <String, String>{};
        await for (final t in client.lookup<TxtResourceRecord>(
          ResourceRecordQuery.text(ptr.domainName),
          timeout: timeout,
        )) {
          txt.addAll(parseTxt(t.text));
        }
        await for (final ip in client.lookup<IPAddressResourceRecord>(
          ResourceRecordQuery.addressIPv4(srv.target),
          timeout: timeout,
        )) {
          final scheme = txt['tls'] == '0' ? 'http' : 'https';
          final endpoint = HubEndpoint(Uri(scheme: scheme, host: ip.address.address, port: srv.port));
          if (seen.add(endpoint.toString())) {
            yield DiscoveredHub(
              name: ptr.domainName.split('._gompeifield').first,
              endpoint: endpoint,
              fingerprint: txt['fp'],
              version: txt['version'],
            );
          }
        }
      }
    }
  } on Object {
    // coverage:ignore-line only without a network
    // see above
  } finally {
    client.stop();
  }
}
