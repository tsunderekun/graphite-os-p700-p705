#!/usr/bin/env python3
"""Download one file from the phone (no sftp server; reads it over exec)."""
import os
import sys

import paramiko

HOST = os.environ.get("GRAPHITE_HOST", "172.16.42.1")
USER = os.environ.get("GRAPHITE_USER", "user")
PWD = os.environ.get("GRAPHITE_PASS", "147147")


def main():
    if len(sys.argv) < 3:
        print("usage: pull.py <remote> <local> [sudo]")
        return 1
    remote, local = sys.argv[1], sys.argv[2]
    sudo = len(sys.argv) > 3 and sys.argv[3] == "sudo"
    c = paramiko.SSHClient()
    c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    c.connect(HOST, username=USER, password=PWD, timeout=20,
              banner_timeout=60, look_for_keys=False, allow_agent=False)
    cmd = "cat " + remote
    if sudo:
        cmd = "echo 147147 | sudo -S " + cmd
    stdin, stdout, stderr = c.exec_command(cmd, timeout=120)
    data = stdout.read()
    err = stderr.read()
    c.close()
    with open(local, "wb") as f:
        f.write(data)
    print("pulled %d bytes -> %s%s" % (len(data), local,
          (" (" + err.decode("utf-8", "replace").strip() + ")") if err else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
