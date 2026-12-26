import unittest
from residual_receipt import check_dsd
class Receipt(unittest.TestCase):
    def test_complete_and_invalid(self):
        expected={(s,r,p) for s in ('sil','sig') for r in (64,128) for p in ('leg','m48','w48')}
        lines=['%s DSD%d %s -200 -190 -180 -190 -180 -210 0'%k for k in sorted(expected)]
        self.assertEqual(check_dsd(lines,expected),len(expected))
        for invalid in (lines[:-1],lines+[lines[0]],lines[:-1]+[lines[-1][:-1]+'1'],
                        lines[:-1]+[lines[-1].replace('-210','nan')],
                        lines+['sig 128 m48: reference failed']):
            with self.assertRaises(ValueError): check_dsd(invalid,expected)
if __name__=='__main__': unittest.main()
