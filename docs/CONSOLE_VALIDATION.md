# Validating on the console

Pictures rendered on a PC prove a screen looks right. Only the console proves
it runs: that the shaders compile there, the frame rate holds, the sound
plays and the app closes cleanly. The app has a self-driving run mode for
exactly that, so a validation takes one launch and no controller.

## The tour run

Two facts about a title's sandbox shape the mechanism:

- It has no `/data`. The app's output (log, pictures, report) goes to its own
  storage, `/download0/hui/dev`, which exists only while the title runs. A PC
  can *read* it over FTP as `/mnt/sandbox/<TITLE_ID>_000/download0/hui/dev`,
  but cannot write there.
- The install folder is writable from a PC and the app sees it as `/app0`.
  So requests travel that way: `/data/homebrew/<TITLE_ID>/dev/request.txt`
  holds one line, `tour <screen id|all> <token>` or `quit - <token>` (`home`,
`search`, `subscriptions`, `settings`, `login`, `player`). The app
  honours a request once per token (it remembers the last one), so a request
  left in place does not make every later launch a tour.

When the app finds a tour request it has not honoured yet, it:

1. shows every screen in turn and replays the inputs its `tour()` describes;
2. saves a small picture (480 x 270) of each tour state to
   `dev/tour/NN-<id>[-<state>].bmp`;
3. measures every presented frame per screen;
4. writes `dev/tour/report.txt` and logs the same lines;
5. stays up for four more minutes, because closing unmounts the storage and
   the evidence with it;
6. asks the system to close it (`sceSystemServiceLoadExec("exit", NULL)`).

`dev/app.log` is the app's log. Put the request in place **before** launching:
the tool does not write into the install folder of a running title.

The id `all` tours every screen; one id (`home`, `search`, `subscriptions`,
`settings`, `login`, `player`) tours only that one.

The report has one line per screen:

```
tour 01 home         frames=412 avg_ms=16.67 worst_ms=16.92 draws=14 shapes=373
```

`avg_ms` near 16.67 with a `worst_ms` under about 20 means the screen held
60 frames per second through its whole tour, including dialogs and blur.

## Running it

