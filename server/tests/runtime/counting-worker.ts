// GoldenNote - The real worker with counters around it, only for tests and measuring.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// GET /test/counts says what a room has cost so far. The production worker has no such address.

import worker, { RoomObject } from "../../src/index.ts";
import type { Env } from "../../src/provider.ts";

/** What the runtime throws when the free plan's day is used up, as far as we know. */
const USED_UP = "Exceeded allowed volume of requests in Durable Objects free tier.";
let storageFails = false;

/** Outlives the rooms, which are thrown away when they sleep. Keyed by code. */
const rooms = new Map<string, Record<string, number>>();

export class CountingRoom extends RoomObject {
  private readonly key: string;

  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    this.key = ctx.id.name ?? "";
    this.count("built", 1);
    const sql = ctx.storage.sql;
    const exec = sql.exec.bind(sql);
    sql.exec = <T extends Record<string, SqlStorageValue>>(query: string, ...more: unknown[]) => {
      if (storageFails && query.startsWith("INSERT")) {
        throw new Error(USED_UP);
      }
      const cursor = exec<T>(query, ...more);
      const rows = cursor.toArray();
      this.count("rowsRead", cursor.rowsRead);
      this.count("rowsWritten", cursor.rowsWritten);
      return Object.assign(Object.create(cursor) as typeof cursor, { toArray: () => rows });
    };
    const setAlarm = ctx.storage.setAlarm.bind(ctx.storage);
    ctx.storage.setAlarm = (at) => {
      this.count("alarmsSet", 1);
      return setAlarm(at);
    };
  }

  private count(what: string, by: number): void {
    const counts = rooms.get(this.key) ?? {};
    rooms.set(this.key, counts);
    counts[what] = (counts[what] ?? 0) + by;
  }

  /** The time with an event in work, and the span from the first event to the last. */
  private event(what: string): void {
    const now = Date.now();
    const counts = rooms.get(this.key) ?? {};
    this.count(what, 1);
    // Cloudflare keeps an idle room in memory for ten seconds before it sleeps.
    const awake = Math.min(10_000, now - (counts.lastEvent ?? now));
    this.count("awakeMs", awake);
    rooms.set(this.key, { ...rooms.get(this.key), lastEvent: now });
  }

  override fetch(request: Request): Promise<Response> {
    this.event("connections");
    return super.fetch(request);
  }

  override webSocketMessage(socket: WebSocket, data: string | ArrayBuffer): Promise<void> {
    this.event("messages");
    this.count("bytesIn", typeof data === "string" ? data.length : data.byteLength);
    return super.webSocketMessage(socket, data);
  }

  override webSocketClose(socket: WebSocket): Promise<void> {
    this.event("closes");
    return super.webSocketClose(socket);
  }

  override alarm(): Promise<void> {
    this.event("alarms");
    return super.alarm();
  }
}

export default {
  async fetch(request: Request<unknown, IncomingRequestCfProperties>, env: Env): Promise<Response> {
    const path = new URL(request.url).pathname;
    if (path === "/test/counts") {
      return Response.json(rooms.get(request.headers.get("X-Room-Key") ?? "") ?? {});
    }
    if (path === "/test/storage") {
      storageFails = request.method === "DELETE";
      return new Response("ok");
    }
    const fault = request.headers.get("X-Test-Fault");
    if (fault) {
      const fetch = () => Promise.reject(new Error(fault === "limit" ? USED_UP : "oops"));
      const ROOMS = { idFromName: () => ({}), get: () => ({ fetch }) };
      return worker.fetch(request, { ...env, ROOMS: ROOMS as unknown as Env["ROOMS"] });
    }
    return worker.fetch(request, env);
  },
};
