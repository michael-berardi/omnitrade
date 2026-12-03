export type BacktestMode = "long_only" | "long_bias" | "long_short";
export type WeightingMethod = "pack" | "equal" | "ewic" | "ridge";
export type LearnMethod = "ewic" | "ridge" | "equal";
export type TradeDirection = "long" | "short" | "flat";

export interface HealthResponse {
  ok: boolean;
  version: string;
}

export interface SignalMeta {
  id: string;
  name: string;
  family: string;
  weight: number;
  sign: number;
}

export interface MetaResponse {
  target: string;
  first: string;
  last: string;
  pack: string;
  signals: SignalMeta[];
}

export interface SignalStats {
  id: string;
  name: string;
  family: string;
  ic: number;
  ic_t: number;
  hit_rate: number;
  sharpe: number;
  is_sharpe: number;
  oos_sharpe: number;
  cagr: number;
  maxdd: number;
  corr_bench: number;
  exposure: number;
  n: number;
}

export interface ScanRequest {
  from?: string;
  to?: string;
  cost_bps?: number;
}

export interface ScanResponse {
  rows: SignalStats[];
}

export interface SignalWeightInput {
  id: string;
  weight: number;
}

export interface BacktestRequest {
  signals: SignalWeightInput[];
  mode: BacktestMode;
  cost_bps: number;
  from?: string;
  to?: string;
  train_frac: number;
}

export interface BacktestStats {
  cagr: number;
  vol: number;
  sharpe: number;
  sortino: number;
  maxdd: number;
  calmar: number;
  hit_rate: number;
  turnover: number;
  exposure: number;
  trades: number;
  bench_cagr: number;
  bench_vol: number;
  bench_sharpe: number;
  bench_maxdd: number;
  alpha: number;
  beta: number;
  info_ratio: number;
  is_sharpe: number;
  oos_sharpe: number;
  deflated_sharpe: number;
  t_stat: number;
  elapsed_us: number;
}

export interface MonthlyReturn {
  ym: string;
  ret: number;
  bench: number;
}

export interface BacktestResult {
  dates: string[];
  equity: number[];
  bench: number[];
  position: number[];
  drawdown: number[];
  bench_drawdown: number[];
  rolling_sharpe: (number | null)[];
  split_date: string;
  stats: BacktestStats;
  monthly: MonthlyReturn[];
  per_signal: SignalStats[];
}

export interface SeriesResponse {
  dates: string[];
  values: (number | null)[];
}

// Section 6.1: Trade book
export interface TradesRequest {
  from?: string;
  to?: string;
  cost_bps?: number;
  aum?: number[];
  impact_k?: number;
  horizon?: number;
}

export interface ProfitByAum {
  aum: number;
  size_usd: number;
  exp_profit_usd: number;
  impact_bps: number;
}

export interface TradeRow {
  id: string;
  name: string;
  family: string;
  signal: number;
  position: number;
  direction: TradeDirection;
  confidence: number;
  confidence_lo: number;
  confidence_hi: number;
  edge_bps: number;
  edge_t: number;
  trades_n: number;
  capacity_usd: number;
  optimal_usd: number;
  profit_at_optimal_usd: number;
  profit_by_aum: ProfitByAum[];
  score: number;
}

export interface TradesResponse {
  asof: string;
  target: string;
  adv_usd: number;
  daily_vol: number;
  rows: TradeRow[];
}

// Section 6.2: Learning
export interface LearnRequest {
  from?: string;
  to?: string;
  method: LearnMethod;
  halflife?: number;
  rebalance?: number;
  lookback?: number;
  min_t?: number;
  cost_bps?: number;
  mode?: BacktestMode;
}

export interface WeightSnapshot {
  date: string;
  weights: Record<string, number>;
}

export interface SignalHealth {
  id: string;
  state: "active" | "demoted";
  ic_trailing: number;
  ic_t: number;
  last_change: string;
}

export interface LearnResponse extends BacktestResult {
  weights_history: WeightSnapshot[];
  signal_health: SignalHealth[];
}

// Engine v0.2 summary & families endpoints
export interface SummaryComposite {
  direction: TradeDirection;
  confidence: number;
  expected_edge_bps: number;
  optimal_usd: number;
}

export interface SummaryResponse {
  asof: string;
  target: string;
  composite: SummaryComposite;
  top_trades: TradeRow[];
  health: {
    active: number;
    demoted: number;
  };
  data: {
    first: string;
    last: string;
    stale_series: string[];
  };
}

export interface FamilySummary {
  family: string;
  count: number;
  mean_ic: number;
  best_signal: string;
}

export type ActiveView =
  | "today"
  | "trades"
  | "signals"
  | "backtest"
  | "learning"
  | "correlation"
  | "data"
  | "settings";

export type PaletteMode = "default" | "colorblind";

export interface DesktopUpdateState {
  current_version: string;
  latest_version: string;
  release_notes: string;
  release_url: string;
  asset_name: string;
  skipped_version: string;
  check_automatically: boolean;
  auto_install: boolean;
  env_disabled: boolean;
  update_available: boolean;
  show_banner: boolean;
  checking: boolean;
  installing: boolean;
  install_ready: boolean;
  can_in_app_install: boolean;
  fake_mode: boolean;
  last_check_epoch: number;
  status_message: string;
  last_error: string;
}

declare global {
  interface Window {
    pqUpdate?: (action: string, argJson?: string) => Promise<DesktopUpdateState>;
    pqUpdateBridge?: {
      isAvailable: () => boolean;
      invoke: (action: string, arg?: Record<string, unknown>) => Promise<DesktopUpdateState>;
      subscribe: (listener: (state: DesktopUpdateState) => void) => () => void;
    };
    __pqInitialView?: string;
  }
}
