import argparse
import datetime
import json
import os
import sys
from typing import Any, Dict

import requests


def _fetch_raw_user_payload(username: str) -> Dict[str, Any]:
    """Fetch raw JSON from the (legacy) Duolingo user endpoint.

    Returns a dict; if the response wraps data in a 'users' list we unwrap the first element.
    """
    url = f"https://www.duolingo.com/2017-06-30/users?username={username}"
    headers = {
        "Accept": "application/json, text/plain, */*",
        "User-Agent": "Mozilla/5.0 (compatible; DuolingoChecker/1.0)"
    }
    resp = requests.get(url, headers=headers, timeout=8)
    resp.raise_for_status()
    data = resp.json()

    # Some responses are shaped like {"users": [{...actual user...}]}.
    if isinstance(data, dict) and "users" in data and isinstance(data["users"], list) and data["users"]:
        return data["users"][0]
    return data


def did_complete_today(username: str, debug: bool = False) -> bool:
    """Determine if the user has completed ANY lesson today.

    Strategy (with fallbacks):
      1. Use 'streak_today_increase' flag if present (value 1 -> True).
      2. Look at 'calendar' entries for today's date (local date) where count > 0.
      3. If still false, attempt UTC date (in case of timezone mismatch).
      4. As final heuristic, compare today's XP via 'xpGoal' / 'totalXp' deltas is not reliable without previous snapshot, so skipped here.
    """
    try:
        data = _fetch_raw_user_payload(username)
    except Exception as e:  # broad on purpose for CLI tool
        if debug:
            print(f"ERROR fetching data: {e}", file=sys.stderr)
        return False

    if debug:
        # Print top-level keys for quick inspection.
        print("Top-level keys:", sorted(list(data.keys())))
        # Show streak flags if present.
        for k in ["streak_today_increase", "streak_extended_today", "site_streak", "streakData", "calendar"]:
            if k in data:
                snippet = data[k]
                if isinstance(snippet, (list, dict)):
                    try:
                        # Limit size
                        text = json.dumps(snippet)[:500]
                    except Exception:
                        text = str(snippet)[:500]
                else:
                    text = str(snippet)
                print(f"DEBUG {k} = {text}")

    # 1. Direct streak increase flag
    val = data.get("streak_today_increase")
    if isinstance(val, bool):  # sometimes API may return boolean
        if debug:
            print(f"Using boolean streak_today_increase={val}")
        return val is True
    if isinstance(val, int):
        if debug:
            print(f"Using int streak_today_increase={val}")
        return val == 1

    # 2. Calendar inspection
    cal = data.get("calendar", [])
    today_local = datetime.date.today().isoformat()
    for day in cal:
        if day.get("date") == today_local:
            if debug:
                print(f"Calendar entry for today_local found: {day}")
            return day.get("count", 0) > 0

    # 3. Try UTC date (if user's local is behind UTC and API uses UTC string)
    today_utc = datetime.datetime.now(datetime.timezone.utc).date().isoformat()
    if today_utc != today_local:
        for day in cal:
            if day.get("date") == today_utc:
                if debug:
                    print(f"Calendar entry for today_utc found: {day}")
                return day.get("count", 0) > 0

    # 4. Fallback: streakData.currentStreak dates. If endDate (or date range) includes today, assume completed.
    streak_data = data.get("streakData") or {}
    current_streak = streak_data.get("currentStreak") if isinstance(streak_data, dict) else None
    if isinstance(current_streak, dict):
        start_date = current_streak.get("startDate")
        end_date = current_streak.get("endDate")
        # Some users report both startDate and endDate are today's ISO string right after the first lesson of the day.
        if end_date == today_local or (start_date == today_local):
            if debug:
                print(f"Heuristic success via streakData.currentStreak: start={start_date} end={end_date} -> True")
            return True
        # If streak length >0 and end_date is before today but same calendar day? (Shouldn't happen, but keep a note.)
        if debug:
            print(f"streakData examined but did not confirm completion: start={start_date} end={end_date}")

    if debug:
        print("No evidence of a completed lesson today (local or UTC) via provided data.")
    return False


def main():
    parser = argparse.ArgumentParser(description="Check if Duolingo user completed a lesson today.")
    parser.add_argument("username", nargs="?", default=os.environ.get("DUO_USER", "OliwiaHejd"), help="Duolingo username")
    parser.add_argument("--debug", action="store_true", help="Print debug information / raw keys")
    args = parser.parse_args()

    result = did_complete_today(args.username, debug=args.debug)
    print(f"{datetime.date.today().isoformat()}: completed lesson? {result}")
    if not result and not args.debug:
        print("Hint: re-run with --debug to inspect raw data.")


if __name__ == "__main__":
    main()
