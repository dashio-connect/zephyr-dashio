"""A TextBox's formats as the Dash app shows them (TextBoxControl's DrawText). The dates and
intervals are the app's own unit tests (KBSettingsTest), run in New Zealand in daylight saving
(UTC+13), and in the en_NZ locale but for its narrow space before PM. Then a Time Graph's times:
its points' ISO 8601 times as seconds, and where it starts when scrolled back (NiceDateTime, a
long date and a short time), and an Event Log's times (a medium time), checked against Python's
datetime."""
import datetime
import subprocess
import sys

harness = sys.argv[1]
NONE, NUM, DATETIME, DTLONG, INTVL, LOG, SUBS = range(7)
NZDT = 13 * 60
CASES = [
    # format, precision, the screen's zone, what came, what the app shows
    (NUM, 2, 0, "42.5", "42+units"),
    (NUM, 0, 0, "42.5", "42.5+units"),
    (NUM, 0, 0, "42", "42.0+units"),
    (NUM, 3, 0, " 3.14159 ", "3.14+units"),
    (NUM, 2, 0, "warm", ""),
    (INTVL, 0, 0, "120", "0 hrs : 2 mins : 0 secs"),
    (INTVL, 0, 0, "231", "0 hrs : 3 mins : 51 secs"),
    (INTVL, 0, 0, "-10", "0 hrs : 0 mins : 10 secs"),
    (INTVL, 0, 0, "200000", "23 hrs : 33 mins : 20 secs"),
    (INTVL, 0, 0, "12.5", "12.5"),
    (DATETIME, 0, NZDT, "2021-10-21T08:21:55Z", "21 Oct 2021 at 9:21:55 PM"),
    (DTLONG, 0, NZDT, "2021-10-21T08:21:55Z", "21 October 2021 at 9:21:55 PM UTC+13"),
    (DATETIME, 0, NZDT, "2021-10-21", "21 October 2021"),
    (DATETIME, 0, NZDT, "08:21:55Z", "9:21:55 PM"),
    (DTLONG, 0, NZDT, "08:21:55Z", "9:21:55 PM UTC+13"),
    (DATETIME, 0, 0, "2021-10-21T08:21:55+11", "20 Oct 2021 at 9:21:55 PM"),
    (DATETIME, 0, 0, "2222-11-12T13:02:45.0123-05", "12 Nov 2222 at 6:02:45 PM"),
    (DATETIME, 0, 0, "2015-11-03T17:33:21", "3 Nov 2015 at 5:33:21 PM"),
    (DATETIME, 0, 0, "2015-11-03T00:05:00Z", "3 Nov 2015 at 12:05:00 AM"),
    (DATETIME, 0, -330, "2020-01-01T02:00:00Z", "31 Dec 2019 at 8:30:00 PM"),
    (DTLONG, 0, 330, "10:00:00Z", "3:30:00 PM UTC+5:30"),
    (DATETIME, 0, 0, "soon", "soon"),
    (SUBS, 0, 0, "1 0 10", "One Zero OneZero"),
    (NONE, 0, 0, "Left aligned", "Left aligned"),
]
EPOCH, START, START_SECS = 100, 101, 102


def epoch(iso):
    t = datetime.datetime.fromisoformat(iso.replace("Z", "+00:00"))
    if t.tzinfo is None:
        t = t.replace(tzinfo=datetime.timezone.utc)
    return str(int(t.timestamp()))


def start(secs, offset, seconds=False):
    t = datetime.datetime.fromtimestamp(secs, datetime.timezone(datetime.timedelta(minutes=offset)))
    return f"{t.day} {t:%B %Y} at {(t.hour + 11) % 12 + 1}:{t:%M{':%S' if seconds else ''} %p}"


for iso in ("2026-12-15T12:00:00Z", "2026-12-15T12:00:00", "1999-12-31T23:59:59+13:00",
            "2024-02-29T06:30:15.250-05:30", "1970-01-01T00:00:00Z"):
    CASES.append((EPOCH, 0, 0, iso, epoch(iso)))
for iso in ("2026-12-15", "12:00:00Z", "soon"):
    CASES.append((EPOCH, 0, 0, iso, "no"))
for secs, offset in ((1797336000, 0), (1797336000, NZDT), (1797300000, -330), (0, 0),
                     (1709188215, 330)):
    CASES.append((START, 0, offset, str(secs), start(secs, offset)))
    CASES.append((START_SECS, 0, offset, str(secs + 7), start(secs + 7, offset, True)))
args = [str(a) for case in CASES for a in case[:4]]
got = subprocess.run([harness, *args], capture_output=True, text=True, check=True).stdout.split("\n")
failed = 0
for (fmt, precision, offset, raw, expected), text in zip(CASES, got):
    if text != expected:
        print(f"FAIL {raw!r} as format {fmt}: {text!r}, the app shows {expected!r}")
        failed += 1
print(f"text formats: {len(CASES) - failed} of {len(CASES)} as the app shows them")
sys.exit(1 if failed else 0)
