# Backtest: order-book-imbalance taker strategy

Simulation only. NASDAQ BX TotalView-ITCH 5.0 sample, 2019-01-30, one symbol at a time,
single-exchange book (not the national best bid/offer).

Strategy: imbalance = (bid qty - ask qty) / (bid qty + ask qty) over the top 3 levels.
Go long above +0.7, short below -0.7, only when both sides exist and the spread is at most $0.05.
Orders are 100 shares, arrive 100 microseconds after the signal, and walk up to 10 displayed
levels (taker only, no market impact). Exit after 1 second. Fee assumed at $0.003 per share
per side (an assumption, not BX's actual schedule).

Safeguards: fills use the book as it stood before the order's arrival time (no look-ahead);
results are split into two halves of the day; a control run trades against the signal.

| Symbol | Window | Trades | Net $ | Mean $/trade | Gross $/trade |
|---|---|---|---|---|---|
| SMH | first half | 3552 | -9,583 | -2.70 | -2.10 |
| SMH | second half | 3627 | -9,325 | -2.57 | -1.97 |
| SMH | full day, signal | 7178 | -18,905 | -2.63 | -2.03 |
| SMH | full day, inverted | 7178 | -24,094 | -3.36 | -2.76 |
| SPY | first half | 4084 | -18,706 | -4.58 | -3.98 |
| SPY | second half | 5765 | -26,039 | -4.52 | -3.92 |
| SPY | full day, signal | 9849 | -44,745 | -4.54 | -3.94 |
| SPY | full day, inverted | 9849 | -44,982 | -4.57 | -3.97 |

## Conclusion
The strategy loses money on both symbols in both halves. Gross PnL is negative before fees
because each round trip crosses the spread. The signal beats its inverse by roughly 0.7 cents
per share on SMH and shows no detectable difference on SPY; with one day of data this is not
evidence of a real effect. The result says nothing about profitability of any other strategy.

## Not modeled
Passive (maker) orders and queue position, market impact, the national best bid and offer,
real fee schedules, multi-symbol or multi-day behavior.