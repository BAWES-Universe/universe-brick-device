"""python3 test_make_sheet.py: the job against a pretend MET Norway on this machine."""
import gzip
import http.server
import json
import pathlib
import subprocess
import sys
import tempfile
import threading
import time

import make_sheet

SEEN = []
MODE = {"fail": set(), "refuse": False, "state": None}
WRITTEN = []   # how many cities were on record as asked when each request arrived


class Met(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        lat = self.path.split("lat=")[1].split("&")[0]
        SEEN.append((time.time(), self.path, self.headers.get("User-Agent"), self.headers.get("If-Modified-Since")))
        if MODE["state"].exists():
            WRITTEN.append(sum("asked" in c for c in json.loads(MODE["state"].read_text()).values()))
        if MODE["refuse"]:
            self.send_response(429)
            self.end_headers()
            return
        if lat in MODE["fail"]:
            self.send_response(500)
            self.end_headers()
            return
        if self.headers.get("If-Modified-Since"):
            self.send_response(304)
            self.send_header("Expires", "Thu, 01 Jan 1970 00:00:01 GMT")
            self.end_headers()
            return
        hour = int(time.time()) // 3600 * 3600
        steps = [{"time": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(hour + i * 3600)),
                  "data": {"instant": {"details": {"air_temperature": -6.5}},
                           "next_1_hours": {"summary": {"symbol_code": "lightsnowshowers_day"}}}}
                 for i in range(40)]
        body = gzip.compress(json.dumps({"properties": {"timeseries": steps}}).encode())
        self.send_response(200)
        self.send_header("Content-Encoding", "gzip")
        self.send_header("Last-Modified", "Thu, 24 Dec 2026 06:00:00 GMT")
        self.send_header("Expires", "Thu, 01 Jan 1970 00:00:01 GMT")
        self.end_headers()
        self.wfile.write(body)


def main():
    for symbol, degrees, sky in [("clearsky_night", 20, "clear"), ("fair_day", 1, "clear"), ("partlycloudy_day", 1, "clouds"),
                                 ("cloudy", 1, "clouds"), ("fog", 1, "fog"), ("heavyrainshowers_day", 9, "rain"),
                                 ("lightrainandthunder", 9, "storm"), ("sleet", 4, "rain"), ("sleet", 0, "snow"),
                                 ("lightssnowshowersandthunder_day", 0, "storm"), ("heavysnow", -3, "snow")]:
        assert make_sheet.word(symbol, degrees) == sky, symbol
    # the hour that has begun is the one said, on a clock of the test's own
    known = {"hours": [[3600, 1.5, "fog"], [7200, -0.5, "cloudy"]], "checked": 7200}
    assert make_sheet.line(9, known, 3601) == "9 2 fog"
    assert make_sheet.line(9, known, 7201) == "9 -1 clouds"
    # a step with no temperature is left out, and an answer with none at all is a failure
    def answer(*temperatures):
        return json.dumps({"properties": {"timeseries": [
            {"time": "2026-12-24T06:00:00Z", "data": {"instant": {"details": {"air_temperature": t}},
                                                     "next_1_hours": {"summary": {"symbol_code": "fog"}}}}
            for t in temperatures]}})
    assert [h[1] for h in make_sheet.hours_of(answer(None, "7", float("nan"), 7))] == [7]
    broken = json.loads(answer(1, 2, 3, 4))["properties"]["timeseries"]
    del broken[0]["data"]["instant"], broken[1]["data"]["next_1_hours"]["summary"], broken[2]["data"]
    assert [h[1] for h in make_sheet.hours_of(json.dumps({"properties": {"timeseries": broken}}))] == [4]
    try:
        make_sheet.hours_of(answer(None))
        raise AssertionError("an answer with no temperature was taken")
    except ValueError:
        pass
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Met)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    here = pathlib.Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        MODE["state"] = tmp / "state.json"
        (tmp / "cities.txt").write_text("# test\n30|A|X/A|29.37|47.98|KUWAIT|SEA|1\n3|B|X/B|-6.123456|7|TOWN|GRASS|0\n"
                                        "31|C|X/C|50.5|1|TOWN|GRASS|0\n")

        def later(hours, *fields):
            """As if that long had passed since each city was last asked (and answered)."""
            state = json.loads((tmp / "state.json").read_text())
            for city in state.values():
                for field in fields:
                    if field in city:
                        city[field] -= hours * 3600
            (tmp / "state.json").write_text(json.dumps(state))

        def run():
            SEEN.clear()
            r = subprocess.run([sys.executable, str(here / "make_sheet.py"), "--cities", str(tmp / "cities.txt"),
                                "--state", str(tmp / "state.json"), "--out", str(tmp / "weather.txt"),
                                "--api", f"http://127.0.0.1:{server.server_port}/compact"],
                               capture_output=True, text=True, timeout=60)
            return r, (tmp / "weather.txt").read_text() if (tmp / "weather.txt").exists() else ""

        r, sheet = run()
        lines = sheet.splitlines()
        assert r.returncode == 0 and lines[0].startswith("brick-weather 1 "), r.stderr
        assert lines[1:] == ["30 -7 snow", "3 -7 snow", "31 -7 snow"], lines
        assert all(s[2] == make_sheet.AGENT and "@" not in s[2] for s in SEEN)
        assert "lat=-6.1235&lon=7.0000" in SEEN[1][1], SEEN[1][1]
        assert WRITTEN == [1, 2, 3], WRITTEN            # each try is on record before it is made
        assert min(b[0] - a[0] for a, b in zip(SEEN, SEEN[1:])) >= make_sheet.GAP_S - .01

        r, sheet = run()                                # too soon: nothing is asked, the sheet is remade
        assert r.returncode == 0 and not SEEN and sheet.splitlines()[1:] == lines[1:], (SEEN, sheet)

        later(3.01, "asked")
        MODE["fail"] = {"29.3700"}                      # one city fails: the others go on, it keeps its line
        r, sheet = run()
        assert all(s[3] for s in SEEN), "no If-Modified-Since"
        assert r.returncode == 0 and "30 -7 snow" in sheet and "31 -7 snow" in sheet, sheet

        r, sheet = run()                                # a failed try is not repeated at once either
        assert not SEEN, SEEN

        state = json.loads((tmp / "state.json").read_text())
        state["30"]["checked"] -= 10 * 3600             # failing for longer than a city is kept
        (tmp / "state.json").write_text(json.dumps(state))
        later(3.01, "asked")
        r, sheet = run()
        assert "30 " not in sheet and "31 -7 snow" in sheet, sheet

        later(3.01, "asked")
        MODE["fail"], MODE["refuse"] = set(), True      # told to stop: one request, then no more
        r, sheet = run()
        assert len(SEEN) == 1, SEEN
        later(10, "asked", "checked")
        r, sheet = run()
        assert r.returncode != 0, "an empty sheet was taken for a good one"
    server.shutdown()
    print("ok")


if __name__ == "__main__":
    main()
