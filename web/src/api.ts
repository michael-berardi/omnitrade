import type {
  BacktestRequest,
  BacktestResult,
  FamilySummary,
  HealthResponse,
  LearnRequest,
  LearnResponse,
  MetaResponse,
  ScanRequest,
  ScanResponse,
  SeriesResponse,
  SummaryResponse,
  TradesRequest,
  TradesResponse,
} from "./types";
import {
  mockBacktest,
  mockFamilies,
  mockHealth,
  mockLearn,
  mockMeta,
  mockScan,
  mockSeries,
  mockSummary,
  mockTrades,
} from "./mock";

let useMockMode = false;
const seriesCache = new Map<string, SeriesResponse>();

function queryWantsMock(): boolean {
  if (typeof window === "undefined") return false;
  const params = new URLSearchParams(window.location.search);
  return params.get("mock") === "1" || params.get("mock") === "true";
}

export function isMockActive(): boolean {
  return useMockMode;
}

export async function initApi(): Promise<{ health: HealthResponse; mock: boolean }> {
  if (queryWantsMock()) {
    useMockMode = true;
    return { health: mockHealth(), mock: true };
  }

  try {
    const controller = new AbortController();
    const timer = window.setTimeout(() => controller.abort(), 1800);
    const res = await fetch("/api/health", { signal: controller.signal });
    window.clearTimeout(timer);
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    const data = (await res.json()) as HealthResponse;
    if (!data.ok) throw new Error("Engine not healthy");
    useMockMode = false;
    return { health: data, mock: false };
  } catch (err) {
    if (import.meta.env.DEV) {
      useMockMode = true;
      return { health: mockHealth(), mock: true };
    }
    throw err;
  }
}

export async function fetchMeta(): Promise<MetaResponse> {
  if (useMockMode) return mockMeta();
  const res = await fetch("/api/meta");
  if (!res.ok) throw new Error(`GET /api/meta failed (${res.status})`);
  return (await res.json()) as MetaResponse;
}

export async function fetchScan(req: ScanRequest, signal?: AbortSignal): Promise<ScanResponse> {
  if (useMockMode) return mockScan(req);
  const res = await fetch("/api/scan", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(req),
    signal,
  });
  if (!res.ok) throw new Error(`POST /api/scan failed (${res.status})`);
  return (await res.json()) as ScanResponse;
}

export async function fetchBacktest(
  req: BacktestRequest,
  signal?: AbortSignal
): Promise<BacktestResult> {
  if (useMockMode) return mockBacktest(req);
  const res = await fetch("/api/backtest", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(req),
    signal,
  });
  if (!res.ok) throw new Error(`POST /api/backtest failed (${res.status})`);
  return (await res.json()) as BacktestResult;
}

export async function fetchTrades(
  req: TradesRequest = {},
  signal?: AbortSignal
): Promise<TradesResponse> {
  if (useMockMode) return mockTrades(req);
  const res = await fetch("/api/trades", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(req),
    signal,
  });
  if (!res.ok) throw new Error(`POST /api/trades failed (${res.status})`);
  return (await res.json()) as TradesResponse;
}

export async function fetchLearn(
  req: LearnRequest,
  signal?: AbortSignal
): Promise<LearnResponse> {
  if (useMockMode) return mockLearn(req);
  const res = await fetch("/api/learn", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(req),
    signal,
  });
  if (!res.ok) throw new Error(`POST /api/learn failed (${res.status})`);
  return (await res.json()) as LearnResponse;
}

export async function fetchSummary(signal?: AbortSignal): Promise<SummaryResponse> {
  if (useMockMode) return mockSummary();
  const res = await fetch("/api/summary", { signal });
  if (!res.ok) throw new Error(`GET /api/summary failed (${res.status})`);
  return (await res.json()) as SummaryResponse;
}

export async function fetchFamilies(signal?: AbortSignal): Promise<FamilySummary[]> {
  if (useMockMode) return mockFamilies();
  const res = await fetch("/api/families", { signal });
  if (!res.ok) throw new Error(`GET /api/families failed (${res.status})`);
  const data = (await res.json()) as FamilySummary[] | { families: FamilySummary[] };
  return Array.isArray(data) ? data : data.families ?? [];
}

export async function fetchSeries(
  id: string,
  from?: string,
  to?: string,
  signal?: AbortSignal
): Promise<SeriesResponse> {
  const key = `${useMockMode ? "m" : "l"}:${id}:${from ?? ""}:${to ?? ""}`;
  const cached = seriesCache.get(key);
  if (cached) return cached;

  let data: SeriesResponse;
  if (useMockMode) {
    data = mockSeries(id, from, to);
  } else {
    const qs = new URLSearchParams();
    if (from) qs.set("from", from);
    if (to) qs.set("to", to);
    const suffix = qs.toString() ? `?${qs.toString()}` : "";
    const res = await fetch(`/api/series/${encodeURIComponent(id)}${suffix}`, { signal });
    if (!res.ok) throw new Error(`GET /api/series/${id} failed (${res.status})`);
    data = (await res.json()) as SeriesResponse;
  }

  seriesCache.set(key, data);
  return data;
}
