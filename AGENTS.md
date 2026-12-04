# Agent Development Guidelines (AGENTS.md)

Read `docs/SPEC.md` completely before writing or modifying code.

## Core Rules
1. **One Step, One Module**: Implement strictly one step/module at a time according to Section 4 of `docs/SPEC.md`. Do not jump ahead to UI code while headless layers (`net/`, `core/`, `ingest/`) have failing tests.
2. **Headless Testability First**: Keep every library under `libs/` (`libs/foundation`, `libs/core`, `libs/privacy`, `libs/net`, `libs/protocols`, `libs/layout`, `libs/js`, `libs/engine`, etc.) completely free of SDL3/ImGui headers. Every module must ship with `doctest` unit tests in `libs/<module>/tests/`.
3. **Verify Before Moving On**: Run `cmake --build` and `ctest --output-on-failure` after each change. Only proceed when all tests pass cleanly.
4. **Offline-Safe Tests**: Put HTML and Gophermap test inputs under `tests/fixtures/` so `ctest` passes without internet access. Mark any live-network smoke tests as opt-in.
5. **Windows-Friendly Dependencies**:
   - Use `curl` with `non-http` and `ssl` features in `vcpkg.json` (resolves to Windows Schannel automatically; never pull OpenSSL on Windows).
   - Pin `quickjs-ng` to `v0.18.0` or newer (never pre-0.16).
   - Do not add new third-party dependencies outside `docs/SPEC.md` without updating `docs/SPEC.md` first.
6. **Keep Changes Scoped**: Prefer small, reviewable commits/PRs mapped to individual steps in `docs/SPEC.md`.
7. **Git Branch Preservation Policy (Never Delete Branches)**:
   - Always create a dedicated branch per step/subtask (e.g., `step1/net-skeleton`, `step2/xanadu-core`, `step3/ingest`, `step4a/layout`, `step4b/ui-shell`, `step5/js-sandbox`, `step6/e2e-polish`), commit, and push it to `origin`.
   - When merging a completed branch into `main`, always use `git merge --no-ff` to preserve the merge commit history.
   - **Never delete** local or remote feature/step branches after merging; keep all branches intact as historical snapshots.
8. **Atomic Commits & Conventional Commits**:
   - Strictly follow **1 commit = 1 logical unit** (atomic commits). Do not bundle multiple unrelated modules or mix implementation with unrelated tests/config in a single commit.
   - Format every commit message as `<type>(<scope>): <summary>` (Conventional Commits):
     - Examples: `docs(plan): add detailed architecture plan`, `build(cmake): add presets and base CMakeLists`, `feat(net): implement URI parser and normalizer`, `feat(net): implement libcurl HTTPS/Gopher fetcher`, `test(net): add offline URI and fetcher unit tests`.
   - Each step branch must remain independently buildable and pass `ctest --output-on-failure` on its own (including incremental `CMakeLists.txt` updates for that step).
