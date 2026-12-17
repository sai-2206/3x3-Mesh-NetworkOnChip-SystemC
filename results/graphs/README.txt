Graphs and CSV files are regenerated from the actual passing run logs.
Fixed manifest: same offered schedule; delivery/injection can be delayed by network backpressure.
Latency: successful PE HEAD injection to successful destination PE TAIL delivery.
Drain: cycles after the generation window until the workload completes.
Manifest backpressure: failed generator-to-traffic-FIFO handoffs, not dropped packets.
Dynamic traffic: matching packet counts alone do not prove identical schedules.
The p=0.30 saved workload counts differ and the sweep is exploratory.
PNG styling differs from the original ZIP; plotted numerical values are checked against its CSV baselines.
No steady-state throughput, synthesis area, hardware timing or power claim is made.
