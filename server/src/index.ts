// GoldenNote - The room server's front door: creating and joining rooms over WebSocket.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// GET /v1/create and GET /v1/join (with the code in X-Room-Key) open a WebSocket to a room.
// The code is a header and not part of the address, because addresses end up in logs.

import { isCode, makeCode } from "./code.ts";
import { PROTOCOL_MAX, PROTOCOL_MIN } from "./limits.ts";
import { type Env, errorKind, nextMidnight } from "./provider.ts";

export { RoomObject } from "./object.ts";

/** A wrong code counts as this many attempts against JOIN_LIMIT. */
const WRONG_CODE_COST = 4;
const CREATE_TRIES = 4;

const STATUS = {
  not_found: 404,
  not_allowed: 403,
  websocket: 426,
  wait: 429,
  no_room: 404,
  busy: 409,
  limit: 503,
  broken: 503,
} as const;

function refuse(code: keyof typeof STATUS, retryAfter?: number): Response {
  const headers = new Headers({ "X-Room-Error": code, "Cache-Control": "no-store" });
  if (retryAfter !== undefined) {
    headers.set("Retry-After", String(retryAfter));
  }
  return Response.json({ code }, { status: STATUS[code], headers });
}

/** Only used as the key of Cloudflare's counters; never stored, logged or passed on. */
export function addressKey(address: string): string {
  if (!address.includes(":")) {
    return address;
  }
  // A home gets a whole /64 of IPv6 addresses: the first four groups, with "::" written out.
  const [front = "", back] = address.split("::");
  const head = front.split(":").filter((group) => group !== "");
  const tail = (back ?? "").split(":").filter((group) => group !== "");
  const middle = Array<string>(Math.max(0, 8 - head.length - tail.length)).fill("0");
  const groups = back === undefined ? head : [...head, ...middle, ...tail];
  return groups
    .slice(0, 4)
    .map((group) => group.toLowerCase().replace(/^0+(?=.)/, ""))
    .join(":");
}

function knock(env: Env, code: string, isNew: boolean): Promise<Response> {
  const headers = new Headers({ Upgrade: "websocket", "X-Room-Code": code });
  if (isNew) {
    headers.set("X-Room-New", "1");
  }
  // A new request: nothing of the caller's own (address, headers) reaches the room.
  return env.ROOMS.get(env.ROOMS.idFromName(code)).fetch("https://room/", { headers });
}

async function create(env: Env, address: string): Promise<Response> {
  if (!(await env.CREATE_LIMIT.limit({ key: address })).success) {
    return refuse("wait", 60);
  }
  for (let i = 0; i < CREATE_TRIES; ++i) {
    const code = makeCode((count) => crypto.getRandomValues(new Uint8Array(count)));
    const response = await knock(env, code, true);
    if (response.status !== 409) {
      return response;
    }
  }
  return refuse("broken");
}

async function join(env: Env, address: string, code: string): Promise<Response> {
  if (!(await env.JOIN_LIMIT.limit({ key: address })).success) {
    return refuse("wait", 60);
  }
  const response = isCode(code) ? await knock(env, code, false) : undefined;
  if (response?.status === 429) {
    return refuse("busy");
  }
  if (response && response.status !== 404) {
    return response;
  }
  for (let i = 1; i < WRONG_CODE_COST; ++i) {
    await env.JOIN_LIMIT.limit({ key: address });
  }
  return refuse("no_room");
}

export default {
  async fetch(request, env): Promise<Response> {
    const path = new URL(request.url).pathname;
    if (path === "/" && request.method === "GET") {
      // Keep "PS5Karoke" in the GET / response so existing clients stay compatible (D-041).
      return Response.json({ server: "PS5Karoke", protocol: [PROTOCOL_MIN, PROTOCOL_MAX] });
    }
    if (path !== "/v1/create" && path !== "/v1/join") {
      return refuse("not_found");
    }
    if (request.headers.has("Origin")) {
      // Consoles don't send one. This keeps web pages from using their visitors as guests.
      return refuse("not_allowed");
    }
    if (request.headers.get("Upgrade")?.toLowerCase() !== "websocket") {
      return refuse("websocket");
    }
    const address = addressKey(request.headers.get("CF-Connecting-IP") ?? "");
    try {
      return path === "/v1/create"
        ? await create(env, address)
        : await join(env, address, request.headers.get("X-Room-Key") ?? "");
    } catch (error) {
      const kind = errorKind(error);
      console.error(`could not reach a room: ${kind}`);
      const now = Date.now();
      return kind === "limit"
        ? refuse("limit", Math.ceil((nextMidnight(now) - now) / 1000))
        : refuse("broken");
    }
  },
} satisfies ExportedHandler<Env>;
