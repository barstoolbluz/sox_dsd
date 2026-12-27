#!/usr/bin/env python3
"""Arithmetic fixtures only; these are not owner measurements."""
import copy, importlib.util, pathlib, unittest
p=pathlib.Path(__file__).resolve().parents[1]/"p58"/"legacy-storage.py"
spec=importlib.util.spec_from_file_location("legacy",p)
legacy=importlib.util.module_from_spec(spec);spec.loader.exec_module(legacy)

class Budget(unittest.TestCase):
    def setUp(self):
        self.report=dict(requested_SRC_bytes=100,spool_disk_bytes=4097,
                         dsf_audio_disk_bytes=4096,known_extent_arithmetic_ok=True)
        self.bounds=dict(schema="p60",memory_available=30000,physical_cores=2,
            non_SRC_heap=100,codec_heap=100,writer_heap=100,allocator_overhead=100,
            other_cgroup_charge=100,regular_file_cache=400,
            threads=[dict(count=2,stack=100,guard=10,tls=20)],
            output_metadata_disk=92,spool_fs="a",output_fs="a",
            filesystems={"a":dict(block_bytes=4096,available_bytes=16384,
                other_disk_bytes=0,memory_backed=True)})
    def check(self,**changes):
        b=copy.deepcopy(self.bounds);b.update(changes)
        return legacy.compose_budget(self.report,b)
    def test_shared(self):
        r=self.check()
        self.assertEqual(r["status"],"WITHIN_DECLARED_BOUNDS")
        self.assertEqual(r["memory_bytes"],100+500+400+260+16384)
        self.assertEqual(r["filesystems"]["a"]["required_bytes"],16384)
    def test_disk_short(self):
        self.bounds["filesystems"]["a"]["available_bytes"]-=1
        self.assertEqual(self.check()["status"],"OVER_OR_INVALID")
    def test_ram_short(self):
        self.assertEqual(self.check(memory_available=16000)["status"],"OVER_OR_INVALID")
    def test_separate(self):
        self.bounds["filesystems"]["b"]=dict(block_bytes=4096,available_bytes=8192,
            other_disk_bytes=0,memory_backed=False)
        r=self.check(output_fs="b")
        self.assertEqual(r["memory_bytes"],100+500+400+260+8192)
        self.assertEqual(r["status"],"WITHIN_DECLARED_BOUNDS")
    def test_missing(self):
        self.assertEqual(self.check(allocator_overhead=None)["status"],"INCOMPLETE")
        self.bounds["threads"][0]["tls"]=None
        self.assertEqual(self.check()["status"],"INCOMPLETE")
    def test_unknown(self):
        self.report["spool_disk_bytes"]=None
        self.report["known_extent_arithmetic_ok"]=None
        self.assertEqual(self.check()["status"],"INCOMPLETE")
    def test_threads(self):
        self.bounds["threads"][0]["count"]=49
        self.assertEqual(self.check()["status"],"OVER_OR_INVALID")
    def test_boolean(self):
        with self.assertRaises(ValueError):self.check(memory_available=True)
    def test_invalid_count(self):
        self.report["known_extent_arithmetic_ok"]=False
        self.assertEqual(self.check()["status"],"OVER_OR_INVALID")
if __name__=="__main__": unittest.main()
