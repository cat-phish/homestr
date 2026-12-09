"""Publish LAN advertisements for the hub without opening a host-side API."""

import json
import re
import socket
import time
from threading import Lock
from pathlib import Path

from zeroconf import IPVersion, ServiceBrowser, Zeroconf

HUE = "_hue._tcp.local."
ESPHOME = "_esphomelib._tcp.local."
SNAPSHOT = Path("/discovery/devices.json")
SEARCH = (
    b"M-SEARCH * HTTP/1.1\r\n"
    b"HOST: 239.255.255.250:1900\r\n"
    b'MAN: "ssdp:discover"\r\n'
    b"MX: 2\r\nST: upnp:rootdevice\r\n\r\n"
)


def advertisement(kind, identity, address, **fields):
    identity = identity.lower().replace(":", "")
    size = 16 if kind == "hue" else 12
    if re.fullmatch(rf"[0-9a-f]{{{size}}}", identity):
        return {"kind": kind, "identity": identity, "address": address, **fields}
    return None


def mdns_records(zeroconf, listeners):
    for service, listener in listeners.items():
        for name in listener.snapshot():
            info = zeroconf.get_service_info(service, name, timeout=500)
            if not info:
                continue
            addresses = info.parsed_addresses(IPVersion.V4Only)
            if not addresses:
                continue
            props = {key: (value or b"").decode(errors="replace")
                     for key, value in info.properties.items()}
            if service == HUE:
                if info.port in (80, 443):
                    yield advertisement("hue", props.get(b"bridgeid", ""), addresses[0])
                continue
            hostname = info.server.rstrip(".")
            label = props.get(b"friendly_name") or name.removesuffix("." + ESPHOME)
            if hostname.lower().startswith("echo-dot-") or label.lower().startswith("echo dot"):
                yield advertisement("echo", props.get(b"mac", ""), addresses[0],
                                    port=info.port, hostname=hostname, name=label)


def ssdp_records():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.sendto(SEARCH, ("239.255.255.250", 1900))
        deadline = time.monotonic() + 2.5
        while (remaining := deadline - time.monotonic()) > 0:
            sock.settimeout(remaining)
            try:
                packet, (address, _) = sock.recvfrom(4096)
            except TimeoutError:
                break
            for line in packet.decode("latin-1").splitlines():
                key, _, value = line.partition(":")
                if key.lower() == "hue-bridgeid":
                    yield advertisement("hue", value.strip(), address)


def run():
    with Zeroconf(ip_version=IPVersion.V4Only) as zeroconf:
        listeners = {service: ServiceNames() for service in (HUE, ESPHOME)}
        browsers = [ServiceBrowser(zeroconf, service, listener=listener)
                    for service, listener in listeners.items()]
        try:
            while True:
                records = {}
                for record in (*ssdp_records(), *mdns_records(zeroconf, listeners)):
                    if record:
                        key = record["kind"], record["identity"], record["address"]
                        records[key] = record
                temporary = SNAPSHOT.with_suffix(".tmp")
                temporary.write_text(json.dumps(list(records.values())), encoding="utf-8")
                temporary.replace(SNAPSHOT)
                time.sleep(3)
        finally:
            for browser in browsers:
                browser.cancel()


class ServiceNames:
    def __init__(self):
        self.names = set()
        self.lock = Lock()

    def snapshot(self):
        with self.lock:
            return tuple(sorted(self.names))

    def add_service(self, zeroconf, service, name):
        with self.lock:
            self.names.add(name)

    def update_service(self, zeroconf, service, name):
        pass

    def remove_service(self, zeroconf, service, name):
        with self.lock:
            self.names.discard(name)


if __name__ == "__main__":
    run()
