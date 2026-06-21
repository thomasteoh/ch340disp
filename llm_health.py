#!/usr/bin/env python3
"""Poll the local inference health endpoint and write $HOME/.cache/ch340disp/llm.txt.

The endpoint URL is taken from the env var CH340_LLM_URL (not hard-coded here
so the URL never shows up in logs or on the display).

Usage:
  llm_health.py             # poll once and exit
  llm_health.py --loop 30   # poll every 30 s (for systemd or background use)
  llm_health.py --verbose   # print each result to stderr
"""

import json
import os
import sys
import time
import argparse
import urllib.request
import urllib.error

HEALTH_URL = os.environ.get("CH340_LLM_URL", "")
OUT_PATH   = os.path.join(os.path.expanduser("~"), ".cache", "ch340disp", "llm.txt")
TIMEOUT    = 6


def fetch():
    if not HEALTH_URL:
        raise ValueError("CH340_LLM_URL not set")
    req = urllib.request.Request(HEALTH_URL,
                                 headers={"User-Agent": "curl/7.88"})
    with urllib.request.urlopen(req, timeout=TIMEOUT) as r:
        return json.loads(r.read().decode())


def write_atomic(text):
    os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
    tmp = OUT_PATH + ".tmp"
    with open(tmp, "w") as fh:
        fh.write(text)
    os.replace(tmp, OUT_PATH)


def poll(verbose=False):
    try:
        data    = fetch()
        status  = data.get("status",      "unknown")
        jobs    = data.get("active_jobs",  0)
        queue   = data.get("queue_depth",  0)
        clients = data.get("clients",      0)
        version = data.get("version",     "")
        text = (f"status={status}\n"
                f"active_jobs={jobs}\n"
                f"queue_depth={queue}\n"
                f"clients={clients}\n"
                f"version={version}\n")
        if verbose:
            print(f"[llm_health] {status}  jobs={jobs}  q={queue}  cli={clients}  {version}",
                  file=sys.stderr)
    except Exception as e:
        text = "status=error\nactive_jobs=0\nqueue_depth=0\nclients=0\nversion=\n"
        if verbose:
            print(f"[llm_health] error: {e}", file=sys.stderr)
    write_atomic(text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--loop",    type=int, metavar="SECS",
                    help="poll every SECS seconds (else run once)")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    if args.loop:
        while True:
            try:
                poll(args.verbose)
            except Exception as e:
                print(f"[llm_health] fatal: {e}", file=sys.stderr)
            time.sleep(args.loop)
    else:
        poll(args.verbose)


if __name__ == "__main__":
    main()
