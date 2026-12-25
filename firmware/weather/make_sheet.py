#!/usr/bin/env python3
"""Makes the one weather sheet every Brick reads, from MET Norway. Run hourly by weather.yml.

The sheet (firmware/main/core/weather.h reads it):
    brick-weather 1 1766570000      version, and when it was made (seconds since 1970, UTC)
    30 24 clear                     city number, whole degrees, sky

Weather data from MET Norway (https://api.met.no), CC BY 4.0. Their rules, kept here: a
User-Agent that names the project, If-Modified-Since, Expires honoured, a place asked for at most
once in three hours, under 5 requests a second, 4 decimals at most. Only the standard library is
used.
"""
import argparse
import calendar
import email.utils
import gzip
import json
import math
import pathlib
import sys
import time
import urllib.error
import urllib.request

AGENT = "UniverseBrickWeather/1.0 https://github.com/BAWES-Universe/universe-brick-device"
API = "https://api.met.no/weatherapi/locationforecast/2.0/compact"
GAP_S = 0.25            # between two requests: 4 a second
TIMEOUT_S = 15
ASK_S = 3 * 60 * 60     # one city is not asked for again sooner, outside the Nordics MET asks for this
KEEP_S = 9 * 60 * 60    # a city that fails keeps its last answer this long: two more tries fit
HOURS = 30              # of the forecast kept between runs
RUN_S = 20 * 60         # give up asking after this; what is left keeps its last answer
SHEET_MAX = 8192        # the most the device takes


def cities(path):
    """(number, latitude, longitude) for each line of cities.txt."""
    out = []
    for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            number, _name, _zone, lat, lon = line.split("|")[:5]
            out.append((int(number), round(float(lat), 4), round(float(lon), 4)))
    return out


def word(symbol, degrees):
    """MET's symbol code as one of the device's six skies."""
    name = symbol.split("_")[0]
    if "thunder" in name:
        return "storm"
    if "snow" in name:
        return "snow"
    if "sleet" in name:
        return "snow" if degrees <= 1 else "rain"
    if "rain" in name:
        return "rain"
    if name == "fog":
        return "fog"
    if name in ("cloudy", "partlycloudy"):
        return "clouds"
    return "clear"      # clearsky, fair


def hours_of(body):
    """The first HOURS of a forecast as [seconds, degrees, symbol]."""
    out = []
    for step in json.loads(body)["properties"]["timeseries"]:
        data = step.get("data") or {}
        span = data.get("next_1_hours") or data.get("next_6_hours") or {}
        degrees = ((data.get("instant") or {}).get("details") or {}).get("air_temperature")
        symbol = (span.get("summary") or {}).get("symbol_code")
        # a step without a real number or a sky is left out: kept, it would stop the whole sheet
        if not isinstance(degrees, (int, float)) or not math.isfinite(degrees) or not isinstance(symbol, str):
            continue
        at = calendar.timegm(time.strptime(step["time"], "%Y-%m-%dT%H:%M:%SZ"))
        out.append([at, degrees, symbol])
        if len(out) >= HOURS:
            break
    if not out:
        raise ValueError("no forecast in the answer")
    return out


def http_time(text):
    try:
        return email.utils.parsedate_to_datetime(text).timestamp()
    except (TypeError, ValueError):
        return 0


def ask(base, lat, lon, known):
    """One request. Returns what to keep for this city; raises if it failed."""
    request = urllib.request.Request(f"{base}?lat={lat:.4f}&lon={lon:.4f}",
                                     headers={"User-Agent": AGENT, "Accept-Encoding": "gzip"})
    if known.get("modified") and known.get("hours"):
        request.add_header("If-Modified-Since", known["modified"])
    now = time.time()
    try:
        with urllib.request.urlopen(request, timeout=TIMEOUT_S) as answer:
            body = answer.read(1 << 20)
            if answer.headers.get("Content-Encoding") == "gzip":
                body = gzip.decompress(body)
            return {"hours": hours_of(body), "modified": answer.headers.get("Last-Modified"),
                    "expires": http_time(answer.headers.get("Expires")), "checked": now}
    except urllib.error.HTTPError as error:
        if error.code != 304:
            raise
        return {**known, "expires": http_time(error.headers.get("Expires")), "checked": now}


def line(number, known, now):
    """The sheet's line for a city, or None when there is nothing recent enough to say."""
    if not known.get("hours") or (now - known.get("checked", 0) > KEEP_S and now >= known.get("expires", 0)):
        return None
    past = [h for h in known["hours"] if h[0] <= now]
    at, degrees, symbol = past[-1] if past else known["hours"][0]
    if abs(now - at) > 6 * 60 * 60:
        return None
    degrees = max(-99, min(99, int(degrees + 0.5) if degrees >= 0 else -int(0.5 - degrees)))
    return f"{number} {degrees} {word(symbol, degrees)}"


def keep(path, state):
    """Writes what is kept between runs, whole or not at all."""
    part = pathlib.Path(f"{path}.part")
    part.write_text(json.dumps(state, separators=(",", ":")))
    part.replace(path)


def main():
    here = pathlib.Path(__file__).resolve().parent
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--cities", default=here.parent / "tools" / "cities.txt")
    p.add_argument("--state", default="state.json", help="kept from one run to the next")
    p.add_argument("--out", default="public/weather.txt")
    p.add_argument("--api", default=API, help="another address, for the test")
    args = p.parse_args()

    try:
        state = json.loads(pathlib.Path(args.state).read_text())
    except (OSError, ValueError):
        state = {}
    start = time.time()
    asked = failed = 0
    refused = False
    for number, lat, lon in cities(args.cities):
        known = state.get(str(number), {})
        now = time.time()
        if now < known.get("expires", 0) or now - known.get("asked", 0) < ASK_S or refused or now - start > RUN_S:
            continue
        asked += 1
        known = state[str(number)] = {**known, "asked": now}      # a failed try counts too
        keep(args.state, state)                                   # before asking: a stopped run remembers it
        try:
            state[str(number)] = {**ask(args.api, lat, lon, known), "asked": now}
        except urllib.error.HTTPError as error:
            failed += 1
            # told to slow down or to stop: no more requests in this run
            refused = error.code in (403, 429)
            if refused:
                print(f"MET Norway answered {error.code}: no more requests this run", file=sys.stderr)
        except Exception as error:      # one city failing must not stop the others
            failed += 1
            print(f"city {number}: {type(error).__name__}", file=sys.stderr)
        time.sleep(GAP_S)

    now = time.time()
    lines = [s for number, _, _ in cities(args.cities) if (s := line(number, state.get(str(number), {}), now))]
    sheet = f"brick-weather 1 {int(now)}\n" + "".join(s + "\n" for s in lines)
    keep(args.state, state)
    if len(sheet.encode()) > SHEET_MAX:
        sys.exit(f"the sheet is {len(sheet)} bytes, more than the device takes")
    out = pathlib.Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(sheet, encoding="ascii")
    print(f"{len(lines)} cities, {len(sheet)} bytes, {asked} asked, {failed} failed")
    if not lines:
        sys.exit("no city has weather: the old sheet stays published")


if __name__ == "__main__":
    main()
