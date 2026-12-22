// GoldenNote - A guest to play with: joins a room by code (or makes one) and sings along for ever.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Usage: guest.ts <server address> [code] [song length in seconds, 60]. For building and trying
// the game's side: it has every song, is always ready, and starts songs if it is the host.

import { ImitatedConsole, pause } from "./console.ts";

const [url = "http://127.0.0.1:8787", code, seconds = "60"] = process.argv.slice(2);
const guest = await ImitatedConsole.join(url, code ? { code } : {});
if (guest.error) {
  console.error(`refused: ${guest.error.code}`);
  process.exit(1);
}
console.log(`room ${guest.code}, seat ${guest.seat}`);
const ping = setInterval(() => guest.socket.send('{"t":"ping"}'), 20_000);
await guest.setClock();
while (guest.closeCode === undefined) {
  const room = guest.room;
  const own = room?.consoles.find((c) => c.seat === guest.seat);
  const isSomebodySlow = room?.consoles.some(
    (c) => c.online && (c.state === "asked" || c.state === "have"),
  );
  const isCompany = room?.consoles.some((c) => c.online && c.seat !== guest.seat);
  if (room?.phase === "choosing" && room.host === guest.seat && isCompany) {
    console.log("proposing a song in five seconds");
    await pause(5_000);
    guest.propose();
    await guest.until(() => guest.room?.phase !== "choosing" || guest.closeCode !== undefined);
  } else if (own?.state === "asked" || own?.state === "have") {
    await guest.setClock();
    guest.ready();
    await guest.until(() => guest.room !== room || guest.closeCode !== undefined);
  } else if (own?.state === "ready" && room?.host === guest.seat && !isSomebodySlow) {
    // Somebody is away or lacks the song, else the server would have started by itself.
    guest.answer("start");
    await guest.until(() => guest.room !== room || guest.closeCode !== undefined);
  } else if (own?.state === "singing") {
    console.log(`singing round ${room?.round?.round}`);
    await guest.sing(Number(seconds) * 1000);
    const isOver = () => guest.room?.phase !== "singing" || guest.closeCode !== undefined;
    await guest.until(isOver, 3_600_000);
    console.log(JSON.stringify(guest.room?.last?.singers ?? []));
  } else {
    const before = guest.room;
    await guest.until(() => guest.room !== before || guest.closeCode !== undefined, 3_600_000);
  }
}
clearInterval(ping);
const reason = guest.inbox.findLast((message) => message.t === "error");
console.log(`closed: ${guest.closeCode} ${reason?.code ?? ""}`);
