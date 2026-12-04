# xanadu-browser Large-Scale Expansion Roadmap (Phase 2A – Phase 4)

## 1. Core Architectural Philosophy: "Lightweight by Design, Modular at Scale"

`xanadu-browser` scales in **capability and architectural depth** without sacrificing its lightweight C++20 runtime footprint.

### Hard Constraints (Lightweight Budget)
- **No heavy runtimes or engines**: Chromium/Blink, WebKit, Skia, Qt, V8, ICU, and Boost remain strictly forbidden.
- **Near-zero new third-party dependencies**: Reuse existing dependencies (`libcurl`, `lexbor`, `sqlite3`, `SDL3`, `Dear ImGui`, `QuickJS-ng`) wherever possible. The only planned external addition across Phases 2–4 is single-header `stb_image.h` (for `libs/media`).
- **Headless-first modular isolation**: Every library under `libs/` must remain free of `SDL3` and `Dear ImGui` headers, own its own `include/`, `src/`, `tests/`, and `CMakeLists.txt`, and verify its contracts through deterministic offline `ctest` suites.
- **No acyclic violations**: Dependencies flow strictly upward via namespaced CMake targets (`Xanadu::<module>`), enforced by `cmake/XanaduTargets.cmake`.

---

## 2. Target Large-Scale Monorepo Layout (`libs/` + `apps/`)

Transition away from a single flat `src/` directory into independently testable, composable C++20 libraries:

```text
xanadu-browser/
├── CMakeLists.txt                # Root orchestrator
├── cmake/
│   └── XanaduTargets.cmake       # xanadu_add_library() / xanadu_add_test() macros & warning flags
├── libs/
│   ├── foundation/               # Result<T,E>, UTF-8, Config, Logger, EventBus (zero internal deps)
│   ├── core/                     # Xanadu core: PieceTable, SpanRef, Standoff, SQLite LinkStore
│   ├── versioning/               # Time-travel snapshots & cross-version paragraph diff spans
│   ├── search/                   # SQLite FTS5 full-text index & query engine (trigram + CJK short fallback)
│   ├── privacy/                  # Tor proxy policy, Stream Isolation, ControlPort, tracker filter, fingerprint guard
│   ├── net/                      # libcurl transport, socks5h routing, Fail-Closed enforcement, AsyncFetchPool
│   ├── protocols/                # HTML5 (lexbor), Gopher (RFC 1436), Gemini (TOFU), RSS/Atom -> XanaduDocument
│   ├── media/                    # stb_image lightweight decoding, LRU cache, rectangular image transclusion
│   ├── layout/                   # Box/inline flow, HTML <table>, mini-math (TeX/MathML), SpanRectMap, BridgeGeometry
│   ├── js/                       # Sandboxed QuickJS-ng v0.18.0+, generational DOM proxy, window.xanadu
│   ├── ext/                      # QuickJS-ng extension host (hooks) & Vim-style keyboard navigation engine
│   ├── graph/                    # Force-directed knowledge graph physics & clustering (xanadu://graph)
│   ├── mcp/                      # Local JSON-RPC / MCP server exposing clean spans, links & transclusions to AI agents
│   └── engine/                   # Headless browser orchestrator: Workspace, Multi-Tab, History, Session, Commands
├── apps/
│   ├── desktop/                  # Thin SDL3 + Dear ImGui presentation & input shell
│   └── cli/                      # Headless fetch, FTS5 search, and MCP bridge runner
├── docs/
│   ├── SPEC.md
│   ├── PLAN.md
│   ├── ROADMAP.md
│   └── adr/                      # Architecture Decision Records
└── tests/fixtures/               # Shared offline fixtures (HTML, Gophermap, Gemtext, RSS, Shift_JIS, mock Tor responses)
```

### Module Dependency Direction (DAG)

```text
apps/desktop, apps/cli
  └── libs/engine
        ├── libs/layout, libs/graph, libs/ext, libs/mcp, libs/media, libs/search, libs/versioning
        ├── libs/js
        ├── libs/protocols
        │     └── libs/net
        │           └── libs/privacy
        └── libs/core
              └── libs/foundation
```

---

## 3. Phase 2A: Modular Monorepo Refactor & `libs/engine`

**Branch**: `phase2a/modular-monorepo` (atomic Conventional Commits per module migration; preserve branch after `--no-ff` merge)

