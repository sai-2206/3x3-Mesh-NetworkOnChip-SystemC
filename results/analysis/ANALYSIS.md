# Six traffic combinations across loads and seeds

This study ran XY and West-First with uniform, hotspot and transpose traffic. It used probabilities 0.02, 0.05, 0.10, 0.20 and 0.30; seeds 101, 202, 303, 404 and 505; 2000 generation cycles; four-flit packets; 10 ns clock; and hotspot PE4. There are 150 simulation runs and 75 matched routing pairs. Each pair has an identical offered manifest hash, packet count and flit count.

These settings are an explicit exploratory design, not an established optimum. Five seeds expose some run-to-run variation but do not prove all-seed behavior or statistical significance. Longer simulation is not by itself a convergence proof. Original 500-cycle regression results are retained separately.

| Traffic | Probability | XY mean cycles | West-First mean cycles | WF minus XY | XY lower in seeds | WF lower in seeds |
|---|---:|---:|---:|---:|---:|---:|
| uniform | 0.02 | 13.5830 | 13.5261 | -0.0569 | 0/5 | 5/5 |
| uniform | 0.05 | 14.6702 | 14.6100 | -0.0602 | 2/5 | 3/5 |
| uniform | 0.10 | 17.6318 | 17.4355 | -0.1963 | 2/5 | 3/5 |
| uniform | 0.20 | 24.0228 | 25.3276 | 1.3048 | 5/5 | 0/5 |
| uniform | 0.30 | 24.1327 | 25.3054 | 1.1726 | 5/5 | 0/5 |
| hotspot | 0.02 | 44.4520 | 43.3613 | -1.0907 | 1/5 | 4/5 |
| hotspot | 0.05 | 83.3313 | 89.4063 | 6.0750 | 5/5 | 0/5 |
| hotspot | 0.10 | 85.0059 | 91.3291 | 6.3232 | 5/5 | 0/5 |
| hotspot | 0.20 | 85.3365 | 91.6293 | 6.2928 | 5/5 | 0/5 |
| hotspot | 0.30 | 85.5543 | 91.8803 | 6.3260 | 5/5 | 0/5 |
| transpose | 0.02 | 12.4742 | 12.2885 | -0.1857 | 0/5 | 5/5 |
| transpose | 0.05 | 13.3380 | 12.8386 | -0.4994 | 0/5 | 5/5 |
| transpose | 0.10 | 17.2860 | 14.8609 | -2.4251 | 0/5 | 5/5 |
| transpose | 0.20 | 18.6093 | 15.8159 | -2.7934 | 0/5 | 5/5 |
| transpose | 0.30 | 18.9499 | 16.6535 | -2.2963 | 0/5 | 5/5 |

Mean latency is the arithmetic mean of the five per-seed packet-average latencies, giving each seed equal weight. P95 graphs average the five per-run P95 values; they are not a pooled percentile. The summary CSV contains sample standard deviations, minima and maxima across seeds. Paired differences are West-First minus XY: negative means West-First had lower mean latency. No confidence or significance claim is inferred from these five seeds.

Probability is a packet-start chance only at an idle source opportunity, not a direct flits/node/cycle rate. Seed chooses a reproducible pseudorandom sequence; it is not a routing-quality control. Do not choose seeds to make an algorithm look better. Light traffic is useful for basic latency; heavier traffic reveals queueing and backpressure. A best setting depends on the question being measured.

Latency starts at successful PE HEAD injection, so waiting in the offered traffic queue before HEAD injection is excluded. At heavy offered loads, latency alone can hide growing source backlog; inspect drain duration and manifest backpressure too. These are finite-workload results with drain, not steady-state saturation throughput measurements. Transpose includes local packets from the three diagonal endpoints, and hotspot includes local traffic from PE4; local packet counts and mean minimal hops are exported per run. Cross-pattern latency differences therefore do not isolate routing quality.

Source context: the model implements the constrained turn-routing idea described by [Glass and Ni](https://www.csl.cornell.edu/courses/ece5750/glass.isca92.pdf), whose evaluation also distinguishes performance by traffic pattern. The conclusions here come from this project's generated CSV data, not from transferring numerical results from that paper.
