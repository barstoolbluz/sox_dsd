"""Fail-closed checks for residual grids."""
import pathlib,sys,unittest
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]/'p46'))
from residual_receipt import check_dsd
class DSD(unittest.TestCase):
    def test_cut_binding(self):
        rows=['binary /build/sox; env -; 96 cuts of 0.25 s',
              'src rate path floor first med worst last med worst inner max fail',
              'sil DSD64 leg -200 -190 -180 -190 -180 -210 0']
        expected={('sil',64,'leg')}
        self.assertEqual(check_dsd(rows,expected),1)
        for bad in (rows[1:],rows[:1]+rows[2:], [rows[0].replace('96 cuts','1 cuts')]+rows[1:],
                    rows+[rows[0]],rows[:2]+[rows[2].replace('-190 -180','-170 -180',1)]):
            with self.assertRaises(ValueError): check_dsd(bad,expected)
if __name__=='__main__': unittest.main()
