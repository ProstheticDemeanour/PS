# powerTool UI, stage 5: renderer shell, step by step

Everything below lives in your `PS\ui` folder. Paths are relative to it. The code is copied from a tree where `npm run typecheck`, `npm run lint`, `npm run format:check` and `npm run test` (178 tests) pass and `npx electron-vite build` succeeds. I could not launch the Electron window here, so the first `npm run dev` is the first time anyone sees it render.

## 0. What you are building

Stage 4 gave you a main process that owns `psc --rpc` and a preload that exposes `window.core`. Stage 5 is the React side that sits on top of it. Four ideas carry the whole stage:

1. **Pure logic first, React second.** Parsing a number box, building the params object, formatting results, deciding what the banner says: all plain functions in `.ts` files, tested by vitest in the node environment. Components only call them.
2. **Zustand stores with named actions.** `jobStore` (what is running or finished), `coreStatusStore` (is psc alive), `catalogStore` (lines and conductors), `inputsStore` (what is typed in the form). Each action is a verb you can read: `startJob`, `failJob`, `selectLine`.
3. **One generic call path.** `runCoreCall` does: register a job, call `window.core.call`, translate the outcome into done / cancelled / failed, update the job. `useCoreCall` wraps it for components. Stage 6 (sweep) reuses both unchanged.
4. **Types come from your schemas.** `PS/schema/*.json` becomes `src/shared/generated/coreSchemas.ts`. If you change a schema in C++, you regenerate and the compiler shows every place the UI must change.

Reading order for the code afterwards: `jobStore.ts` -> `runCoreCall.ts` -> `useCoreCall.ts` -> `TransmissionPage.tsx`. That is the spine; everything else hangs off it.

## 1. Install dependencies

```powershell
cd "C:\Users\KurejsepiD\OneDrive - AECOM\Documents\30 Engineering\31 Source\PS\ui"
npm install react react-dom zustand
npm install -D @vitejs/plugin-react @types/react @types/react-dom json-schema-to-typescript @types/json-schema
```

This should leave `package.json` with the entries shown in step 2. Versions are what the registry gave me; if npm picks newer ones, that is fine unless typecheck complains.

## 2. Config edits

Seven small edits. Do them first so the later files typecheck and lint cleanly.

### 2a. `package.json`: add two scripts and check the dependency blocks

Add `generate:types` and make sure `lint` lists the generator file. The full file as it stands:

`package.json`

```json
{
  "name": "powertool-ui",
  "version": "0.1.0",
  "private": true,
  "type": "module",
  "description": "powerTool desktop UI. Talks to the psc core only over stdin/stdout.",
  "scripts": {
    "postinstall": "npm --prefix tools/lint install --no-audit --no-fund",
    "generate:types": "node tools/generateTypes.ts",
    "typecheck": "tsc -p tsconfig.node.json --noEmit && tsc -p tsconfig.web.json --noEmit",
    "lint": "node tools/lint/node_modules/eslint/bin/eslint.js src tests tools/mock-core.ts tools/generateTypes.ts",
    "format": "prettier --write .",
    "format:check": "prettier --check .",
    "test": "vitest run",
    "check": "npm run typecheck && npm run lint && npm run format:check && npm run test",
    "dev": "electron-vite dev",
    "build": "electron-vite build",
    "preview": "electron-vite preview"
  },
  "devDependencies": {
    "@types/json-schema": "^7.0.15",
    "@types/node": "^26.6.11",
    "@types/react": "^19.3.3",
    "@types/react-dom": "^19.3.0",
    "@vitejs/plugin-react": "^6.3.1",
    "electron": "^45.6.1",
    "electron-vite": "^6.0.0",
    "json-schema-to-typescript": "^16.0.0",
    "prettier": "^3.10.2",
    "typescript": "^7.0.2",
    "vite": "^8.4.1",
    "vitest": "^5.1.2"
  },
  "main": "./out/main/index.js",
  "dependencies": {
    "react": "^19.3.1",
    "react-dom": "^19.3.1",
    "zustand": "^5.1.0"
  }
}
```

### 2b. `tools/lint/eslint.config.js`: ignore the generated file

Generated code will never satisfy your id-length and function-length rules, and it should not. Add this string to the global `ignores` array:

```js
'src/shared/generated/**'
```

### 2c. `.prettierignore`: add one line

```
src/shared/generated
```

### 2d. `tsconfig.node.json`: include the generator

Add `"tools/generateTypes.ts"` to the `include` array, so the generator is typechecked like the rest of the Node-side code.

### 2e. `electron.vite.config.ts`: add the React plugin to the renderer

`electron.vite.config.ts`

```ts
import path from 'node:path';

import react from '@vitejs/plugin-react';
import { defineConfig } from 'electron-vite';
import type { Plugin } from 'vite';

import { buildContentSecurityPolicy } from './src/main/contentSecurityPolicy.ts';

/** Puts the Content-Security-Policy into index.html, so file:// pages are protected too. */
function contentSecurityPolicyPlugin(): Plugin {
  let isDevelopment = false;
  return {
    name: 'powertool-content-security-policy',
    configResolved(config) {
      isDevelopment = config.command === 'serve';
    },
    transformIndexHtml(html) {
      const devServerOrigin = process.env.ELECTRON_RENDERER_URL ?? 'http://localhost:5173';
      const policy = buildContentSecurityPolicy({ isDevelopment, devServerOrigin });
      return html.replace('%CONTENT_SECURITY_POLICY%', policy);
    },
  };
}

export default defineConfig({
  main: {
    build: { rollupOptions: { input: { index: 'src/main/index.ts' } } },
  },
  preload: {
    build: {
      rollupOptions: {
        input: { index: 'src/preload/index.ts' },
        // A sandboxed preload must be CommonJS, even though the project itself is ESM.
        output: { format: 'cjs', entryFileNames: '[name].cjs' },
      },
    },
  },
  renderer: {
    root: 'src/renderer',
    plugins: [react(), contentSecurityPolicyPlugin()],
    // Absolute, because Vite resolves a relative input against the renderer root, not the project root.
    build: {
      rollupOptions: {
        input: { index: path.resolve(import.meta.dirname, 'src/renderer/index.html') },
      },
    },
  },
});
```

### 2f. `eslint.config.mjs` (project root, new if you do not have it)

ESLint 10 resolves paths against the config file folder. Your real config lives in `tools/lint`, so this one-line re-export at the root makes `src` resolve correctly. If you already added it earlier, leave it.

`eslint.config.mjs`

```js
export { default } from './tools/lint/eslint.config.js';
```

### 2g. Delete `src/renderer/placeholder.ts`

Stage 4 used it as a stand-in entry. `index.html` now points at `main.tsx`.

## 3. Generate the types from your schemas

### 3a. The generator

Reads every `*.json` in `PS/schema` (one folder above `ui`), compiles each to TypeScript, writes one file. Needs Node 22.6 or later, which runs `.ts` directly.

`tools/generateTypes.ts`

```ts
/**
 * Generates TypeScript types from the core's JSON Schemas, so the UI never hand-writes a type
 * that the schema already describes. Run with `npm run generate:types` after a schema changes.
 *
 * Input:  ../schema/*.json (next to the C++ sources)
 * Output: src/shared/generated/coreSchemas.ts (committed, but never edited by hand)
 */
import { readdir, readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';

import { compile } from 'json-schema-to-typescript';
import type { JSONSchema4 } from 'json-schema';

const schemaDirectory = path.resolve(import.meta.dirname, '..', '..', 'schema');
const outputFile = path.resolve(
  import.meta.dirname,
  '..',
  'src',
  'shared',
  'generated',
  'coreSchemas.ts',
);

const fileBanner = [
  '/* eslint-disable */',
  '// GENERATED by tools/generateTypes.ts from ../schema/*.json. Do not edit by hand.',
  '',
].join('\n');

/** Methods the stage 5 UI uses. The other schemas are generated too, so later stages can import them. */
async function listSchemaFileNames(): Promise<string[]> {
  const entries = await readdir(schemaDirectory);
  return entries.filter((name) => name.endsWith('.json')).sort();
}

async function compileSchemaFile(fileName: string): Promise<string> {
  const schemaText = await readFile(path.join(schemaDirectory, fileName), 'utf8');
  const schema = JSON.parse(schemaText) as JSONSchema4;
  return compile(schema, fileName, {
    bannerComment: '',
    format: true,
    additionalProperties: false,
    // Fixed width style so that the generated file is stable between runs.
    style: { singleQuote: true, printWidth: 100 },
  });
}

async function main(): Promise<void> {
  const fileNames = await listSchemaFileNames();
  const sections: string[] = [];
  for (const fileName of fileNames) {
    sections.push(`// ---- ${fileName}\n${await compileSchemaFile(fileName)}`);
  }
  await writeFile(outputFile, fileBanner + sections.join('\n'), 'utf8');
  console.log(`Wrote ${outputFile} from ${String(fileNames.length)} schemas.`);
}

await main();
```

### 3b. Run it

```powershell
npm run generate:types
```

You should get `src/shared/generated/coreSchemas.ts`. Open it and find `TransmissionComputeParams` and `TransmissionComputeResult`. Every later file imports from there. Rerun this whenever a schema changes. If it says ENOENT on a `schema` folder, your `ui` folder is not a sibling of `PS\schema`; adjust the path at the top of the generator.

## 4. Pure logic and stores (no React yet)

Create these in the order shown. Each only depends on the ones above it.

### 4a. Core error text: turning an IPC failure into one sentence

The contract from stage 4 gives you `CallOutcome` with a serialized error. This maps `kind` and JSON-RPC code (-32002 invalid params, -32001 cancelled) to something a person can read.

`src/renderer/core/coreErrorText.ts`

```ts
import type { SerializedCoreError } from '../../shared/ipcContract.ts';

const INVALID_PARAMS_CODE = -32002;
const CANCELLED_CODE = -32001;

function describeRpcError(error: SerializedCoreError): string {
  if (error.code === INVALID_PARAMS_CODE) {
    return `Invalid input: ${error.message}`;
  }
  if (error.code === CANCELLED_CODE) {
    return 'The calculation was cancelled.';
  }
  return `The core reported an error: ${error.message}`;
}

/** Turns an error from the core into one sentence a user can act on. */
export function describeCoreError(error: SerializedCoreError): string {
  switch (error.kind) {
    case 'rpc':
      return describeRpcError(error);
    case 'cancelled':
      return 'The calculation was cancelled.';
    case 'timeout':
      return `The core did not answer in time. ${error.message}`;
    case 'unavailable':
      return `The calculation core is not available. ${error.message}`;
    case 'handshake':
      return `The core speaks a different protocol version. ${error.message}`;
    case 'invalid-request':
      return `The request was rejected before it was sent. ${error.message}`;
    case 'unknown':
      return error.message;
  }
}
```

### 4b. Job store: the state machine you should understand best

A job is a discriminated union: the `status` field decides which other fields exist. TypeScript then refuses `job.errorText` unless you have checked `status === 'failed'`. `endRunningJob` is the guard that makes late events harmless: a progress message arriving after a job finished is ignored, not resurrected.

`src/renderer/state/jobStore.ts`

```ts
import { create } from 'zustand';

