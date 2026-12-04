# xanadu-browser

A lightweight C++20 browser for **WWW (HTTPS)** and **Gopher** built on a **Project Xanadu-inspired standoff document & transclusion core**, powered by **QuickJS-ng** and **SDL3 + Dear ImGui**.

Instead of treating pages as isolated, copy-pasted HTML trees, `xanadu-browser` normalizes both modern web documents and Gopher resources into a single standoff text/span model—enabling **live transclusion**, **local bidirectional backlinks**, and **side-by-side transpointing bridge lines**.

## Architecture Overview

```text
xanadu-browser/
├── CMakeLists.txt          # Root CMake orchestrator (C++20 + Ninja)
├── cmake/
│   └── XanaduTargets.cmake # DAG-rank & headless UI-isolation target macros
├── vcpkg.json              # Native dependencies (curl, lexbor, sqlite3, sdl3)
├── AGENTS.md               # Workflow & atomic Conventional Commit rules
├── docs/
│   ├── SPEC.md             # Core architecture specification
│   ├── PLAN.md             # Step 1-6 detailed design
│   ├── ROADMAP.md          # Phase 2A-4 large-scale expansion roadmap
│   └── adr/                # Architecture Decision Records
├── libs/                   # 100% Headless C++20 libraries (zero SDL3/ImGui)
│   ├── foundation/         # Result<T,E>, UTF-8, SHA-256/HMAC, Config, EventBus
│   ├── core/               # PieceTable, SpanRef, StandoffAnnotation, SQLite LinkStore
│   ├── net/                # libcurl HTTPS/Gopher/file/xanadu transport & AsyncFetchPool
│   ├── protocols/          # HTML5 (lexbor), Shift_JIS normalizer & Gopher (RFC 1436)
│   ├── layout/             # Headless block/inline layout, SpanRectMap & BridgeGeometry
│   ├── js/                 # Sandboxed QuickJS-ng (v0.18.0+) + generational DOM proxy
│   └── engine/             # Workspace, Multi-Tab PaneModel, History, SessionStore, CommandBus
├── apps/
│   ├── desktop/            # Thin SDL3 + Dear ImGui multi-pane/multi-tab shell
│   └── cli/                # Headless CLI fetch runner
└── tests/fixtures/         # Shared offline HTML, Gophermap, and Shift_JIS fixtures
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
