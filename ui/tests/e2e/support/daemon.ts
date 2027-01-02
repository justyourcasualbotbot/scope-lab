import { type ChildProcess, spawn } from "node:child_process";
import { existsSync, rmSync } from "node:fs";
import { cp, mkdir, mkdtemp, readFile, realpath, writeFile } from "node:fs/promises";
import { request as httpRequest, type IncomingMessage } from "node:http";
import { tmpdir } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

/**
 * A real `scoped` with the mock driver for one test run: its own copy of `config/`, its own port,
 * socket, captures, and port registry, all inside one temporary folder.
 */

const PROJECT_ROOT = fileURLToPath(new URL("../../../..", import.meta.url));
const UI_DIST = path.join(PROJECT_ROOT, "ui", "dist");
const START_TIMEOUT_MS = 10_000;
const STOP_TIMEOUT_MS = 5_000;

export type SystemName = "acquisition" | "analysis" | "config" | "hardware" | "transport";
export type SystemSettings = Partial<Record<SystemName, Readonly<Record<string, unknown>>>>;

export interface DaemonOptions {
  /** Values for `config/systems/<name>.json` on top of the test defaults. `dir` is the folder. */
  readonly settings?: (dir: string) => SystemSettings;
  /** Extra environment, for example the API token of `lan` mode. */
  readonly env?: Readonly<Record<string, string>>;
}

export interface Daemon {
  /** Address from the start message, for example `http://127.0.0.1:41235`. */
  readonly url: string;
  /** Holds the config copy, the captures, and the socket. */
  readonly dir: string;
  /** What `scoped` has written since it was first started. */
  log(): string;
  /** Calls the HTTP API and returns the JSON body; an error status throws. */
  api(method: "GET" | "POST" | "PUT", route: string, body?: unknown): Promise<unknown>;
  /** Changes a setting that needs a restart, so that pages show the "Restart needed" banner. */
  needRestart(): Promise<void>;
  /** Ends the process and keeps the folder. */
  stop(): Promise<void>;
  /** Starts it again after `stop`, on the same port. */
  start(): Promise<void>;
  /** Stops it and removes the folder. */
  dispose(): Promise<void>;
}

