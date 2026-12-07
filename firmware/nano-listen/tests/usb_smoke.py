"""Exercise a USB-only NANO on the bench. Resets the board, never writes flash."""
import argparse
import re
import time
from serial import Serial


def check(port):
    serial = Serial(port=None, baudrate=115200, timeout=0.25)
    serial.port = port
    serial.dtr = serial.rts = False
    with serial:
        def expect(pattern, seconds=8):
            end = time.monotonic() + seconds
            while time.monotonic() < end:
                line = serial.readline().decode("ascii", "replace").strip()
                if "panic'ed" in line or "abort() was called" in line:
                    raise RuntimeError(line)
                match = re.fullmatch(pattern, line)
                if match:
                    print(line)
                    return match
            raise RuntimeError(f"Timed out waiting for {pattern}")

        def command(text, pattern):
            serial.write(text + b"\n")
            return expect(pattern)

        serial.reset_input_buffer()
        serial.rts = True
        time.sleep(0.15)
        serial.rts = False
        expect(r"P4CAN NANO READY version=\S+ flash=16777216 psram=33554432 controllers=3 mode=LISTEN_ONLY tx=none", 15)
        command(b"LOGGER HELLO", r"@HELLO,2,\S+")
        command(b"LOGGER START ACTIVE", r"@ERROR,listen_only")
        command(b"LOGGER STATUS", r"@CTRL,0,1,1,0,0,2,0,0,3,0,0")
        expect(r"@STAT,0,0,0,0,0")
        for session in (1, 2):
            command(b"LOGGER START PASSIVE", rf"@START,{session},PASSIVE")
            expect(rf"@CTRL,{session},1,1,0,0,2,0,0,3,0,0")
            command(b"LOGGER START PASSIVE", r"@ERROR,session_busy")
            expect(rf"@STAT,{session},0,0,0,0")
            command(b"LOGGER STOP", rf"@STOP,{session},0,0,0,0")
        command(b"A" * 80, r"@ERROR,command_too_long")
        command(b"UNKNOWN", r"@ERROR,unknown_command")
        serial.write(b"LOGGER DIAG\n")
        for bus, pin in enumerate((21, 23, 27), start=1):
            expect(rf"@DIAG,{bus},{pin},LISTEN_ONLY,0,0,0,0,0,0,0")
        for _ in range(45):
            state = command(b"LOGGER WEB", r"@WEB,(.*)").group(1)
            if state.startswith("READY,P4-CAN-") and state.endswith(",192.168.4.1"):
                return
            if state != "STARTING":
                raise RuntimeError(state)
            time.sleep(1)
        raise RuntimeError("AP did not start")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    check(parser.parse_args().port)
