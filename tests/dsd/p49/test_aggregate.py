import unittest
from aggregate import combine, record
class Conditional(unittest.TestCase):
    def test_roles(self):
        rows={(1,88200):(100,40,32),(88200,2822400):(80,50,64)}
        self.assertEqual(combine(rows,1,88200,2822400,1),(270,334))
        self.assertEqual(combine(rows,1,88200,2822400,64),(11610,11674))
        for bad in ((0,88200,2822400,64),(1,88200,2822400,65),
                    (1,88200,5644800,2)):
            with self.assertRaises(ValueError): combine(rows,*bad)
    def test_malformed_bounds(self):
        row=dict(input=1,output=88200,caps=[16384,32768],fixed=100,
                 context_upper=49252,shared_64_context_upper=64*(49152+40)+60)
        self.assertEqual(record(row,(40,30,30)),((1,88200),(49192,60,32768)))
        for change in (dict(caps=[16385]),dict(fixed=99),dict(context_upper=0),
                       dict(shared_64_context_upper=0)):
            with self.assertRaises(ValueError): record(row|change,(40,30,30))
if __name__=="__main__": unittest.main()
