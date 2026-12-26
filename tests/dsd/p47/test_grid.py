import unittest
import numpy as np
from owner_grid import offsets,span,windows
class Grid(unittest.TestCase):
    def test_offsets(self):
        for hz in (2822400,5644800,11289600):
            a,n=offsets(hz//8,hz)
            self.assertEqual(len(set(a)),64)
            self.assertEqual(n*8,hz//4)
            self.assertTrue(all(x*8*48000%hz==0 for x in a))
    def test_span(self):
        x=np.zeros((48000,2));y=x.copy();y[47,0]=1;y[-96,1]=.5
        self.assertEqual(span(x,y,48000),(1,2,-float('inf'),-float('inf'),-float('inf'),-float('inf')))
    def test_floor(self):
        x=np.repeat(np.arange(8),48).reshape(-1,1)*np.array([[1,2]])
        a,b,c,d=windows(x)
        np.testing.assert_equal(a,[0,0]);np.testing.assert_equal(b,[3.5,7])
        np.testing.assert_equal(c,[5,10]);np.testing.assert_equal(d,[7,14])
if __name__=='__main__':unittest.main()
