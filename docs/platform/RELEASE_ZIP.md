# The app folder and the release ZIP

Every build creates and validates `dist/<TITLE_ID>/`, the complete title
folder. The default build also archives it as a ZIP:

```bash
make app
```

On Windows, `./build.ps1` runs the same build through WSL.

Every CI build keeps a `.zip` with that folder's contents, the matching source
archive and their `SHA256SUMS`. A tagged GitHub Release has them too, beside the
packages for PS5, PS4, Windows and Linux. The ZIP has no
folder of its own inside: extract it into a folder named `<TITLE_ID>` and
upload that folder to `/data/homebrew`; see
[Deployment](DEPLOYMENT.md).

No filesystem image is built. The `.ffpkg` (UFS2) and `.ffpfsc` (compressed)
images of earlier versions are gone, with `make ffpkg`, `make ffpfsc`,
`make packages` and the `DEPLOY_FORMAT` variable. If an old
`<TITLE_ID>.ffpkg` or `<TITLE_ID>.ffpfsc` is still in `/data/homebrew`, delete
it before installing the folder (`make undeploy` removes it together with
the folder): a folder and an image with the same title ID must not both be in
the loader's scan paths.

## Experimental native PS5 debug package

On Linux or WSL with the normal PS5 dependencies installed, add CMake 3.20+,
a C++20 host compiler and zlib development headers. From the repository root run

```bash
make ps5-fpkg-deps
make ps5-fpkg
```

The first command builds the pinned [Alembic CLI](https://github.com/fthdgn-gh/Alembic)
and downloads its hash-checked homebrew packaging inputs into
`build/ps5-fpkg/`. Repeat it after `make clean`. The second builds the usual
folder and ZIP, then writes `dist/GoldenNote-PS5.pkg` only after checking
the digests, outer filesystem integrity and every original file against an
extracted copy. A failed build leaves any previous package in place.
The extra files are icon, keystone, licence, version and PlayGo metadata.
CI builds it the same way for a release and for a run started by hand, not for
a pull request.

### Console check (pending)

1. Record firmware and [kstuff-ng](https://github.com/EchoStretch/kstuff-ng)
   version. Close GoldenNote and keep any ShadowMount+ copy of `PPSA99361`
   unmounted and outside its scan paths. Both builds share the same ID.
2. Copy `GoldenNote-PS5.pkg` to the root of a USB drive. With the console's
   package installer available and kstuff-ng reporting FPKG readiness,
   select the package in Package Installer and wait for installation to finish.
3. Select GoldenNote on the home screen and press Cross. Check that the
   song browser opens, start a song, and check video, audio and controller
   microphone scoring. Close and relaunch the app to check saved settings.
4. On failure, capture the installer or launch error code and the relevant
   console kernel log from launch through exit. Include firmware, kstuff-ng
   version and the package SHA-256 printed by the build. Redact personal data.
