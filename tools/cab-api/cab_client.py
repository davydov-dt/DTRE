"""A client of openRTS's cab API (docs/controls-api.md): Python 3.8+, nothing to install.

    python cab_client.py list                     the cab's controls, gauges and lamps
    python cab_client.py watch                    what changes, as it changes
    python cab_client.py watch brake_pipe DTM     only these values
    python cab_client.py set train_brake V        a control into a position
    python cab_client.py set independent_brake 2.4
    python cab_client.py press horn 1.5           a button down for 1.5 s
    python cab_client.py draw train_brake 2.4     the handle drawn between two positions

In the game: Esc, "Controls", "Desks and joysticks", "Other programs on this
computer may read and work the cab".

As a module (a board with needles over a serial port, with pyserial):

    from cab_client import Cab
    with Cab() as cab:
        for state in cab.states():
            pipe = state.get("train", {}).get("brake_pipe")
            if pipe is not None:
                port.write(f"{pipe:.3f}\\n".encode())

A real handle: `at` is its place, in the cab's positions from 0:

    if round(at) != position:                     # to the cab: the positions alone
        position = round(at)
        cab.say(type="set", control="train_brake", at=position)
    cab.draw("train_brake", at)                   # to the picture: each time it moves
"""

import argparse
import json
import socket
import sys
import time

PORT = 47616


class Cab:
    def __init__(self, port=PORT, hz=None):
        self.socket = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.socket.settimeout(None)
        self.lines = self.socket.makefile("r", encoding="utf-8", newline="\n")
        self.cab = None  # the last "cab" message
        self.waiting = []  # states that came while a command was answered
        self.last_id = 0
        self.say(type="hello")
        if hz:
            self.command(type="rate", hz=hz)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.socket.close()

    def say(self, **message):
        self.socket.sendall((json.dumps(message, ensure_ascii=False) + "\n").encode("utf-8"))

    def hear(self):
        """The next message; an error when the game has gone."""
        line = self.lines.readline()
        if not line:
            raise ConnectionError("the game closed the connection")
        message = json.loads(line)
        if message["type"] == "cab":
            self.cab = message
        return message

    def command(self, **message):
        """Says it and waits for its answer: None done, else why not."""
        self.last_id += 1
        self.say(id=self.last_id, **message)
        while True:
            answer = self.hear()
            if answer.get("id") == self.last_id:
                return None if answer["type"] == "done" else answer["text"]
            if answer["type"] in ("state", "cab"):
                self.waiting.append(answer)

    def set(self, control, position):
        """A position's name ("II"), or a number between two for a smooth control."""
        where = {"at": position} if isinstance(position, (int, float)) else {"position": position}
        return self.command(type="set", control=control, **where)

    def draw(self, control, at):
        """Where the real handle stands, in positions from 0, for the picture only; None: the cab's own.
        Without an answer to wait for: as often as the handle moves."""
        self.say(type="draw", control=control, at=at)

    def press(self, control):
        return self.command(type="press", control=control)

    def release(self, control):
        return self.command(type="release", control=control)

    def states(self):
        """What changes: messages of "state", a "cab" when the player changes it."""
        while True:
            message = self.waiting.pop(0) if self.waiting else self.hear()
            if message["type"] in ("state", "cab"):
                yield message


def wait_for_cab(cab):
    for message in cab.states():
        if message["type"] == "cab" and message["locomotive"] is not None:
            return message
        if message["type"] == "cab":
            print("the player has no cab now, waiting", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description="openRTS's cab for other programs")
    parser.add_argument("what", choices=["list", "watch", "set", "press", "draw"])
    parser.add_argument("names", nargs="*")
    parser.add_argument("--port", type=int, default=PORT)
    parser.add_argument("--hz", type=float, help="changes a second at most (25)")
    options = parser.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    try:
        cab = Cab(options.port, options.hz)
    except OSError as error:
        sys.exit(f"no game on 127.0.0.1:{options.port}: {error}")
    with cab:
        wait_for_cab(cab)
        if options.what == "list":
            print(cab.cab["locomotive"])
            for c in cab.cab["controls"]:
                where = " ".join(p["position"] for p in c.get("positions", []))
                print(f"  control {c['name']} ({c['label']}) {c.get('role', '')}: {where}")
            for g in cab.cab["gauges"]:
                print(f"  gauge {g['name']} ({g['label']}) {g['low']}..{g['high']}")
            for lamp in cab.cab["lamps"]:
                print(f"  lamp {lamp['name']} ({lamp['label']})")
        elif options.what == "watch":
            for message in cab.states():
                if message["type"] == "cab":
                    print("cab:", message["locomotive"])
                    continue
                for part in ("train", "gauges", "lamps", "controls"):
                    for name, value in message.get(part, {}).items():
                        if not options.names or name in options.names:
                            print(f"{time.time():.3f} {part} {name} = {json.dumps(value, ensure_ascii=False)}", flush=True)
        elif options.what == "set":
            if len(options.names) != 2:
                parser.error("set <control> <position>")
            control, position = options.names
            # A number is a place between two only for a smooth control; "2" of a stepped one is its name.
            smooth = any(c.get("smooth") for c in cab.cab["controls"] if control in (c["name"], c.get("role")))
            try:
                wrong = cab.set(control, float(position) if smooth else position)
            except ValueError:
                wrong = cab.set(control, position)
            if wrong:
                sys.exit(wrong)
            print("done")
            if smooth:
                input("held between its positions till this program ends; Enter to end ")
        elif options.what == "draw":
            if len(options.names) != 2:
                parser.error("draw <control> <place, in positions from 0>")
            control, at = options.names
            wrong = cab.command(type="draw", control=control, at=float(at))
            if wrong:
                sys.exit(wrong)
            input("drawn there till this program ends or the control moves away; Enter to end ")
        elif options.what == "press":
            if not options.names:
                parser.error("press <control> [seconds]")
            wrong = cab.press(options.names[0])
            if not wrong:
                time.sleep(float(options.names[1]) if len(options.names) > 1 else 0.5)
                wrong = cab.release(options.names[0])
            if wrong:
                sys.exit(wrong)
            print("done")


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, ConnectionError) as end:
        sys.exit(str(end))
