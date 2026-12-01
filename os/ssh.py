#!/usr/bin/env python3
"""Run one command on the phone over SSH (host via GRAPHITE_HOST)."""
import os
import sys

import paramiko

HOST = os.environ.get("GRAPHITE_HOST", "172.16.42.1")
USER = os.environ.get("GRAPHITE_USER", "user")
PWD = os.environ.get("GRAPHITE_PASS", "147147")


def main():
    cmd = " ".join(sys.argv[1:]) or "uptime"
    c = paramiko.SSHClient()
    c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    c.connect(HOST, username=USER, password=PWD, timeout=15,
              banner_timeout=60, look_for_keys=False, allow_agent=False)
    stdin, stdout, stderr = c.exec_command(cmd, timeout=60)
    out = stdout.read().decode("utf-8", "replace")
    err = stderr.read().decode("utf-8", "replace")
    c.close()
    print(out, end="")
    if err:
        print(err, file=sys.stderr, end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
