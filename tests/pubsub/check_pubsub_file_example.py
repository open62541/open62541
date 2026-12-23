# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at http://mozilla.org/MPL/2.0/.

"""Exercise the file example with real input files and a graceful shutdown."""

from pathlib import Path
import signal
import subprocess
import sys
import tempfile


def run(*args, starts=True, disabled=False):
    hint = False
    with subprocess.Popen([sys.argv[1], *args], stdout=subprocess.PIPE) as server:
        for line in server.stdout:
            hint |= b"Nothing is started" in line
            if b"Press Ctrl-C" in line:
                server.send_signal(signal.SIGINT)
                break
        else:
            assert not starts, "Server exited before startup"
            assert server.wait() > 0, "Invalid input must fail cleanly"
            return
        server.communicate(timeout=10)
        assert starts, "Invalid input reached startup"
        assert server.returncode == 0, server.returncode
        assert hint == disabled


with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / "input.bin"
    target = Path(tmp) / "output.bin"
    run(source, target, "extra", starts=False)
    run(source, starts=False)
    source.write_bytes(b"invalid")
    run(source, target, starts=False)
    assert source.read_bytes() == b"invalid" and not target.exists()

    original = Path(__file__).with_name("check_publisher_configuration.bin").read_bytes()
    source.write_bytes(original)
    run()
    run(source, disabled=True)
    assert source.read_bytes() == original
    run(source, source, starts=False)
    assert source.read_bytes() == original
    alias = Path(tmp) / "alias.bin"
    alias.symlink_to(source)
    run(source, alias, starts=False)
    assert source.read_bytes() == original
    run(source, Path(tmp) / "missing" / "output.bin", starts=False)
    run(source, target, disabled=True)
    assert source.read_bytes() == original
    assert b"Demo WriterGroup" in target.read_bytes()
    run(target, disabled=True)

    # The connection is enabled in the file. The last byte enables PubSub.
    assert original[-1] == 0
    source.write_bytes(original[:-1] + b"\1")
    run(source)
