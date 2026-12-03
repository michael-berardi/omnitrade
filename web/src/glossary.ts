export interface MetricHelp {
  label: string;
  short?: string;
  tooltip: string;
}

export const METRICS: Record<string, MetricHelp> = {
  direction: {
    label: "Direction",
    tooltip: "Today's stance on the target asset: Long (buy), Short (sell), or Flat (stay out).",
  },
  confidence: {
    label: "Confidence",
    short: "90% CI",
    tooltip:
      "Estimated chance the next day moves in this trade's direction, based on similar past signals. The bar shows the 90% uncertainty range.",
  },
  edge_bps: {
    label: "Edge per trade",
    short: "bps",
    tooltip:
      "Average next-day return in basis points (100 bps = 1%) after trading costs, measured only on out-of-sample history.",
  },
  evidence_t: {
    label: "Evidence",
    short: "t-stat",
    tooltip:
      "How reliably the edge beats random noise (t-statistic). Above 2.0 is strong statistical evidence.",
  },
  optimal_usd: {
    label: "Best size",
    short: "Q*",
    tooltip:
      "Position size that maximizes expected dollar profit per trade before market impact starts eating the edge.",
  },
  capacity_usd: {
    label: "Max size",
    short: "Break-even",
    tooltip:
      "Largest position size before trading impact completely erases the signal's expected edge.",
  },
  profit_optimal: {
    label: "Expected profit",
    short: "per trade",
    tooltip:
      "Expected dollar profit on a single trade when sized at the optimal position size, net of market impact.",
  },
  profit_aum: {
    label: "Profit at your size",
    short: "your AUM",
    tooltip:
      "Expected dollar profit per trade for your chosen portfolio size, capped automatically at the optimal size.",
  },
  sharpe: {
    label: "Sharpe",
    tooltip:
      "Return per unit of risk (annualized). Above 1.0 is good; above 2.0 is very strong.",
  },
  oos_sharpe: {
    label: "Out-of-sample Sharpe",
    short: "OOS",
    tooltip:
      "Risk-adjusted return on the held-out test period that was not used for fitting. The most honest measure of live quality.",
  },
  is_sharpe: {
    label: "In-sample Sharpe",
    short: "IS",
    tooltip:
      "Risk-adjusted return on the earlier training period. Compare with Out-of-sample Sharpe to check for overfitting.",
  },
  deflated_sharpe: {
    label: "Overfit check",
    short: "DSR",
    tooltip:
      "Probability that this Sharpe ratio is real after accounting for how many signals were tested. Closer to 100% is better.",
  },
  cagr: {
    label: "Annual return",
    short: "CAGR",
    tooltip: "Compound annual growth rate of the strategy over the selected date range.",
  },
  vol: {
    label: "Annual swing",
    short: "Vol",
    tooltip: "Annualized volatility — how much the portfolio typically fluctuates in a year.",
  },
  maxdd: {
    label: "Worst drop",
    short: "Max DD",
    tooltip: "Largest peak-to-trough decline experienced during the backtest period.",
  },
  sortino: {
    label: "Downside Sharpe",
    short: "Sortino",
    tooltip: "Like Sharpe, but only penalizes harmful downward swings instead of upside moves.",
  },
  calmar: {
    label: "Return / drop",
    short: "Calmar",
    tooltip: "Annual return divided by the worst peak-to-trough drop. Higher means smoother recovery.",
  },
  hit_rate: {
    label: "Win rate",
    tooltip: "Percentage of active trading days that finished with a positive return.",
  },
  turnover: {
    label: "Annual trading",
    short: "Turnover",
    tooltip: "How many times the portfolio's capital is turned over per year. Lower means less trading cost.",
  },
  exposure: {
    label: "Time invested",
    short: "Exposure",
    tooltip: "Average share of capital deployed in the market across all trading days.",
  },
  alpha: {
    label: "Extra return",
    short: "Alpha",
    tooltip: "Annualized return above what the market benchmark alone explains.",
  },
  beta: {
    label: "Market sensitivity",
    short: "Beta",
    tooltip: "How strongly the strategy moves with the benchmark. 1.0 moves 1-for-1; 0.0 is market-neutral.",
  },
  info_ratio: {
    label: "Active skill",
    short: "IR",
    tooltip: "Excess return over the benchmark divided by tracking error. Measures consistency of outperformance.",
  },
  ic: {
    label: "Predictive skill",
    short: "IC",
    tooltip:
      "Rank correlation between today's signal and tomorrow's return (Information Coefficient). Even +0.03 to +0.08 is meaningful daily.",
  },
  corr_bench: {
    label: "Market link",
    short: "Corr",
    tooltip: "Correlation of the signal's returns with the target benchmark. Lower values add more diversification.",
  },
  adv_usd: {
    label: "Daily liquidity",
    short: "20d ADV",
    tooltip: "20-day average daily dollar volume of the target asset, used to estimate market impact.",
  },
  daily_vol: {
    label: "Daily swing",
    short: "Daily vol",
    tooltip: "Typical single-day percentage move of the target asset.",
  },
  eff_bets: {
    label: "Independent bets",
    short: "N_eff",
    tooltip: "Effective number of independent signals after accounting for correlations between them.",
  },
  mean_abs_corr: {
    label: "Average overlap",
    short: "Mean |r|",
    tooltip: "Average absolute correlation across signal pairs. Lower means better diversification.",
  },
  signal_health: {
    label: "Signal status",
    tooltip:
      "Active signals earn weight in the walk-forward model. Demoted signals fell below the minimum evidence threshold and are paused until they recover.",
  },
};
