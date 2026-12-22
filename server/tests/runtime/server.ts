// GoldenNote - Starts the worker in Cloudflare's real local runtime (workerd).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

import { fileURLToPath } from "node:url";
import { build } from "esbuild";
import { convertV4MiniflareOptions, Log, LogLevel, Miniflare } from "miniflare";

const here = fileURLToPath(new URL(".", import.meta.url));

export interface LocalServer {
  url: string;
  counts(code: string): Promise<Record<string, number>>;
  /** Everything the worker has logged. */
  log(): string;
  stop(): Promise<void>;
}

export async function startServer(
  limits: { create?: number; join?: number } = {},
): Promise<LocalServer> {
  const bundle = await build({
    entryPoints: [`${here}counting-worker.ts`],
    bundle: true,
    write: false,
    format: "esm",
    target: "es2024",
    external: ["cloudflare:workers"],
  });
  let log = "";
  const options = convertV4MiniflareOptions({
    modules: true,
    script: bundle.outputFiles[0]?.text ?? "",
    compatibilityDate: "2026-12-01",
    host: "127.0.0.1",
    port: 0,
    // Without this it asks a server of Cloudflare's for an example of request data.
    cf: false,
    log: new Log(LogLevel.ERROR),
    bindings: { MIN_GAME: "1.0.0" },
    durableObjects: { ROOMS: { className: "CountingRoom", useSQLite: true } },
    ratelimits: {
      CREATE_LIMIT: { namespace_id: "1", simple: { limit: limits.create ?? 1000, period: 60 } },
      JOIN_LIMIT: { namespace_id: "2", simple: { limit: limits.join ?? 1000, period: 60 } },
    },
  });
  const runtime = new Miniflare({
    ...options,
    handleStructuredLogs: ({ message }) => {
      log += `${message}\n`;
    },
  });
  const url = (await runtime.ready).href.replace(/\/$/, "");
  return {
    url,
    counts: async (code) => {
      const answer = await fetch(`${url}/test/counts`, { headers: { "X-Room-Key": code } });
      return (await answer.json()) as Record<string, number>;
    },
    log: () => log,
    stop: () => runtime.dispose(),
  };
}
