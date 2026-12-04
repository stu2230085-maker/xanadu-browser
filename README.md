# xanadu-browser

A lightweight C++20 browser for **WWW (HTTPS)** and **Gopher** built on a **Project Xanadu-inspired standoff document & transclusion core**, powered by **QuickJS-ng** and **SDL3 + Dear ImGui**.

Instead of treating pages as isolated, copy-pasted HTML trees, `xanadu-browser` normalizes both modern web documents and Gopher resources into a single standoff text/span model—enabling **live transclusion**, **local bidirectional backlinks**, and **side-by-side transpointing bridge lines**.

## Architecture Overview

```text
xanadu-browser/
├── CMakeLists.txt      # CMake + Ninja build (C++20)
├── vcpkg.json          # Native dependencies (curl, lexbor, sqlite3, sdl3)
├── AGENTS.md           # Workflow rules for autonomous coding agents (Antigravity, etc.)
├── docs/
│   └── SPEC.md         # Full architecture specification & Step 1-6 acceptance criteria
├── src/
│   ├── net/            # Layer 1: HTTPS / Gopher / file / xanadu:// fetcher
│   ├── core/           # Layer 2: Xanadu core (PieceTable, SpanRef, Standoff, SQLite LinkStore)
│   ├── ingest/         # Layer 3: HTML5 (lexbor) & Gophermap -> XanaduDocument normalizer
│   ├── js/             # Layer 4: Sandboxed QuickJS-ng (v0.18.0+) + minimal DOM proxy & window.xanadu
│   ├── layout/         # Layer 5: Headless block/inline box layout & span rect tracker
│   └── ui/             # Layer 6: SDL3 + Dear ImGui multi-pane workspace & transpointing ribbons
└── tests/              # doctest unit tests & offline fixtures
```

## Key Dependencies

| Component | Library | Source |
|---|---|---|
| Network (HTTPS + Gopher) | `libcurl` (`non-http`, `ssl` -> Schannel on Windows) | vcpkg |
| HTML5 / CSS Parsing | `lexbor` | vcpkg |
| Link Graph & Storage | `sqlite3` | vcpkg |
| JS Engine | `quickjs-ng` (`v0.18.0+`) | CMake FetchContent |
| Windowing & UI | `SDL3` + `Dear ImGui` | vcpkg + FetchContent |
| Testing | `doctest` | CMake FetchContent |

## Development Roadmap

See [`docs/SPEC.md`](docs/SPEC.md) for detailed module boundaries and acceptance criteria:

1. **Step 1**: CMake/vcpkg skeleton + headless `net/` (HTTPS & Gopher)
2. **Step 2**: `core/` Xanadu PieceTable, Span addressing & SQLite bidirectional LinkStore
3. **Step 3**: `ingest/` HTML5 (`lexbor`) & Gophermap unified converter
4. **Step 4**: `layout/` + `ui/` SDL3/ImGui 2-pane viewer & live Bezier bridge lines
5. **Step 5**: `js/` Sandboxed QuickJS-ng + minimal DOM proxy + `window.xanadu`
6. **Step 6**: Drag-and-drop transclusion, `xanadu://` synthesis notes, Backlinks inspector & `Ctrl+K` command palette
