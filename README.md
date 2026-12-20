# Retreat-Engine-3D

The 3D game engine of the Retreat ecosystem, responsible for rendering, the game loop, networking, and other fundamental runtime systems.

It supports integrating gameplay modules from [Retreat-Modules](https://github.com/RetreatSoftware/Retreat-Modules).

## Technical direction

- C++23 (`engine/`), own renderer on Dawn (WebGPU, WebGL2 fallback), own physics, WebRTC networking.
- Browser-first: games compile to WebAssembly (Emscripten) and run in the player's browser with no download. The same engine builds natively, for example for authoritative game servers.
- Details, rules and decisions: [CLAUDE.md](CLAUDE.md).

## Build and test

```bash
node scripts/cpp/cpp.mjs build native-debug
node scripts/cpp/cpp.mjs test native-debug
node scripts/verify/all.mjs --fast
```

## Run the sandbox

```bash
engine/build/native-debug/sandbox/retreat_sandbox --headless --commands scripts/verify/cpp_snapshot.cmds
```

A command script (one command per tick) exits with code 0 if every line passed; `snapshot` writes `target/snapshots/cpp/<name>.png`.

## Browser

```bash
node scripts/web/build_web.mjs --cpp web-dev
node scripts/web/run_in_browser.mjs scripts/verify/cpp_snapshot.cmds --web-dir target/web_cpp
```

Third-party assets and their licenses are listed in [sandbox/assets/CREDITS.md](sandbox/assets/CREDITS.md).

## Part of the Retreat ecosystem

- [Retreat-CoreSDK](https://github.com/RetreatSoftware/Retreat-CoreSDK) — shared SDK
- [Retreat-Website](https://github.com/RetreatSoftware/Retreat-Website) — web platform
- [Retreat-Forge](https://github.com/RetreatSoftware/Retreat-Forge) — game creation tool
- [Retreat-Modules](https://github.com/RetreatSoftware/Retreat-Modules) — pluggable gameplay systems
