# xanadu-browser Technical Specification

## 1. Product Goal & Scope

Build a **fast, lightweight C++20 desktop browser** (Windows primary, Linux CI compatible) tailored for deep reading, research, and cross-referencing across **WWW (`https://`)** and **Gopher (`gopher://`)**, unified internally under a **Xanadu-inspired standoff document model**.

### Explicit Non-Goals
- Full Chromium/WebKit compatibility (heavy SPAs, WebGL games, YouTube, complex CSS Grid/animations are out of scope).
- Heavy JIT JavaScript runtimes (V8/SpiderMonkey). We deliberately use `QuickJS-ng` for minimal binary size, fast startup, and strict sandboxing.
- Heavy rendering stacks that require multi-gigabyte local builds (e.g., Skia, OpenSSL on Windows).

### Target Experience
- Open Wikipedia, technical documentation, blogs, and Gopherholes instantaneously.
- Display 2-3 panes side by side with **visible transpointing Bezier ribbons** connecting linked or transcluded spans across panes.
- Drag text from any web or Gopher pane into a local `xanadu://` synthesis document to create a **live transclusion** (reference, not copy-paste) automatically indexed in the local bidirectional link graph.

---

## 2. Architecture (Headless-First 6 Layers)

Layers 1 through 5 **must have zero dependency on SDL3 or Dear ImGui** so that 80%+ of the browser can be verified via headless `ctest` unit tests.

```text
[6. ui/]      SDL3 + Dear ImGui (Omnibar, Multi-pane canvas, ImDrawList bridge ribbons, Inspector)
    |
[5. layout/]  Headless block/inline text flow + exact screen rect mapping per SpanRef
    |
[4. js/]      Sandboxed QuickJS-ng (v0.18.0+) + thin DOM Proxy over Xanadu + window.xanadu
    |
[3. ingest/]  HTML5/minimal-CSS (lexbor) + Gophermap (RFC 1436) -> XanaduDocument
    |
[2. core/]    PieceTable, SpanRef, StandoffAnnotation, SQLite bidirectional LinkStore
    |
[1. net/]     libcurl (HTTPS, HTTP, GOPHER, GOPHERS) + local file:// & xanadu://
```

### Layer Details

#### Layer 1: `src/net/`
- Uses `libcurl` built with `non-http` and platform-native `ssl` (Schannel on Windows, OpenSSL on Linux).
- Supports schemes: `https://`, `http://`, `gopher://`, `gophers://`, `file://`, `xanadu://`.
- Enforces response size caps, connection timeouts, and clean UTF-8/MIME detection.

#### Layer 2: `src/core/` (The Xanadu Core)
- **`DocumentId`**: Stable identifier mapping canonical URI + snapshot hash.
- **`SpanRef`**: `{ doc_id, byte_offset, byte_length }` addressing an exact UTF-8 slice of any immutable source buffer.
- **`PieceTable`**: Represents a logical document as an ordered sequence of `SpanRef` pieces pointing to either immutable original buffers (remote web/Gopher snapshots) or append-only local edit buffers. Enables O(1) slice transclusion without copying text.
- **`StandoffAnnotation`**: Decoupled formatting/semantic ranges `{ start, end, kind, attributes }` (headings, links, emphasis, code blocks, user highlights, element IDs/classes). Never mutates raw text streams.
- **`LinkStore` (SQLite3)**: Local persistent database storing directed links `(source_span -> target_span, link_type, created_at)` with indexes on both endpoints for instant **backlink queries**.

#### Layer 3: `src/ingest/`
- **HTML Ingest (`lexbor`)**: Parses real-world HTML5 safely, extracts clean UTF-8 text into the original buffer, records structural tags (`h1`-`h6`, `p`, `a`, `code`, `pre`, `ul/li`, `blockquote`, `id`/`class`) as `StandoffAnnotation`s, and registers outbound `<a href>` links.
- **Gopher Ingest (RFC 1436)**: Parses tab-delimited `gophermap` lines (`<type><display>\t<selector>\t<host>\t<port>`) into the exact same `XanaduDocument` representation (type `i` as info text, `0`/`1`/`h` as typed link annotations).

#### Layer 4: `src/js/`
- Embeds `quickjs-ng` (`v0.18.0` or newer; avoids pre-0.16 integer overflow CVEs).
- **Mandatory Sandbox**:
  - Memory limit: default `32 MB` per context (`JS_SetMemoryLimit`).
  - Execution timeout: interrupt handler (`JS_SetInterruptHandler`) aborting scripts exceeding `500 ms` per turn.
  - Zero access to OS filesystem, sockets, or process APIs.
- **Minimal DOM Proxy**: Thin C++ bindings exposing `console.log`, `document.getElementById`, `document.querySelector`, `textContent`, `setAttribute`, and basic `addEventListener`, backed directly by `XanaduDocument` + `StandoffAnnotation` mutations.
- **Native Extension API (`window.xanadu`)**: Exposes `getBacklinks()`, `transclude(spanRef)`, and `annotate(start, end, tag)` for user scripts.

#### Layer 5: `src/layout/`
- Pure C++ box model (vertical block flow + inline line wrapping with pluggable text-measurement callback so tests run without GPU/fonts).
- Outputs a flat `DisplayList` of positioned text runs, borders, and a **`SpanRectMap`** mapping `(doc_id, offset..end)` to viewport rectangles (used by Layer 6 to draw bridge lines).

