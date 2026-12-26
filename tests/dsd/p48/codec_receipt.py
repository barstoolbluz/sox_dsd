"""Adjudicate switch-controlled codec fault receipts; no media or timing."""
import sys
from pathlib import Path

CASES = {
    "vorbis": ("close-ok", "write-refuse", "stream-flush", "write-and-flush",
               "read-ok", "read-refuse", "seek-ok", "seek-refuse"),
    "wavpack": ("close-ok", "first-flush", "stream-flush", "first-and-stream",
                "read-ok", "seek-ok", "seek-refuse"),
}
HEADER = ("case", "accepted", "operation", "error", "before", "after",
          "close", "write_hits", "codec_flush_calls", "codec_flush_hits",
          "stream_flush_calls", "stream_flush_hits", "read_hits", "seek_hits",
          "codec_close_calls")

def require(ok, message):
    if not ok:
        raise ValueError(message)

def check(text, codec):
    lines = text.splitlines()
    require(bool(lines) and tuple(lines[0].split("\t")) == HEADER, "header")
    rows = {}
    for line in lines[1:]:
        fields = line.split("\t")
        require(len(fields) == len(HEADER), "column count")
        case = fields[0]
        require(case in CASES[codec] and case not in rows, "case coverage")
        try:
            r = dict(zip(HEADER[1:], map(int, fields[1:])))
        except ValueError as e:
            raise ValueError("noninteger receipt") from e
        rows[case] = r
        require(all(r[k] >= 0 for k in HEADER[1:] if k not in ("operation", "close", "error")), case + ": negative counter")
        require(r["operation"] in (0, -1) and r["close"] in (0, -1), case + ": status")
        terminal = case in CASES[codec][:4]
        is_write = case in ("write-refuse", "write-and-flush")
        is_first = case in ("first-flush", "first-and-stream")
        is_stream = case in ("stream-flush", "write-and-flush", "first-and-stream")
        is_read = case == "read-refuse"
        is_seek = case == "seek-refuse"
        for k, expected in (("write_hits", is_write), ("codec_flush_hits", is_first),
                            ("stream_flush_hits", is_stream), ("read_hits", is_read),
                            ("seek_hits", is_seek)):
            require(r[k] == int(expected), case + ": " + k)
        if terminal:
            require(r["accepted"] == 256 and r["operation"] == 0, case + ": prior admission")
            require(r["before"] == 0 and r["after"] == 0 and r["error"] == 0, case + ": inappropriate fields")
            require(r["stream_flush_calls"] >= 1, case + ": no terminal stream flush")
            if codec == "wavpack":
                require(r["codec_flush_calls"] >= 1 and r["codec_close_calls"] == 1, case + ": codec flush/cleanup")
            else:
                require(r["codec_flush_calls"] == r["codec_close_calls"] == 0, case + ": foreign codec")
            require(r["close"] == (0 if case == "close-ok" else -1), case + ": terminal failure lost")
        else:
            require(r["accepted"] <= 16 and r["codec_flush_calls"] == 0 and r["stream_flush_calls"] == 0, case + ": inappropriate fields")
            require(r["codec_close_calls"] == (1 if codec == "wavpack" else 0), case + ": codec cleanup")
            if case.startswith("read"):
                require(r["before"] == 0 and r["after"] == r["accepted"], case + ": count")
                if is_read:
                    require(r["accepted"] == 0 and r["error"] != 0 and r["operation"] == -1, case + ": read error not distinguished from EOF")
                else:
                    require(r["accepted"] == 16 and r["error"] == 0 and r["operation"] == 0 and r["close"] == 0, case + ": read control")
            else:
                require(r["accepted"] == 16 and r["before"] == 16, case + ": pre-seek read")
                require(r["operation"] == (-1 if is_seek else 0) and r["after"] == (16 if is_seek else 64), case + ": seek result/position")
                if not is_seek:
                    require(r["error"] == 0 and r["close"] == 0, case + ": seek control")
    require(set(rows) == set(CASES[codec]), "missing cases")
    return len(rows)

if __name__ == "__main__":
    try:
        print(f"PASS {check(Path(sys.argv[2]).read_text(), sys.argv[1])} isolated codec fault controls")
    except ValueError as exc:
        sys.exit(str(exc))