### Scope
1. Introduce `cmake/XanaduTargets.cmake` with uniform C++20 flags, MSVC `/utf-8`, namespaced `Xanadu::*` static libraries, and per-module `tests/` registration.
2. Migrate existing Step 1–6 code from flat `src/` into:
   - `libs/foundation` (`result.hpp`, `utf8.{hpp,cpp}`, `event_bus.hpp`, `config.{hpp,cpp}`)
   - `libs/core`, `libs/net`, `libs/protocols` (former `ingest/`), `libs/layout`, `libs/js`
   - `apps/desktop` (former `ui/` + `main.cpp`) and `apps/cli` (former `cli_fetch_main.cpp`)
3. Extract orchestration logic out of `app.cpp` into **`libs/engine`**:
   - `Workspace`, `TabManager` (multi-tab per pane), `NavigationHistory`, `CommandBus`, and SQLite-backed `SessionStore` (restore open tabs, panes, and active `xanadu://` notes on restart).
   - Keep `apps/desktop` strictly as a thin ImGui view + input adapter over `libs/engine`.

### Gate Criteria (DoD)
- All existing 6 test suites pass without regression under the new `libs/` layout, plus new `test_foundation` and `test_engine` headless tests.
- Zero `SDL3` or `ImGui` headers anywhere inside `libs/`.

---

## 4. Phase 2B: `libs/privacy` & Hardened Tor Proxy Integration (Priority Focus)

**Branch**: `phase2b/tor-privacy`

Because `xanadu-browser` has no WebRTC, no Canvas/WebGL fingerprinting surface, and no sprawling third-party cookie jar, it can enforce strict Tor privacy invariants directly at the C++ transport and JS sandbox layers.

### Technical Requirements
1. **Strict `socks5h://` Resolution (Zero DNS Leaks)**:
   - Route Tor traffic exclusively via `socks5h://` (`CURLOPT_PROXY`) so hostname resolution—including `.onion` addresses—occurs strictly inside the Tor network. Plain `socks5://` is rejected at the type/validator level.
2. **Fail-Closed Policy & Routing Matrix**:
   - Routing modes: `Direct`, `TorOnly` (global Tor), `AutoOnion` (`.onion` always Tor, clearnet configurable), and per-domain overrides.
   - **Fail-Closed guarantee**: When a request requires Tor (`.onion`, `TorOnly`, or domain rule) and the Tor proxy is unreachable or misconfigured, `libs/net` **must fail immediately** (`NetErrorKind::TorProxyUnavailable`) and never fall back to clearnet.
   - Block cross-boundary redirects (`clearnet <-> .onion`) and strip `Referer` across origins and protocol boundaries.
3. **Per-Tab / First-Party Stream Isolation (`IsolateSOCKSAuth`)**:
   - Generate deterministic per-isolation-key credentials (`pane_<id>_<first_party_host>:<ephemeral_nonce>`) passed via `CURLOPT_PROXYUSERPWD`, instructing Tor's SOCKS5 listener to allocate separate circuits per tab/site so requests cannot be correlated via shared exit nodes.
4. **Tor ControlPort Client (Port 9051 / Configurable)**:
   - Implement a lightweight pure-socket ControlPort protocol client in `libs/privacy` supporting `PROTOCOLINFO`, `SAFECOOKIE` / `HASHEDPASSWORD` authentication, `SIGNAL NEWNYM` (one-click "New Tor Circuit" with rate-limit handling), `GETINFO status/bootstrap-phase`, and `GETINFO circuit-status`.
   - Optional external `tor` process supervisor (user supplies path to Tor Expert Bundle binary; browser starts/stops cleanly without bloating the browser binary itself).
5. **Lightweight Tracker & Ad Host Filter**:
   - Compact memory-mapped / sorted reverse-domain suffix matcher (supports standard hosts-list / domain rules) evaluated in `libs/privacy` before `libcurl` opens any connection.
6. **Fingerprint & Header Normalization**:
   - Uniform minimal `User-Agent`, standardized `Accept-Language`, and no persistent cross-site cookies in Tor mode.
   - In `libs/js` (QuickJS-ng): quantize high-resolution timers (`Date.now()` / `performance.now()`) when Tor/Privacy Hardening mode is active to mitigate timing-based fingerprinting.
7. **UI Integration (`apps/desktop`)**:
   - `.onion` Omnibar badge (violet), live Tor status indicator in status bar (bootstrap %, active circuit/isolation key, fail-closed lock icon), and one-click `New Circuit (NEWNYM)` action in toolbar & `Ctrl+K` palette.