export async function startDaemon(options: DaemonOptions = {}): Promise<Daemon> {
  const binary = path.resolve(PROJECT_ROOT, process.env["SCOPED_BIN"] ?? "build/debug/scoped");
  if (!existsSync(binary)) {
    throw new Error(`No daemon at ${binary}. Run scripts/build.sh debug, or set SCOPED_BIN.`);
  }
  if (!existsSync(path.join(UI_DIST, "index.html"))) {
    throw new Error("ui/dist is missing. Run scripts/build_ui.sh first.");
  }
  // A Unix socket path has about 100 characters, so the folder name is short.
  const dir = await mkdtemp(path.join(tmpdir(), "sl-"));
  const configDir = path.join(dir, "config");
  let child: ChildProcess | null = null;
  let url = "";
  let written = "";

  const cleanUp = (): void => {
    child?.kill("SIGKILL");
    rmSync(dir, { recursive: true, force: true });
  };
  // Also when the test process ends without disposing.
  process.once("exit", cleanUp);

  async function edit(system: SystemName, values: Readonly<Record<string, unknown>>) {
    const file = path.join(configDir, "systems", `${system}.json`);
    const json = JSON.parse(await readFile(file, "utf8")) as { values: Record<string, unknown> };
    Object.assign(json.values, values);
    await writeFile(file, JSON.stringify(json));
  }

  async function launch(): Promise<void> {
    const started = spawn(binary, ["--config", configDir, "--driver", "mock"], {
      cwd: dir,
      env: { ...process.env, ...options.env, PORTMAP_HOME: path.join(dir, "portmap") },
      stdio: ["ignore", "pipe", "pipe"],
    });
    child = started;
    for (const stream of [started.stdout, started.stderr]) {
      stream?.on("data", (chunk: Buffer) => {
        written = (written + chunk.toString()).slice(-20_000);
      });
    }
    url = await addressOf(started);
    await enableAllChannels();
  }

  async function stop(): Promise<void> {
    const running = child;
    child = null;
    if (running === null || running.exitCode !== null || running.signalCode !== null) {
      return;
    }
    const exited = new Promise<void>((resolve) => running.once("exit", () => resolve()));
    running.kill("SIGTERM");
    const forced = setTimeout(() => running.kill("SIGKILL"), STOP_TIMEOUT_MS);
    await exited;
    clearTimeout(forced);
  }

  async function api(method: string, route: string, body?: unknown): Promise<unknown> {
    const token = options.env?.["SCOPED_API_TOKEN"];
    // With native TLS the Unix socket is used: it needs neither the certificate nor the token.
    const target = url.startsWith("https:")
      ? { socketPath: path.join(dir, "s"), path: route }
      : new URL(route, url);
    const sent = body === undefined ? undefined : JSON.stringify(body);
    const headers = {
      "content-type": "application/json",
      ...(sent === undefined ? {} : { "content-length": Buffer.byteLength(sent) }),
      ...(token === undefined ? {} : { authorization: `Bearer ${token}` }),
    };
    const { status, text } = await send(target, method, headers, sent);
    if (status >= 400) {
      throw new Error(`${method} ${route}: ${status} ${text}`);
    }
    return JSON.parse(text);
  }

  /** 4 analog channels and 16 digital pins. `scoped` forgets this when it restarts. */
  async function enableAllChannels(): Promise<void> {
    const { config } = (await api("GET", "/api/v1/config")) as {
      config: {
        channels: { enabled: boolean; range_mv: number }[];
        digital_ports: { enabled: boolean }[];
      };
    };
    for (const channel of config.channels) channel.range_mv = 2000;
    for (const input of [...config.channels, ...config.digital_ports]) {
      input.enabled = true;
    }
    await api("PUT", "/api/v1/config", { config });
  }

  async function dispose(): Promise<void> {
    await stop();
    process.off("exit", cleanUp);
    cleanUp();
  }

  async function needRestart(): Promise<void> {
    const file = path.join(configDir, "systems", "acquisition.json");
    const { values } = JSON.parse(await readFile(file, "utf8")) as {
      values: { preview_slab_count: number };
    };
    // Never back to 2, the value that runs: that would need no restart. The range ends at 8.
    const count = values.preview_slab_count;
    await edit("acquisition", { preview_slab_count: count >= 8 ? 3 : count + 1 });
    // The daemon looks at its files twice a second. Before it has seen this one, the clean-up of
    // a failed test would leave the banner to the next one.
    for (let tries = 0; tries < 50; tries += 1) {
      const status = (await api("GET", "/api/v1/status")) as { restart_required: string[] };
      if (status.restart_required.length > 0) return;
      await new Promise((resolve) => setTimeout(resolve, 100));
    }
    throw new Error("The daemon did not notice the changed file.");
  }

  try {
    // Follows links, so that no edit below reaches the real files.
    await cp(await realpath(path.join(PROJECT_ROOT, "config")), configDir, {
      recursive: true,
      dereference: true,
    });
    await mkdir(path.join(dir, "portmap"));
    const settings = options.settings?.(dir) ?? {};
    const defaults: SystemSettings = {
      hardware: { mock_motion: true, profiles_dir: path.join(configDir, "profiles") },
      acquisition: { data_dir: path.join(dir, "captures"), preview_target_fps: 60 },
      transport: { http_port: 0, uds_path: path.join(dir, "s"), ui_dist_dir: UI_DIST },
    };
    for (const system of new Set([...Object.keys(defaults), ...Object.keys(settings)])) {
      const name = system as SystemName;
      await edit(name, { ...defaults[name], ...settings[name] });
    }
    await launch();
  } catch (error) {
    await dispose();
    throw error;
  }

  return {
    get url() {
      return url;
    },
    dir,
    log: () => written,
    api,
    needRestart,
    stop,
    async start() {
      // The port that was chosen first. Written while it runs, this would show "Restart needed" on
      // the page at a random moment.
      await edit("transport", { http_port: Number(new URL(url).port) });
      await launch();
    },
    dispose,
  };
}

/** One request, on a connection of its own. */
function send(
  target: URL | { readonly socketPath: string; readonly path: string },
  method: string,
  headers: Record<string, string | number>,
  body: string | undefined,
): Promise<{ status: number; text: string }> {
  return new Promise((resolve, reject) => {
    const answer = (response: IncomingMessage): void => {
      let text = "";
      response.setEncoding("utf8");
      response.on("data", (chunk) => {
        text += chunk;
      });
      response.on("end", () => resolve({ status: response.statusCode ?? 0, text }));
    };
    const options = { method, headers, agent: false } as const;
    const request =
      target instanceof URL
        ? httpRequest(target, options, answer)
        : httpRequest({ ...target, ...options }, answer);
    request.on("error", reject);
    request.end(body);
  });
}

/** The address that the daemon prints once it listens. */
function addressOf(child: ChildProcess): Promise<string> {
  return new Promise((resolve, reject) => {
    let output = "";
    const fail = (why: string): void => {
      clearTimeout(timer);
      reject(new Error(`scoped ${why}:\n${output}`));
    };
    const timer = setTimeout(() => fail("printed no address"), START_TIMEOUT_MS);
    // Keeps reading after the address was found, so that the pipes never fill up.
    const read = (chunk: Buffer): void => {
      if (output.length > 20_000) {
        return;
      }
      output += chunk.toString();
      const found = /https?:\/\/[0-9.]+:\d+(?=\D)/.exec(output);
      if (found !== null) {
        clearTimeout(timer);
        resolve(found[0]);
      }
    };
    child.stdout?.on("data", read);
    child.stderr?.on("data", read);
    child.once("error", (error) => fail(error.message));
    child.once("exit", (code, signal) => fail(`ended (${signal ?? code})`));
  });
}
