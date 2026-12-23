/* Search constants: P(name, value, min, max for tuning); see engine.c. */
P(t_Lazy, 78, 0, 160)
P(t_Delta, 278, 40, 400)
P(t_Rfp, 70, 20, 220)
P(t_Fut, 140, 20, 300)
P(t_Lmp1, 13, 2, 30)
P(t_Lmp2, 7, 3, 40)
P(t_Lmp3, 31, 4, 60)
P(t_LmrA, 2, 1, 12)
P(t_LmrB, 7, 2, 30)
P(t_LmrC, 42, 6, 60)
P(t_Asp, 64, 10, 200)
P(t_Soft, 100, 10, 100) /* percent of the time after which no new iteration starts */
P(t_MLazy, 108, 0, 400) /* the same margin at main-search nodes */
P(t_TcM, 127, 0, 500) /* margin for hash scores a ply too shallow */
/* the clock (clock_start, clock_stop) */
P(t_Horizon, 45, 15, 60) /* moves the time left is spread over, at most */
P(t_Allow, 62, 20, 400) /* percent of the move's share after which no iteration is started */
P(t_Chg, 46, 0, 300)     /* more percent if the best move changed */
P(t_Fell, 49, 0, 300)    /* or the score fell */
P(t_Hard, 500, 100, 800) /* percent of the share when an iteration is cut short */
