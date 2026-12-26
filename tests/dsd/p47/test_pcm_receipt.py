import unittest
from pcm_receipt import check
class Receipt(unittest.TestCase):
    def test_grid(self):
        rows=[f'{s} cut {n} -> {hz} {q}: old: first -90.0/-89.0 last -80.0/-79.0 new: first -110.0/-109.0 last -100.0/-99.0'
              for s in ('sine','tones','pink','white','sine+n') for n in (11025,2048)
              for hz,q in ((48000,''),(48000,'-v'),(96000,''))]
        self.assertEqual(check(rows),30)
        for bad in (rows[:-1],rows[:-1]+[rows[0]],rows[:-1]+[rows[-1].replace('new:','old:')],rows[:-1]+[rows[-1].replace('-110.0','nan')],rows[:-1]+[rows[-1].replace('-110.0','-108.0')]):
            with self.assertRaises(ValueError):check(bad)
if __name__=='__main__':unittest.main()