interface JobIdentity {
  readonly id: string;
  readonly name: string;
}

/**
 * One call to the core, as the jobs panel shows it. A union keyed by `status`, so a finished job
 * cannot carry a progress fraction and a failed job always carries its error text.
 */
export type Job =
  | (JobIdentity & {
      readonly status: 'running';
      readonly fraction: number;
      readonly message: string;
    })
  | (JobIdentity & { readonly status: 'done' })
  | (JobIdentity & { readonly status: 'failed'; readonly errorText: string })
  | (JobIdentity & { readonly status: 'cancelled' });

export interface JobStoreState {
  /** Newest first. */
  readonly jobs: readonly Job[];
  readonly startJob: (jobId: string, name: string) => void;
  readonly updateProgress: (jobId: string, fraction: number, message: string) => void;
  readonly finishJob: (jobId: string) => void;
  readonly failJob: (jobId: string, errorText: string) => void;
  readonly cancelJob: (jobId: string) => void;
  readonly clearFinished: () => void;
}

/** Returns a new list in which the job with this id has been rewritten by `rewrite`. */
function rewriteJob(
  jobs: readonly Job[],
  jobId: string,
  rewrite: (job: Job) => Job,
): readonly Job[] {
  return jobs.map((job) => (job.id === jobId ? rewrite(job) : job));
}

/**
 * Ends a job, but only if it is still running. A late progress or result event for a job that has
 * already ended is ignored. `end` builds the final job from the id and name it already has.
 */
function endRunningJob(
  jobs: readonly Job[],
  jobId: string,
  end: (identity: JobIdentity) => Job,
): readonly Job[] {
  return rewriteJob(jobs, jobId, (job) =>
    job.status === 'running' ? end({ id: job.id, name: job.name }) : job,
  );
}

/**
 * The job store. Components read from it; only the named actions below change it, so the whole
 * life of a job is visible in one place.
 */
export const useJobStore = create<JobStoreState>()((set) => ({
  jobs: [],

  startJob: (jobId, name) => {
    const running: Job = { id: jobId, name, status: 'running', fraction: 0, message: '' };
    set((state) => ({ jobs: [running, ...state.jobs] }));
  },

  updateProgress: (jobId, fraction, message) => {
    set((state) => ({
      jobs: rewriteJob(state.jobs, jobId, (job) =>
        job.status === 'running' ? { ...job, fraction, message } : job,
      ),
    }));
  },

  finishJob: (jobId) => {
    set((state) => ({
      jobs: endRunningJob(state.jobs, jobId, (identity) => ({ ...identity, status: 'done' })),
    }));
  },

  failJob: (jobId, errorText) => {
    set((state) => ({
      jobs: endRunningJob(state.jobs, jobId, (identity) => ({
        ...identity,
        status: 'failed',
        errorText,
      })),
    }));
  },

  cancelJob: (jobId) => {
    set((state) => ({
      jobs: endRunningJob(state.jobs, jobId, (identity) => ({ ...identity, status: 'cancelled' })),
    }));
  },

  clearFinished: () => {
    set((state) => ({ jobs: state.jobs.filter((job) => job.status === 'running') }));
  },
}));
```

### 4c. Core status store and banner text

`describeCoreState` is a pure function from the main process state event to what the banner shows. The store just holds the latest event and the `hello` handshake result.

`src/renderer/state/coreStatusStore.ts`

```ts
import { create } from 'zustand';

import type { CoreStateEvent, HelloResult } from '../../shared/coreTypes.ts';

export interface CoreStatusState {
  readonly event: CoreStateEvent;
  /** What the core said about itself in the handshake. Null until the core is ready. */
  readonly hello: HelloResult | null;
  readonly setEvent: (event: CoreStateEvent) => void;
  readonly setHello: (hello: HelloResult | null) => void;
}

export const useCoreStatusStore = create<CoreStatusState>()((set) => ({
  event: { state: 'starting', detail: '' },
  hello: null,
  setEvent: (event) => {
    set({ event });
  },
  setHello: (hello) => {
    set({ hello });
  },
}));

export type BannerSeverity = 'info' | 'warning' | 'error';

export interface BannerContent {
  /** False while the core works, so the banner stays out of the way. */
  readonly isVisible: boolean;
  readonly severity: BannerSeverity;
  readonly text: string;
  /** True when pressing "Retry" can help. */
  readonly canRetry: boolean;
}

function withDetail(sentence: string, detail: string): string {
  return detail.length === 0 ? sentence : `${sentence} ${detail}`;
}

/** Turns the core state into what the banner shows. Pure, so it is easy to test. */
export function describeCoreState(event: CoreStateEvent): BannerContent {
  switch (event.state) {
    case 'ready':
      return { isVisible: false, severity: 'info', text: '', canRetry: false };
    case 'starting':
      return {
        isVisible: true,
        severity: 'info',
        text: 'Starting the calculation core.',
        canRetry: false,
      };
    case 'restarting':
      return {
        isVisible: true,
        severity: 'warning',
        text: withDetail('The calculation core stopped and is restarting.', event.detail),
        canRetry: false,
      };
    case 'failed':
      return {
        isVisible: true,
        severity: 'error',
        text: withDetail('The calculation core is not running.', event.detail),
        canRetry: true,
      };
    case 'stopped':
      return {
        isVisible: true,
        severity: 'info',
        text: 'The calculation core is stopped.',
        canRetry: true,
      };
  }
}
```

### 4d. `runCoreCall`: the one function every core call goes through

`src/renderer/core/runCoreCall.ts`

```ts
import type { CoreApi } from '../../shared/ipcContract.ts';
import { useJobStore } from '../state/jobStore.ts';
import { describeCoreError } from './coreErrorText.ts';

export type CallResult<Result> =
  | { readonly kind: 'done'; readonly result: Result; readonly binary: ArrayBuffer }
  | { readonly kind: 'cancelled' }
  | { readonly kind: 'failed'; readonly errorText: string };

export interface RunCoreCallOptions {
  readonly api: CoreApi;
  readonly method: string;
  /** What the jobs panel shows for this call. */
  readonly jobName: string;
  readonly params: Record<string, unknown>;
  readonly callId?: string;
  readonly timeoutMilliseconds?: number;
}

/**
 * Makes one call to the core and records its whole life in the job store:
 * start, then (through connectCoreEvents) progress, then done, failed or cancelled.
 *
 * `Result` is what the caller expects the core to return. It is not checked at run time, so use
 * the types generated from the schemas and keep the schemas in step with the core.
 */
export async function runCoreCall<Result>(
  options: RunCoreCallOptions,
): Promise<CallResult<Result>> {
  const callId = options.callId ?? crypto.randomUUID();
  const jobs = useJobStore.getState();
  jobs.startJob(callId, options.jobName);

  const outcome = await options.api.call({
    callId,
    method: options.method,
    params: options.params,
    timeoutMilliseconds: options.timeoutMilliseconds,
  });

  if (outcome.succeeded) {
    jobs.finishJob(callId);
    return { kind: 'done', result: outcome.result as Result, binary: outcome.binary };
  }
  if (outcome.error.kind === 'cancelled') {
    jobs.cancelJob(callId);
    return { kind: 'cancelled' };
  }
  const errorText = describeCoreError(outcome.error);
  jobs.failJob(callId, errorText);
  return { kind: 'failed', errorText };
}
```

### 4e. `callState`: what a component shows for one call

Idle, running, done, failed. A failed call keeps the previous result so the screen does not blank.

`src/renderer/core/callState.ts`

```ts
import type { CallResult } from './runCoreCall.ts';

export type CallPhase = 'idle' | 'running' | 'done' | 'failed' | 'cancelled';

export interface CoreCallState<Result> {
  readonly phase: CallPhase;
  /** The latest successful result, kept while a newer call runs so the screen does not flicker. */
  readonly result: Result | null;
  readonly errorText: string;
}

export function idleCallState<Result>(): CoreCallState<Result> {
  return { phase: 'idle', result: null, errorText: '' };
}

export function runningCallState<Result>(previous: CoreCallState<Result>): CoreCallState<Result> {
  return { ...previous, phase: 'running', errorText: '' };
}

/** The state after a call ends. A failed or cancelled call keeps the previous result on screen. */
export function stateAfterCall<Result>(
  previous: CoreCallState<Result>,
  callResult: CallResult<Result>,
): CoreCallState<Result> {
  switch (callResult.kind) {
    case 'done':
      return { phase: 'done', result: callResult.result, errorText: '' };
    case 'cancelled':
      return { ...previous, phase: 'cancelled' };
    case 'failed':
      return { ...previous, phase: 'failed', errorText: callResult.errorText };
  }
}
```

### 4f. `connectCoreEvents`: wiring main-process events into the stores

Returns a disconnect function so React can clean up. Takes the api as an argument, which is what lets the tests pass a fake.

`src/renderer/core/connectCoreEvents.ts`

```ts
import type { CoreStateEvent } from '../../shared/coreTypes.ts';
import type { CoreApi } from '../../shared/ipcContract.ts';
import { useCoreStatusStore } from '../state/coreStatusStore.ts';
import { useJobStore } from '../state/jobStore.ts';

/** Fetches the handshake result. It changes when the core restarts, so it is read on every "ready". */
async function refreshHello(api: CoreApi): Promise<void> {
  const hello = await api.getHello();
  useCoreStatusStore.getState().setHello(hello);
}

function handleStateEvent(api: CoreApi, event: CoreStateEvent): void {
  useCoreStatusStore.getState().setEvent(event);
  if (event.state === 'ready') {
    void refreshHello(api);
  }
}

/**
 * Wires the events that main pushes (core state, call progress) into the stores, and loads the
 * current state once, because the core may have started before this page did.
 * Returns a function that undoes the wiring.
 */
export function connectCoreEvents(api: CoreApi): () => void {
  const stopState = api.onStateChanged((event) => {
    handleStateEvent(api, event);
  });
  const stopProgress = api.onProgress((progress) => {
    useJobStore.getState().updateProgress(progress.callId, progress.fraction, progress.message);
  });

  void api.getState().then((event) => {
    handleStateEvent(api, event);
  });

  return () => {
    stopState();
    stopProgress();
  };
}
```

### 4g. Catalog store: lines and conductors

`src/renderer/state/catalogStore.ts`

```ts
import { create } from 'zustand';

import type { ConductorsListResult, LineListResult } from '../../shared/generated/coreSchemas.ts';
import type { CoreApi } from '../../shared/ipcContract.ts';
import { runCoreCall } from '../core/runCoreCall.ts';

export type ConductorSummary = ConductorsListResult['conductors'][number];

export type CatalogPhase = 'idle' | 'loading' | 'ready' | 'failed';

export interface CatalogState {
  readonly phase: CatalogPhase;
  /** Names of the saved line definitions in the data folder. May be empty. */
  readonly lines: readonly string[];
  readonly conductors: readonly ConductorSummary[];
  readonly warnings: readonly string[];
  readonly errorText: string;
  readonly load: (api: CoreApi) => Promise<void>;
}

/**
 * The lists the pages need before they can offer a choice: saved lines and the conductor table.
 * Loaded once the core is ready, and again after a failure when the core comes back.
 */
