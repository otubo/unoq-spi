import subprocess
import tempfile
import time
import sys
import os

binary = sys.argv[1]


def contents(log):
    return os.pread(log.fileno(), 65536, 0).decode()


def wait_ready(proc, log):
    deadline = time.monotonic() + 5

    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(contents(log))

        if "UNOQ MODEM DAEMON: READY" in contents(log):
            return

        time.sleep(0.05)

    raise TimeoutError("Daemon startup")


with tempfile.TemporaryFile() as log:
    p = subprocess.Popen(
        [binary], stdout=log, stderr=subprocess.STDOUT
    )

    try:
        wait_ready(p, log)
        time.sleep(2)

        print("=== BEFORE SIGKILL ===")
        print(contents(log).strip())

        p.kill()
        assert p.wait(timeout=5) == -9

        print("SIGKILL: CONFIRMED")

        assert os.path.islink("/dev/unoq-modem")
        print("STALE LINK: CONFIRMED")

    finally:
        if p.poll() is None:
            p.terminate()
            p.wait(timeout=5)


with tempfile.TemporaryFile() as log:
    p = subprocess.Popen(
        [binary], stdout=log, stderr=subprocess.STDOUT
    )

    try:
        wait_ready(p, log)
        time.sleep(2)

    finally:
        if p.poll() is None:
            p.terminate()
            p.wait(timeout=5)

        output = contents(log)
        print(output.strip())

    assert p.returncode == 0
    assert "STALE DEVICE LINK: REMOVED" in output
    assert "RDY RECOVERY: PASS" in output
    assert "SESSION SYNC: PASS" in output
    assert "RDY STOP: PASS" in output
    assert not os.path.lexists("/dev/unoq-modem")

print("CRASH RECOVERY: PASS")
