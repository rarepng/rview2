import { readFile } from "node:fs/promises";
import { argv, exit, stderr, stdout } from "node:process";

// !!  AI CONTAMINATED SCRIPT but it works !!
//
// Compares medians of two sets of rview2 JSON perf reports (A = baseline, B = candidate)
// and prints an aligned metric / A / B / %diff table to stdout.
//
// Usage:
//   pnpm dlx tsx tools/perfdiff.mts --a A1.json [A2.json ...] --b B1.json [B2.json ...]
//
// Behavior & caveats:
//   - Hard-fails (exit 1) if any report is missing or differs on:
//     build.config, build.demo, bench.mode, or bench.nocap.
//   - Reports startup/exit timelines, loads_summary, jobs, and BOTH loading & steady frame
//     metrics; ignores -1 sentinel values when computing medians.
//   - For each phase, only the top 3 frame stages by B's median p99 are shown (stages that
//     improved heavily from A to B may drop out of the table).

type JsonRecord = Readonly<Record<string, unknown>>;
type Phase = "loading" | "steady";

interface CliArgs {
  readonly a: readonly string[];
  readonly b: readonly string[];
}

interface ParseState {
  readonly mode: "none" | "a" | "b";
  readonly a: readonly string[];
  readonly b: readonly string[];
  readonly error: string | undefined;
}

interface LoadedReport {
  readonly path: string;
  readonly data: JsonRecord;
}

interface Row {
  readonly name: string;
  readonly a: number | undefined;
  readonly b: number | undefined;
}

const PHASES: readonly Phase[] = ["loading", "steady"];

const MATCH_KEYS: readonly (readonly string[])[] = [
  ["build", "config"],
  ["build", "demo"],
  ["bench", "mode"],
  ["bench", "nocap"],
];

const isRecord = (v: unknown): v is JsonRecord =>
  typeof v === "object" && v !== null && !Array.isArray(v);

const getPath = (root: JsonRecord, path: readonly string[]): unknown =>
  path.reduce<unknown>((cur, key) => (isRecord(cur) ? cur[key] : undefined), root);

const getMetric = (root: JsonRecord, path: readonly string[]): number | undefined => {
  const val = getPath(root, path);
  return typeof val === "number" && Number.isFinite(val) && val !== -1 ? val : undefined;
};

const median = (values: readonly number[]): number | undefined => {
  if (values.length === 0) return undefined;
  const sorted = values.toSorted((x, y) => x - y);
  const mid = Math.floor(sorted.length / 2);
  const hi = sorted[mid];
  if (hi === undefined) return undefined;
  if (sorted.length % 2 === 1) return hi;
  const lo = sorted[mid - 1];
  return lo === undefined ? hi : (lo + hi) / 2;
};

const medianForPath = (
  reports: readonly LoadedReport[],
  path: readonly string[],
): number | undefined =>
  median(
    reports
      .map((r) => getMetric(r.data, path))
      .filter((v): v is number => v !== undefined),
  );

const parseArgs = (raw: readonly string[]): CliArgs | string => {
  const state = raw.reduce<ParseState>(
    (acc, token) => {
      if (acc.error !== undefined) return acc;
      if (token === "--a") return { ...acc, mode: "a" };
      if (token === "--b") return { ...acc, mode: "b" };
      if (token.startsWith("--")) {
        return { ...acc, error: `Unknown option: ${token}` };
      }
      if (acc.mode === "a") return { ...acc, a: [...acc.a, token] };
      if (acc.mode === "b") return { ...acc, b: [...acc.b, token] };
      return { ...acc, error: `Unexpected argument before --a or --b: ${token}` };
    },
    { mode: "none", a: [], b: [], error: undefined },
  );

  if (state.error !== undefined) return state.error;
  if (state.a.length === 0 || state.b.length === 0) {
    return "Usage: pnpm dlx tsx tools/perfdiff.mts --a A1.json [A2.json ...] --b B1.json [B2.json ...]";
  }
  return { a: state.a, b: state.b };
};

const loadReport = async (path: string): Promise<LoadedReport> => {
  const text = await readFile(path, "utf8");
  const parsed: unknown = JSON.parse(text);
  if (!isRecord(parsed)) {
    throw new Error(`Expected JSON object in ${path}`);
  }
  return { path, data: parsed };
};

const validateCompatibility = (reports: readonly LoadedReport[]): readonly string[] => {
  const first = reports[0];
  if (first === undefined) return [];

  return MATCH_KEYS.flatMap((keyPath): readonly string[] => {
    const label = keyPath.join(".");
    const missing = reports.filter((r) => getPath(r.data, keyPath) === undefined);
    if (missing.length > 0) {
      return missing.map((r) => `Cannot compare: missing ${label} in ${r.path}`);
    }

    const baseVal = getPath(first.data, keyPath);
    const mismatch = reports.find((r) => getPath(r.data, keyPath) !== baseVal);
    if (mismatch === undefined) return [];

    const otherVal = getPath(mismatch.data, keyPath);
    return [
      `Cannot compare: ${label} differs (${first.path} has ${JSON.stringify(baseVal)}, ${mismatch.path} has ${JSON.stringify(otherVal)})`,
    ];
  });
};

