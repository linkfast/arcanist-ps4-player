# Arcanist Player for PS4

A homebrew music player for the PlayStation 4 (and the PS5 through its PS4 compatibility) that plays an
[Arcanist](https://github.com/linkfast) server's library, with LinkFast PRO'VIZ as its visualizer, drawn on the GPU.

Status (see [docs/feasibility.md](docs/feasibility.md)):
- Runs on a PS4 Pro with GoldHEN (firmware 11.00). Not yet confirmed there: downloads, StarTrack, and the fix for
  single-frame particle flickers. PS5 is untested.
- Built with the open-source OpenOrbis PS4 Toolchain in Docker into an fPKG (for consoles with GoldHEN) and a folder
  shadPS4 runs. No Sony SDK, library or shader compiler.
- The GPU is driven directly through GNM ([docs/gpu.md](docs/gpu.md)): our own command buffers and GCN shaders
  assembled by LLVM for the app's screens; **U4 EX in full and HighPulse** with PRO'VIZ's own programs, compiled ahead
  into GCN code by Mesa's RADV (built from source in Docker), at up to 1920×1080 and 60 fps
  ([shots](docs/shots/u4ex-full-gnm.png)).
- The screens are the Wii U player's (themselves the Vita's): finding Arcanist servers on the network or typing an
  address, signing in with a QR code and a code approved from a phone (or user and password, two-step by code), the
  library, the player (MP3/FLAC as they are, anything else converted to MP3 by the server), offline downloads, PRO'VIZ
  full screen listening to the music. Laid out in 960×544 and scaled onto the screen.
- Platform layer: HTTP over the system's sockets (`src/net.c`, http:// for now), `sceAudioOut` at 48 kHz, the
  DualShock 4 / DualSense through `scePad`, the system keyboard (`sceImeDialog`).

## Build

Needs Docker Desktop running. The first build makes the `arcanist-ps4-dev` image (`docker/Dockerfile`) and the
`arcanist-ps4-mesa` image (`docker/mesa`: Mesa 25.2.8's RADV from source, patched; a few minutes). It also needs
the `linkfast-proviz` repository: PRO'VIZ is one crate for every platform and is used, never copied. Until its `ps4`
branch is merged into `main`, build with that branch checked out (`PROVIZ_PATH` in `.env`): it holds fixes the
console needs.

What is particular to your computer goes in `.env` (not committed): copy `.env.example` and fill it in.

```powershell
./build.ps1          # build/pkg (the app as a folder) and build/IV0000-ARCP40001_00-ARCANISTPLAYER00.pkg
./build.ps1 -Clean
```

## Run

In shadPS4 (`SHADPS4` in `.env`; its data stays in its own `user` folder):

```powershell
./run-shadps4.ps1 -Seconds 30 -ShotEvery 5     # pictures of the window into build/shots
./tools/autotest.ps1 -Script tests/autotest/signin.txt
```

The app's log is `/data/arcanist/log.txt` (in shadPS4: `user\data\arcanist\log.txt`). For networking, shadPS4's
`Network.connected_to_network` must be on (`user\config.json`).

On a PS4 with GoldHEN: copy the `.pkg` to the console (GoldHEN's FTP, port 2121, into `/data/pkg`) or a USB stick, and
install it from Debug Settings → Package Installer.

## Controls

| | Pad |
|---|---|
| Move between fields and buttons | D-pad or left stick (held: repeats) |
| Use the focused item / back | ✕ / ○ |
| What the bottom bar says | the button shown (△, □, L1, R1…) |
| An album, playlist or StarTracks | R2 downloads it (or its Download button): playable without the server, from Downloads |
| PRO'VIZ full screen | as the Symbian player: ✕ play/pause, ←→ or L1/R1 songs, △ StarTrack, ○ back; □ U4 EX ↔ HighPulse, L2/R2 scenes, touch pad all scenes, OPTIONS statistics. The bar hides after 6 s |

## License

MIT (`LICENSE`). Third-party: cJSON (MIT), dr_libs (public domain), Nayuki's QR Code generator (MIT), stb (public
domain, from the toolchain), Inter (SIL OFL 1.1, `third_party/fonts`).
