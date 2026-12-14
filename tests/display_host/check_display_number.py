"""Numbers as the Dash app shows them (KBGraphs' FormatNumber: NumberFormatter with
maximumSignificantDigits, half to even; scientific from 10000 up and below 0.001). The first ones
are from the app's screenshots of tests/display_gallery."""
import subprocess
import sys

harness = sys.argv[1]
CASES = [
    # value, precision (0 is off: 8 figures), what the app shows
    ("21.5", 1, "20"),
    ("81.25", 2, "81"),
    ("12.5", 1, "10"),
    ("42", 0, "42"),
    ("88", 0, "88"),
    ("42.5", 2, "42"),
    ("0.75", 0, "0.75"),
    ("-3.14159", 3, "-3.14"),
    ("99.96", 3, "100"),
    ("9.96", 2, "10"),
    ("0.125", 2, "0.12"),
    ("0.135", 2, "0.14"),
    ("9999.5", 0, "9999.5"),
    ("10000", 0, "1e+4"),
    ("123456", 0, "1.23456e+5"),
    ("123456", 3, "1.23e+5"),
    ("-250000", 2, "-2.5e+5"),
    ("0.001", 0, "0.001"),
    ("0.0005", 0, "5e-4"),
    ("0.00012345", 2, "1.2e-4"),
    ("0", 2, "0"),
    ("-0.4", 1, "-0.4"),
    ("1e-20", 0, "0"),
]
args = [a for value, precision, _ in CASES for a in (value, str(precision))]
got = subprocess.run([harness, *args], capture_output=True, text=True, check=True).stdout.split("\n")
failed = 0
for (value, precision, expected), text in zip(CASES, got):
    if text != expected:
        print(f"FAIL {value} at {precision}: {text!r}, the app shows {expected!r}")
        failed += 1
print(f"numbers: {len(CASES) - failed} of {len(CASES)} as the app shows them")
sys.exit(1 if failed else 0)
