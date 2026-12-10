"""Translate HomeStr commands into encrypted ESPHome media-player calls."""

import asyncio
import json
import logging
import os
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

from aioesphomeapi import (
    APIClient,
    APIConnectionError,
    MediaPlayerCommand as Command,
    MediaPlayerEntityFeature as Feature,
    MediaPlayerEntityState,
    MediaPlayerInfo,
    MediaPlayerState as State,
)

HOST = os.environ["HOMESTR_ECHO_HOST"]
PORT = int(os.environ["HOMESTR_ECHO_PORT"])
CLIP_URL = os.environ["HOMESTR_ECHO_CLIP_URL"]
KEY_FILE = Path("/run/secrets/echo_api_key")

TRANSPORT = {
    "pause": (Feature.PAUSE, Command.PAUSE, State.PAUSED),
    "resume": (Feature.PLAY, Command.PLAY, State.PLAYING),
    "stop": (Feature.STOP, Command.STOP, State.IDLE),
}
COMMANDS = {*TRANSPORT, "play", "setVolume", "mute", "unmute", "connect"}


def player_state(state, features):
    playback = {
        State.PLAYING: "PLAYING",
        State.ANNOUNCING: "PLAYING",
        State.PAUSED: "PAUSED",
    }
    return {
        "playbackState": playback.get(state.state, "STOPPED"),
        "volume": round(state.volume * 100),
        "muted": state.muted,
        "supportsPause": bool(features & Feature.PAUSE),
        "supportsResume": bool(features & Feature.PLAY),
        "supportsStop": bool(features & Feature.STOP),
        "supportsMute": bool(features & Feature.VOLUME_MUTE),
    }


def prepare_command(command, params, state):
    if command in TRANSPORT:
        feature, action, target = TRANSPORT[command]

        def confirmed(updated):
            if target == State.IDLE:
                return updated.state in (State.IDLE, State.OFF)
            return updated.state == target

        return feature, {"command": action}, confirmed
    if command == "play":
        return (
            Feature.PLAY_MEDIA,
            {"media_url": CLIP_URL, "announcement": False},
            lambda updated: updated.state == State.PLAYING,
        )
    if command == "setVolume":
        level = params["level"]
        return (
            Feature.VOLUME_SET,
            {"volume": level / 100},
            lambda updated: round(updated.volume * 100) == level,
        )
    muted = command == "mute"
    return (
        Feature.VOLUME_MUTE,
        {"command": Command.MUTE if muted else Command.UNMUTE},
        lambda updated: updated.muted == muted,
    )


async def send_command(command, params, expected_mac=None):
    if command not in COMMANDS:
        return 409, {"error": f"Unsupported Echo command: {command}."}
    if command == "setVolume":
        level = params.get("level")
        if type(level) is not int or not 0 <= level <= 100:
            return 409, {"error": "Echo volume must be an integer from 0 to 100."}
    if command == "play" and params.get("track", ""):
        return 409, {"error": "The Echo plays the configured demo clip."}

    try:
        key = KEY_FILE.read_text().strip()
        if not key:
            raise ValueError
        client = APIClient(HOST, PORT, None, noise_psk=key, client_info="HomeStr")
    except (OSError, ValueError):
        return 503, {"error": "The Echo encryption key is unavailable or invalid."}

    try:
        async with asyncio.timeout(4):
            await client.connect(login=True, log_errors=False)
            info = await client.device_info()
            mac = info.mac_address.replace(":", "").lower()
            if len(mac) != 12 or any(digit not in "0123456789abcdef" for digit in mac):
                return 503, {"error": "The Echo did not report a valid hardware address."}
            if expected_mac is not None and mac != expected_mac:
                return 503, {"error": "The configured Echo differs from the registered device."}
            entities, _ = await client.list_entities_services()
            players = [
                entity for entity in entities
                if isinstance(entity, MediaPlayerInfo) and not entity.disabled_by_default
            ]
            if len(players) != 1:
                return 503, {"error": "Expected one enabled media player on the Echo."}
            player = players[0]
            features = player.feature_flags_compat(client.api_version)
            states = asyncio.Queue()

            def on_state(state):
                if (isinstance(state, MediaPlayerEntityState)
                        and state.key == player.key and state.device_id == player.device_id):
                    states.put_nowait(state)

            client.subscribe_states(on_state)
            state = await states.get()

        def report():
            return {"hardwareAddress": mac, "state": player_state(state, features)}

        if command == "connect":
            return 200, report()

        feature, options, confirmed = prepare_command(command, params, state)
        if not features & feature:
            return 409, {
                "error": f"The Echo firmware does not support {command}.",
                **report(),
            }
        if command != "play" and confirmed(state):
            return 200, report()

        client.media_player_command(player.key, device_id=player.device_id, **options)
        try:
            async with asyncio.timeout(2):
                while True:
                    state = await states.get()
                    if confirmed(state):
                        return 200, report()
        except TimeoutError:
            if client.api_version is None:
                return 503, {"error": "The Echo connection dropped during the command."}
            return 409, {
                "error": f"The Echo did not confirm {command}.",
                **report(),
            }
    except (APIConnectionError, OSError, TimeoutError, ValueError):
        return 503, {"error": "Could not connect to the Echo or read its media state."}
    finally:
        await client.disconnect(force=True)


class Handler(BaseHTTPRequestHandler):
    timeout = 8

    def log_message(self, *_):
        pass

    def do_POST(self):
        if self.path != "/command":
            self.send_error(404)
            return
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 4096:
                raise ValueError
            body = json.loads(self.rfile.read(size))
            if not isinstance(body, dict):
                raise ValueError
            command, params = body.get("command"), body.get("params")
            if not isinstance(command, str) or not isinstance(params, dict):
                raise ValueError
        except (TypeError, ValueError):
            self.reply(409, {"error": "Invalid Echo command request."})
            return
        try:
            status, response = asyncio.run(send_command(command, params, body.get("hardwareAddress")))
        except Exception:
            # Client failures may contain connection details. Return a fixed error.
            status, response = 503, {"error": "The Echo adapter could not complete the command."}
        self.reply(status, response)

    def reply(self, status, response):
        payload = json.dumps(response).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


if __name__ == "__main__":
    logging.getLogger("aioesphomeapi").addHandler(logging.NullHandler())
    logging.getLogger("aioesphomeapi").propagate = False
    HTTPServer(("0.0.0.0", 8090), Handler).serve_forever()