#### Layer 6: `src/ui/`
- `SDL3` window + `Dear ImGui` docking/multi-pane interface.
- **Omnibar**: Unified input for `https://`, `gopher://`, `xanadu://` with protocol color badge (HTTPS = mint, Gopher = amber, Xanadu = cyan).
- **Transpointing Canvas**: 2-3 split panes. Uses `ImGui::GetForegroundDrawList()` to render translucent Bezier ribbons connecting related spans visible in adjacent panes, updating smoothly on scroll and highlighting spans on hover.
- **Drag-and-Drop Transclusion**: Dragging a text selection from one pane into an editable `xanadu://` pane inserts a live `PieceTable` reference and persists the link in `LinkStore`.
- **Right Inspector (Collapsible)**: Backlinks list, annotation layer toggles (Original / Reader / User Notes), and span inspector.
- **Status Bar**: Active span coordinates (`doc#id [start..end]`), protocol, and QuickJS-ng heap/execution stats.
- **Command Palette (`Ctrl+K`)**: Fast keyboard navigation, pane splitting, and backlink jump.

---

## 3. Coding Conventions & Tooling

- **Standard**: C++20 (`/std:c++20` on MSVC, `-std=c++20` on GCC/Clang).
- **Build System**: CMake 3.25+ with Ninja generator and `vcpkg` manifest mode.
- **Testing**: `doctest` via `FetchContent`. All network/parser tests must use deterministic local fixtures under `tests/fixtures/` so `ctest` passes completely offline.
- **Warnings**: Treat compiler warnings seriously; avoid raw owning pointers (prefer value semantics, `std::unique_ptr`, `std::span`, `std::string_view`).
- **UTF-8 Everywhere**: All internal text buffers and offsets are UTF-8 byte offsets (with helper utilities for grapheme/codepoint boundaries).

---

## 4. Phased Implementation Plan & Acceptance Criteria

### Step 1: Project Skeleton & Headless Network Layer (`src/net/`)
- **Deliverables**: `CMakeLists.txt`, `vcpkg.json`, `src/net/fetcher.{hpp,cpp}`, `tests/test_net.cpp`, minimal CLI test runner.
- **Done when**:
  - Clean CMake + vcpkg build succeeds on Windows (MSVC + Ninja) and Linux.
  - Unit tests validate URL parsing (`https`, `gopher`, `file`, `xanadu`), `file://` fixture loading, and optional live smoke tests for HTTPS and Gopher.

### Step 2: Xanadu Core & SQLite Link Graph (`src/core/`)
- **Deliverables**: `span.hpp`, `piece_table.{hpp,cpp}`, `annotation.hpp`, `document.{hpp,cpp}`, `link_store.{hpp,cpp}`, `tests/test_core.cpp`.
- **Done when**:
  - Transcluding a slice from Document A into Document B works without copying source buffers.
  - Edits to a document preserve/adjust standoff annotation offsets accurately.
  - `LinkStore` persists links in SQLite (in-memory for tests, file-backed in app) and returns accurate forward links and backlinks.

### Step 3: Unified WWW & Gopher Ingest (`src/ingest/`)
- **Deliverables**: `html_ingest.{hpp,cpp}` (`lexbor`), `gopher_ingest.{hpp,cpp}`, `tests/fixtures/*.html`, `tests/fixtures/*.gophermap`, `tests/test_ingest.cpp`.
- **Done when**:
  - Both HTML5 snapshots and Gopher menus convert into `XanaduDocument` with extracted text, standoff annotations, and outbound link records.
  - Malformed HTML does not crash or leak memory.

### Step 4: Headless Layout + SDL3/ImGui Shell & Transpointing Ribbons (`src/layout/`, `src/ui/`)
- **Deliverables**: `layout_engine.{hpp,cpp}`, `tests/test_layout.cpp`, SDL3 + ImGui app shell with Japanese font loading (Noto Sans JP fallback to Windows system fonts like Meiryo/Yu Gothic UI), 2-pane split view, and Bezier bridge lines.
- **Done when**:
  - Layout unit tests verify wrapping and `SpanRectMap` coordinates headlessly.
  - Launching the executable renders two documents side by side with live scroll-tracking Bezier ribbons connecting linked spans.

### Step 5: QuickJS-ng Sandbox & Minimal DOM Proxy (`src/js/`)
- **Deliverables**: `js_runtime.{hpp,cpp}`, `dom_proxy.{hpp,cpp}`, `xanadu_api.{hpp,cpp}`, `tests/test_js.cpp`.
- **Done when**:
  - Infinite loop test (`while(true){}`) terminates cleanly via interrupt handler within timeout.
  - Memory bomb test fails cleanly via memory limit without crashing host process.
  - `document.getElementById`, `querySelector`, `textContent`, and `window.xanadu.getBacklinks()` work in headless tests and trigger UI re-layout.

### Step 6: End-to-End Xanadu Workflow Polish
- **Deliverables**: Drag-and-drop transclusion UI, `xanadu://` local note persistence, Backlinks inspector panel, layer visibility toggles, `Ctrl+K` command palette.
- **Done when**:
  - A user can open an HTTPS page in Pane 1 and a Gopher document in Pane 2, drag passages from both into a `xanadu://` note, restart the browser, and see the transclusions and glowing bridge ribbons restored intact.

---

## 5. Phase 2–3 Approved Dependency & Architecture Addendum
- **Modular Monorepo (`libs/` + `apps/`)**: See `docs/ROADMAP.md` and `docs/adr/0001-phase2-monorepo-and-tor.md`.
- **SQLite FTS5 (`sqlite3[fts5]`)**: Enable the built-in `fts5` feature on the existing `sqlite3` dependency in `vcpkg.json` for `libs/search`.
- **Single-Header `stb_image.h` (`nothings/stb`)**: Authorized as the sole external header addition for `libs/media` (PNG/JPEG/GIF/BMP decoding with `STBI_NO_STDIO` and strict image-bomb dimension/byte limits; see `docs/adr/0002-phase3-search-protocols-media-diff.md`).