export const useCatalogStore = create<CatalogState>()((set, get) => ({
  phase: 'idle',
  lines: [],
  conductors: [],
  warnings: [],
  errorText: '',

  load: async (api) => {
    if (get().phase === 'loading' || get().phase === 'ready') {
      return;
    }
    set({ phase: 'loading', errorText: '' });

    const [linesCall, conductorsCall] = await Promise.all([
      runCoreCall<LineListResult>({ api, method: 'line.list', jobName: 'Load lines', params: {} }),
      runCoreCall<ConductorsListResult>({
        api,
        method: 'conductors.list',
        jobName: 'Load conductors',
        params: {},
      }),
    ]);

    if (linesCall.kind === 'done' && conductorsCall.kind === 'done') {
      set({
        phase: 'ready',
        lines: linesCall.result.lines,
        conductors: conductorsCall.result.conductors,
        warnings: conductorsCall.result.warnings,
      });
      return;
    }
    set({ phase: 'failed', errorText: firstErrorText(linesCall, conductorsCall) });
  },
}));

function firstErrorText(
  ...calls: readonly { readonly kind: string; readonly errorText?: string }[]
): string {
  const failed = calls.find((call) => call.kind === 'failed');
  return failed?.errorText ?? 'The lists could not be loaded.';
}

/** Distinct conductor codenames in the order the core returned them. */
export function listConductorCodenames(conductors: readonly ConductorSummary[]): string[] {
  return [...new Set(conductors.map((conductor) => conductor.codename))];
}

/** Distinct conductor types (AAC, ACSR/GZ and so on) for the type filter. */
export function listConductorTypes(conductors: readonly ConductorSummary[]): string[] {
  return [...new Set(conductors.map((conductor) => conductor.type))].sort();
}
```

### 4h. Inputs store

`src/renderer/state/inputsStore.ts`

```ts
import { create } from 'zustand';

import type { LineFieldKey } from '../forms/lineFields.ts';

export interface InputsState {
  /** Empty means "no saved line": start from the base file only. */
  readonly selectedLine: string;
  /** Empty means "the conductor named by the line or base file". */
  readonly selectedConductor: string;
  /** What the user typed, by field. A missing or empty entry means "use the default". */
  readonly texts: Readonly<Partial<Record<LineFieldKey, string>>>;
  /** The values the core resolved last time, shown greyed out in empty boxes. */
  readonly placeholders: Readonly<Partial<Record<LineFieldKey, string>>>;
  readonly setText: (key: LineFieldKey, text: string) => void;
  readonly selectLine: (name: string) => void;
  readonly selectConductor: (codename: string) => void;
  readonly setPlaceholders: (placeholders: Readonly<Partial<Record<LineFieldKey, string>>>) => void;
  readonly reset: () => void;
}

/**
 * The form inputs, kept outside the page so they survive switching pages and so the sweep page
 * (stage 6) can share them with this one.
 */
export const useInputsStore = create<InputsState>()((set) => ({
  selectedLine: '',
  selectedConductor: '',
  texts: {},
  placeholders: {},

  setText: (key, text) => {
    set((state) => ({ texts: { ...state.texts, [key]: text } }));
  },
  selectLine: (name) => {
    set({ selectedLine: name });
  },
  selectConductor: (codename) => {
    set({ selectedConductor: codename });
  },
  setPlaceholders: (placeholders) => {
    set({ placeholders });
  },
  reset: () => {
    set({ selectedLine: '', selectedConductor: '', texts: {}, placeholders: {} });
  },
}));
```

### 4i. Number parsing

Strict on purpose. `Number("0x10")` is 16 and `Number("")` is 0, both wrong for an engineering form, so a regex decides what counts as a number before `Number` is called.

`src/renderer/forms/numberInput.ts`

```ts
/** What a number box may hold. */
export type NumberRule = 'any' | 'positive' | 'nonNegative' | 'positiveInteger';

export type NumberParse =
  | { readonly kind: 'empty' }
  | { readonly kind: 'value'; readonly value: number }
  | { readonly kind: 'invalid'; readonly message: string };

