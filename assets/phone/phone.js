// GoldenNote - Turns a phone into a microphone: finds the notes here, sends them to the PS5.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

const el = id => document.getElementById(id);
const now = () => performance.now();
// "?c=ABCDEFGH", scanned, or typed: codes have no O and no V, which look like 0 and U.
const code = location.search.slice(3).toUpperCase().replaceAll("O", "0").replaceAll("V", "U");
// A random number for this tab, so that a reload or a short sleep keeps the singer's place.
const id = sessionStorage.phone ||= Array.from(crypto.getRandomValues(new Uint8Array(8)),
    b => b.toString(16).padStart(2, "0")).join("");

const problems = {
    code: "This code is no longer valid. Scan the code on the TV again.",
    wait: "Too many wrong codes. Wait a minute, then scan the code on the TV again.",
    full: "Four singers are already connected.",
    other: "This phone is connected in another tab.",
};
function joinMessage() {
    const hello = {code, id, seq};
    try {
        const saved = localStorage.getItem("micDelay");
        if (saved !== null && /^\d+$/.test(saved) && +saved <= 800) hello.delay = +saved;
    } catch { /* Private browsing can disable storage. */ }
    return hello;
}

let worklet, measuring = false, tones = [];
function measure(active) {
    if (measuring === active) return;
    measuring = active;
    tones = [];
    worklet?.port.postMessage(active);
}

let stopped = false;   // nothing more to try without the singer
let singing = false;   // the microphone should be on
let singer = 0;
let waiting = 0;       // 1: connected, but not singing
let refused = "";       // why the microphone didn't start, until the next try
let seq = 0;           // of the next batch; 0 tells the PS5 that the page is new

function say(text, problem) {
    el("status").textContent = text;
    el("status").dataset.kind = problem ? "problem" : "";
}

function lightUp() {
    const light = el("light");
    light.textContent = waiting === 1 ? "" : singer;
    light.className = "";
    void light.offsetWidth; // starts the animation again
    light.className = "on";
}

function showState() {
    if (stopped) return;
    const online = socket?.readyState === 1 && singer || posting;
    el("start").hidden = !online || singing;
    if (!online) say("Looking for the PS5… Is this phone on the same Wi-Fi?", tries > 1);
    else if (!singing && refused) say(refused, true);
    else if (!singing) say("Connected. Tap the button and allow the microphone.");
    else if (now() - lastFrame > 1500) say("Waiting for the microphone…", true);
    else if (!clock) say("Connected. Setting the clock…");
    else if (waiting && !measuring)
        say("Connected, but not singing now. Change it on the TV, under Microphones.");
    else say(measuring ? "Connected. Listening for clicks…" : "Connected. Sing!");
}

function stop(reason) {
    stopped = true;
    say(problems[reason] || reason, true);
    el("start").hidden = true;
    drop();
    silence();
}

// ---- The console's clock ----------------------------------------------------------------

let clock = null;      // {rtt, offset}, or null: not known, so nothing can be sent
let clockRun = 0;      // goes up when a running measurement is no longer wanted
let clockAsked = -1;   // the clockRun a measurement is under way for

async function request(path, data) {
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 3000);
    try {
        return await fetch(path, {signal: controller.signal, redirect: "error", cache: "no-store",
            ...(data && {method: "POST", headers: {"Content-Type": "application/json"},
                body: JSON.stringify(data)})});
    } finally {
        clearTimeout(timeout);
    }
}

async function setClock() {
    const run = clockRun;
    if (clockAsked === run) return;
    clockAsked = run;
    try {
        const measured = await measureClock(
            async () => parseFloat(await (await request("/clock")).text()), now);
        if (run === clockRun) clock = measured;
    } catch {
        // Without an answer the old offset stays; the connection's own check finds the cause.
    } finally {
        if (clockAsked === run) clockAsked = -1;
    }
}

function forgetClock() {
    clock = null;
    clockRun++;
    pending = [];
    audioClock.forget();
    setClock();
}

// ---- Connection -------------------------------------------------------------------------

