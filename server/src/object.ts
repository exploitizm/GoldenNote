// GoldenNote - The Cloudflare shell around a room: sockets, storage, alarm (Durable Object).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sockets are accepted for hibernation: between messages Cloudflare may throw this object away
// and keep the sockets. So nothing may live only in memory: the room is a row in SQLite, written
// when something changes, and what changes with every message travels with the socket.

import { DurableObject } from "cloudflare:workers";
import { FINAL_ERRORS } from "./messages.ts";
import { type Env, errorKind, nextMidnight } from "./provider.ts";
import { type Attachment, Room, type Rules } from "./room.ts";

const PING = '{"t":"ping"}';
const PONG = '{"t":"pong"}';
const ALARM_SOON_MS = 60_000;

/**
 * For a socket the room is done with. The runtime may tell of its last messages and its end much
 * later, perhaps to a room rebuilt since; without an attachment they are nobody's.
 */
function nameless(socket: WebSocket): void {
  socket.serializeAttachment(null);
}

export class RoomObject extends DurableObject<Env> {
  private room: Room | undefined;
  private readonly sockets = new Map<number, WebSocket>();
  /** undefined: not asked yet; null: none set. */
  private alarmAt: number | null | undefined;
  private readonly rules: Rules;

  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    this.rules = {
      random: (count) => crypto.getRandomValues(new Uint8Array(count)),
      minGame: env.MIN_GAME,
    };
    // Cloudflare answers these itself, without waking the room.
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair(PING, PONG));
  }

  override async fetch(request: Request): Promise<Response> {
    try {
      return await this.open(request);
    } catch (error) {
      // The front door turns it into an answer.
      this.giveUp(error);
      throw error;
    }
  }

  private async open(request: Request): Promise<Response> {
    const now = Date.now();
    let room = this.load(now);
    const code = request.headers.get("X-Room-Code") ?? "";
    if (request.headers.get("X-Room-New") === "1") {
      if (room) {
        return new Response(null, { status: 409 });
      }
      this.ctx.storage.sql.exec(
        "CREATE TABLE IF NOT EXISTS room (id INTEGER PRIMARY KEY, state TEXT NOT NULL)",
      );
      room = Room.create(this.rules, code, now);
      this.room = room;
    } else if (!room) {
      return new Response(null, { status: 404 });
    } else if (!room.canConnect()) {
      return new Response(null, { status: 429 });
    }
    const { 0: client, 1: server } = new WebSocketPair();
    const id = room.connect(now);
    this.ctx.acceptWebSocket(server);
    this.sockets.set(id, server);
    await this.carryOut(room, id);
    return new Response(null, { status: 101, webSocket: client });
  }

  override async webSocketMessage(socket: WebSocket, data: string | ArrayBuffer): Promise<void> {
    const text = typeof data === "string" ? data : undefined;
    await this.handle(socket, (room, id, now) => room.message(id, text, now));
  }

  override async webSocketClose(socket: WebSocket): Promise<void> {
    await this.lost(socket);
  }

  override async webSocketError(socket: WebSocket): Promise<void> {
    await this.lost(socket);
  }

  private lost(socket: WebSocket): Promise<void> {
    return this.handle(socket, (room, id, now) => {
      this.sockets.delete(id);
      nameless(socket);
      room.closed(id, now);
    });
  }

  override async alarm(): Promise<void> {
    this.alarmAt = null;
    await this.handle(undefined, (room, _id, now) => room.timer(now));
  }

  private async handle(
    socket: WebSocket | undefined,
    what: (room: Room, id: number, now: number) => void,
  ): Promise<void> {
    try {
      const now = Date.now();
      const room = this.load(now);
      if (!room) {
        socket?.close(FINAL_ERRORS.idle, "idle");
        return;
      }
      for (const [id, open] of this.sockets) {
        const at = this.ctx.getWebSocketAutoResponseTimestamp(open);
        if (at) {
          room.heard(id, at.getTime());
        }
      }
      const id = (socket?.deserializeAttachment() as Attachment | null)?.connection.id ?? 0;
      what(room, id, now);
      await this.carryOut(room, id);
    } catch (error) {
      this.giveUp(error);
    }
  }

  private load(now: number): Room | undefined {
    if (this.room) {
      return this.room;
    }
    const sql = this.ctx.storage.sql;
    const tables = sql.exec("SELECT name FROM sqlite_master WHERE name = 'room'").toArray();
    const row =
      tables.length > 0
        ? sql.exec<{ state: string }>("SELECT state FROM room WHERE id = 1").toArray()[0]
        : undefined;
    if (!row) {
      return undefined;
    }
    const attachments: Attachment[] = [];
    this.sockets.clear();
    for (const socket of this.ctx.getWebSockets()) {
      const attachment = socket.deserializeAttachment() as Attachment | null;
      if (attachment && socket.readyState === WebSocket.OPEN) {
        attachments.push(attachment);
        this.sockets.set(attachment.connection.id, socket);
      }
    }
    this.room = Room.load(this.rules, row.state, attachments, now);
    return this.room;
  }

  /** Saves first, then sends: nobody hears of something that could still be lost. */
  private async carryOut(room: Room, id: number): Promise<void> {
    if (room.ended) {
      this.send(room);
      const { consoles, songs, late, tooFast, malformed } = room.counts;
      console.log(
        `room ended: ${consoles} consoles, ${songs} songs, ` +
          `${late} late, ${tooFast} too fast, ${malformed} malformed`,
      );
      this.room = undefined;
      this.sockets.clear();
      this.alarmAt = null;
      await this.ctx.storage.deleteAlarm();
      await this.ctx.storage.deleteAll();
      return;
    }
    if (room.needsSaving) {
      this.ctx.storage.sql.exec(
        "INSERT OR REPLACE INTO room (id, state) VALUES (1, ?)",
        room.stored(),
      );
      room.needsSaving = false;
    }
    const attachment = room.attachment(id);
    if (attachment) {
      this.sockets.get(id)?.serializeAttachment(attachment);
    }
    this.send(room);
    await this.planAlarm(room.wakeAt());
  }

  /**
   * Setting an alarm costs a written row, an alarm that goes off costs a request and, if the
   * room slept, ten seconds of being awake. So one that is too early is left alone as long as
   * it is far off, and moved when it would soon go off for nothing.
   */
  private async planAlarm(wakeAt: number | undefined): Promise<void> {
    this.alarmAt ??= await this.ctx.storage.getAlarm();
    if (wakeAt === undefined || wakeAt === this.alarmAt) {
      return;
    }
    const isSoon = this.alarmAt !== null && this.alarmAt - Date.now() < ALARM_SOON_MS;
    if (this.alarmAt === null || wakeAt < this.alarmAt || isSoon) {
      this.alarmAt = wakeAt;
      await this.ctx.storage.setAlarm(wakeAt);
    }
  }

  private send(room: Room): void {
    for (const action of room.take()) {
      const socket = this.sockets.get(action.to);
      try {
        if (action.do === "send") {
          socket?.send(action.text);
        } else {
          this.sockets.delete(action.to);
          if (socket) {
            nameless(socket);
            socket.close(action.code, action.reason);
          }
        }
      } catch {
        // Already closed; webSocketClose tells the room.
      }
    }
  }

  /**
   * Storage failed, most likely because the free plan's day is used up. The consoles are told;
   * the row as last saved stays, so that they can come back to their places.
   */
  private giveUp(error: unknown): void {
    const now = Date.now();
    const code = errorKind(error);
    console.error(`room failed: ${code}`);
    const text = JSON.stringify({
      t: "error",
      code,
      final: true,
      ...(code === "limit" ? { until: nextMidnight(now) } : {}),
    });
    for (const socket of this.ctx.getWebSockets()) {
      try {
        nameless(socket);
        socket.send(text);
        socket.close(FINAL_ERRORS[code], code);
      } catch {
        // Already closed.
      }
    }
    this.room = undefined;
    this.sockets.clear();
  }
}
