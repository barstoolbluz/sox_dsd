import unittest
from codec_receipt import CASES, HEADER, check

def valid(codec):
    rows = ["\t".join(HEADER)]
    for i, case in enumerate(CASES[codec]):
        terminal = i < 4
        write = case in ("write-refuse", "write-and-flush")
        first = case in ("first-flush", "first-and-stream")
        stream = case in ("stream-flush", "write-and-flush", "first-and-stream")
        read = case == "read-refuse"
        seek = case == "seek-refuse"
        values = [256 if terminal else 0 if read else 16,
                  -1 if read or seek else 0, 5 if read else 0,
                  16 if case.startswith("seek") else 0,
                  16 if case in ("read-ok", "seek-refuse") else 64 if case == "seek-ok" else 0,
                  -1 if terminal and i else 0,
                  int(write), int(terminal and codec == "wavpack"), int(first),
                  int(terminal), int(stream), int(read), int(seek), int(codec == "wavpack")]
        rows.append("\t".join([case, *map(str, values)]))
    return rows

class Receipts(unittest.TestCase):
    def test_controls(self):
        for codec in CASES:
            rows = valid(codec)
            self.assertEqual(check("\n".join(rows), codec), len(CASES[codec]))
            for bad in (rows[1:], rows[:-1], rows + rows[1:2], rows[:1] + ["x"] + rows[2:]):
                with self.assertRaises(ValueError): check("\n".join(bad), codec)

    def test_lost_faults_and_cleanup(self):
        for codec, case, key, value in [
            ("vorbis", "write-refuse", "close", 0),
            ("vorbis", "write-refuse", "write_hits", 0),
            ("vorbis", "write-and-flush", "stream_flush_hits", 0),
            ("wavpack", "first-flush", "close", 0),
            ("wavpack", "first-and-stream", "codec_close_calls", 0),
            ("wavpack", "first-flush", "codec_flush_hits", 0),
            ("vorbis", "read-refuse", "error", 0),
            ("wavpack", "seek-refuse", "after", 64),
            ("vorbis", "seek-ok", "after", 16),
        ]:
            rows = valid(codec)
            index = CASES[codec].index(case) + 1
            fields = rows[index].split("\t")
            fields[HEADER.index(key)] = str(value)
            rows[index] = "\t".join(fields)
            with self.subTest(codec=codec, case=case, key=key), self.assertRaises(ValueError):
                check("\n".join(rows), codec)

if __name__ == "__main__":
    unittest.main()