let socket = null;
let posting = false;   // the way around, for phones that refuse the WebSocket
let postBusy = false;
let everOpen = false;
let tries = 0;
let lastWord = 0;      // when the PS5 last said something
let retry = 0;

function drop() {
    measure(false);
    const old = socket;
    socket = null;
    posting = false;
    if (old) {
        old.onopen = old.onmessage = old.onclose = null;
        old.close();
    }
}

function lost() {
    drop();
    if (stopped) return;
    tries++;
    clearTimeout(retry);
    retry = setTimeout(connect, Math.min(4000, 250 * 2 ** tries));
    showState();
}

function connect() {
    clearTimeout(retry);
    if (stopped) return;
    drop();
    if (tries >= 2 && tries % 2 === 0 && !everOpen) return joinByPost();
    lastWord = now();
    try {
        const ws = socket = new WebSocket("wss://" + location.host + "/wss");
        ws.onopen = () => {
            lastWord = now();
            ws.send(JSON.stringify(joinMessage()));
        };
        ws.onmessage = event => {
            lastWord = now();
            hear(JSON.parse(event.data));
        };
        ws.onclose = event => event.code === 4002 ? stop("other") : lost();
    } catch {
        lost();
    }
}

function hear(message) {
    if (message.singer) {
        if (!clock || tries) setClock();
        everOpen = everOpen || !posting;
        tries = 0;
        const changed = singer !== message.singer || waiting !== message.waiting;
        singer = message.singer;
        waiting = message.waiting;
        measure(message.measure === 1);
        if (Number.isInteger(message.save) && message.save >= 0 && message.save <= 800) {
            try {
                if (localStorage.micDelay !== String(message.save)) localStorage.micDelay = message.save;
            } catch { /* The current game still uses the measured delay. */ }
        } else if (message.save === -2) {
            try {
                localStorage.removeItem("micDelay");
            } catch { /* Nothing was kept then. */ }
        }
        document.documentElement.dataset.singer = waiting === 1 ? 0 : singer;
        el("singer").textContent = waiting === 1 ? "Not singing" : "Singer " + singer;
        el("phone").textContent = "This is Phone " + message.phone;
        if (changed) lightUp();
    } else if (message.error === "clock") forgetClock();
    else if (message.error === "join") return lost();
    else if (problems[message.error]) return stop(message.error);
    showState();
}

async function joinByPost() {
    try {
        const response = await request("/join", joinMessage());
        const message = await response.json();
        posting = response.ok;
        lastWord = now();
        hear(message);
    } catch {
        lost();
    }
}

async function post(batch) {
    postBusy = true;
    try {
        const response = await request("/post", {code, id, ...batch});
        lastWord = now();
        hear(await response.json());
    } catch {
        lost();
    } finally {
        postBusy = false;
    }
}

// ---- Microphone -------------------------------------------------------------------------

const audioClock = new AudioClock();
let context = null, stream = null, wake = null, wakePending = false;
let pending = [], lastFrame = 0, reviving = false, lastRevive = 0;

function silence() {
    singing = false;
    stream?.getTracks().forEach(track => track.stop());
    stream = null;
    if (context && context.state !== "closed") context.close();
    context = null;
    wake?.release();
    el("note").textContent = "–";
    el("level").style.transform = "scaleX(0)";
}

// Safari only starts audio from inside a tap, so nothing may be awaited before these calls.
async function openMicrophone() {
    stream?.getTracks().forEach(track => track.stop());
    if (context && context.state !== "closed") context.close();
    const audio = context = new AudioContext();
    const running = audio.resume();
    const input = await navigator.mediaDevices.getUserMedia({audio: {
        echoCancellation: false, noiseSuppression: false, autoGainControl: false, channelCount: 1
    }});
    stream = input;
    await audio.audioWorklet.addModule("/pitch.js");
    const node = worklet = new AudioWorkletNode(audio, "singer");
    node.port.postMessage(measuring);
    node.port.onmessage = event => {
        if (audio !== context) return;
        if (event.data.tone) {
            if (!measuring || !clock || audioClock.anchor == null) return;
            const [time, power, purity] = event.data.tone;
            tones.push([+(audioClock.anchor + time * 1000).toFixed(2),
                Math.round(power * 1e8), +purity.toFixed(3)]);
            if (tones.length > 120) tones.shift();
        } else frame(event.data);
    };
    audio.createMediaStreamSource(input).connect(node).connect(audio.destination);
    audioClock.forget();
    await Promise.race([running, new Promise(done => setTimeout(done, 1000))]);
}

