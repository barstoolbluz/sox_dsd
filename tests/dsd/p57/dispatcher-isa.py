"""Test narrow dispatcher exception, never execute XGETBV in test objects."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from check_xed_isa import audit, violations

class Dispatcher(unittest.TestCase):
    def check(self, asm, allowed):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)
            (p/"x.s").write_text(".text\n"+asm+"\n")
            subprocess.run(["cc","-c",str(p/"x.s"),"-o",str(p/"x.o")],check=True)
            r=audit(p/"x.o")
            self.assertTrue(violations(r,"baseline"))
            try:
                bad=violations(r,"dispatcher")
            except (KeyError,ValueError):
                if allowed: raise
                return
            self.assertEqual(not bad,allowed)

    def test_local(self):
        self.check(".type host_xgetbv,@function\nhost_xgetbv:\nxgetbv\nret\n"
                   ".size host_xgetbv,.-host_xgetbv",True)

    def test_global(self):
        self.check(".globl host_xgetbv\n.type host_xgetbv,@function\nhost_xgetbv:\n"
                   "xgetbv\nret\n.size host_xgetbv,.-host_xgetbv",False)

    def test_other(self):
        self.check(".type host_xgetbv,@function\nhost_xgetbv:\nxgetbv\nret\n"
                   ".size host_xgetbv,.-host_xgetbv\nxgetbv\nret",False)

    def test_twice(self):
        self.check(".type host_xgetbv,@function\nhost_xgetbv:\nxgetbv\nxgetbv\nret\n"
                   ".size host_xgetbv,.-host_xgetbv",False)

    def test_extra_isa(self):
        self.check(".type host_xgetbv,@function\nhost_xgetbv:\nxgetbv\n"
                   "andn %eax,%ebx,%ecx\nret\n.size host_xgetbv,.-host_xgetbv",False)

    def test_wrong_name(self):
        self.check(".type other,@function\nother:\nxgetbv\nret\n.size other,.-other",False)

    def test_real(self):
        r=audit(Path(os.environ["SOX_DISPATCH_OBJECT"]))
        self.assertTrue(violations(r,"baseline"))
        self.assertFalse(violations(r,"dispatcher"))

if __name__=="__main__": unittest.main()