### Gate Criteria (DoD)
- Offline unit tests (`test_privacy`, `test_net`) using a local loopback mock SOCKS5/ControlPort server verify:
  - `socks5h://` enforcement and `.onion` Fail-Closed blocking when proxy is down.
  - Distinct SOCKS5 auth credentials across two tabs/origins (Stream Isolation).
  - `SAFECOOKIE` handshake + `SIGNAL NEWNYM` + `GETINFO` parsing against mock ControlPort.
  - Cross-boundary redirect blocking (`https://example.com -> http://...onion` rejected) and tracker URL blocking.
  - Opt-in live Tor smoke test (`XANADU_RUN_TOR_TESTS=1`).

---

## 5. Phase 3: Search, Extended Protocols, Media & Time-Travel Diff

Implement each library on its own dedicated branch (`phase3a/search-fts5`, `phase3b/protocols-gemini-rss`, `phase3c/media-table-math`, `phase3d/versioning-diff`):

1. **`libs/search` (SQLite FTS5 Cross-Protocol Search — `xanadu://search`)**:
   - Index all ingested WWW, Gopher, `.onion` (opt-out toggle for ephemeral Tor sessions!), and `xanadu://` notes into SQLite FTS5 (`tokenize='trigram'`) with a short-query (< 3 chars CJK) fallback, returning exact matched `SpanRef`s for instant jump & highlight.
2. **`libs/protocols` (`gemini://` + RSS/Atom)**:
   - Native Gemini protocol client over TLS (with SQLite-persisted TOFU certificate pinning & mismatch warnings) + Gemtext -> `XanaduDocument` converter.
   - RSS 2.0 / Atom feed parser converting feeds into navigable `XanaduDocument` streams.
3. **`libs/media` & `libs/layout` (Images, Tables, Mini-Math)**:
   - `stb_image.h` PNG/JPEG decoding with bounded LRU texture cache (respects Tor proxy & tracker filter before fetching!).
   - **Rectangular Image Transclusion**: Address `{ doc_id, image_id, x, y, w, h }` as a visual span so figures/diagrams can be transcluded into `xanadu://` notes with live bridge ribbons.
   - HTML `<table>` layout and lightweight TeX/MathML box renderer (fractions, sub/superscripts, Greek letters, summation/integral glyphs).
4. **`libs/versioning` (Xanadu Time-Travel Diff)**:
   - Retain historical snapshots per URI; compute paragraph/span diffs between two timestamps and display them side by side with transpointing ribbons tracing moved and edited passages.

---

## 6. Phase 4: Spatial Graph, Extension Host & Local AI/MCP Bridge

Implement each library on its own dedicated branch (`phase4a/knowledge-graph`, `phase4b/extensions-vim`, `phase4c/mcp-bridge`):

1. **`libs/graph` (`xanadu://graph`)**:
   - Headless force-directed layout solver (Barnes-Hut or bounded iteration) visualizing the bidirectional link & transclusion graph across WWW, Gopher, Gemini, `.onion`, and `xanadu://` notes; clicking any node opens it directly in a pane.
2. **`libs/ext` (QuickJS-ng Plugin System & Vim Navigation)**:
   - Sandboxed user extensions hooking `onBeforeFetch`, `onIngest`, and `onCommand` (adding custom `Ctrl+K` actions).
   - Keyboard-first Vim navigation layer (`j`/`k` scroll, `gg`/`G`, `f` link hint overlay, pane focus switching).
3. **`libs/mcp` (Local JSON-RPC / MCP Server)**:
   - Optional localhost-only (or stdio via `apps/cli`) MCP server exposing `get_active_document_spans`, `search_fts5`, `get_backlinks`, and `create_transclusion_note`—letting AI coding/research agents read structured UTF-8 spans without brittle HTML scraping and generate verifiable `xanadu://` synthesis notes wired back to original sources via glowing bridge ribbons.

---

## 7. Git Workflow Reminder

Follow `AGENTS.md` strictly across all phases:
- One dedicated branch per phase/module; **never delete merged branches**.
- Atomic Conventional Commits (`refactor(build): ...`, `feat(privacy): ...`, `test(privacy): ...`)—never bundle unrelated modules into one giant commit.
- Every branch must build and pass `ctest --output-on-failure` cleanly on its own before merging into `main` with `--no-ff`.
