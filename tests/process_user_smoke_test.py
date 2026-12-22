#!/usr/bin/env python3
import os
import selectors
import subprocess
import sys
import time


def main():
    qemu, image = sys.argv[1:]
    command = [
        qemu, "-cdrom", image, "-machine", "q35", "-cpu", "max",
        "-m", "1024", "-smp", "8", "-display", "none", "-monitor", "none",
        "-no-reboot", "-serial", "stdio",
    ]
    output = bytearray()
    process = subprocess.Popen(
        command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)
    deadline = time.monotonic() + 60

    def wait_for(marker):
        while marker not in output:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not selector.select(remaining):
                raise RuntimeError(f"timed out waiting for {marker!r}")
            chunk = os.read(process.stdout.fileno(), 65536)
            if not chunk:
                raise RuntimeError(f"QEMU exited while waiting for {marker!r}")
            output.extend(chunk)
            if b"[FATAL]" in output:
                raise RuntimeError("guest reported a fatal exception")

    try:
        wait_for(b"smp: self-test migration=")
        for byte in b"process-user-smoke\n":
            process.stdin.write(bytes([byte]))
            process.stdin.flush()
            time.sleep(0.02)
        wait_for(b"PV3")
        if b"ring-3 int 0x80 getpid result is 1" not in output:
            raise RuntimeError("getpid result was not reported")
        print("PASS: ring-3 getpid result, hardware frame, and user return")
    except (BrokenPipeError, OSError, RuntimeError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        print(output.decode(errors="replace"), file=sys.stderr)
        return 1
    finally:
        selector.close()
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        process.stdin.close()
        process.stdout.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
