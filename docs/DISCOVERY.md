# Song discovery and vocal cues

## Controls

| Action | Keyboard | Controller | Mouse |
| --- | --- | --- | --- |
| Search | Type or F3 | Top face button | Click the search field |
| Finish search | Enter or Escape | Done or Back | Click a result or Close |
| Favourite in browser or setup | F2 | Press the right stick | Click the heart |
| Surprise me | F4 | Left face button in the grid | Click the die |
| Browse | Arrows, Page Up, Page Down | D-pad, stick, bumpers | Wheel or drag the scrollbar |
| Filters | Up to the toolbar, Right, Enter | Up to the toolbar, Right, Confirm | Click Filters |
| Pause or resume offline | Space | Menu | Click the video, then Resume |
| Back | Escape | Back | Right-click |

The table assumes the default confirm mapping. Follow the prompts if you
swap confirm and back. The desktop editor appends committed Unicode text
up to 256 UTF-8 bytes. Backspace removes a code point, Ctrl+Backspace a
word, Ctrl+A selects all and Ctrl+V pastes. Click the × to clear the text.
On a controller the left face button deletes and the top face button adds
a space while the keyboard is open.

Move up or down through Filters and use left or right to change a value.
Click the left or right half of a row to go backwards or forwards.
Show results returns to the grid. Back keeps the changes. Clear all filters
keeps the query and sort. Sort cycles through title and artist in both
directions, oldest and newest release, play and addition times, and length.
Surprise me shuffles just the matches and leaves the chosen song focused.

The library uses chart languages, year and genre. Duration uses the chart
duration header or the last note's end. The ranges split at 3, 4 and 5
minutes, with exactly 5 minutes in the 4–5 group. Recently added means the
last 30 days by local chart file modification time, including revisions.
Existing duplicate resolution gives the personal copy priority.
History comes from played.txt. Favourites live beside settings.bin in
favourites-default.txt. A versioned header precedes one stable song ID per
line. Named profiles use the same format with an ID suffix. See [Profiles and parties](PARTY.md). Missing songs
stay saved and count toward the total. A failed atomic write keeps the old set.

Settings → Singing → Vocal countdowns defaults to On. The cue follows the
lyrics clock, including the lyrics adjustment. Intros of at least four seconds
and gaps of at least eight seconds use the combined vocal parts. The final
three seconds count down. A known chart end or duration at least eight seconds
after the last note allows a vocals-complete message. Playback still finishes
at its existing cutoff, normally two seconds after the last active line.
Absolute B beat BPM markers change the shared beat conversion. Scores use
the same rules. Charts without tempo changes retain their fingerprint.

## Hardware checks

1. For PS5 run `make`, close the game, upload the contents of
   `dist/PPSA99361/` to `/data/homebrew/PPSA99361/` by FTP in binary mode
   and launch GoldenNote. For PS4 run `make ps4`, place the two modules from
   your own console as described in [PS4 setup](PS4.md), copy
   `dist/GoldenNote-PS4.pkg` to USB and install it with GoldHEN Package
   Installer. Launch GoldenNote. On both consoles put personal charts under
   `/data/GoldenNote/songs/` and use Settings → Songs → Rescan personal songs.
2. On PC run `build/pc/GoldenNote` or `dist/windows/GoldenNote/GoldenNote.exe`.
   Connect each available PlayStation, Xbox or Nintendo controller in turn.
   Move the stick, then the mouse, then type an accented title. Check the
   prompts change, the stationary pointer leaves focus alone and the game
   stays open when you type T, Q and Space. Try an international layout,
   Ctrl+A and paste. Check the window corners and black bars after resizing
   and F11 at 720p, 1080p, 1440p, 4K and ultrawide.
3. With each controller choose Sing. Press Triangle, Xbox Y or Nintendo X.
   Enter two letters and choose Done. Confirm a song, press R3 or RS,
   then go back. Check the text and filled heart. Quit normally, relaunch,
   select Filters → Favourites → Hearts only and Show results. Press Square,
   Xbox X or Nintendo Y repeatedly with several matches. Check focus changes
   without starting playback. Remove the last heart and check the empty state.
4. Unmute the DualSense, plug a headset into the DualShock 4 or connect a USB
   microphone on PC. Open Microphones, choose Add a microphone on PC, choose
   the device and assign Singer 1. Add a second source or use Add a phone and
   scan its QR code. Sing into each separately and verify only its meter rises.
   Choose Calibrate all, let the clicks finish with speakers audible and check
   both delays. On PC adjust a delay with the arrows and drag the value.
   Reopen Microphones after restart and check the delays.
5. Choose a duet with a long intro and an eight-second shared gap. Assign
   different parts. Check that the cue disappears when either singer enters,
   lyrics remain visible and scores advance normally. Pause during a gap,
   wait five seconds, resume and compare the countdown with the first note.
   Restart and check the intro repeats. Turn Vocal countdowns off, relaunch
   and repeat. Check Results → Change setup and Back to songs retain filters.
6. On two devices enter Online, create a room on one and join by code on
   the other. Pick the same duet, choose opposite parts, ready both and
   compare the cues against each device's first note. Open the online menu
   and check the room clock keeps advancing.
7. For failures record the platform, chart ID, input and media time. While
   PS5 is running retrieve `/mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log`
   by FTP. On PS4 retrieve `/data/GoldenNote.log` or the legacy log listed in
   [PS4 setup](PS4.md). On PC collect `yt.log` from the data directory.
   Remove personal information before sharing relevant lines.
