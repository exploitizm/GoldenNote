GoldenNote for Windows 11
=========================

Installed copy: open GoldenNote from Start. Run Setup again to update.
Remove it in Settings > Apps > Installed apps. Songs and settings stay on disk.

Portable copy: double-click GoldenNote.exe. Keep the whole folder together
when moving or copying the game.

The first start
- "Windows protected your PC": the program isn't signed, so Windows doesn't know
  its maker. Click "More info", then "Run anyway". Do this only if the folder
  comes from somebody you trust.
- "Do you want to allow public and private networks to access this app?" appears
  the first time you use phones as microphones. Tick "Private networks", leave
  "Public networks" off, and allow it. If you said no, phones can't connect:
  open "Allow an app through Windows Firewall" in the Start menu and tick
  "Private" for GoldenNote there. The same question comes again when the folder
  has moved.

Songs
- The community catalogue downloads in the background on first launch.
  Use Settings > Songs to check for updates or turn automatic updates off.
  Turn Community catalogue off to hide downloaded songs and stop checks.
- Rescan personal songs refreshes local files without a network request.
- Recently added sorts by local chart time, including updates.
- Put UltraStar charts (.txt) into Documents\GoldenNote\songs, in folders if you
  like. The game makes this folder at the first start.
- Settings, scores and the YouTube sign-in are in %LOCALAPPDATA%\GoldenNote
  (paste that into the address bar of the Explorer). To remove the game, delete
  that folder and this one.
- Other folders: GoldenNote.exe --songs "D:\Karaoke" --data "D:\Karaoke data"

Keys
  Arrows        move             Enter         choose (Cross)
  Escape        back (Circle)    Space         pause (Options)
  T             Triangle         Q             Square
  Page Up/Down  L1 / R1          F11           full screen
Gamepads work too, also the DualSense, by cable or Bluetooth.

Singing
- The game listens to the microphone that is chosen in Windows (Settings,
  System, Sound, Input). If it hears nothing: Settings, Privacy & security,
  Microphone, "Let desktop apps access your microphone".
- Measure the delay once (Microphones, Calibrate), and again when you change
  speakers. Bluetooth speakers and headphones are late: a cable is
  better.
- Phones: open Microphones, press T (Triangle) and scan the code. Both must be
  in the same home network. The phone warns about the certificate, because the
  game makes its own; the code on the screen leads to your own PC.

If something goes wrong
- The game needs a graphics card with OpenGL 4.5 and its maker's newest driver.
- %LOCALAPPDATA%\GoldenNote\yt.log says what happened, also after a crash. It
  holds no passwords and no recordings.

Licences: the folder "licences". The game is free software under the GNU
General Public License, version 3 or later.
