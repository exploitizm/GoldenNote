// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
(() => {
    const mic = document.querySelector("main");
    const node = (parent, tag, text = "", cls = "") => {
        const child = document.createElement(tag);
        child.textContent = text;
        child.className = cls;
        parent.append(child);
        return child;
    };
    const button = (parent, text, action, cls = "") => {
        const b = node(parent, "button", text, cls);
        b.onclick = action;
        return b;
    };
    const field = (parent, label, choices) => {
        const wrap = node(parent, "label", label);
        const control = node(wrap, choices ? "select" : "input");
        if (choices) for (const [value, name] of choices) node(control, "option", name).value = value;
        return control;
    };
    const root = node(document.body, "div", "", "party");
    const logo = node(root, "img");
    logo.src = "/logo.png";
    logo.alt = "GoldenNote";
    const status = node(root, "div", "Connecting…", "connection");
    status.setAttribute("role", "status");
    const page = node(root, "div");
    const nav = node(root, "nav");
    const tabs = ["Now", "Browse", "Queue", "Mic", "Scores", "Profile"];
    const token = localStorage.partyKey ||= Array.from(crypto.getRandomValues(new Uint8Array(16)),
        b => b.toString(16).padStart(2, "0")).join("");
    let rulesOpen = false;
    let game = null, gameAt = 0, role = "", champ = null, aud = null;
    let state = {}, tab = "", micOn = false, busy = false, seq = 0, last = "", searchId = 0;
    const saved = new Set(JSON.parse(localStorage.partyHearts || "[]"));
    const clockText = s => Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0");
    const send = async (op, data = {}) => {
        const reply = await request("/party?c=" + code,
            {v: 1, token, session: state.session, op, rev: game?.rev || 0, ...data});
        if (!reply.ok) throw Error(reply.status === 403 ? "Scan the new code on the TV." : "Reconnecting…");
        const result = await reply.json();
        if (result.error) throw Error(result.error);
        return result;
    };
    // A party game. The host sends all of it when something changed, else only the numbers that
    // move: seconds to the next turn and the two sides of a duel. The countdown runs on here.
    const buzzes = () => "vibrate" in navigator && localStorage.partyBuzz !== "0";
    function takeGame(next) {
        if (!next) { game = null; role = ""; return; }
        game = next.mode ? next : {...game, live: undefined, ...next};
        gameAt = Date.now();
        // Once for each new role, and never instead of the words on the screen.
        if (game.role !== role && ["next", "sing"].includes(game.role) && buzzes())
            try { navigator.vibrate(game.role === "sing" ? [90, 60, 90] : 120); } catch {}
        role = game.role;
    }
    const seconds = () => game?.eta >= 0 ? Math.max(0, Math.ceil(game.eta - (Date.now() - gameAt) / 1000)) : -1;
    const turn = node(root, "div", "", "turn");
    turn.setAttribute("role", "status");
    root.insertBefore(turn, page);
    function showTurn() {
        const left = seconds();
        const on = game && ["next", "sing"].includes(game.role);
        turn.hidden = !on;
        if (!on) return;
        turn.dataset.role = game.role;
        const mic = game.mic ? "  ·  Microphone " + game.mic : "";
        turn.textContent = game.role === "sing" ? "Your turn. Sing!" + mic :
            (left >= 0 ? "Your turn in " + left : "You're up next. Get ready!") + mic;
    }
    const singers = list => list.join(" + ");
    function showChampionship() {
        if (!champ || !champ.name) return;
        const box = node(page, "div", "", "card championship");
        node(box, "small", [champ.formatTitle, "Round " + champ.round + "/" + champ.totalRounds, champ.stageLabel].filter(Boolean).join("  ·  "));
        node(box, "h2", champ.name);
        if (champ.note) node(box, "p", champ.note, "mod-active");
        if (typeof champ.myPoints === "number" && !champ.cooperative) {
            const pts = (champ.myPoints / 10).toFixed(champ.myPoints % 10 ? 1 : 0);
            const mv = champ.myDelta > 0 ? " (↑" + champ.myDelta + ")" : (champ.myDelta < 0 ? " (↓" + Math.abs(champ.myDelta) + ")" : "");
            const parts = ["Your rank: #" + (champ.myRank || "–") + mv, pts + " pts"];
            if (champ.myTeam) parts.push(champ.myTeam);
            if (champ.nextOpponent) parts.push("Next vs " + champ.nextOpponent);
            node(box, "p", parts.join("  ·  "), "champ-me");
        }
        if (champ.match) {
            const m = champ.match;
            node(box, "p", m.a + " " + m.winsA + " – " + m.winsB + " " + m.b + "  (Bo" + m.bestOf + ")", "coop-stat");
        }
        if (Array.isArray(champ.venues) && champ.venues.length) {
            for (const v of champ.venues) {
                const icon = v.done ? "★".repeat(v.stars) + "☆".repeat(Math.max(0, 3 - v.stars)) : (v.unlocked ? "OPEN" : "LOCKED");
                node(box, "p", v.name + "  ·  " + icon + (v.assisted ? " (Assisted)" : ""), "coop-obj");
            }
        }
        if (Array.isArray(champ.standings) && champ.standings.length && !champ.cooperative) {
            const list = node(box, "div", "", "table");
            for (const [rank, name, pts10, delta, avg, me] of champ.standings) {
                const row = node(list, "div", "", "row" + (me ? " me" : ""));
                const mv = delta > 0 ? "↑" + delta : (delta < 0 ? "↓" + Math.abs(delta) : "");
                node(row, "b", (rank || "–") + (mv ? " " + mv : ""));
                node(row, "span", name + (me ? " (you)" : ""));
                node(row, "span", (pts10 / 10).toFixed(pts10 % 10 ? 1 : 0) + " pts · " + avg + "%");
            }
        }
        if (Array.isArray(champ.upcoming) && champ.upcoming.length && !champ.finished) {
            node(box, "p", "Upcoming: " + champ.upcoming.join(" → "), "mods");
        }
        if (champ.finished) {
            if (champ.winner) node(box, "p", "Champion: " + champ.winner, "coop-rating");
            if (champ.explanation) node(box, "p", champ.explanation);
            if (Array.isArray(champ.awards) && champ.awards.length)
                node(box, "p", "Awards: " + champ.awards.map(a => a.title + " (" + a.who + ")").join(" · "), "coop-awards");
        }
    }
    function showGame() {
        const colors = ["blue", "pink", "orange", "turquoise", "green", "purple"];
        const box = node(page, "div", "", "card game");
        box.dataset.game = game.id;
        node(box, "small", [game.round, game.kind].filter(Boolean).join("  ·  "));
        node(box, "h2", game.mode);
        node(box, "p", game.text, "role");
        if (game.song) node(box, "div", game.song + "  ·  " + game.artist);
        if (game.coop && game.coop.mode) {
            const co = game.coop;
            const cbox = node(box, "div", "", "coop-box");
            if (co.mode === "save_show") {
                const bar = node(cbox, "div", "", "coop-bar");
                node(bar, "i").style.width = Math.min(100, Math.max(0, co.energy || 0)) + "%";
                const info = "Crowd Energy: " + (co.energy || 0) + "%" +
                    (co.crowdState ? "  ·  " + co.crowdState : "") +
                    (typeof co.encores === "number" ? "  ·  Encores: " + co.encores : "") +
                    (co.songTotal > 1 ? "  ·  Song " + (co.songNum || 1) + "/" + co.songTotal : "");
                node(cbox, "p", info, "coop-stat");
                if (co.recovery) node(cbox, "p", "Bring them back! Sing together!", "mod-warn");
                if (typeof co.myAcc === "number")
                    node(cbox, "p", "Your accuracy: " + co.myAcc + "%", "coop-me");
            } else if (co.mode === "harmony") {
                const info = "Harmony: " + (co.harmony || 0) + "%" +
                    (typeof co.coverage === "number" ? "  ·  Coverage: " + co.coverage + "%" : "") +
                    (typeof co.streak === "number" && co.streak > 0 ? "  ·  " + co.streak + " in sync" : "") +
                    (typeof co.myAcc === "number" ? "  ·  Your accuracy: " + co.myAcc + "%" : "");
                node(cbox, "p", info, "coop-stat");
            } else if (co.mode === "relay") {
                const info = "Team Score: " + (co.teamScore || 0) + " / " + (co.target || 0) +
                    (typeof co.streak === "number" && co.streak > 0 ? "  ·  " + co.streak + " streak" : "") +
                    (typeof co.totalSec === "number" ? "  ·  " + (co.doneSec || 0) + "/" + co.totalSec + " sections" : "") +
                    (typeof co.myAcc === "number" ? "  ·  Your accuracy: " + co.myAcc + "%" : "");
                node(cbox, "p", info, "coop-stat");
            }
            if (co.banner) node(cbox, "p", co.banner, "mod-active");
            if (Array.isArray(co.objectives) && co.objectives.length) {
                for (const obj of co.objectives) {
                    const mark = obj.done ? "✓ " : (obj.failed ? "✕ " : (obj.primary ? "★ " : "○ "));
                    node(cbox, "p", mark + obj.title + " (" + obj.progress + "/" + obj.target + ")", "coop-obj");
                }
            }
            if (co.rating && co.rating !== "Incomplete")
                node(cbox, "p", "Team Rating: " + co.rating, "coop-rating");
            else if (!co.live && co.showFailed)
                node(cbox, "p", "Show Over — try again!", "coop-rating");
            if (Array.isArray(co.awards) && co.awards.length)
                node(cbox, "p", "Awards: " + co.awards.join(" · "), "coop-awards");
        }
        if (game.modifiers && Array.isArray(game.modifiers.enabled) && game.modifiers.enabled.length) {
            const mrow = node(box, "p", "Challenges: " + game.modifiers.enabled.join(" · "), "mods");
            if (game.modifiers.warn)
                node(box, "p", "⚠ " + game.modifiers.warn + " in " + game.modifiers.warnIn + "s", "mod-warn");
            else if (game.modifiers.active)
                node(box, "p", "Active: " + game.modifiers.active + " (" + game.modifiers.activeLeft + "s)", "mod-active");
            if (game.modifiers.me) {
                const me = game.modifiers.me;
                const parts = [];
                if (typeof me.lives === "number")
                    parts.push(me.out ? "OUT" : "♥".repeat(me.lives));
                if (typeof me.combo === "number")
                    parts.push(me.combo + " combo (x" + (me.mult / 10).toFixed(1).replace(/\.0$/, "") + ")");
                if (typeof me.perfect === "number")
                    parts.push("Perfect " + me.perfect + "/" + me.total);
                if (parts.length) node(box, "p", parts.join("  ·  "), "mod-me");
            }
            void mrow;
        }
        if (game.now.length) node(box, "p", "On stage:  " + singers(game.now));
        if (game.next.length) node(box, "p", "Next:  " + singers(game.next));
        if (game.champion) node(box, "p", "♛ " + game.champion + "  ·  " + game.streak + " in a row");
        if (game.live) {
            const [a, b] = game.live;
            const bar = node(box, "div", "", "pull");
            node(bar, "i").style.width = Math.min(95, Math.max(5, 50 + (a - b) / 50)) + "%";
            node(box, "p", a + "  :  " + b + (a === b ? "" : "   (+" + Math.abs(a - b) + ")"));
        }
        if (game.teams) {
            const pair = node(page, "div", "", "pair teams");
            game.teams.forEach(([name, score, color], i) => {
                const team = node(pair, "div", "", "card");
                team.dataset.team = colors[color];
                node(team, "small", i === game.team ? "Your team" : "Team " + "AB"[i]);
                node(team, "h2", name);
                node(team, "div", score + " points");
                for (const row of game.table) if (row[7] === i)
                    node(team, "p", (row[6] ? "You  ·  " : row[1] + "  ·  ") + row[2]);
            });
        } else {
            const list = node(page, "div", "", "card table");
            for (const [rank, name, value, color, icon, inside, me] of game.table) {
                const row = node(list, "div", "", "row" + (inside ? "" : " out") + (me ? " me" : ""));
                row.dataset.singer = color + 1;
                node(row, "b", rank || "–");
                node(row, "span", name + (me ? "  (you)" : ""));
                node(row, "span", value);
                row.title = icon;
            }
        }
        const rules = node(page, "details", "", "card");
        node(rules, "summary", "Rules");
        node(rules, "p", game.rules);
        node(rules, "p", game.how);
    }
    async function refresh(op = "poll", data = {}) {
        if (busy) {
            if (op !== "poll") status.textContent = "Syncing… Tap again in a moment.";
            return;
        }
        busy = true;
        try {
            const next = await send(op, {...data, seq: ++seq});
            if (next.left) {
                localStorage.removeItem("partyKey");
                location.reload();
                return;
            }
            if (!next.session) throw Error("Party unavailable. Scan the party code on the TV.");
            const first = !state.me || state.session !== next.session;
            state = next;
            takeGame(next.game);
            champ = next.championship || null;
            aud = next.audience || null;
            delete state.game;
            delete state.championship;
            delete state.audience;
            seq = Math.max(seq, state.seq || 0);
            const up = state.queue?.find(q => q.id === state.next)?.sing;
            status.textContent = !state.live ? "Party finished" : up && !game ? "You're up next!" :
                (state.message || "Connected") + "  ·  " + state.name;
            showTurn();
            if (!state.live && state.me && tab !== "Scores") switchTo("Scores");
            else if (first && state.me) switchTo(data.mic ? "Mic" : "Now");
            else if (!state.me && tab !== "Join") switchTo("Join");
            else if (!["Browse", "Join", "Mic"].includes(tab)) render();
        } catch (error) { status.textContent = error.message; }
        finally { busy = false; }
    }
    function join() {
        node(page, "h1", state.name);
        if (!state.guests) {
            node(page, "p", "Ask the host to add a local singer.");
            return;
        }
        const name = field(page, "Your name");
        name.maxLength = 24;
        name.autocomplete = "off";
        const row = node(page, "div", "", "pair");
        const colors = field(row, "Colour", ["Blue", "Red", "Green", "Purple"].map((v, i) => [i, v]));
        const icons = field(row, "Icon", ["Star", "Moon", "Sun", "Vinyl", "Heart", "Bolt"].map((v, i) => [i, v]));
        const mode = field(page, "Join as", [[0, "Browse and request"], [1, "Phone microphone"],
            [2, "Both"], [3, "Spectator"]]);
        button(page, "Join party", () => {
            if (!name.value.trim()) return name.focus();
            refresh("join", {name: name.value.trim(), color: +colors.value, icon: +icons.value,
                watch: +(mode.value === "3"), mic: ["1", "2"].includes(mode.value)});
        });
        node(page, "p", "No account needed. The microphone stays off until you start singing.");
    }
    function switchTo(name) {
        tab = name;
        last = "";
        searchId++;
        window.scrollTo(0, 0);
        mic.hidden = name !== "Mic";
        logo.hidden = !mic.hidden;
        if (!mic.hidden && !micOn) { micOn = true; startPhone(); }
        nav.replaceChildren();
        if (state.me) for (const t of tabs)
            button(nav, t, () => switchTo(t), t === tab ? "selected" : "");
        render();
    }
    function browse() {
        node(page, "h1", "Find a song");
        const q = field(page, "Title or artist");
        q.type = "search";
        const filters = node(page, "details");
        node(filters, "summary", "Filters");
        const lang = field(filters, "Language");
        const decade = field(filters, "Decade", [[0, "All decades"], ...Array.from({length: 11},
            (_, i) => [2020 - i * 10, (2020 - i * 10) + "s"])]);
        const length = field(filters, "Length", ["Any", "Under 3 min", "3–4 min", "4–5 min", "Over 5 min"].map((v, i) => [i, v]));
        const flag = text => {
            const check = field(filters, text);
            check.type = "checkbox";
            return check;
        };
        const duet = flag("Duets"), recent = flag("Added this month"), hearts = flag("Favourites");
        button(page, "Surprise me", () => search(0, 1), "soft");
        const results = node(page, "div");
        let timer;
        async function search(offset = 0, random = 0) {
            clearTimeout(timer);
            const index = ++searchId;
            results.textContent = "Looking for songs…";
            if (offset) window.scrollTo(0, 0);
            try {
                const res = await send("search", {offset, random, q: q.value, lang: lang.value,
                    decade: +decade.value, length: +length.value, duet: +duet.checked,
                    recent: +recent.checked, hearts: +hearts.checked, saved: [...saved]});
                if (index !== searchId) return;
                results.textContent = res.total + " matches";
                for (const [song, title, artist, pair, year, duration, language] of res.songs) {
                    const card = node(results, "details", "", "card");
                    const caption = node(card, "summary", title);
                    node(caption, "small", artist + (pair ? "  ·  Duet" : ""));
                    node(card, "p", [year, language, clockText(duration)].filter(Boolean).join("  ·  "));
                    const heart = button(card, saved.has(song) ? "Remove favourite" : "Favourite", () => {
                        if (!saved.delete(song)) {
                            if (saved.size >= 100) return status.textContent = "100 favourites saved on this phone";
                            saved.add(song);
                        }
                        localStorage.partyHearts = JSON.stringify([...saved]);
                        heart.textContent = saved.has(song) ? "Remove favourite" : "Favourite";
                    }, "soft");
                    if (state.watch) continue;
                    const choices = [["self", "I'll sing"], ["suggest", "Suggest only"]];
                    for (const [other, name] of state.people) if (other !== state.me) {
                        choices.push(["i" + other, "Invite " + name]);
                        if (pair) choices.push(["d" + other, "Duet with " + name]);
                    }
                    const who = field(card, "Singers", choices);
                    button(card, "Request song", async () => {
                        const value = who.value;
                        await refresh("request", {song, suggest: +(value === "suggest"),
                            other: +value.slice(1) || 0, duet: +value.startsWith("d")});
                        if (state.message === "Approved" || state.message === "Awaiting approval") switchTo("Queue");
                    });
                }
                if (offset) button(results, "Previous", () => search(offset - 20));
                if (!random && offset + 20 < res.total) button(results, "Next page", () => search(offset + 20));
            } catch (error) { results.textContent = error.message; }
        }
        page.oninput = event => {
            if (event.target.closest(".card")) return;
            clearTimeout(timer);
            timer = setTimeout(() => { if (tab === "Browse") search(); }, 300);
        };
        search();
    }
    function card(song, label) {
        const box = node(page, "div", "", "card");
        node(box, "small", label);
        node(box, "h2", song.title);
        node(box, "div", song.artist);
        node(box, "p", song.singers.join(" + ") || "Open mic");
        return box;
    }
    function showAudience() {
        if (!aud || !aud.enabled) return;
        const box = node(page, "div", "", "card aud-box");
        node(box, "small", "Audience" + (aud.quiet ? "  ·  Quiet mode" : ""));
        if (aud.note) node(box, "p", aud.note, "mod-warn");
        if (aud.energy > 0 && !aud.quiet && game?.coop?.mode !== "save_show") {
            const bar = node(box, "div", "", "aud-energy");
            node(bar, "i").style.width = Math.min(100, Math.max(0, aud.energy)) + "%";
            node(box, "p", "Audience Buzz: " + aud.energy + "%" +
                (aud.reactors > 0 ? "  ·  " + aud.reactors + " active" : ""), "coop-stat");
        }
        if (aud.reactions && state.live) {
            const bar = node(box, "div", "", "aud-bar");
            const kinds = [["applause", "Applause"], ["heart", "♥ Love"], ["cheer", "♪ Cheer"],
                ["star", "★ Star"], ["fire", "✦ Fire"]];
            for (const [kind, label] of kinds) {
                const reaction = button(bar, label, () => {
                    status.textContent = label + "!";
                    refresh("react", {kind});
                }, "aud-react");
                reaction.dataset.action = kind;
            }
        } else if (aud.muted) {
            node(box, "p", "Reactions and voting are paused for your device.", "mod-warn");
        }
        if (aud.poll && aud.poll.id) {
            const p = aud.poll;
            const pbox = node(box, "div", "", "aud-poll");
            const meta = [p.state.toUpperCase(), p.left > 0 ? p.left + "s left" : "",
                p.total > 0 ? p.total + (p.total === 1 ? " vote" : " votes") : ""].filter(Boolean).join("  ·  ");
            node(pbox, "small", meta);
            node(pbox, "h2", p.question);
            if (p.note) node(pbox, "p", p.note, "mod-active");
            for (const o of (p.options || [])) {
                const picked = p.myVote === o.id;
                const won = p.state === "settled" && p.winner === o.id;
                const txt = o.label + (o.detail ? " — " + o.detail : "") +
                    (p.state === "settled" ? " (" + o.votes + ")" : "") +
                    (picked ? "  ✓" : "") + (won ? "  ★" : "") +
                    (o.blocked ? "  (not eligible)" : "");
                const btn = button(pbox, txt, () => {
                    if (p.state === "open" && !o.blocked) refresh("poll_vote", {poll: p.id, option: o.id});
                }, "aud-opt" + (picked ? " aud-picked" : ""));
                btn.dataset.action = "poll-" + p.id + "-" + o.id;
                btn.setAttribute("aria-pressed", String(picked));
                btn.disabled = p.state !== "open" || o.blocked || aud.muted;
            }
        }
        if (aud.prediction && aud.prediction.id) {
            const pr = aud.prediction;
            const prbox = node(box, "div", "", "aud-poll");
            node(prbox, "small", "Prediction  ·  " + pr.state.toUpperCase());
            node(prbox, "h2", pr.label);
            if (pr.note) node(prbox, "p", pr.note, "mod-active");
            for (const o of (pr.options || [])) {
                const picked = pr.myPick === o.id;
                const btn = button(prbox, o.label + (picked ? "  ✓" : ""), () => {
                    if (pr.state === "open") refresh("predict", {pred: pr.id, option: o.id});
                }, "aud-opt" + (picked ? " aud-picked" : ""));
                btn.dataset.action = "pick-" + pr.id + "-" + o.id;
                btn.setAttribute("aria-pressed", String(picked));
                btn.disabled = pr.state !== "open" || aud.muted;
            }
        }
        if (Array.isArray(aud.leaders) && aud.leaders.length) {
            const lbox = node(box, "div", "", "table");
            node(lbox, "small", "Spectator Prediction Leaderboard");
            for (const [rank, name, pts, me] of aud.leaders) {
                const row = node(lbox, "div", "", "row" + (me ? " me" : ""));
                node(row, "b", "#" + rank);
                node(row, "span", name + (me ? " (you)" : ""));
                node(row, "span", pts + (pts === 1 ? " pt" : " pts"));
            }
        }
        if (Array.isArray(aud.awards) && aud.awards.length) {
            const abox = node(box, "div", "", "aud-awards");
            node(abox, "small", "Audience Awards");
            for (const aw of aud.awards)
                node(abox, "p", aw.title + (aw.who ? ": " + aw.who : "") + "  ·  " + aw.detail, "coop-awards");
        }
    }
    function render() {
        const current = tab + JSON.stringify({...state, pos: tab === "Now" ? state.pos : 0}) +
            (tab === "Now" && game ? JSON.stringify({...game, eta: 0}) : "") +
            (tab === "Now" && champ ? JSON.stringify(champ) : "") +
            (tab === "Now" && aud ? JSON.stringify(aud) : "");
        if (last === current) return;
        last = current;
        const focusAction = document.activeElement?.dataset.action;
        page.replaceChildren();
        page.oninput = null;
        if (tab === "Join") return join();
        if (tab === "Browse") return browse();
        if (tab === "Mic") return;
        if (tab === "Profile") {
            node(page, "h1", state.user);
            node(page, "p", (state.watch ? "Spectator mode" : "Singer mode") + "  ·  " + saved.size + " favourites on this phone");
            button(page, state.watch ? "Switch to Singer" : "Switch to Spectator",
                () => refresh("set_role", {watch: state.watch ? 0 : 1}), "soft");
            if ("vibrate" in navigator)
                button(page, "Vibrate before my turn:  " + (buzzes() ? "on" : "off"), () => {
                    localStorage.partyBuzz = buzzes() ? "0" : "1";
                    last = "";
                    render();
                }, "soft");
            node(page, "p", "Your identity and votes stay linked while this server runs. If the TV restarts, scan the new QR code to rejoin.");
            button(page, "Leave party", () => refresh("leave"));
        } else if (tab === "Now") {
            node(page, "h1", champ ? "Championship" : (game ? "Party game" : "Now playing"));
            // Keep time-sensitive choices within reach above long standings.
            const voting = aud?.poll?.state === "open" || aud?.prediction?.state === "open";
            if (voting) showAudience();
            if (champ) showChampionship();
            if (!voting) showAudience();
            if (focusAction) {
                for (const option of page.querySelectorAll("[data-action]"))
                    if (option.dataset.action === focusAction) option.focus({preventScroll: true});
            }
            if (game) {
                // The details someone opened stay open through an update.
                const open = rulesOpen;
                showGame();
                const rules = page.querySelector("details");
                rules.open = open;
                rules.ontoggle = () => { rulesOpen = rules.open; };
            } else if (state.now.id) {
                const box = card(state.now, clockText(state.pos) + " / " + clockText(state.now.duration));
                const bar = node(box, "progress");
                bar.max = state.now.duration || 1;
                bar.value = state.pos;
            } else node(page, "p", "Between songs");
            const next = state.queue.find(item => item.id === state.next);
            if (next && !game) card(next, "Up next");
            else button(page, "Browse songs", () => switchTo("Browse"));
            const mine = state.queue.findIndex(item => item.sing);
            if (mine >= 0 && !game) node(page, "p", "Your turn  ·  #" + (mine + 1));
            if (state.last.id && state.voting && state.live)
                button(page, "Applaud " + state.last.title, () => refresh("cheer", {id: state.last.id}));
        } else if (tab === "Queue") {
            node(page, "h1", "Song queue");
            if (!state.queue.length) node(page, "p", "Be the first to request a song.");
            state.queue.forEach((item, i) => {
                const id = item.id;
                const box = card(item, item.pending ? "Awaiting approval" : !item.available ? "Waiting" :
                    (state.next === id ? "Up next" : "Approved") + "  ·  #" + (i + 1) + "  ·  ~" + clockText(item.wait));
                if (item.mine && item.pending) button(box, "Withdraw", () => refresh("withdraw", {id}));
                if (item.sing) {
                    if (item.mine) button(box, "Move back", () => refresh("back", {id}), "soft");
                    button(box, "Skip my turn", () => refresh("skip", {id}), "soft");
                }
                if (!item.pending && state.voting)
                    button(box, "Vote  ·  " + item.votes, () => refresh("vote", {id}));
            });
        } else {
            node(page, "h1", "Leaderboard");
            node(page, "p", state.ranking + "  ·  Ranked by difficulty");
            if (!state.board.length) node(page, "p", "No scores to show yet.");
            for (const [rank, name, level, best, average, total, count, pb, color, icon] of state.board) {
                const box = node(page, "div", "", "card score");
                box.dataset.singer = color + 1;
                node(box, "small", level + "  ·  " + icon);
                node(box, "h2", "#" + rank + "   " + name);
                node(box, "div", count + (count === 1 ? " song" : " songs") + "  ·  " + pb + (pb === 1 ? " personal best" : " personal bests"));
                node(box, "p", "Best " + best + "  /  Avg " + average + "  /  Total " + total);
            }
        }
    }
    refresh();
    // Turns come quicker than songs, so while a game's song is on the phone asks more often.
    let idle = 0;
    setInterval(() => {
        showTurn();
        if (document.hidden || ++idle < (["playing", "loading"].includes(game?.stage) ? 3 : 6)) return;
        idle = 0;
        refresh();
    }, 420);
    document.addEventListener("visibilitychange", () => { if (!document.hidden) refresh(); });
})();