function frame([time, hz, db]) {
    const arrival = now();
    lastFrame = arrival;
    const stamp = audioClock.toPhone(time, context.currentTime, arrival);
    if (!clock) return;
    pending.push([+stamp.toFixed(2), +hz.toFixed(2), +Math.max(-120, db).toFixed(1)]);
    if (pending.length > 12) pending.shift();
}

function flush() {
    if (!singing || !pending.length || !clock) return;
    const [, hz, db] = pending[pending.length - 1];
    el("note").textContent = noteName(hz);
    el("level").style.transform = "scaleX(" + Math.min(1, Math.max(0, (db + 50) / 45)) + ")";
    const online = socket?.readyState === 1 && singer;
    if (posting && postBusy) return; // they go with the next batch
    const batch = {seq, offset: +clock.offset.toFixed(3), rtt: +clock.rtt.toFixed(2), notes: pending};
    if (measuring && tones.length) batch.tones = tones;
    tones = [];
    pending = [];
    if (!online && !posting) return;
    seq++;
    if (posting) post(batch);
    else if (socket.bufferedAmount < 16384) socket.send(JSON.stringify(batch));
}

async function keepAwake() {
    if (wake || wakePending || document.hidden || !singing) return;
    wakePending = true;
    try {
        wake = await navigator.wakeLock.request("screen");
        wake.onrelease = () => wake = null;
    } catch {
        // Older phones: the screen goes dark after a while, and singing stops until it's back.
    } finally {
        wakePending = false;
    }
}

// After a lock, a call or another app the microphone may be gone or asleep. First wake it,
// then open it again; if the phone wants a tap for that, show the button.
async function revive() {
    if (reviving || now() - lastRevive < 2500) return;
    reviving = true;
    try {
        const ended = !stream || stream.getAudioTracks()[0].readyState === "ended";
        if (!ended && now() - lastFrame < 5000) await Promise.race(
            [context.resume(), new Promise(done => setTimeout(done, 1000))]);
        else {
            await openMicrophone();
            if (context.state !== "running") throw Error("needs a tap");
        }
    } catch {
        singing = false;
        el("start").textContent = "Go on singing";
    } finally {
        reviving = false;
        lastRevive = now();
        showState();
    }
}

el("start").onclick = async () => {
    el("start").hidden = true;
    refused = "";
    say("Allow the microphone when the phone asks.");
    try {
        await openMicrophone();
        singing = true;
        lastFrame = now();
        keepAwake();
        showState();
    } catch (error) {
        silence();
        el("start").textContent = "Try again";
        refused = error.name === "NotAllowedError" || error.name === "SecurityError"
            ? "The microphone is not allowed. Allow it for this page in the browser's settings, then load the page again."
            : "The microphone doesn't start: " + error.name;
        showState();
    }
};

function startPhone() {
document.onvisibilitychange = () => {
    if (document.hidden || stopped) return;
    // The phone's clock may have stood still while it slept.
    forgetClock();
    if (now() - lastWord > 2000) {
        tries = 0;
        connect();
    }
    keepAwake();
    lastRevive = 0;
};

setInterval(flush, 50);
setInterval(setClock, 10000);
setInterval(() => {
    if (stopped || document.hidden) return;
    if (socket && now() - lastWord > 5000) lost();
    if (singing && now() - lastFrame > 1500) revive();
    if (singing) showState();
}, 1000);

if (!isSecureContext || !navigator.mediaDevices) stop("This browser gives web pages no microphone. Try Safari or Chrome.");
else if (!/^[A-Z0-9]{8}$/.test(code)) stop("code");
else connect();
}
if (location.hash === "#party") {
    document.querySelector("main").hidden = true;
    const script = document.createElement("script");
    script.src = "/party.js";
    document.body.append(script);
} else startPhone();