const topStages = (reportsB: readonly LoadedReport[], phase: Phase): readonly string[] => {
  const stageNames = [
    ...new Set(
      reportsB.flatMap((r) => {
        const stages = getPath(r.data, ["frames", phase, "stages_ms"]);
        return isRecord(stages) ? Object.keys(stages) : [];
      }),
    ),
  ];

  return stageNames
    .map((stage) => ({
      stage,
      p99: medianForPath(reportsB, ["frames", phase, "stages_ms", stage, "p99"]),
    }))
    .filter(
      (entry): entry is { readonly stage: string; readonly p99: number } =>
        entry.p99 !== undefined,
    )
    .toSorted((x, y) => (y.p99 !== x.p99 ? y.p99 - x.p99 : x.stage.localeCompare(y.stage)))
    .slice(0, 3)
    .map((entry) => entry.stage);
};

const buildPaths = (reportsB: readonly LoadedReport[]): readonly (readonly string[])[] => [
  ["timeline_ms", "firstframe"],
  ["timeline_ms", "firstmodel"],
  ["timeline_ms", "allboot"],
  ["exit_ms", "join"],
  ["exit_ms", "total"],
  ["loads_summary", "wait_ms", "p50"],
  ["loads_summary", "job_ms", "p50"],
  ["loads_summary", "visible_ms", "max"],
  ...PHASES.flatMap((phase): readonly (readonly string[])[] => [
    ["frames", phase, "n"],
    ["frames", phase, "work_ms", "p50"],
    ["frames", phase, "work_ms", "p99"],
    ["frames", phase, "work_ms", "p999"],
    ["frames", phase, "work_ms", "max"],
    ["frames", phase, "interval_ms", "p50"],
    ["frames", phase, "interval_ms", "p99"],
    ["frames", phase, "interval_ms", "p999"],
    ["frames", phase, "interval_ms", "max"],
    ["frames", phase, "interval_ms", "over_16_67"],
    ["frames", phase, "interval_ms", "over_33_33"],
    ...topStages(reportsB, phase).map(
      (stage): readonly string[] => ["frames", phase, "stages_ms", stage, "p99"],
    ),
  ]),
  ["jobs", "wake_ms", "p99"],
  ["jobs", "anim", "loading", "wait_ms", "p99"],
  ["jobs", "anim", "steady", "wait_ms", "p99"],
  ["jobs", "queue_depth", "low", "max"],
  ["jobs", "full"],
];

const formatNum = (v: number | undefined): string => {
  if (v === undefined) return "n/a";
  return Number.isInteger(v) ? String(v) : v.toFixed(4);
};

const formatDiff = (a: number | undefined, b: number | undefined): string => {
  if (a === undefined || b === undefined) return "n/a";
  if (a === 0) return b === 0 ? "0.0%" : "n/a";
  const pct = ((b - a) / a) * 100;
  if (Math.abs(pct) < 0.05) return "0.0%";
  return `${pct > 0 ? "+" : ""}${pct.toFixed(1)}%`;
};

const formatTable = (rows: readonly Row[]): string => {
  const cells = [
    ["metric", "A", "B", "diff"] as const,
    ...rows.map(
      (r) => [r.name, formatNum(r.a), formatNum(r.b), formatDiff(r.a, r.b)] as const,
    ),
  ];

  const widths = [0, 1, 2, 3].map((col) =>
    Math.max(...cells.map((line) => line[col].length)),
  );

  const w0 = widths[0] ?? 0;
  const w1 = widths[1] ?? 0;
  const w2 = widths[2] ?? 0;
  const w3 = widths[3] ?? 0;

  return cells
    .map(
      ([c0, c1, c2, c3]) =>
        `${c0.padEnd(w0)}  ${c1.padStart(w1)}  ${c2.padStart(w2)}  ${c3.padStart(w3)}`,
    )
    .join("\n");
};

const parsed = parseArgs(argv.slice(2));
if (typeof parsed === "string") {
  stderr.write(`${parsed}\n`);
  exit(1);
}

let reportsA: readonly LoadedReport[];
let reportsB: readonly LoadedReport[];

try {
  [reportsA, reportsB] = await Promise.all([
    Promise.all(parsed.a.map(loadReport)),
    Promise.all(parsed.b.map(loadReport)),
  ]);
} catch (err: unknown) {
  const msg = err instanceof Error ? err.message : String(err);
  stderr.write(`Failed to load report: ${msg}\n`);
  exit(1);
}

const errors = validateCompatibility([...reportsA, ...reportsB]);
if (errors.length > 0) {
  stderr.write(`${errors.join("\n")}\n`);
  exit(1);
}

const rows: readonly Row[] = buildPaths(reportsB).map((path) => ({
  name: path.join("."),
  a: medianForPath(reportsA, path),
  b: medianForPath(reportsB, path),
}));

stdout.write(`${formatTable(rows)}\n`);
