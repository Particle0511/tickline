# Passive fill model (queue position)

Code: `include/tickline/fill_simulator.hpp`, tests in `tests/fill_simulator_test.cpp`,
validation tool `tools/queue_probe.cpp`.

## Model
Simulated orders are post-only limit orders that live outside the real book; the feed is never
changed by them.
- After a latency (default 100 us) an order joins the back of the real line at its price and the
  orders in front of it are snapshotted.
- A cancel, delete, replace or execution of an order in that snapshot moves us forward.
- An execution of an order that arrived after us fills us once nothing is left ahead of us. If
  something is still ahead, the feed broke FIFO: counted as a violation, no fill.
- An execution at a strictly worse price on our side means the market swept our level: the whole
  remainder fills at our limit price. If orders are still ahead of us at that moment, the feed
  contradicts price priority: counted, and no fill in strict mode (the default).
- Cancels take effect after the latency and can lose the race against a fill.

Assumptions: no market impact, fills only at our limit price, fills only from observed
executions, valid input events.

## Verification
- Hand-computed scenarios for queue advance, partial fills, cancels, deletes, replaces, trade
  through (both sides), post-only rejection, latency races, fees, strict and lenient modes.
- Differential test: tens of thousands of comparisons of our tracked queue position against the
  position the same order has when it is inserted into a real copy of the book at its arrival time,
  on random valid feeds. The test asserts that it exercises fills, cancels and rejects.

## Real-data check (NASDAQ BX, 2019-01-30)
`queue_probe`: a 100-share probe at the best bid and best ask every second (spread at most $0.05),
cancelled after 5 s, latency 100 us. Book rejects 0.

SMH (33,416 probes, 3,721 fills):

| Shares ahead at join | Probes | Any fill | Full fill | Median ms to fill |
|---|---|---|---|---|
| 0 | 504 | 14.1% | 13.3% | 2244 |
| 1-199 | 16,115 | 12.1% | 11.2% | 2530 |
| 200-999 | 14,176 | 9.8% | 9.1% | 2765 |
| 1000-4999 | 2,621 | 5.3% | 4.8% | 3000 |

SPY (40,002 probes, 4,904 fills):

| Shares ahead at join | Probes | Any fill | Full fill | Median ms to fill |
|---|---|---|---|---|
| 0 | 349 | 27.8% | 25.8% | 1302 |
| 1-199 | 33,376 | 10.7% | 10.2% | 2499 |
| 200-999 | 4,406 | 16.4% | 16.0% | 2167 |
| 1000-4999 | 1,870 | 8.2% | 8.0% | 2152 |
| 5000+ | 1 | 100% | 100% | 734 |

Observations:
- On SMH the fill probability falls as the queue ahead grows. SPY is not monotone and the cause
  has not been investigated (small extreme buckets; a possible explanation is that thin inside
  levels vanish and leave the probe off the inside, which has not been tested).
- 36% (SMH) and 50% (SPY) of fills come from trade-throughs. In strict mode every one of them had
  an empty line ahead: the feed showed 0 price-priority violations, and strict and lenient modes
  gave identical results.
- FIFO violations in the feed: 2 (SMH) and 6 (SPY). Late cancels: 9 on each.
- Median time to fill is biased low because unfilled probes are cancelled at 5 s.

## Limits
One venue (BX, thin), one day, two symbols. The model ignores our own market impact, assumes
fills at our limit price only, and uses a fixed latency. Fill probability here says nothing about
profitability: it ignores adverse selection (being filled just before the price moves against us).