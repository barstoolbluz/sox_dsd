/* A successful probe checks all upper coordinates of every active parent.
 * For the following three layers, the exact rational envelope in
 * verify_guard.py bounds coordinates 3..11 under the inherited box.
 * Coordinates 1 and 2 remain guarded in every layer. A failed probe
 * checks the full inherited box and disables skipping for the interval. */
static const double guard_tight[12]={8.,1.,.25,0x1p-6,0x1.4p-7,0x1.4p-9,0x1.8p-9,0x1.4p-11,0x1.8p-11,0x1.8p-12,0x1.8p-12,0x1.8p-13};