`tools/console-tour.py` does the whole cycle from a PC on the same network.
It needs FTP (2121), the kernel log (3232), an ELF loader (9021) and
[ShadowMount Plus](https://github.com/drakmor/ShadowMountPlus) on the
console, and the launch helper from
[ps5-homebrew-dev-protocol](https://github.com/blackbearreloaded/ps5-homebrew-dev-protocol).

```bash
make                                            # build dist/<TITLE_ID>
PS5_HOST=<console address> tools/console-tour.py results/run-1
```

It uploads the build (every file read back and compared by hash), writes the
trigger, waits until the console has registered the title, records the kernel
log, launches the title, waits for the app's own exit, downloads the report,
the pictures and `app.log`, and checks the log for errors. It never kills the
app and never retries.

A title copied to `/data/homebrew` for the first time is not known to the
console yet. ShadowMount Plus registers it once the folder has stopped
changing (about ten seconds), which creates `/user/app/<TITLE_ID>/mount.lnk`;
the tool waits for that file. Launching earlier only shows the system's
"title not found" screen: nothing starts and nothing is harmed, but the run
is wasted.

What to look at afterwards, in `results/run-1/`:

| File | Check |
| --- | --- |
| `report.txt` | Every screen present; `avg_ms` about 16.67; no outlier `worst_ms` |
| `tour/*.bmp` | Compare with `build/snapshots/*.png` from the PC: same layout, colours and text |
| `app.log` | `gl 4.6`, `sounds files=67 rejected=0`, no `fatal`, `shader ... failed` or `rejected` lines; `tour finished`; `quit requested` |
| `klog.txt` | The title's start and its clean exit; no crash report |
| `shadowmount.txt` | The title's lines from the console's lifecycle log: registered, started, released |

## Rules for console runs

These come from hard experience with shared development consoles:

- **Finish on the PC first.** Tests and snapshots must pass before a console
  is involved.
- **One run at a time, a handful per session.** Long unattended series of
  launches are how consoles get lost. Check that the console still answers
  between runs and stop at the first anomaly.
- **Let the app end itself.** The tour exits through the system. Do not send
  a kill to a title that is still rendering.
- **Take the console's lock** if it is shared, and release only your own.
- **Verify what you uploaded** after a pause: files written just before an
  unclean shutdown can come back empty.
- **Never touch the console's settings**, and never run anything that was not
  declared for the test.

## What a PC cannot tell you

State these as "not verified" until someone has checked them by hand:

- how the sounds actually sound through a TV, and their balance against music;
- how the controller rumble feels, and the light bar colour;
- how focus movement feels on a real stick (dead zone, repeat rate);
- text legibility from the sofa on the actual TV.

## Diagnosing a playback refusal

Use the build timestamp in `yt.log` to separate launches. For a cross-platform
comparison use the same song, account state and network, and distinguish a
preview from a song start. Compare each log's `request=` group separately.
Those numbers are local timestamps and can repeat across launches.

- `playback lookup` describes the metadata request. HTTP 200 can still carry
  `LOGIN_REQUIRED`. A positive format count only means the video was listed.
  `session=signed_in` means the app has an access token. Only lookups with
  `account_request=1` sent it. If no lookup supplies formats, an HTTP 401
  from an account request can trigger one token refresh. `visitor_present=1`
  means the request included visitor data, which signed-out sessions can also have.
- Compare `ip=` on each lookup with `media connection` for the stream itself.
  This records the connected peer's address family (possibly a proxy), or
  `unknown` if unavailable. It cannot identify a public address or prove
  why a request was refused. HTTP 206 means the server returned partial content.
- `video: media refused` records an HTTP 403 while opening the stream.
  `source=cache refresh=1` permits one fresh lookup for a cached answer.
  `source=fresh refresh=0` includes the lookup made in song setup. A refusal
  ends codec retries for that answer. Decoder failures have their own retry logic.
- Check for `ffmpeg: first frame` and audio output before recording success.
  A refusal before the first frame alone cannot identify the server's reason.

When reporting results, share only the relevant status lines. Keep account
files, private URLs and raw server responses on the device.

### PS5 dual-stack playback check

Build with `make ps5-fpkg` and install `dist/GoldenNote-PS5.pkg` using the
console's package installer. On a network with working IPv4 and IPv6, start
GoldenNote, keep the existing account state, select the same song with Cross
and press Cross to start. Leave the game open after playback starts or fails.
Read the latest launch in `/mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log`.
Record the build timestamp, lookup and media address families, HTTP statuses,
and whether picture and sound started. Repeat on an IPv4-only network if
available to check compatibility. A dual-stack network can still select IPv4.
An HTTP refusal is a completed connection and does not trigger a family switch.

### PS5 TV sound and controller microphone

1. Run `make` and copy the contents of `dist/PPSA99361/` to
   `/data/homebrew/PPSA99361/` with the game closed. Launch GoldenNote on the
   console with audio through the TV. Leave Remote Play off.
2. Choose the unmuted controller as Singer 1. In **Sing**, highlight a song
   with a clear lead vocal, press Cross to select it and Cross to start.
   Play through to results without singing. Repeat at a louder TV setting,
   then sing the same song at that setting. Keep the mic position and delay
   unchanged. Include a quiet verse and a sustained note along with the lead.
3. Check that silent runs score close to zero and that the pitch line follows
   the singer on the sung run. While the app is open, collect the three
   `sing singer=1 source=controller` lines from
   `/mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log`. Report those lines
   with the run order and TV settings. `spectrum_rejected` counts additional
   frames blocked by frequency matching. It can be zero when the level gate
   already caught the TV. Flag sustained losses of the singer's pitch line.
