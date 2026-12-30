#!/usr/bin/env python3
"""Test-only instrumentation of actual output-open and effect-start boundaries.

Build ordinary P87 and candidate with the three generated source replacements
(in their disposable build trees, not the committed source). No codec needed:
both runs write 16-bit WAV; the second simulates one output-start PRNG draw,
and exposes that handler's draw policy to the candidate's output preview.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError("instrumentation anchor changed: " + old)
    return text.replace(old, new)


def instrument(source, out):
    out.mkdir(parents=True, exist_ok=True)
    for name in ("effects.c", "formats.c", "sox_ng.c"):
        text = (source / "src" / name).read_text()
        if name == "effects.c":
            text = replace_once(text, "  ret = start(effp);",
                '  fprintf(stderr, "RNG_START %s %zu %d\\n", effp->handler.name, (size_t)effp->flow, (int)sox_globals.ranqd1);\n'
                "  ret = start(effp);")
            text = replace_once(text, "    if (start(&flows[f]) != SOX_SUCCESS) {",
                '    fprintf(stderr, "RNG_START %s %zu %d\\n", flows[f].handler.name, f, (int)sox_globals.ranqd1);\n'
                "    if (start(&flows[f]) != SOX_SUCCESS) {")
        elif name == "formats.c":
            trace = ('  fprintf(stderr, "RNG_OPEN %d\\n", (int)sox_globals.ranqd1);\n'
                     '  if (getenv("SOX_TEST_OUTPUT_DRAW")) {\n'
                     '    (void)RANQD1;\n'
                     '    fprintf(stderr, "RNG_DRAW %d\\n", (int)sox_globals.ranqd1);\n'
                     '  }\n')
            for function in ("sox_open_write(", "sox_open_write_dsd("):
                begin = text.index("sox_format_t * " + function)
                anchor = text.index("  return open_write(", begin)
                text = text[:anchor] + trace + text[anchor:]
        elif "static int prepare_graph_output(void)" in text:
            # For the preview only, expose a handler that consumes a single
            # draw, without changing the actual WAV writer or its metadata.
            anchor = "  ft->handler=*handler;"
            text = replace_once(text, anchor, anchor +
                '\n  if (getenv("SOX_TEST_OUTPUT_DRAW")) {\n'
                '    static const char *names[] = {"vorbis", "wav", NULL};\n'
                '    ft->handler.names=names;\n'
                '  }')
        (out / name).write_text(text)


def run(binary, fixture, directory, draw):
    env = dict(os.environ, LC_ALL="C", OMP_NUM_THREADS="2")
    env.pop("SOX_TEST_OUTPUT_DRAW", None)
    if draw:
        env["SOX_TEST_OUTPUT_DRAW"] = "1"
    output = directory / "out.wav"
    output.unlink(missing_ok=True)
    result = subprocess.run([str(binary.resolve()), "-R", str(fixture.resolve()),
                             "-b", "16", "-r", "44100", str(output)],
                            env=env, capture_output=True, text=True, check=True)
    lines = [line for line in result.stderr.splitlines() if line.startswith("RNG_")]
    opens = [line for line in lines if line.startswith("RNG_OPEN")]
    draws = [line for line in lines if line.startswith("RNG_DRAW")]
    starts = [line for line in lines if line.startswith("RNG_START")]
    assert len(opens) == 1 and len(draws) == int(draw), lines
    assert any(line.startswith("RNG_START dither ") for line in starts), lines
    return (opens, draws, starts), output.read_bytes(), lines


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    p = sub.add_parser("instrument")
    p.add_argument("source", type=Path)
    p.add_argument("output", type=Path)
    p = sub.add_parser("compare")
    p.add_argument("--reference", type=Path, required=True)
    p.add_argument("--candidate", type=Path, required=True)
    p.add_argument("--input", type=Path, required=True)
    args = parser.parse_args()
    if args.mode == "instrument":
        instrument(args.source, args.output)
        return
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for draw in (False, True):
            a, a_bytes, a_order = run(args.reference, args.input, Path(tmp), draw)
            b, b_bytes, b_order = run(args.candidate, args.input, Path(tmp), draw)
            # Order of opening vs constructing changes; values at the
            # historical logical boundaries must not. Verify both traces,
            # every individual flow start, and the actual output bytes.
            print("one output draw" if draw else "no output draw")
            print("P87:", *a_order, sep="\n")
            print("candidate:", *b_order, sep="\n")
            good = a == b and a_bytes == b_bytes
            print("PASS" if good else "FAIL")
            failures += not good
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