// Plain decimal numbers with an optional exponent. Number() alone would also accept "0x10" and "Infinity".
const DECIMAL_NUMBER = /^[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?$/;

function checkRule(value: number, rule: NumberRule): string | null {
  switch (rule) {
    case 'any':
      return null;
    case 'positive':
      return value > 0 ? null : 'Must be greater than 0.';
    case 'nonNegative':
      return value >= 0 ? null : 'Must be 0 or more.';
    case 'positiveInteger':
      return Number.isInteger(value) && value >= 1 ? null : 'Must be a whole number, 1 or more.';
  }
}

/**
 * Reads the text of a number box. An empty box is not an error: it means "use the value from the
 * base file", so the core is simply not sent that parameter.
 */
export function parseNumberInput(text: string, rule: NumberRule): NumberParse {
  const trimmed = text.trim();
  if (trimmed.length === 0) {
    return { kind: 'empty' };
  }
  if (!DECIMAL_NUMBER.test(trimmed)) {
    return { kind: 'invalid', message: 'Enter a number, for example 12.5.' };
  }
  const value = Number(trimmed);
  if (!Number.isFinite(value)) {
    return { kind: 'invalid', message: 'That number is too large.' };
  }
  const ruleProblem = checkRule(value, rule);
  return ruleProblem === null
    ? { kind: 'value', value }
    : { kind: 'invalid', message: ruleProblem };
}
```

### 4j. Field definitions: why they are data, not JSX

Your id-length rule bans `x1`, `ds`, `rAc` as new object keys in hand-written code. Fields are therefore described as rows (`key` is a string typed as `keyof` the generated inputs type), and both the form and the results page loop over them. Adding a field is one row.

`src/renderer/forms/lineFields.ts`

```ts
import type { TransmissionComputeResult } from '../../shared/generated/coreSchemas.ts';
import type { NumberRule } from './numberInput.ts';

/**
 * The names of the numeric inputs. Taken from the schema, so a renamed or removed parameter
 * stops this file compiling instead of failing at run time.
 */
export type LineFieldKey = keyof TransmissionComputeResult['inputs'];

export interface LineField {
  readonly key: LineFieldKey;
  readonly label: string;
  readonly unit: string;
  readonly rule: NumberRule;
}

export interface LineFieldGroup {
  readonly title: string;
  readonly fields: readonly LineField[];
}

export const LINE_FIELD_GROUPS: readonly LineFieldGroup[] = [
  {
    title: 'System',
    fields: [
      { key: 'voltage', label: 'Line voltage (line-to-line)', unit: 'kV', rule: 'positive' },
      { key: 'current', label: 'Line current', unit: 'A', rule: 'nonNegative' },
      { key: 'length', label: 'Line length', unit: 'km', rule: 'positive' },
      { key: 'freq', label: 'System frequency', unit: 'Hz', rule: 'positive' },
    ],
  },
  {
    title: 'Phase geometry',
    fields: [
      { key: 'x1', label: 'Phase A x', unit: 'm', rule: 'any' },
      { key: 'y1', label: 'Phase A height', unit: 'm', rule: 'any' },
      { key: 'x2', label: 'Phase B x', unit: 'm', rule: 'any' },
      { key: 'y2', label: 'Phase B height', unit: 'm', rule: 'any' },
      { key: 'x3', label: 'Phase C x', unit: 'm', rule: 'any' },
      { key: 'y3', label: 'Phase C height', unit: 'm', rule: 'any' },
    ],
  },
  {
    title: 'Conductor',
    fields: [
      { key: 'ds', label: 'Conductor GMR', unit: 'm', rule: 'positive' },
      { key: 'radius', label: 'Conductor radius', unit: 'm', rule: 'positive' },
      { key: 'rAc', label: 'AC resistance per phase', unit: 'ohm/km', rule: 'positive' },
      { key: 'bundleNo', label: 'Sub-conductors per phase', unit: '', rule: 'positiveInteger' },
      { key: 'bundleSpace', label: 'Sub-conductor spacing', unit: 'm', rule: 'nonNegative' },
    ],
  },
];

export const ALL_LINE_FIELDS: readonly LineField[] = LINE_FIELD_GROUPS.flatMap(
  (group) => group.fields,
);
```

### 4k. Build the params object

Empty boxes are omitted so the core applies the base line defaults. That is also why the placeholders matter: they show what the core resolved.

`src/renderer/forms/buildComputeParams.ts`

```ts
import type { TransmissionComputeParams } from '../../shared/generated/coreSchemas.ts';
import { ALL_LINE_FIELDS } from './lineFields.ts';
import type { LineFieldKey } from './lineFields.ts';
import { parseNumberInput } from './numberInput.ts';

export interface InputSnapshot {
  readonly selectedLine: string;
  readonly selectedConductor: string;
  readonly texts: Readonly<Partial<Record<LineFieldKey, string>>>;
}

export interface BuiltParams {
  readonly params: TransmissionComputeParams;
  /** Error message by field, for every box that holds something invalid. */
  readonly errors: Readonly<Partial<Record<LineFieldKey, string>>>;
  readonly isValid: boolean;
}

/** Writable view of the generated type, so the function can fill it in field by field. */
type EditableParams = {
  -readonly [Key in keyof TransmissionComputeParams]: TransmissionComputeParams[Key];
};

/**
 * Turns the form into the parameters for transmission.compute. Empty boxes are left out, so the
 * core fills them from the line file or the base file.
 */
export function buildComputeParams(snapshot: InputSnapshot): BuiltParams {
  const params: EditableParams = {};
  const errors: Partial<Record<LineFieldKey, string>> = {};

  if (snapshot.selectedLine.length > 0) {
    params.line = snapshot.selectedLine;
  }
  if (snapshot.selectedConductor.length > 0) {
    params.conductor = snapshot.selectedConductor;
  }

  for (const field of ALL_LINE_FIELDS) {
    const parsed = parseNumberInput(snapshot.texts[field.key] ?? '', field.rule);
    if (parsed.kind === 'value') {
      params[field.key] = parsed.value;
    } else if (parsed.kind === 'invalid') {
      errors[field.key] = parsed.message;
    }
  }

  return { params, errors, isValid: Object.keys(errors).length === 0 };
}
```

`src/renderer/forms/placeholders.ts`

```ts
import type { TransmissionComputeResult } from '../../shared/generated/coreSchemas.ts';
import { formatNumber } from '../results/resultRows.ts';
import { ALL_LINE_FIELDS } from './lineFields.ts';
import type { LineFieldKey } from './lineFields.ts';

/** After a calculation, the values the core resolved become the grey hints shown in empty boxes. */
export function placeholdersFrom(
  inputs: TransmissionComputeResult['inputs'],
): Partial<Record<LineFieldKey, string>> {
  const placeholders: Partial<Record<LineFieldKey, string>> = {};
  for (const field of ALL_LINE_FIELDS) {
    placeholders[field.key] = formatNumber(inputs[field.key]);
  }
  return placeholders;
}
```

### 4l. Results formatting

`src/renderer/results/resultRows.ts`

```ts
import type { TransmissionComputeResult } from '../../shared/generated/coreSchemas.ts';
import { ALL_LINE_FIELDS } from '../forms/lineFields.ts';

export interface ResultRow {
  readonly name: string;
  readonly value: string;
  readonly unit: string;
}

export interface ResultGroup {
  readonly title: string;
  readonly rows: readonly ResultRow[];
}

/** Six significant digits; very small values switch to exponent form so they do not print as 0. */
export function formatNumber(value: number): string {
  if (value === 0) {
    return '0';
  }
  if (Math.abs(value) < 0.001) {
    return value.toExponential(4);
  }
  return String(Number(value.toPrecision(6)));
}

function row(name: string, value: number, unit: string): ResultRow {
  return { name, value: formatNumber(value), unit };
}

function phasorRow(name: string, phasor: { magnitude: number; angleDeg: number }): ResultRow {
  const text = `${formatNumber(phasor.magnitude)} ∠ ${formatNumber(phasor.angleDeg)}°`;
  return { name, value: text, unit: '' };
}

/** Groups the results the way an engineer reads them: per km, characteristic, whole line, ABCD, geometry. */
export function buildResultGroups(results: TransmissionComputeResult['results']): ResultGroup[] {
  return [
    {
      title: 'Per unit length',
      rows: [
        row('Inductance', results.inductanceMhPerKm, 'mH/km'),
        row('Capacitance', results.capacitanceUfPerKm, 'uF/km'),
        row('Reactance', results.reactanceOhmPerKm, 'ohm/km'),
        row('Susceptance', results.susceptanceSPerKm, 'S/km'),
      ],
    },
    {
      title: 'Characteristics',
      rows: [
        row('Characteristic impedance Zc', results.zcOhm, 'ohm'),
        row('Phase constant', results.betaRadPerKm, 'rad/km'),
        row('Velocity factor', results.velocityFactor, ''),
        row('Surge impedance loading', results.silMva, 'MVA'),
        row('Quarter wavelength', results.quarterWaveKm, 'km'),
      ],
    },
    {
      title: 'Whole line',
      rows: [
        row('Total shunt admittance', results.totalAdmittanceS, 'S'),
        row('Charging', results.chargingMvar, 'Mvar'),
        row('Loadability', results.loadabilityMw, 'MW'),
      ],
    },
    {
      title: 'ABCD constants',
      rows: [
        phasorRow('A', results.abcd.a),
        phasorRow('B', results.abcd.b),
        phasorRow('C', results.abcd.c),
        phasorRow('D', results.abcd.d),
      ],
    },
    {
      title: 'Geometry',
      rows: [
        row('Distance A-B', results.geometry.d12M, 'm'),
        row('Distance B-C', results.geometry.d23M, 'm'),
        row('Distance A-C', results.geometry.d13M, 'm'),
        row('Geometric mean distance', results.geometry.gmdM, 'm'),
      ],
    },
  ];
}

/** The inputs the core actually used, labelled with the same names and units as the form. */
export function buildResolvedInputRows(inputs: TransmissionComputeResult['inputs']): ResultRow[] {
  return ALL_LINE_FIELDS.map((field) => row(field.label, inputs[field.key], field.unit));
}

/** Tab-separated text of the groups, which pastes into Excel as columns. */
export function toTabSeparatedText(groups: readonly ResultGroup[]): string {
  const lines: string[] = [];
  for (const group of groups) {
    for (const resultRow of group.rows) {
      lines.push([group.title, resultRow.name, resultRow.value, resultRow.unit].join('\t'));
    }
  }
  return lines.join('\n');
}
```

## 5. The React hook

`useCoreCall<Params, Result>(method, jobName)` returns the call state plus `run(params)` and `cancel()`. The typed generics are the payoff of step 3: `useCoreCall<TransmissionComputeParams, TransmissionComputeResult>` makes the compiler check both ends.

`src/renderer/core/useCoreCall.ts`

```ts
import { useCallback, useEffect, useRef, useState } from 'react';

import { idleCallState, runningCallState, stateAfterCall } from './callState.ts';
import type { CoreCallState } from './callState.ts';
import { runCoreCall } from './runCoreCall.ts';

export interface CoreCallControls<Params extends object, Result> extends CoreCallState<Result> {
  readonly run: (params: Params) => Promise<void>;
  readonly cancel: () => void;
}

/** Interfaces have no index signature, so the typed params are copied into a plain record for the wire. */
function toWireParams(params: object): Record<string, unknown> {
  return Object.fromEntries(Object.entries(params));
}

/** A ref that is true while the component is on screen. Stops a late result from updating an unmounted page. */
function useIsMounted(): { readonly current: boolean } {
  const isMounted = useRef(true);
  useEffect(() => {
    isMounted.current = true;
    return () => {
      isMounted.current = false;
    };
  }, []);
  return isMounted;
}

/**
 * One generic hook for every method: `useCoreCall<ParamsType, ResultType>('method.name', 'Job name')`.
 * It owns the call's phase, result and error text, and registers the call in the job store.
 */
export function useCoreCall<Params extends object, Result>(
  method: string,
  jobName: string,
): CoreCallControls<Params, Result> {
  const [state, setState] = useState<CoreCallState<Result>>(idleCallState<Result>());
  const activeCallId = useRef<string | null>(null);
  const isMounted = useIsMounted();

  const run = useCallback(
    async (params: Params): Promise<void> => {
      const callId = crypto.randomUUID();
      activeCallId.current = callId;
      setState(runningCallState);

      const callResult = await runCoreCall<Result>({
        api: window.core,
        method,
        jobName,
        params: toWireParams(params),
        callId,
      });

      if (isMounted.current && activeCallId.current === callId) {
        activeCallId.current = null;
        setState((previous) => stateAfterCall(previous, callResult));
      }
    },
    [method, jobName, isMounted],
  );

  const cancel = useCallback((): void => {
    if (activeCallId.current !== null) {
      void window.core.cancel(activeCallId.current);
    }
  }, []);

  return { ...state, run, cancel };
}
```

## 6. Components

Small on purpose: your 50-line function limit forced it, and it makes each file readable in one screen.

### CoreBanner

Hidden while ready. Retry calls `window.core.retry()`.

`src/renderer/components/CoreBanner.tsx`

```tsx
import { useState } from 'react';

import { describeCoreState, useCoreStatusStore } from '../state/coreStatusStore.ts';

/** Shows the state of the core, but only when it is not simply working. */
export function CoreBanner() {
  const event = useCoreStatusStore((state) => state.event);
  const [isRetrying, setIsRetrying] = useState(false);
  const banner = describeCoreState(event);

  if (!banner.isVisible) {
    return null;
  }

  const retry = async (): Promise<void> => {
    setIsRetrying(true);
    await window.core.retry();
    setIsRetrying(false);
  };

  return (
    <div className={`banner banner-${banner.severity}`} role="status">
      <span>{banner.text}</span>
      {banner.canRetry ? (
        <button
          type="button"
          disabled={isRetrying}
          onClick={() => {
            void retry();
          }}
        >
          Retry
        </button>
      ) : null}
    </div>
  );
}
```

### JobsPanel

Bottom strip listing jobs with progress bar and Cancel.

`src/renderer/components/JobsPanel.tsx`

```tsx
import { useJobStore } from '../state/jobStore.ts';
import type { Job } from '../state/jobStore.ts';

function describeJob(job: Job): string {
  switch (job.status) {
    case 'running':
      return job.message.length > 0 ? job.message : 'Running';
    case 'done':
      return 'Done';
    case 'failed':
      return job.errorText;
    case 'cancelled':
      return 'Cancelled';
  }
}

function JobRow({ job }: { readonly job: Job }) {
  return (
    <li className={`job job-${job.status}`}>
      <span className="job-name">{job.name}</span>
      {job.status === 'running' ? <progress max={1} value={job.fraction} /> : null}
      <span className="job-status">{describeJob(job)}</span>
      {job.status === 'running' ? (
        <button
          type="button"
          onClick={() => {
            void window.core.cancel(job.id);
          }}
        >
          Cancel
        </button>
      ) : null}
    </li>
  );
}

/** Every call made to the core in this session, newest first. */
export function JobsPanel() {
  const jobs = useJobStore((state) => state.jobs);
  const clearFinished = useJobStore((state) => state.clearFinished);
  const runningCount = jobs.filter((job) => job.status === 'running').length;

  return (
    <details className="jobs" open={runningCount > 0}>
      <summary>
        Jobs ({runningCount} running, {jobs.length} total)
      </summary>
      <button type="button" onClick={clearFinished}>
        Clear finished
      </button>
      <ul>
        {jobs.map((job) => (
          <JobRow key={job.id} job={job} />
        ))}
      </ul>
    </details>
  );
}
```

### NumberField

One labelled text box with unit, placeholder and error.

`src/renderer/components/NumberField.tsx`

```tsx
import { parseNumberInput } from '../forms/numberInput.ts';
import type { LineField } from '../forms/lineFields.ts';
import { useInputsStore } from '../state/inputsStore.ts';

/** One number box. It validates as the user types and shows the core's resolved value as a hint when empty. */
export function NumberField({ field }: { readonly field: LineField }) {
  const text = useInputsStore((state) => state.texts[field.key] ?? '');
  const placeholder = useInputsStore((state) => state.placeholders[field.key] ?? '');
  const setText = useInputsStore((state) => state.setText);

  const parsed = parseNumberInput(text, field.rule);
  const label = field.unit.length > 0 ? `${field.label} (${field.unit})` : field.label;

  return (
    <label className="field">
      <span className="field-label">{label}</span>
      <input
        type="text"
        inputMode="decimal"
        value={text}
        placeholder={placeholder}
        aria-invalid={parsed.kind === 'invalid'}
        onChange={(event) => {
          setText(field.key, event.target.value);
        }}
      />
      {parsed.kind === 'invalid' ? <span className="field-error">{parsed.message}</span> : null}
    </label>
  );
}
```

### ChoiceBox

A labelled select used for line and conductor.

`src/renderer/components/ChoiceBox.tsx`

```tsx
export interface ChoiceBoxProps {
  readonly label: string;
  /** Text of the first option, the one that means "no choice". */
  readonly noneLabel: string;
  readonly options: readonly string[];
  readonly value: string;
  readonly onChange: (value: string) => void;
}

/** A drop-down with an explicit "none" entry. */
export function ChoiceBox(props: ChoiceBoxProps) {
  return (
    <label className="field">
      <span className="field-label">{props.label}</span>
      <select
        value={props.value}
        onChange={(event) => {
          props.onChange(event.target.value);
        }}
      >
        <option value="">{props.noneLabel}</option>
        {props.options.map((option) => (
          <option key={option} value={option}>
            {option}
          </option>
        ))}
      </select>
    </label>
  );
}
```

### LineSelectors

The two selects wired to the inputs store.

`src/renderer/components/LineSelectors.tsx`

```tsx
import { useMemo } from 'react';

import { listConductorCodenames, useCatalogStore } from '../state/catalogStore.ts';
import { useInputsStore } from '../state/inputsStore.ts';
import { ChoiceBox } from './ChoiceBox.tsx';

/** The saved-line and conductor drop-downs. Both are optional. */
export function LineSelectors() {
  const lines = useCatalogStore((state) => state.lines);
  const conductors = useCatalogStore((state) => state.conductors);
  const selectedLine = useInputsStore((state) => state.selectedLine);
  const selectedConductor = useInputsStore((state) => state.selectedConductor);
  const selectLine = useInputsStore((state) => state.selectLine);
  const selectConductor = useInputsStore((state) => state.selectConductor);
  const codenames = useMemo(() => listConductorCodenames(conductors), [conductors]);

  return (
    <div className="row">
      <ChoiceBox
        label="Line"
        noneLabel="(none, base file only)"
        options={lines}
        value={selectedLine}
        onChange={selectLine}
      />
      <ChoiceBox
        label="Conductor"
        noneLabel="(from line or base file)"
        options={codenames}
        value={selectedConductor}
        onChange={selectConductor}
      />
    </div>
  );
}
```

### FieldGroups

Loops `LINE_FIELD_GROUPS` and renders NumberFields.

`src/renderer/components/FieldGroups.tsx`

```tsx
import { LINE_FIELD_GROUPS } from '../forms/lineFields.ts';
import { NumberField } from './NumberField.tsx';

/** Every numeric input of the line, grouped as in lineFields.ts. */
export function FieldGroups() {
  return (
    <>
      {LINE_FIELD_GROUPS.map((group) => (
        <fieldset key={group.title}>
          <legend>{group.title}</legend>
          <div className="row">
            {group.fields.map((field) => (
              <NumberField key={field.key} field={field} />
            ))}
          </div>
        </fieldset>
      ))}
    </>
  );
}
```

### ComputeActions

Compute, Cancel, Reset, Copy results.

`src/renderer/components/ComputeActions.tsx`

```tsx
import type {
  TransmissionComputeParams,
  TransmissionComputeResult,
} from '../../shared/generated/coreSchemas.ts';
import type { CoreCallControls } from '../core/useCoreCall.ts';
import { buildComputeParams } from '../forms/buildComputeParams.ts';
import { useInputsStore } from '../state/inputsStore.ts';

export interface ComputeActionsProps {
  readonly call: CoreCallControls<TransmissionComputeParams, TransmissionComputeResult>;
  /** Text for the "Copy results" button. Empty when there is nothing to copy. */
  readonly copyText: string;
}

/** Compute, Cancel, Reset and Copy. Compute is disabled while any box holds invalid text. */
export function ComputeActions({ call, copyText }: ComputeActionsProps) {
  const selectedLine = useInputsStore((state) => state.selectedLine);
  const selectedConductor = useInputsStore((state) => state.selectedConductor);
  const texts = useInputsStore((state) => state.texts);
  const reset = useInputsStore((state) => state.reset);
  const built = buildComputeParams({ selectedLine, selectedConductor, texts });

  return (
    <div className="row actions">
      <button
        type="button"
        className="primary"
        disabled={!built.isValid || call.phase === 'running'}
        onClick={() => {
          void call.run(built.params);
        }}
      >
        Compute
      </button>
      {call.phase === 'running' ? (
        <button type="button" onClick={call.cancel}>
          Cancel
        </button>
      ) : null}
      <button type="button" onClick={reset}>
        Reset
      </button>
      <button
        type="button"
        disabled={copyText.length === 0}
        onClick={() => {
          void navigator.clipboard.writeText(copyText);
        }}
      >
        Copy results
      </button>
    </div>
  );
}
```

### ResultGroups

Renders the grouped result rows as tables.

`src/renderer/components/ResultGroups.tsx`

```tsx
import type { ResultGroup } from '../results/resultRows.ts';

/** Result groups as tables: name, value, unit. */
export function ResultGroups({ groups }: { readonly groups: readonly ResultGroup[] }) {
  return (
    <div className="result-groups">
      {groups.map((group) => (
        <section key={group.title}>
          <h3>{group.title}</h3>
          <table>
            <tbody>
              {group.rows.map((row) => (
                <tr key={row.name}>
                  <th scope="row">{row.name}</th>
                  <td className="number">{row.value}</td>
                  <td className="unit">{row.unit}</td>
                </tr>
              ))}
            </tbody>
          </table>
        </section>
      ))}
    </div>
  );
}
```

## 7. Pages

### Transmission page (the one that matters)

Read this after the hook. It is about 80 lines because everything else was pushed into the pieces above.

`src/renderer/pages/TransmissionPage.tsx`

```tsx
import { useEffect, useMemo } from 'react';

import type {
  TransmissionComputeParams,
  TransmissionComputeResult,
} from '../../shared/generated/coreSchemas.ts';
import { ComputeActions } from '../components/ComputeActions.tsx';
import { FieldGroups } from '../components/FieldGroups.tsx';
import { LineSelectors } from '../components/LineSelectors.tsx';
import { ResultGroups } from '../components/ResultGroups.tsx';
import { useCoreCall } from '../core/useCoreCall.ts';
import { placeholdersFrom } from '../forms/placeholders.ts';
import {
  buildResolvedInputRows,
  buildResultGroups,
  toTabSeparatedText,
} from '../results/resultRows.ts';
import { useInputsStore } from '../state/inputsStore.ts';

function Warnings({ warnings }: { readonly warnings: readonly string[] }) {
  if (warnings.length === 0) {
    return null;
  }
  return (
    <ul className="message-warning">
      {warnings.map((warning) => (
        <li key={warning}>{warning}</li>
      ))}
    </ul>
  );
}

export function TransmissionPage() {
  const call = useCoreCall<TransmissionComputeParams, TransmissionComputeResult>(
    'transmission.compute',
    'Compute transmission line',
  );
  const setPlaceholders = useInputsStore((state) => state.setPlaceholders);
  const result = call.result;

  // A new result updates the grey hints in the empty boxes.
  useEffect(() => {
    if (result !== null) {
      setPlaceholders(placeholdersFrom(result.inputs));
    }
  }, [result, setPlaceholders]);

  const resultGroups = useMemo(
    () => (result === null ? [] : buildResultGroups(result.results)),
    [result],
  );
  const usedInputGroups = useMemo(
    () =>
      result === null
        ? []
        : [{ title: 'Inputs used', rows: buildResolvedInputRows(result.inputs) }],
    [result],
  );

  return (
    <div className="page">
      <h2>Transmission line</h2>
      <LineSelectors />
      <FieldGroups />
      <ComputeActions call={call} copyText={toTabSeparatedText(resultGroups)} />

      {call.phase === 'failed' ? <p className="message-error">{call.errorText}</p> : null}
      {call.phase === 'cancelled' ? <p className="message-note">Cancelled.</p> : null}
      <Warnings warnings={result?.warnings ?? []} />

      <ResultGroups groups={resultGroups} />
      {usedInputGroups.length > 0 ? (
        <details>
          <summary>Inputs used by the core</summary>
          <ResultGroups groups={usedInputGroups} />
        </details>
      ) : null}
    </div>
  );
}
```

### Conductors page

`src/renderer/pages/filterConductors.ts`

```ts
import type { ConductorSummary } from '../state/catalogStore.ts';

/** Keeps the rows whose type matches (when one is chosen) and whose codename contains the search text. */
export function filterConductors(
  conductors: readonly ConductorSummary[],
  typeFilter: string,
  searchText: string,
): ConductorSummary[] {
  const needle = searchText.trim().toLowerCase();
  return conductors.filter((conductor) => {
    const matchesType = typeFilter === '' || conductor.type === typeFilter;
    const matchesSearch = needle === '' || conductor.codename.toLowerCase().includes(needle);
    return matchesType && matchesSearch;
  });
}
```

`src/renderer/pages/ConductorsPage.tsx`

```tsx
import { useMemo, useState } from 'react';

import { ChoiceBox } from '../components/ChoiceBox.tsx';
import { listConductorTypes, useCatalogStore } from '../state/catalogStore.ts';
import type { ConductorSummary } from '../state/catalogStore.ts';
import { filterConductors } from './filterConductors.ts';

function ConductorTable({ rows }: { readonly rows: readonly ConductorSummary[] }) {
  return (
    <table className="data-table">
      <thead>
        <tr>
          <th>Codename</th>
          <th>Type</th>
          <th>Stranding</th>
          <th className="number">Diameter (mm)</th>
          <th className="number">Area (mm2)</th>
          <th className="number">R 50 Hz (ohm/km)</th>
          <th className="number">X 50 Hz (ohm/km)</th>
        </tr>
      </thead>
      <tbody>
        {rows.map((conductor) => (
          <tr key={conductor.id}>
            <td>{conductor.codename}</td>
            <td>{conductor.type}</td>
            <td>{conductor.stranding}</td>
            <td className="number">{conductor.overallDiameterMm}</td>
            <td className="number">{conductor.areaMm2}</td>
            <td className="number">{conductor.acResistance50HzOhmPerKm}</td>
            <td className="number">{conductor.reactance50HzOhmPerKm}</td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

export function ConductorsPage() {
  const conductors = useCatalogStore((state) => state.conductors);
  const phase = useCatalogStore((state) => state.phase);
  const errorText = useCatalogStore((state) => state.errorText);
  const [typeFilter, setTypeFilter] = useState('');
  const [searchText, setSearchText] = useState('');

  const types = useMemo(() => listConductorTypes(conductors), [conductors]);
  const rows = useMemo(
    () => filterConductors(conductors, typeFilter, searchText),
    [conductors, typeFilter, searchText],
  );

  return (
    <div className="page">
      <h2>Conductors</h2>
      <div className="row">
        <ChoiceBox
          label="Type"
          noneLabel="All types"
          options={types}
          value={typeFilter}
          onChange={setTypeFilter}
        />
        <label className="field">
          <span className="field-label">Search codename</span>
          <input
            type="text"
            value={searchText}
            onChange={(event) => {
              setSearchText(event.target.value);
            }}
          />
        </label>
      </div>

      {phase === 'failed' ? <p className="message-error">{errorText}</p> : null}
      {phase === 'loading' ? <p className="message-note">Loading conductors.</p> : null}
      <p className="message-note">
        {rows.length} of {conductors.length} conductors
      </p>
      <ConductorTable rows={rows} />
    </div>
  );
}
```

### Sweep placeholder (stage 6)

`src/renderer/pages/SweepPage.tsx`

```tsx
/** Placeholder. The sweep page needs the charts, which arrive in stage 6. */
export function SweepPage() {
  return (
    <div className="page">
      <h2>Sweep</h2>
      <p className="message-note">The sweep page is built in stage 6, together with the charts.</p>
    </div>
  );
}
```

## 8. Entry points and styling

`src/renderer/index.html`

```html
<!doctype html>
<html lang="en">
  <head>
    <meta charset="UTF-8" />
    <meta http-equiv="Content-Security-Policy" content="%CONTENT_SECURITY_POLICY%" />
    <link rel="stylesheet" href="./styles.css" />
    <title>powerTool</title>
  </head>
  <body>
    <div id="root"></div>
    <script type="module" src="./main.tsx"></script>
  </body>
</html>
```

`src/renderer/main.tsx`

```tsx
import { StrictMode } from 'react';
import { createRoot } from 'react-dom/client';

import { App } from './App.tsx';

const rootElement = document.getElementById('root');
if (rootElement === null) {
  throw new Error('index.html has no element with id "root".');
}

createRoot(rootElement).render(
  <StrictMode>
    <App />
  </StrictMode>,
);
```

`src/renderer/App.tsx`

```tsx
import { useEffect, useState } from 'react';

import { CoreBanner } from './components/CoreBanner.tsx';
import { JobsPanel } from './components/JobsPanel.tsx';
import { connectCoreEvents } from './core/connectCoreEvents.ts';
import { ConductorsPage } from './pages/ConductorsPage.tsx';
import { SweepPage } from './pages/SweepPage.tsx';
import { TransmissionPage } from './pages/TransmissionPage.tsx';
import { useCatalogStore } from './state/catalogStore.ts';
import { useCoreStatusStore } from './state/coreStatusStore.ts';

type PageName = 'transmission' | 'sweep' | 'conductors';

const PAGES: readonly { readonly name: PageName; readonly title: string }[] = [
  { name: 'transmission', title: 'Transmission line' },
  { name: 'sweep', title: 'Sweep' },
  { name: 'conductors', title: 'Conductors' },
];

function CurrentPage({ page }: { readonly page: PageName }) {
  switch (page) {
    case 'transmission':
      return <TransmissionPage />;
    case 'sweep':
      return <SweepPage />;
    case 'conductors':
      return <ConductorsPage />;
  }
}

export function App() {
  const [page, setPage] = useState<PageName>('transmission');
  const coreState = useCoreStatusStore((state) => state.event.state);
  const loadCatalog = useCatalogStore((state) => state.load);

  // Listen to the core for as long as the window lives.
  useEffect(() => connectCoreEvents(window.core), []);

  // Load the line and conductor lists as soon as the core is ready. It does nothing if already loaded.
  useEffect(() => {
    if (coreState === 'ready') {
      void loadCatalog(window.core);
    }
  }, [coreState, loadCatalog]);

  return (
    <div className="shell">
      <CoreBanner />
      <div className="body">
        <nav>
          {PAGES.map((entry) => (
            <button
              key={entry.name}
              type="button"
              className={entry.name === page ? 'nav-item selected' : 'nav-item'}
              onClick={() => {
                setPage(entry.name);
              }}
            >
              {entry.title}
            </button>
          ))}
        </nav>
        <main>
          <CurrentPage page={page} />
        </main>
      </div>
      <JobsPanel />
    </div>
  );
}
```

`src/renderer/styles.css`

```css
/* Plain styling for stage 5. The Swan Song kit replaces this later; keep colours in the variables. */
:root {
  color-scheme: light dark;
  --background: #f6f7f9;
  --surface: #ffffff;
  --border: #d3d7de;
  --text: #1c1f24;
  --muted: #5d6673;
  --accent: #0b64c0;
  --accent-text: #ffffff;
  --error: #b3261e;
  --warning: #8a5a00;
  font-family: 'Segoe UI', system-ui, sans-serif;
  font-size: 14px;
}

@media (prefers-color-scheme: dark) {
  :root {
    --background: #16181c;
    --surface: #1f2228;
    --border: #353a43;
    --text: #e6e8ec;
    --muted: #9aa3b0;
    --accent: #4c9aff;
    --accent-text: #08111d;
    --error: #ff8a80;
    --warning: #ffcc66;
  }
}

* {
  box-sizing: border-box;
}

body {
  margin: 0;
  background: var(--background);
  color: var(--text);
}

.shell {
  display: flex;
  flex-direction: column;
  height: 100vh;
}

.body {
  display: flex;
  flex: 1;
  min-height: 0;
}

nav {
  display: flex;
  flex-direction: column;
  gap: 4px;
  width: 190px;
  padding: 12px 8px;
  border-right: 1px solid var(--border);
  background: var(--surface);
}

.nav-item {
  text-align: left;
  border: 0;
  background: transparent;
  color: var(--text);
  padding: 8px 10px;
  border-radius: 6px;
  cursor: pointer;
}

.nav-item.selected {
  background: var(--background);
  font-weight: 600;
}

main {
  flex: 1;
  overflow: auto;
  padding: 16px 24px;
}

h2 {
  margin: 0 0 12px;
}

h3 {
  margin: 16px 0 6px;
  font-size: 14px;
}

fieldset {
  border: 1px solid var(--border);
  border-radius: 6px;
  margin: 12px 0;
  padding: 8px 12px 4px;
}

legend {
  padding: 0 6px;
  font-weight: 600;
}

.row {
  display: flex;
  flex-wrap: wrap;
  gap: 12px;
  align-items: flex-end;
}

.field {
  display: flex;
  flex-direction: column;
  gap: 4px;
  width: 210px;
  margin-bottom: 8px;
}

.field-label {
  color: var(--muted);
  font-size: 12px;
}

.field-error {
  color: var(--error);
  font-size: 12px;
}

input,
select,
button {
  font: inherit;
  color: var(--text);
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 6px 8px;
}

input[aria-invalid='true'] {
  border-color: var(--error);
}

button {
  cursor: pointer;
}

button:disabled {
  opacity: 0.5;
  cursor: default;
}

button.primary {
  background: var(--accent);
  border-color: var(--accent);
  color: var(--accent-text);
}

.actions {
  margin: 12px 0;
}

.banner {
  display: flex;
  gap: 12px;
  align-items: center;
  padding: 8px 16px;
  border-bottom: 1px solid var(--border);
}

.banner-error {
  color: var(--error);
}

.banner-warning {
  color: var(--warning);
}

.message-error {
  color: var(--error);
}

.message-warning {
  color: var(--warning);
}

.message-note {
  color: var(--muted);
}

table {
  border-collapse: collapse;
}

.result-groups table {
  min-width: 460px;
}

th,
td {
  padding: 3px 12px 3px 0;
  text-align: left;
}

th[scope='row'] {
  font-weight: 400;
  width: 240px;
}

.number {
  text-align: right;
  font-family: Consolas, monospace;
}

.unit {
  color: var(--muted);
}

.data-table th {
  border-bottom: 1px solid var(--border);
  padding-bottom: 6px;
}

.jobs {
  border-top: 1px solid var(--border);
  background: var(--surface);
  padding: 6px 16px;
  max-height: 200px;
  overflow: auto;
}

.jobs ul {
  list-style: none;
  margin: 6px 0 0;
  padding: 0;
}

.job {
  display: flex;
  gap: 12px;
  align-items: center;
  padding: 2px 0;
}

.job-name {
  width: 220px;
}

.job-failed .job-status {
  color: var(--error);
}
```

## 9. Tests

Two helpers and eight test files. `fakeCoreApi` is an in-memory `window.core`: you register what each method returns, call the code under test, then inspect `requests`. That is how `runCoreCall` and `catalogStore` are tested without Electron.

`tests/helpers/fakeCoreApi.ts`

```ts
import type { CoreStateEvent, HelloResult } from '../../src/shared/coreTypes.ts';
import type {
  CallOutcome,
  CallProgress,
  CallRequest,
  CoreApi,
} from '../../src/shared/ipcContract.ts';

export interface FakeCoreApi extends CoreApi {
  /** Every request the code under test sent, in order. */
  readonly requests: CallRequest[];
  readonly cancelledCallIds: string[];
  /** Registers what a method returns. A function is evaluated on each call. */
  readonly respondWith: (method: string, outcome: CallOutcome) => void;
  readonly emitState: (event: CoreStateEvent) => void;
  readonly emitProgress: (progress: CallProgress) => void;
  readonly setState: (event: CoreStateEvent) => void;
  readonly setHello: (hello: HelloResult | null) => void;
  readonly listenerCount: () => number;
}

export function succeeded(result: unknown): CallOutcome {
  return { succeeded: true, result, binary: new ArrayBuffer(0) };
}

interface Emitter<Payload> {
  readonly subscribe: (listener: (payload: Payload) => void) => () => void;
  readonly emit: (payload: Payload) => void;
  readonly size: () => number;
}

function createEmitter<Payload>(): Emitter<Payload> {
  const listeners = new Set<(payload: Payload) => void>();
  return {
    subscribe: (listener) => {
      listeners.add(listener);
      return () => listeners.delete(listener);
    },
    emit: (payload) => {
      listeners.forEach((listener) => {
        listener(payload);
      });
    },
    size: () => listeners.size,
  };
}

/** An in-memory stand-in for window.core, so renderer logic can be tested without Electron. */
export function createFakeCoreApi(): FakeCoreApi {
  const outcomes = new Map<string, CallOutcome>();
  const stateEvents = createEmitter<CoreStateEvent>();
  const progressEvents = createEmitter<CallProgress>();
  const requests: CallRequest[] = [];
  const cancelledCallIds: string[] = [];
  let currentState: CoreStateEvent = { state: 'ready', detail: '' };
  let currentHello: HelloResult | null = { protocol: 1, coreVersion: '0.0.0', methods: [] };

  const answer = (request: CallRequest): Promise<CallOutcome> => {
    requests.push(request);
    const outcome = outcomes.get(request.method);
    if (outcome === undefined) {
      throw new Error(`The fake core has no answer for ${request.method}`);
    }
    return Promise.resolve(outcome);
  };

  return {
    requests,
    cancelledCallIds,
    respondWith: (method, outcome) => {
      outcomes.set(method, outcome);
    },
    emitState: stateEvents.emit,
    emitProgress: progressEvents.emit,
    setState: (event) => {
      currentState = event;
    },
    setHello: (hello) => {
      currentHello = hello;
    },
    listenerCount: () => stateEvents.size() + progressEvents.size(),
    call: answer,
    cancel: (callId) => {
      cancelledCallIds.push(callId);
      return Promise.resolve();
    },
    getState: () => Promise.resolve(currentState),
    getHello: () => Promise.resolve(currentHello),
    getRecentStderr: () => Promise.resolve([]),
    retry: () =>
      Promise.resolve({ succeeded: false, error: { kind: 'unknown', message: 'not used' } }),
    onStateChanged: stateEvents.subscribe,
    onProgress: progressEvents.subscribe,
  };
}
```

`tests/renderer/jobStore.test.ts`

```ts
import { beforeEach, expect, test } from 'vitest';

import { useJobStore } from '../../src/renderer/state/jobStore.ts';

beforeEach(() => {
  useJobStore.setState({ jobs: [] });
});

test('a started job is running, with no progress yet, and is listed first', () => {
  // Arrange
  const store = useJobStore.getState();
  store.startJob('first', 'First job');

  // Act
  store.startJob('second', 'Second job');

  // Assert
  const [newest, oldest] = useJobStore.getState().jobs;
  expect(newest).toEqual({
    id: 'second',
    name: 'Second job',
    status: 'running',
    fraction: 0,
    message: '',
  });
  expect(oldest?.id).toBe('first');
});

test('progress updates the running job and leaves other jobs alone', () => {
  // Arrange
  const store = useJobStore.getState();
  store.startJob('one', 'One');
  store.startJob('two', 'Two');

  // Act
  store.updateProgress('one', 0.4, 'halfway');

  // Assert
  const jobs = useJobStore.getState().jobs;
  expect(jobs.find((job) => job.id === 'one')).toMatchObject({ fraction: 0.4, message: 'halfway' });
  expect(jobs.find((job) => job.id === 'two')).toMatchObject({ fraction: 0 });
});

test('a finished job keeps its name and ignores late progress', () => {
  // Arrange
  const store = useJobStore.getState();
  store.startJob('one', 'Compute');
  store.finishJob('one');

  // Act
  store.updateProgress('one', 0.9, 'too late');

  // Assert
  expect(useJobStore.getState().jobs).toEqual([{ id: 'one', name: 'Compute', status: 'done' }]);
});

test('a failed job carries its error text', () => {
  // Arrange
  const store = useJobStore.getState();
  store.startJob('one', 'Compute');

  // Act
  store.failJob('one', 'Invalid input: voltage must be positive');

  // Assert
  expect(useJobStore.getState().jobs[0]).toEqual({
    id: 'one',
    name: 'Compute',
    status: 'failed',
    errorText: 'Invalid input: voltage must be positive',
  });
});

test('a job that already ended cannot be cancelled or failed afterwards', () => {
  // Arrange
  const store = useJobStore.getState();
  store.startJob('one', 'Compute');
  store.finishJob('one');

  // Act
  store.cancelJob('one');
  store.failJob('one', 'late error');

  // Assert
  expect(useJobStore.getState().jobs[0]?.status).toBe('done');
});

test('clearing removes finished jobs and keeps running ones', () => {
  // Arrange
  const store = useJobStore.getState();
  store.startJob('done', 'Done');
  store.finishJob('done');
  store.startJob('cancelled', 'Cancelled');
  store.cancelJob('cancelled');
  store.startJob('running', 'Running');

  // Act
  store.clearFinished();

  // Assert
  expect(useJobStore.getState().jobs.map((job) => job.id)).toEqual(['running']);
});
```

`tests/renderer/coreStatus.test.ts`

```ts
import { beforeEach, expect, test } from 'vitest';

import { connectCoreEvents } from '../../src/renderer/core/connectCoreEvents.ts';
import { describeCoreState, useCoreStatusStore } from '../../src/renderer/state/coreStatusStore.ts';
import { useJobStore } from '../../src/renderer/state/jobStore.ts';
import { createFakeCoreApi } from '../helpers/fakeCoreApi.ts';

beforeEach(() => {
  useCoreStatusStore.setState({ event: { state: 'starting', detail: '' }, hello: null });
  useJobStore.setState({ jobs: [] });
});

test('the banner stays hidden while the core is ready', () => {
  // Act
  const banner = describeCoreState({ state: 'ready', detail: '' });

  // Assert
  expect(banner.isVisible).toBe(false);
});

test('a failed core shows an error with the reason and offers a retry', () => {
  // Act
  const banner = describeCoreState({ state: 'failed', detail: 'gave up after 3 restarts' });

  // Assert
  expect(banner).toEqual({
    isVisible: true,
    severity: 'error',
    text: 'The calculation core is not running. gave up after 3 restarts',
    canRetry: true,
  });
});

test('a restarting core is a warning without a retry button', () => {
  // Act
  const banner = describeCoreState({ state: 'restarting', detail: '' });

  // Assert
  expect(banner).toMatchObject({ severity: 'warning', canRetry: false });
  expect(banner.text).toBe('The calculation core stopped and is restarting.');
});

test('connecting loads the current state and the handshake result', async () => {
  // Arrange
  const api = createFakeCoreApi();
  api.setState({ state: 'ready', detail: '' });
  api.setHello({ protocol: 1, coreVersion: '1.2.3', methods: ['hello'] });

  // Act
  connectCoreEvents(api);
  await new Promise((resolve) => setTimeout(resolve, 0));

  // Assert
  const status = useCoreStatusStore.getState();
  expect(status.event.state).toBe('ready');
  expect(status.hello?.coreVersion).toBe('1.2.3');
});

test('a state event from main reaches the store', () => {
  // Arrange
  const api = createFakeCoreApi();
  connectCoreEvents(api);

  // Act
  api.emitState({ state: 'failed', detail: 'spawn ENOENT' });

  // Assert
  expect(useCoreStatusStore.getState().event).toEqual({ state: 'failed', detail: 'spawn ENOENT' });
});

test('progress from main updates the matching job', () => {
  // Arrange
  const api = createFakeCoreApi();
  connectCoreEvents(api);
  useJobStore.getState().startJob('call-1', 'Sweep');

  // Act
  api.emitProgress({ callId: 'call-1', fraction: 0.25, message: 'point 50 of 200' });

  // Assert
  expect(useJobStore.getState().jobs[0]).toMatchObject({
    fraction: 0.25,
    message: 'point 50 of 200',
  });
});

test('disconnecting removes both listeners', () => {
  // Arrange
  const api = createFakeCoreApi();
  const disconnect = connectCoreEvents(api);

  // Act
  disconnect();

  // Assert
  expect(api.listenerCount()).toBe(0);
});
```

`tests/renderer/coreErrorText.test.ts`

```ts
import { expect, test } from 'vitest';

import { describeCoreError } from '../../src/renderer/core/coreErrorText.ts';

test('invalid parameters are reported as invalid input with the core message', () => {
  // Act
  const text = describeCoreError({
    kind: 'rpc',
    code: -32002,
    message: 'voltage must be positive',
  });

  // Assert
  expect(text).toBe('Invalid input: voltage must be positive');
});

test('an unavailable core says so and keeps the reason', () => {
  // Act
  const text = describeCoreError({ kind: 'unavailable', message: 'spawn ENOENT' });

  // Assert
  expect(text).toBe('The calculation core is not available. spawn ENOENT');
});

test('other core errors name the core as the source', () => {
  // Act
  const text = describeCoreError({ kind: 'rpc', code: -32000, message: 'singular matrix' });

  // Assert
  expect(text).toBe('The core reported an error: singular matrix');
});

test('a cancelled call, whichever way it arrives, reads as cancelled', () => {
  // Act
  const fromKind = describeCoreError({ kind: 'cancelled', message: 'x' });
  const fromCode = describeCoreError({ kind: 'rpc', code: -32001, message: 'x' });

  // Assert
  expect(fromKind).toBe('The calculation was cancelled.');
  expect(fromCode).toBe('The calculation was cancelled.');
});
```

`tests/renderer/numberInput.test.ts`

```ts
import { expect, test } from 'vitest';

import { parseNumberInput } from '../../src/renderer/forms/numberInput.ts';
import type { NumberRule } from '../../src/renderer/forms/numberInput.ts';

test('an empty or blank box is not an error', () => {
  // Act and assert
  expect(parseNumberInput('', 'positive')).toEqual({ kind: 'empty' });
  expect(parseNumberInput('   ', 'positive')).toEqual({ kind: 'empty' });
});

const acceptedCases: [string, NumberRule, number][] = [
  ['220', 'positive', 220],
  [' 12.5 ', 'positive', 12.5],
  ['-3.5', 'any', -3.5],
  ['1e3', 'positive', 1000],
  ['.5', 'positive', 0.5],
  ['0', 'nonNegative', 0],
  ['2', 'positiveInteger', 2],
];

test.each(acceptedCases)('"%s" is accepted under rule %s', (text, rule, expected) => {
  // Act
  const parsed = parseNumberInput(text, rule);

  // Assert
  expect(parsed).toEqual({ kind: 'value', value: expected });
});

const rejectedCases: [string, NumberRule][] = [
  ['abc', 'any'],
  ['0x10', 'any'],
  ['Infinity', 'any'],
  ['1,5', 'any'],
  ['1e999', 'any'],
  ['0', 'positive'],
  ['-1', 'nonNegative'],
  ['1.5', 'positiveInteger'],
  ['0', 'positiveInteger'],
];

test.each(rejectedCases)('"%s" is rejected under rule %s', (text, rule) => {
  // Act
  const parsed = parseNumberInput(text, rule);

  // Assert
  expect(parsed.kind).toBe('invalid');
});
```

`tests/renderer/buildComputeParams.test.ts`

```ts
/* eslint-disable id-length -- field names are fixed by the core schema */
import { expect, test } from 'vitest';

import { buildComputeParams } from '../../src/renderer/forms/buildComputeParams.ts';

test('empty boxes are left out so the core uses its own defaults', () => {
  // Act
  const built = buildComputeParams({ selectedLine: '', selectedConductor: '', texts: {} });

  // Assert
  expect(built.params).toEqual({});
  expect(built.isValid).toBe(true);
});

test('line, conductor and typed numbers are sent under the schema parameter names', () => {
  // Act
  const built = buildComputeParams({
    selectedLine: 'test_220',
    selectedConductor: 'Iodine',
    texts: { voltage: '220', length: '60.5', bundleNo: '2', rAc: ' 0.09 ' },
  });

  // Assert
  expect(built.params).toEqual({
    line: 'test_220',
    conductor: 'Iodine',
    voltage: 220,
    length: 60.5,
    bundleNo: 2,
    rAc: 0.09,
  });
  expect(built.isValid).toBe(true);
});

test('an invalid box is reported by field and keeps the form from being valid', () => {
  // Act
  const built = buildComputeParams({
    selectedLine: '',
    selectedConductor: '',
    texts: { voltage: '-5', x1: 'abc', length: '10' },
  });

  // Assert
  expect(built.isValid).toBe(false);
  expect(Object.keys(built.errors).sort()).toEqual(['voltage', 'x1']);
  expect(built.params).toEqual({ length: 10 });
});
```

`tests/renderer/resultRows.test.ts`

```ts
/* eslint-disable id-length -- field names are fixed by the core schema */
import { expect, test } from 'vitest';

import { placeholdersFrom } from '../../src/renderer/forms/placeholders.ts';
import {
  buildResolvedInputRows,
  buildResultGroups,
  formatNumber,
  toTabSeparatedText,
} from '../../src/renderer/results/resultRows.ts';
import type { TransmissionComputeResult } from '../../src/shared/generated/coreSchemas.ts';

const phasor = (magnitude: number, angleDeg: number) => ({ magnitude, angleDeg });

const sampleResult: TransmissionComputeResult = {
  source: { base: 'base_line.linetool', line: 'test_220', conductor: 'Iodine', overrides: [] },
  inputs: {
    voltage: 220,
    current: 100,
    length: 60,
    freq: 50,
    x1: -5,
    y1: 20,
    x2: 0,
    y2: 20,
    x3: 5,
    y3: 20,
    ds: 0.0112,
    radius: 0.0075,
    rAc: 0.3,
    bundleNo: 1,
    bundleSpace: 0.4,
  },
  warnings: [],
  results: {
    inductanceMhPerKm: 1.2345678,
    capacitanceUfPerKm: 0.009,
    reactanceOhmPerKm: 0.388,
    susceptanceSPerKm: 0.0000028,
    zcOhm: 372.5,
    betaRadPerKm: 0.00105,
    velocityFactor: 0.99,
    silMva: 130.0,
    quarterWaveKm: 1496,
    totalAdmittanceS: 0.00017,
    chargingMvar: 8.2,
    loadabilityMw: 311,
    abcd: {
      a: phasor(0.9987, 0.1),
      b: phasor(23.4, 80),
      c: phasor(0.00017, 90),
      d: phasor(0.9987, 0.1),
    },
    geometry: { d12M: 5, d23M: 5, d13M: 10, gmdM: 6.3 },
  },
};

test('numbers print with six significant digits and no trailing zeros', () => {
  // Act and assert
  expect(formatNumber(1.2345678)).toBe('1.23457');
  expect(formatNumber(130)).toBe('130');
  expect(formatNumber(0)).toBe('0');
});

test('very small numbers switch to exponent form instead of printing as zero', () => {
  // Act and assert
  expect(formatNumber(0.0000028)).toBe('2.8000e-6');
});

test('results come out in five named groups', () => {
  // Act
  const groups = buildResultGroups(sampleResult.results);

  // Assert
  expect(groups.map((group) => group.title)).toEqual([
    'Per unit length',
    'Characteristics',
    'Whole line',
    'ABCD constants',
    'Geometry',
  ]);
});

test('ABCD rows show magnitude and angle together', () => {
  // Act
  const abcd = buildResultGroups(sampleResult.results).find(
    (group) => group.title === 'ABCD constants',
  );

  // Assert
  expect(abcd?.rows[1]).toEqual({ name: 'B', value: '23.4 ∠ 80°', unit: '' });
});

test('resolved inputs use the form labels and units', () => {
  // Act
  const rows = buildResolvedInputRows(sampleResult.inputs);

  // Assert
  expect(rows[0]).toEqual({ name: 'Line voltage (line-to-line)', value: '220', unit: 'kV' });
  expect(rows).toHaveLength(15);
});

test('placeholders hold the resolved value of every field', () => {
  // Act
  const placeholders = placeholdersFrom(sampleResult.inputs);

  // Assert
  expect(placeholders.voltage).toBe('220');
  expect(placeholders.bundleNo).toBe('1');
  expect(Object.keys(placeholders)).toHaveLength(15);
});

test('the clipboard text has one tab-separated line per row', () => {
  // Arrange
  const groups = [
    { title: 'Whole line', rows: [{ name: 'Charging', value: '8.2', unit: 'Mvar' }] },
  ];

  // Act
  const text = toTabSeparatedText(groups);

  // Assert
  expect(text).toBe('Whole line\tCharging\t8.2\tMvar');
});
```

`tests/renderer/runCoreCall.test.ts`

```ts
import { beforeEach, expect, test } from 'vitest';

import { idleCallState, stateAfterCall } from '../../src/renderer/core/callState.ts';
import { runCoreCall } from '../../src/renderer/core/runCoreCall.ts';
import { useJobStore } from '../../src/renderer/state/jobStore.ts';
import { createFakeCoreApi, succeeded } from '../helpers/fakeCoreApi.ts';

beforeEach(() => {
  useJobStore.setState({ jobs: [] });
});

test('a successful call returns the result and leaves a done job', async () => {
  // Arrange
  const api = createFakeCoreApi();
  api.respondWith('line.list', succeeded({ lines: ['test_220'] }));

  // Act
  const outcome = await runCoreCall<{ lines: string[] }>({
    api,
    method: 'line.list',
    jobName: 'Load lines',
    params: {},
    callId: 'call-1',
  });

  // Assert
  expect(outcome).toMatchObject({ kind: 'done', result: { lines: ['test_220'] } });
  expect(useJobStore.getState().jobs[0]).toEqual({
    id: 'call-1',
    name: 'Load lines',
    status: 'done',
  });
  expect(api.requests[0]).toMatchObject({ callId: 'call-1', method: 'line.list' });
});

test('a core error becomes failed, with readable text, and a failed job', async () => {
  // Arrange
  const api = createFakeCoreApi();
  api.respondWith('transmission.compute', {
    succeeded: false,
    error: { kind: 'rpc', code: -32002, message: 'voltage must be positive' },
  });

  // Act
  const outcome = await runCoreCall({
    api,
    method: 'transmission.compute',
    jobName: 'Compute',
    params: { voltage: -1 },
    callId: 'call-2',
  });

  // Assert
  expect(outcome).toEqual({ kind: 'failed', errorText: 'Invalid input: voltage must be positive' });
  expect(useJobStore.getState().jobs[0]).toMatchObject({ status: 'failed' });
});

test('a cancelled call is cancelled, not failed', async () => {
  // Arrange
  const api = createFakeCoreApi();
  api.respondWith('transmission.sweep', {
    succeeded: false,
    error: { kind: 'cancelled', message: 'x' },
  });

  // Act
  const outcome = await runCoreCall({
    api,
    method: 'transmission.sweep',
    jobName: 'Sweep',
    params: {},
    callId: 'call-3',
  });

  // Assert
  expect(outcome).toEqual({ kind: 'cancelled' });
  expect(useJobStore.getState().jobs[0]?.status).toBe('cancelled');
});

test('a call without a given id gets a unique one', async () => {
  // Arrange
  const api = createFakeCoreApi();
  api.respondWith('line.list', succeeded({ lines: [] }));

  // Act
  await runCoreCall({ api, method: 'line.list', jobName: 'One', params: {} });
  await runCoreCall({ api, method: 'line.list', jobName: 'Two', params: {} });

  // Assert
  const [first, second] = api.requests;
  expect(first?.callId).not.toBe(second?.callId);
});

test('a failed call keeps the previous result on screen', () => {
  // Arrange
  const withResult = stateAfterCall(idleCallState<number>(), {
    kind: 'done',
    result: 42,
    binary: new ArrayBuffer(0),
  });

  // Act
  const afterFailure = stateAfterCall(withResult, { kind: 'failed', errorText: 'boom' });

  // Assert
  expect(afterFailure).toEqual({ phase: 'failed', result: 42, errorText: 'boom' });
});
```

`tests/renderer/catalogStore.test.ts`

```ts
import { beforeEach, expect, test } from 'vitest';

import {
  listConductorCodenames,
  listConductorTypes,
  useCatalogStore,
} from '../../src/renderer/state/catalogStore.ts';
import type { ConductorSummary } from '../../src/renderer/state/catalogStore.ts';
import { filterConductors } from '../../src/renderer/pages/filterConductors.ts';
import { useJobStore } from '../../src/renderer/state/jobStore.ts';
import { createFakeCoreApi, succeeded } from '../helpers/fakeCoreApi.ts';

function conductor(id: number, type: string, codename: string): ConductorSummary {
  return {
    id,
    type,
    codename,
    stranding: '7/2.5',
    overallDiameterMm: 7.5,
    areaMm2: 34.4,
    massKgPerKm: 94.3,
    acResistance50HzOhmPerKm: 1,
    reactance50HzOhmPerKm: 0.29,
  };
}

const sampleConductors = [
  conductor(1, 'AAC', 'Leo'),
  conductor(2, 'AAC', 'Libra'),
  conductor(3, 'ACSR/GZ', 'Zebra'),
];

beforeEach(() => {
  useCatalogStore.setState({
    phase: 'idle',
    lines: [],
    conductors: [],
    warnings: [],
    errorText: '',
  });
  useJobStore.setState({ jobs: [] });
});

test('loading fills the lines and the conductor table', async () => {
  // Arrange
  const api = createFakeCoreApi();
  api.respondWith('line.list', succeeded({ lines: ['test_220'] }));
  api.respondWith(
    'conductors.list',
    succeeded({ conductors: sampleConductors, warnings: ['note'] }),
  );

  // Act
  await useCatalogStore.getState().load(api);

  // Assert
  const catalog = useCatalogStore.getState();
  expect(catalog.phase).toBe('ready');
  expect(catalog.lines).toEqual(['test_220']);
  expect(catalog.conductors).toHaveLength(3);
  expect(catalog.warnings).toEqual(['note']);
});

test('a failed load reports the first error and can be tried again', async () => {
  // Arrange
  const api = createFakeCoreApi();
  api.respondWith('line.list', {
    succeeded: false,
    error: { kind: 'unavailable', message: 'spawn ENOENT' },
  });
  api.respondWith('conductors.list', {
    succeeded: false,
    error: { kind: 'unavailable', message: 'spawn ENOENT' },
  });
  await useCatalogStore.getState().load(api);
  api.respondWith('line.list', succeeded({ lines: [] }));
  api.respondWith('conductors.list', succeeded({ conductors: sampleConductors, warnings: [] }));

  // Act
  const failedState = useCatalogStore.getState();
  await failedState.load(api);

  // Assert
  expect(failedState.phase).toBe('failed');
  expect(failedState.errorText).toContain('spawn ENOENT');
  expect(useCatalogStore.getState().phase).toBe('ready');
});

test('loading twice does not call the core twice', async () => {
  // Arrange
  const api = createFakeCoreApi();
  api.respondWith('line.list', succeeded({ lines: [] }));
  api.respondWith('conductors.list', succeeded({ conductors: [], warnings: [] }));
  await useCatalogStore.getState().load(api);

  // Act
  await useCatalogStore.getState().load(api);

  // Assert
  expect(api.requests).toHaveLength(2);
});

test('codenames and types are distinct, and types are sorted', () => {
  // Arrange
  const rows = [...sampleConductors, conductor(4, 'AAC', 'Leo')];

  // Act and assert
  expect(listConductorCodenames(rows)).toEqual(['Leo', 'Libra', 'Zebra']);
  expect(listConductorTypes(rows)).toEqual(['AAC', 'ACSR/GZ']);
});

test('the conductor filter combines type and a case-insensitive codename search', () => {
  // Act and assert
  expect(filterConductors(sampleConductors, '', '').map((row) => row.codename)).toEqual([
    'Leo',
    'Libra',
    'Zebra',
  ]);
  expect(filterConductors(sampleConductors, 'AAC', '').map((row) => row.codename)).toEqual([
    'Leo',
    'Libra',
  ]);
  expect(filterConductors(sampleConductors, '', 'LI').map((row) => row.codename)).toEqual([
    'Libra',
  ]);
  expect(filterConductors(sampleConductors, 'ACSR/GZ', 'leo')).toEqual([]);
});
```

## 10. Verify, then run

```powershell
npm run check
npm run dev
```

`check` runs typecheck, lint, prettier and vitest. Expect 178 tests. If Prettier complains, `npm run format` fixes it, then rerun check.

In the app: the banner should be absent, Line and Conductor dropdowns should fill, and Compute with empty boxes should return the base line values and fill the boxes' placeholders with what the core used. If you see "spawn ... psc.exe ENOENT", set `CORE_PATH` to the built exe, as before.

## 11. Exercises (they teach more than reading)

1. Add a field to the form: add a row in `lineFields.ts`. Nothing else should need to change; if something does, tell me.
2. Make `describeCoreError` handle -32003 (busy) with its own sentence, test first.
3. Trace one click: Compute -> `run` -> `runCoreCall` -> `window.core.call` -> back -> `stateAfterCall` -> re-render. Put a `console.log` in each and watch the DevTools console.

## Not verified

- No Electron window was launched; layout, CSS and the clipboard button are untested visually.
- Results are cast to the generated types, not validated at runtime. A core that returns the wrong shape crashes in a component, not at the boundary. Adding ajv fixes that.
- react-hook-form and ajv were skipped to keep dependencies down; the forms are small enough not to need the first.
- The generator assumes `PS/schema` sits next to `ui`.
- Dependency versions were taken from the registry in my environment.
