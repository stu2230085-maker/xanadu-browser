# xanadu-browser

A lightweight, modular C++20 desktop browser unifying **WWW (`https://`)**, **Gopher (`gopher://`)**, **Gemini (`gemini://`)**, **RSS/Atom**, **`.onion` (Tor)**, and local **`xanadu://`** synthesis notes on top of a **Project Xanadu-inspired standoff document & zero-copy transclusion core**.

Built without Chromium, WebKit, Skia, Qt, V8, or ICU—powered by `libcurl`, `lexbor`, `sqlite3` (FTS5), `stb_image`, `QuickJS-ng` (`v0.18.0+`), and `SDL3 + Dear ImGui`.

## Modular Architecture (`libs/` + `apps/`)

All 14 core libraries under `libs/` are **100% headless** (zero `SDL3` / `Dear ImGui` headers) and follow strict upward DAG ranks enforced by `cmake/XanaduTargets.cmake`:

```text
xanadu-browser/
├── CMakeLists.txt          # Root CMake orchestrator (C++20 + Ninja)
├── cmake/
│   └── XanaduTargets.cmake # DAG-rank & headless UI-isolation target macros
├── vcpkg.json              # Native dependencies (curl[non-http,ssl], lexbor, sqlite3[fts5], sdl3)
├── AGENTS.md               # Workflow & atomic Conventional Commit rules
├── docs/
│   ├── SPEC.md             # Core architecture specification
│   ├── PLAN.md             # Step 1-6 detailed design
│   ├── ROADMAP.md          # Phase 2A-4 large-scale expansion roadmap
│   └── adr/                # Architecture Decision Records
├── libs/                   # 14 Headless C++20 libraries (strict DAG ranks)
│   ├── foundation/         # [Rank 10] Result<T,E>, UTF-8, Base64, SHA-256/HMAC, Config, EventBus
│   ├── core/               # [Rank 20] PieceTable, SpanRef, ImageSpanRef, Standoff, SQLite LinkStore & SchemaMigrator
│   ├── privacy/            # [Rank 25] Tor socks5h:// policy, Stream Isolation, SAFECOOKIE ControlPort, TrackerBlocker
│   ├── net/                # [Rank 30] libcurl HTTPS/Gopher/Gemini(TOFU)/file/xanadu transport & AsyncFetchPool
│   ├── search/             # [Rank 35] SQLite FTS5 trigram + short-CJK cross-protocol search (xanadu://search)
│   ├── media/              # [Rank 35] stb_image decoder, image-bomb guard & partitioned RAM LRU cache
│   ├── versioning/         # [Rank 35] Time-Travel snapshots & LIS + Jaccard paragraph Move/Modify diff engine
│   ├── graph/              # [Rank 35] Force-directed Knowledge Graph solver (xanadu://graph)
│   ├── protocols/          # [Rank 40] HTML5 (lexbor), Shift_JIS normalizer, Gopher, Gemtext, RSS 2.0 / Atom 1.0
│   ├── layout/             # [Rank 40] Headless box/inline flow, 2-pass <table>, mini-math boxes, SpanRectMap & Bridges
│   ├── js/                 # [Rank 45] Sandboxed QuickJS-ng v0.18.0+, generational DOM proxy, timer quantization
│   ├── ext/                # [Rank 50] Sandboxed QuickJS-ng ExtensionHost (hooks/commands) & VimNavigator ('f' hints)
│   ├── mcp/                # [Rank 55] Zero-dependency JSON-RPC 2.0 / MCP stdio server for AI agent integration
│   └── engine/             # [Rank 60] Workspace, Multi-Tab PaneModel, History, SessionStore, CommandBus, Async Tor
├── apps/
│   ├── desktop/            # Thin SDL3 + Dear ImGui multi-pane/multi-tab shell, Bezier ribbons & GraphCanvas
│   └── cli/                # Headless CLI (fetch, --tor, search, diff, graph, mcp)
└── tests/                  # Offline fixtures & mock SOCKS5 / Tor ControlPort test servers
```

## CLI Subcommands

```bash
# Fetch WWW / Gopher / Gemini / .onion via Tor socks5h://
xanadu-cli --tor socks5h://127.0.0.1:9050 --tor-only https://example.com

# Cross-protocol SQLite FTS5 search
xanadu-cli search xanadu_links.sqlite3 "トランスクルージョン"

# Time-Travel paragraph diff between latest 2 saved snapshots
xanadu-cli diff xanadu_links.sqlite3 https://example.org/article

# Knowledge Graph summary
xanadu-cli graph xanadu_links.sqlite3

# Start local stdio MCP server (NDJSON & Content-Length framing)
xanadu-cli mcp xanadu_links.sqlite3
```

## Completed Roadmap

- **Phase 1 (Steps 1–6)**: Headless `net`, Xanadu `PieceTable` / `LinkStore`, HTML5 & Gopher ingest, layout + Bezier transpointing ribbons, sandboxed `QuickJS-ng`, D&D transclusion & `Ctrl+K` Command Palette.
- **Phase 2A & 2B**: Modular `libs/` + `apps/` monorepo with DAG rank guards, `libs/engine`, and hardened Tor privacy (`socks5h://`, Fail-Closed, `IsolateSOCKSAuth`, `SAFECOOKIE` ControlPort / `NEWNYM`, flat-arena `TrackerBlocker`, JS timer quantization).
- **Phase 3A–3D**: SQLite FTS5 Japanese/English search, `gemini://` (pre-send TOFU) + RSS/Atom, `stb_image` rectangular image transclusion + `<table>` + mini-math, and Time-Travel paragraph Move/Modify Diff.
- **Phase 4A–4C**: `libs/graph` force-directed Knowledge Graph (`xanadu://graph`), `libs/ext` QuickJS-ng extension host & Vim `'f'` link hints, and `libs/mcp` local JSON-RPC 2.0 / MCP stdio bridge (`xanadu-cli mcp`).
