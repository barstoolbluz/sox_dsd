"""Real assembler objects, never execution of unsupported instructions."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
try:
    from check_xed_isa import audit, violations
except ImportError:
    # On the unchanged parent the old checker misses the exact patch 09 form.
    from check_p11_isa import inspect_objdump
    def audit(path):
        return inspect_objdump(path)
    def violations(report, tier):
        return report["possible_avx2_mnemonics"]

class Gate(unittest.TestCase):
    def obj(self, asm):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)
            (p/"x.s").write_text(".text\n.globl probe\nprobe:\n"+asm+"\n")
            subprocess.run(["cc","-c",str(p/"x.s"),"-o",str(p/"x.o")],check=True)
            return audit(p/"x.o")
    def test_patch09(self):
        # Same mnemonic, distinct requirements. F-only must reject EVEX.256.
        r=self.obj(".byte 0x62,0xf3,0x7d,0x28,0x18,0xc1,0x01\nret")
        self.assertTrue(violations(r,"avx512f"))
        self.assertFalse(violations(r,"avx512vl"))
        r=self.obj(".byte 0x62,0xf3,0x7d,0x48,0x18,0xc1,0x01\nret")
        self.assertFalse(violations(r,"avx512f"))
    def test_avx_boundaries(self):
        for asm in ["vptest %ymm0,%ymm1","vpxor %xmm0,%xmm1,%xmm2",
                    "vpermilpd $5,%ymm0,%ymm1","vperm2f128 $33,%ymm0,%ymm1,%ymm2"]:
            self.assertFalse(violations(self.obj(asm+"\nret"),"avx1"),asm)
        for asm in ["vpxor %ymm0,%ymm1,%ymm2","vpaddq %ymm0,%ymm1,%ymm2",
                    "vpshufd $0,%ymm0,%ymm1","vpermpd $27,%ymm0,%ymm1","vpbroadcastd %xmm0,%ymm1"]:
            r=self.obj(asm+"\nret")
            self.assertTrue(violations(r,"avx1"),asm)
            self.assertFalse(violations(r,"avx2"),asm)
    def test_other_features(self):
        for asm,tier in [("andn %eax,%ebx,%ecx","avx512vl"),
                         ("vpmullq %zmm0,%zmm1,%zmm2","avx512vl"),
                         ("vfmadd132pd %ymm0,%ymm1,%ymm2","avx2"),
                         ("vfmadd132pd %zmm0,%zmm1,%zmm2","avx512vl"),
                         ("vfmaddpd %ymm0,%ymm1,%ymm2,%ymm3","avx2")]:
            self.assertTrue(violations(self.obj(asm+"\nret"),tier),asm)
        self.assertFalse(violations(self.obj("mov %rax,%rbx\nret"),"baseline"))
    def test_bad(self):
        with self.assertRaises((ValueError,RuntimeError)):
            self.obj(".byte 0x62")
    def test_all_sections(self):
        r=self.obj("ret\n.section .text.extra,\"ax\"\nvpaddq %ymm0,%ymm1,%ymm2\nret")
        self.assertTrue(violations(r,"avx1"))
        self.assertGreater(r["covered_bytes"],3)

if __name__=="__main__":unittest.main()
