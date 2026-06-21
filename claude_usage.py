#!/usr/bin/env python3
"""Compute Claude Code subscription usage from local session transcripts and
write it where the ch340disp 'claude' module can read it.

This is the ccusage-style approach: Claude Code logs every assistant turn to
~/.claude/projects/**/*.jsonl with a UTC timestamp and a token-usage object.
We sum those tokens into:

  * the current 5-hour rate-limit window  -> session_pct
  * the current Mon-Sun week              -> day_tokens / week_pct

Anthropic does not publish the limits as fixed token numbers, so SESSION_LIMIT
and WEEK_LIMIT below are *calibration* constants: run with --verbose, compare
the printed raw totals against what Claude Code's /usage shows at the same
moment, and adjust so 100% lines up with your real cap. Override without
editing the file via the env vars CH340_SESSION_LIMIT / CH340_WEEK_LIMIT.

Usage:
  claude_usage.py            # compute once, write claude.txt
  claude_usage.py --verbose  # also print raw totals (for calibration)
  claude_usage.py --loop 60  # recompute every 60s (run alongside the display)
"""

import os
import sys
import json
import glob
import time
import argparse
from datetime import datetime, timedelta, timezone

HOME = os.path.expanduser("~")
PROJECTS_GLOB = os.path.join(HOME, ".claude", "projects", "**", "*.jsonl")
OUT_PATH = os.path.join(HOME, ".cache", "ch340disp", "claude.txt")

# --- Calibration constants (see module docstring) ---------------------------
SESSION_LIMIT = int(os.environ.get("CH340_SESSION_LIMIT", 50_000_000))
WEEK_LIMIT = int(os.environ.get("CH340_WEEK_LIMIT", 300_000_000))

# ccusage counts cache reads in its "total tokens"; they are heavily discounted
# in reality, so toggle this if you prefer a tighter gauge.
INCLUDE_CACHE_READ = True

FIVE_HOURS = 5 * 3600
WEEK_LOOKBACK_DAYS = 8  # skip files older than this when scanning


def parse_ts(s):
    """ISO-8601 (with trailing Z) -> aware UTC datetime, or None."""
    if not s:
        return None
    try:
        return datetime.fromisoformat(s.replace("Z", "+00:00"))
    except ValueError:
        return None


def entry_tokens(usage):
    t = (usage.get("input_tokens", 0)
         + usage.get("output_tokens", 0)
         + usage.get("cache_creation_input_tokens", 0))
    if INCLUDE_CACHE_READ:
        t += usage.get("cache_read_input_tokens", 0)
    return t


def collect_entries():
    """Return a list of (utc_datetime, tokens) for recent assistant turns."""
    cutoff = datetime.now(timezone.utc) - timedelta(days=WEEK_LOOKBACK_DAYS)
    cutoff_epoch = cutoff.timestamp()
    entries = []
    for path in glob.glob(PROJECTS_GLOB, recursive=True):
        try:
            if os.path.getmtime(path) < cutoff_epoch:
                continue
        except OSError:
            continue
        try:
            fh = open(path, "r", encoding="utf-8", errors="replace")
        except OSError:
            continue
        with fh:
            for line in fh:
                line = line.strip()
                if not line or '"assistant"' not in line:
                    continue
                try:
                    o = json.loads(line)
                except ValueError:
                    continue
                if o.get("type") != "assistant":
                    continue
                ts = parse_ts(o.get("timestamp"))
                if ts is None or ts < cutoff:
                    continue
                usage = o.get("message", {}).get("usage")
                if not isinstance(usage, dict):
                    continue
                entries.append((ts, entry_tokens(usage)))
    entries.sort(key=lambda e: e[0])
    return entries


def session_tokens(entries, now):
    """Tokens in the active 5-hour block (ccusage-style hourly-floored blocks).

    Blocks start at the first activity floored to the hour and span 5h; a gap
    of >=5h between turns also opens a fresh block. The window is "active" only
    if `now` falls within 5h of the current block's start."""
    if not entries:
        return 0
    block_start = None
    block_tok = 0
    last = None
    for ts, tok in entries:
        epoch = ts.timestamp()
        if (block_start is None
                or epoch - block_start >= FIVE_HOURS
                or (last is not None and epoch - last >= FIVE_HOURS)):
            block_start = epoch - (epoch % 3600)  # floor to the hour
            block_tok = 0
        block_tok += tok
        last = epoch
    if block_start <= now.timestamp() < block_start + FIVE_HOURS:
        return block_tok
    return 0


def weekly_buckets(entries, now_local):
    """Per-day token totals for the current Mon-Sun week (local time)."""
    monday = (now_local - timedelta(days=now_local.weekday())).replace(
        hour=0, minute=0, second=0, microsecond=0)
    days = [0] * 7
    for ts, tok in entries:
        local = ts.astimezone()
        if local < monday:
            continue
        idx = (local - monday).days
        if 0 <= idx < 7:
            days[idx] += tok
    return days


def write_atomic(text):
    os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
    tmp = OUT_PATH + ".tmp"
    with open(tmp, "w") as fh:
        fh.write(text)
    os.replace(tmp, OUT_PATH)


def compute_and_write(verbose=False):
    now_utc = datetime.now(timezone.utc)
    now_local = datetime.now().astimezone()
    entries = collect_entries()

    sess = session_tokens(entries, now_utc)
    days = weekly_buckets(entries, now_local)
    week_total = sum(days)

    session_pct = 100.0 * sess / SESSION_LIMIT if SESSION_LIMIT else 0.0
    week_pct = 100.0 * week_total / WEEK_LIMIT if WEEK_LIMIT else 0.0

    text = (
        f"week_limit={WEEK_LIMIT}\n"
        f"day_tokens={','.join(str(d) for d in days)}\n"
        f"week_pct={week_pct:.1f}\n"
        f"session_pct={session_pct:.1f}\n"
    )
    write_atomic(text)

    if verbose:
        print(f"[claude_usage] entries={len(entries)} "
              f"5h_window={sess:,} tok ({session_pct:.1f}% of {SESSION_LIMIT:,}) "
              f"week={week_total:,} tok ({week_pct:.1f}% of {WEEK_LIMIT:,})",
              file=sys.stderr)
        print(f"[claude_usage] day_tokens(Mon..Sun)={days}", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser(description="Claude Code usage -> ch340disp")
    ap.add_argument("--loop", type=int, metavar="SECONDS",
                    help="recompute every SECONDS (else run once)")
    ap.add_argument("--verbose", action="store_true",
                    help="print raw totals to stderr (for calibration)")
    args = ap.parse_args()

    if args.loop:
        while True:
            try:
                compute_and_write(args.verbose)
            except Exception as e:  # keep the daemon alive
                print(f"[claude_usage] error: {e}", file=sys.stderr)
            time.sleep(args.loop)
    else:
        compute_and_write(args.verbose)


if __name__ == "__main__":
    main()
