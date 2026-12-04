# Phase 3 (3A–3D) 詳細アーキテクチャ設計および実装計画

## Goal Description

Phase 2A（モノレポ再編・DAG ランク強制）および Phase 2B（`libs/privacy` & ゼロリーク Tor プロキシ統合）の上に、**Phase 3（3A〜3D）** の 4 つの独立ブランチを構築する。軽量性（Chromium/WebKit/OpenSSL on Windows/ICU/Boost 禁止、ヘッドレス `libs/` の SDL3/ImGui 完全隔離）と Phase 2B の Tor プライバシー不変条件を 100% 維持したまま、以下を実現する：

1. **`phase3a/search-fts5` (`libs/search`)**: 日本語対応 SQLite FTS5 横断検索（`trigram` + 1〜2文字フォールバック）と `SpanRef` 正確ジャンプ（`xanadu://search`）。
2. **`phase3b/protocols-gemini-rss` (`libs/net` + `libs/protocols`)**: 追加暗号ライブラリなしのクロスプラットフォーム `gemini://`（`libcurl` `CONNECT_ONLY` TLS + TOFU ピン留め + Tor `socks5h://` 統合）、Gemtext パーサ、RSS 2.0 / Atom 1.0 フィード取込。
3. **`phase3c/media-table-math` (`libs/media` + `libs/layout` + `apps/desktop`)**: `stb_image.h` 超軽量画像デコード・画像ボム防御・RAM LRU キャッシュ・**画像矩形トランスクルージョン (`ImageSpanRef`)**、HTML `<table>` 自動組版、軽量 TeX/MathML ミニ数式レンダラ。
4. **`phase3d/versioning-diff` (`libs/versioning` + `libs/engine` + `apps/desktop`)**: URI 別スナップショット保存と **段落移動（Move）検出付き時空 Diff**＋2ペイン `BridgeRenderer` 色分けリボン可視化。

---

## User Review Required

> [!IMPORTANT]
> **`vcpkg.json` の `sqlite3` フィーチャ追加（新規ライブラリ追加なし）**
> 本 Linux VM の `libsqlite3.so.0` は `ENABLE_FTS5` 有効ですが、Windows `vcpkg` の `sqlite3` デフォルトビルドは FTS5 が無効です。Phase 3A で [vcpkg.json](file:///home/antigravity/stu2230085-maker/xanadu-browser/vcpkg.json) の `"sqlite3"` を `{"name": "sqlite3", "features": ["fts5"]}` に更新します（追加依存ゼロ、既存 SQLite のコンパイルオプション有効化のみ）。

> [!IMPORTANT]
> **`stb_image.h` の導入と `docs/SPEC.md` の更新（`AGENTS.md` Rule 5 準拠）**
> `docs/ROADMAP.md` で唯一許可されている外部追加依存 `stb_image.h`（Public Domain / MIT 単一ヘッダ）を Phase 3C で導入します。`AGENTS.md` Rule 5 に従い、導入コミットに先立って `docs/SPEC.md` へ `stb_image.h` を明記します。

> [!WARNING]
> **Ephemeral Tor / `.onion` のプライバシー鉄則（ディスク書き込み全面禁止）**
> ユーザーが明示的に `persist_tor_history = true` を設定しない限り、Tor 経由または `.onion` の文書・証明書・画像は **SQLite FTS5 (`search_docs`/`search_fts`)・TOFU DB (`tofu_certs`)・スナップショット (`document_snapshots`)・ディスクキャッシュへ一切書き込みません**。`.onion` の Gemini TOFU ピンは RAM 内セッションマップのみで保持し、終了時または `NEWNYM` 時に破棄されます。

---

## Open Questions

1. **`stb_image.h` の取得方式**：
   - **案 A（推奨）**: `CMakeLists.txt` で `FetchContent` により `nothings/stb` の固定コミット SHA を取得（既存の `imgui`・`doctest` と統一）し、`libs/media/src/stb_image_impl.cpp` のみで `STBI_NO_STDIO` + `STBI_ONLY_PNG`/`JPEG`/`GIF`/`BMP` を有効化して静的コンパイルする。
   - **案 B**: 単一ヘッダ `stb_image.h` を `third_party/stb/stb_image.h` に直接ベンダー配置する（完全オフライン configure が可能）。
   - 特にご指定がなければ **案 A**（既存 `FetchContent` 統一）で進めますが、オフライン configure 重視であれば **案 B** に切り替え可能です。

2. **Gemini TOFU の `.onion` ピン保持**：
   - デフォルトでは `.onion` カプセルの TOFU ピンは「RAM 内セッション限定（再起動で消去、ディスクに `.onion` ホスト名を残さない）」とし、クリアネットの `gemini://` ホストのみ SQLite `tofu_certs` へ永続化する方針でよいでしょうか？

---

## 全体アーキテクチャと DAG ランク設計

Phase 2A の [XanaduTargets.cmake](file:///home/antigravity/stu2230085-maker/xanadu-browser/cmake/XanaduTargets.cmake) が強制する「厳密な単調増加 DAG ランク」および「`libs/` 内 SDL3/ImGui 完全排除」を次のように拡張する。循環依存は CMake configure 時に物理的にエラーとなる。

```mermaid
flowchart BT
    foundation["libs/foundation (Rank 10)\nResult, UTF-8, SHA-256, Base64"]
    core["libs/core (Rank 20)\nPieceTable, SpanRef, ImageSpanRef,\nLinkStore, SchemaMigrator (SQLite)"]
    privacy["libs/privacy (Rank 25)\nTorPolicy, StreamIsolation, TrackerBlocker,\nControlPort, PersistenceGuard"]
    net["libs/net (Rank 30)\nURI(+gemini), Fetcher, GeminiClient,\nTofuCertStore, AsyncFetchPool"]
    search["libs/search (Rank 35)\nSQLite FTS5 trigram + CJK fallback"]
    versioning["libs/versioning (Rank 35)\nSnapshotStore, Paragraph Move Diff"]
    media["libs/media (Rank 35)\nstb_image, ImageBombGuard, RAM LRU"]
    protocols["libs/protocols (Rank 40)\nHTML5(+table/img/math), Gopher,\nGemtext, RSS/Atom"]
    layout["libs/layout (Rank 40)\nFlow, TableLayout, MathLayout,\nImageSizeProvider, BridgeGeometry"]
    js["libs/js (Rank 45)\nQuickJS-ng + Timer Quantization"]
    engine["libs/engine (Rank 60)\nWorkspace, Tabs, SessionStore,\nxanadu://search & diff"]
    desktop["apps/desktop\nSDL3 + ImGui + GPU TextureCache"]
    cli["apps/cli\nfetch / --tor / search / diff"]

    core --> foundation
    privacy --> foundation
    net --> core
    net --> privacy
    search --> core
    search --> privacy
    versioning --> core
    versioning --> privacy
    media --> core
    media --> privacy
    media --> net
    protocols --> core
    protocols --> net
    layout --> core
    js --> core
    engine --> search
    engine --> versioning
    engine --> media
    engine --> protocols
    engine --> layout
    engine --> js
    desktop --> engine
    cli --> engine
```

> [!NOTE]
> **`libs/layout` (Rank 40) を `libs/media` (Rank 35) から独立させる理由**
> `layout` に `TextMeasurer` と同型のヘッドレスコールバック `ImageSizeProvider`（`image_uri -> std::optional<ImageDimensions>`）を注入することで、`libs/layout` は `Xanadu::core` のみに依存し続け、`stb_image` やネットワークなしで画像レイアウト・矩形トランスクルージョン座標を単体テストできる。

---

## 6つの設計上の難所に対する決定案

### 難所 1: 軽量制約の死守と `gemini://` TLS + TOFU（Tor 完全統合）

#### 採用アーキテクチャ: `libcurl` `CURLOPT_CONNECT_ONLY` + `CURLOPT_CERTINFO` 方式
Windows で OpenSSL を一切導入せず（Schannel 自動利用）、Linux では既存の `libcurl` をそのまま使い回しつつ、Phase 2B の Tor `socks5h://`・Stream Isolation・Fail-Closed を 100% 継承するため、**`libcurl` の `CURLOPT_CONNECT_ONLY = 1L` による生 TLS ソケット確立**を採用する。

- **検証済みの技術的事実**:
  - `CURLOPT_CERTINFO` は OpenSSL だけでなく **Windows Schannel でも libcurl 7.50.0 以降ネイティブ対応**（`CURLINFO_CERTINFO` の `ci->certinfo[0]` に `"Cert:-----BEGIN CERTIFICATE-----..."` PEM が格納される）。
  - `CURLOPT_URL` に内部接続用 `https://<host>:<port>/` を指定し、`CURLOPT_CONNECT_ONLY = 1L`・`CURLOPT_SSL_ENABLE_ALPN = 0L`・`CURLOPT_SSLVERSION = CURL_SSLVERSION_TLSv1_2`・`CURLOPT_FRESH_CONNECT = 1L`・`CURLOPT_FORBID_REUSE = 1L` を設定すると、`libcurl` は **TCP → SOCKS5h（Tor 時）→ TLS ハンドシェイク（SNI 付き）** のみを完了し、HTTP バイト列は 1 バイトも送らない。
  - Gemini カプセルの自己署名証明書を許容するため `CURLOPT_SSL_VERIFYPEER = 0L` / `CURLOPT_SSL_VERIFYHOST = 0L` とし、認証責任を **TOFU フィンガープリント検証** に移譲する。

#### ゼロリーク実行シーケンス（TOFU 検証はリクエスト送信より前）

```mermaid
sequenceDiagram
    participant App as Workspace / Fetcher
    participant Priv as PrivacyManager
    participant Curl as libcurl (CONNECT_ONLY)
    participant Tofu as TofuCertStore (SQLite / RAM)
    participant Server as Gemini Capsule (:1965 or .onion)

    App->>Priv: evaluate_request("gemini", host, isolation_ctx)
    alt TrackerBlocked or Fail-Closed (.onion without Tor / proxy down)
        Priv-->>App: Error (Zero packets sent)
    end
    App->>Curl: CONNECT_ONLY (socks5h + IsolateSOCKSAuth if Tor, ALPN=OFF, CERTINFO=1)
    Curl->>Server: TLS 1.2+ Handshake (SNI=host, ATYP=0x03 if Tor)
    Server-->>Curl: Server X.509 Certificate (self-signed OK)
    Curl-->>App: CURLINFO_CERTINFO -> leaf PEM -> Base64->DER -> SHA-256
    App->>Tofu: verify_or_pin(host, port, sha256_hex, privacy_ctx)
    alt Fingerprint Mismatch (not user-approved)
        Tofu-->>App: Mismatch(expected_fp, observed_fp)
        App->>Curl: Close TLS socket immediately (NEVER sends URI!)
        App-->>App: Return NetErrorKind::GeminiTofuMismatch
    else FirstUsePinned or Matched
        App->>Curl: curl_easy_send("<canonical_gemini_uri>\r\n")
        Curl->>Server: Gemini 1-line request (<= 1024 B)
        Server-->>Curl: "<STATUS> <META>\r\n[body]" (close-notify EOF)
        Curl-->>App: Stream body (<= 10 MiB, poll/WSAPoll + stop_token)
    end
```

#### 主要 C++20 インターフェース（`libs/net` + `libs/foundation`）
- `libs/foundation/include/xanadu/foundation/base64.hpp`:
  - `std::optional<std::vector<std::uint8_t>> base64_decode(std::string_view input);`
  - `std::optional<std::vector<std::uint8_t>> extract_pem_certificate_der(std::string_view pem_text);`
- `libs/net/include/xanadu/net/tofu_store.hpp`:
  ```cpp
  enum class TofuStatus : std::uint8_t { FirstUsePinned, Matched, Mismatch };
  struct TofuRecord {
      std::string host;
      std::uint16_t port{1965};
      std::string fingerprint_sha256; // 64 hex chars (lowercase)
      std::string subject;
      std::string expires_at;
      std::int64_t first_seen_ms{0};
      std::int64_t last_seen_ms{0};
      bool ephemeral_ram_only{false};
  };
  struct TofuCheckResult {
      TofuStatus status{TofuStatus::FirstUsePinned};
      TofuRecord observed;
      std::optional<TofuRecord> expected; // Populated on Mismatch
  };
  class TofuCertStore {
  public:
      static Result<TofuCertStore, core::CoreError> open(const std::filesystem::path& db_path);
      [[nodiscard]] Result<TofuCheckResult, core::CoreError> verify_or_pin(
          std::string_view host, std::uint16_t port,
          std::string_view fingerprint_sha256, std::string_view subject, std::string_view expires_at,
          const privacy::DocumentPrivacyContext& privacy_ctx);
      Result<std::monostate, core::CoreError> trust_new_fingerprint(
          const TofuRecord& new_record, const privacy::DocumentPrivacyContext& privacy_ctx);
      void clear_ephemeral_pins() noexcept;
  };
  ```
- `libs/net/include/xanadu/net/gemini_transport.hpp`:
  - 抽象トランスポート `IGeminiTransport`（`connect_tls` / `send_request` / `recv_chunk` / `close`）を用意し、本番実装 `CurlGeminiTransport` とテスト用 `MockGeminiTransport` を差し替え可能にする。
- `libs/net/include/xanadu/net/fetcher.hpp`:
  - `NetErrorKind` に `GeminiTofuMismatch`, `GeminiClientCertRequired`, `GeminiProtocolError` を追加。
  - `NetError` に `std::optional<TofuCheckResult> tofu_mismatch` を追加（UI が旧/新フィンガープリントと「信頼して再読込」ボタンを表示可能）。
  - `FetchResponse` に `std::string gemini_meta` を追加（ステータス `10`/`11` の入力プロンプト文字列伝達用）。
  - ステータス `30`/`31` のリダイレクトは HTTP と同じ **自前 5 ホップ検証ループ** に通し、`.onion ↔ clearnet` 跨ぎ・Tor 下の `gemini:// -> http://` ダウングレードを遮断する。

---

### 難所 2: SQLite スキーマ統合マイグレーションとプライバシー境界の強制

#### 単一 SQLite DB・前方互換マイグレーション（`libs/core`）
`LinkStore` / `SessionStore` / `SearchIndex` / `TofuCertStore` / `SnapshotStore` はすべて同一の SQLite DB ファイル（既定 `xanadu_links.sqlite3`、テスト時 `:memory:` または一時ファイル）を WAL モード（`PRAGMA busy_timeout = 5000; PRAGMA journal_mode = WAL;`）で共有し、**`libs/core/include/xanadu/core/schema_migrator.hpp`** が `PRAGMA user_version` をトランザクション内で逐次昇格させる：

| `user_version` | 導入ブランチ | 追加テーブル・インデックス |
| :---: | :--- | :--- |
| `0 → 1` | Phase 3A | 既存 Phase 1/2 テーブル群（`links`, `origin_buffers`, `local_documents`, `local_pieces`, `local_annotations`, `session_meta`, `session_tabs`）を `IF NOT EXISTS` で冪等保証 |
| `1 → 2` | `phase3a/search-fts5` | `search_docs` + `search_fts USING fts5(title, content_utf8, content='search_docs', content_rowid='doc_rowid', tokenize='trigram')` + 同期トリガ（INSERT/DELETE/UPDATE） |
| `2 → 3` | `phase3b/protocols-gemini-rss` | `tofu_certs (host, port, fingerprint_sha256, subject, first_seen_ms, last_seen_ms, expires_at, PRIMARY KEY(host, port))` |
| `3 → 4` | `phase3c/media-table-math` | `image_transclusions (link_id, source_doc_id, source_offset, image_uri, origin_doc_id, crop_x, crop_y, crop_w, crop_h, created_at_ms)` |
| `4 → 5` | `phase3d/versioning-diff` | `document_snapshots (snapshot_id, canonical_uri, doc_id, title, origin_kind, content_utf8, annotations_json, captured_at_ms, UNIQUE(canonical_uri, doc_id))` + `idx_snapshots_uri_time` |

#### プライバシー境界の型レベル強制（`libs/privacy/include/xanadu/privacy/persistence_guard.hpp`）
呼び出し元の「書き忘れ」を防ぐため、すべての永続化 API が **`privacy::DocumentPrivacyContext`** を必須引数として受け取り、内部で `PersistenceGuard::evaluate(ctx)` を通す設計にする：

```cpp
enum class StorageScope : std::uint8_t {
    PersistentDisk = 0,       // SQLite への書き込み許可
    EphemeralMemoryOnly = 1,  // RAM セッションマップのみ許可（終了時・NEWNYM で破棄）
    Denied = 2                // 保存自体を禁止
};

struct DocumentPrivacyContext {
    std::string canonical_uri;
    std::string host;
    bool routed_via_tor{false};
    bool ephemeral_tor_session{false};
    bool user_opted_in_tor_persistence{false};
};

class PersistenceGuard {
public:
    [[nodiscard]] static StorageScope evaluate(const DocumentPrivacyContext& ctx) noexcept;
};
```

- **不変条件**: `is_onion_host(ctx.host) || ctx.routed_via_tor || ctx.ephemeral_tor_session` が真かつ `!ctx.user_opted_in_tor_persistence` の場合：
  - `SearchIndex::index_document()` → **`SkippedEphemeralTor` を返して SQLite へ一切書かない**。
  - `TofuCertStore::verify_or_pin()` → **RAM 内マップのみにピン留めし、`tofu_certs` テーブルへ一切書かない**。
  - `ImageCache` → **常時 RAM 限定 LRU（ディスクキャッシュ自体を持たない）**＋ Tor エントリは `NEWNYM` 時に即時 `purge_ephemeral()`。
  - `SnapshotStore::capture_snapshot()` → **`SkippedEphemeralTor` を返して `document_snapshots` へ一切書かない**。

---

### 難所 3: 日本語対応 SQLite FTS5 横断検索（`libs/search`）

#### 2 段クエリ戦略（`trigram` 高速検索 + 1〜2 文字 CJK フォールバック）
1. クエリ文字列を空白でトークン分割し、各トークンの Unicode コードポイント長を計測する（`foundation::utf8_codepoint_count`）。
2. **高速経路（全トークン ≥ 3 コードポイント）**:
   - 各トークン内の `"` を `""` にエスケープしてフレーズクエリ（例: `"トランスクルージョン" "検索"`）を構築し、`search_fts MATCH ? ORDER BY bm25(search_fts, 3.0, 1.0) LIMIT ?` で検索（タイトル重み 3.0、本文 1.0）。
3. **短語フォールバック（1〜2 コードポイントのトークンを含む場合、例: `"光"`, `"検索"`, `"AI"`）**:
   - SQLite FTS5 `trigram` は 3 文字未満にマッチしないため、`search_docs` に対して `LIKE ? ESCAPE '\'`（`%`/`_`/`\` をエスケープ、複数トークンは `AND` 結合）を実行し、C++ 側でタイトル一致加点＋出現回数でスコアリングしてソートする。
4. **プロトコルフィルタ**: `std::uint32_t origin_mask` により WWW / Gopher / Gemini / RSS / `xanadu://` ノートを絞り込み可能。

#### 正確な UTF-8 バイト区間 `SpanRef` とスニペット算出
```cpp
struct SearchHit {
    core::SpanRef matched_span;   // { DocumentId, exact UTF-8 byte_offset, byte_length }
    std::string canonical_uri;
    std::string title;
    core::DocumentOriginKind origin_kind{core::DocumentOriginKind::WebHtml};
    std::string snippet_utf8;     // UTF-8 境界にスナップ済みの前後抜粋
    std::uint32_t snippet_match_offset{0};
    std::uint32_t snippet_match_length{0};
    double score{0.0};
};
```
- SQLite から取得した `content_utf8` に対し、ASCII 大文字小文字を無視した UTF-8 境界厳守の部分一致探索で最初のヒット位置 `(byte_offset, byte_length)` を特定（タイトルのみ一致時は `{doc_id, 0, 0}`）。
- 前後 `±48` バイトを `foundation::utf8_prev_boundary` / `utf8_next_boundary` でスナップし、マルチバイト文字を絶対に割らないスニペットを生成。
- **`xanadu://search` ジャンプ連携**: `Workspace::navigate_tab` が `xanadu://search?q=...` を受け取ると検索結果を構造化 `XanaduDocument`（各ヒットが `xanadu://open?uri=...&off=...&len=...` または専用クリックハンドラ付きリンク）として生成し、ワンクリックで対象 URI を開いて `selection_range` 設定＆ `pending_scroll_target_y` へ自動スクロールする。

---

### 難所 4: 超軽量画像（`stb_image.h`）＋ 画像矩形トランスクルージョン（`libs/media`）

#### 画像ボム防御・RAM 限定 LRU・Tor 強制経由
- **デコーダ隔離 (`libs/media/src/image_decoder.cpp`)**:
  - `stb_image.h` は `libs/media/src/stb_image_impl.cpp` のみでインクルード（公開ヘッダへの露出ゼロ）。
  - コンパイルマクロ: `STBI_NO_STDIO`, `STBI_ONLY_PNG`, `STBI_ONLY_JPEG`, `STBI_ONLY_GIF`, `STBI_ONLY_BMP`。
  - **2 段階デコードによる画像ボム防御**:
    1. 生バイト長 > `max_encoded_bytes` (8 MiB) → 即拒否 (`MediaError::EncodedTooLarge`)。
    2. `stbi_info_from_memory()` でヘッダ解像度 `(w, h)` のみ先読みし、`w <= 0 || h <= 0 || w > 4096 || h > 4096` または `uint64_t(w) * uint64_t(h) * 4ULL > max_decoded_bytes` (32 MiB) → ピクセル確保前に即拒否 (`MediaError::ImageBombRejected`)。
    3. 通過時のみ `stbi_load_from_memory(..., 4)` で RGBA8 を取得し `stbi_image_free()` 後に `DecodedImage` へ移譲。
- **プライバシー強制取得 (`libs/media/include/xanadu/media/image_cache.hpp`)**:
  - `ImageCache` は `net::Fetcher`（共有 `PrivacyManager` 付き）経由でのみ取得（`FetchOptions::reject_binary_content = false`, `isolation = tab_isolation_ctx`）。
  - よって **トラッカー画像（1×1 ピクセル等）は接続前に `TrackerBlocked`、`.onion` / `TorOnly` 画像は必ず `socks5h://` + `IsolateSOCKSAuth` + `Referer` 遮断 + Fail-Closed** が自動保証される。
  - RAM LRU 上限（既定 64 MiB）超過時は最古エントリを破棄し、`ephemeral_tor == true` のエントリは `purge_ephemeral()` で一括消去可能。

#### テキスト `SpanRef` を壊さない画像矩形トランスクルージョン (`ImageSpanRef`)
- `libs/core/include/xanadu/core/span.hpp` に既存 `SpanRef` と並列で追加：
  ```cpp
  struct NormalizedRect {
      float x{0.0f}, y{0.0f}, w{1.0f}, h{1.0f}; // UV 正規化座標 [0.0, 1.0]
      [[nodiscard]] bool is_valid() const noexcept;
      auto operator<=>(const NormalizedRect&) const = default;
  };
  struct ImageSpanRef {
      DocumentId origin_doc_id;
      std::string image_uri;
      NormalizedRect crop;
      auto operator<=>(const ImageSpanRef&) const = default;
  };
  ```
- **U+FFFC アンカー設計（`PieceTable` 不変条件を一切壊さない）**:
  - HTML `<img>` や `xanadu://` ノート内の画像矩形トランスクルージョンは、`PieceTable` 上で UTF-8 3 バイトの Object Replacement Character `"\xEF\xBF\xBC"` (U+FFFC) を 1 文字分占有し、その 3 バイト区間に対して `AnnotationKind::Image` の `StandoffAnnotation`（属性: `src`, `alt`, `origin_doc_id`, `crop_x/y/w/h`）を付与する。
  - これによりテキストの挿入・削除・`AnnotationSet::rebase_on_edit`・UTF-8 境界チェックがすべて既存ロジックのまま無傷で動作する。
- **レイアウト＆ブリッジ接続**:
  - `LayoutOutput` に `std::vector<ImageDrawItem> images` を追加（`doc_rect`, `logical_range`, `image_uri`, `uv_crop`, `transclusion_source`）。
  - `BridgeRenderer` は、右ペインの `ImageDrawItem` が `transclusion_source` を持つとき、左ペイン（元文書）の対応 `ImageDrawItem` の `doc_rect` 内に `crop` を射影した部分矩形 `Rect{ r.x + crop.x*r.w, r.y + crop.y*r.h, crop.w*r.w, crop.h*r.h }` を算出し、既存の `compute_bridge_ribbon()` / `tessellate_bridge_ribbon()` でベジェリボンを描画する。
  - `apps/desktop` 側にのみ薄い `DesktopTextureCache`（`SDL_Texture*` 生成・LRU 解放）を置き、`libs/media` を完全にヘッドレスに保つ。

---

### 難所 5: 軽量 `<table>` 組版とミニ数式ボックスレンダラ（`libs/layout`）

既存の `TextMeasurer` 契約（SDL3/ImGui ゼロ依存）を維持したまま、`libs/layout` に 2 つの純粋レイアウトモジュールを追加する。

#### 1. HTML `<table>` 組版（`libs/layout/src/table_layout.{hpp,cpp}`）
- `AnnotationKind` に `Table`, `TableRow`, `TableCell` を追加（`html_ingest.cpp` が `<table>`/`<tr>`/`<td>`/`<th>` と `colspan`（1〜16 クランプ）を抽出）。
- **2 パス列幅ソルバ**:
  - **Pass 1（計測）**: `colspan == 1` セルについて `min_word_width`（最長語＋パディング）と `pref_width`（1 行幅＋パディング）を `TextMeasurer` で計測。合計が `available_width` 以下なら `pref_width` 採用、超過時は `min_width` を下限として余剰幅を `(pref - min)` 比率で配分（`sum(min_width) > available_width` 時は均等縮小して横はみ出しを防止）。`colspan > 1` セルは跨ぐ列幅の合計を使用。
  - **Pass 2（折り返し・配置）**: 各セル内を既存ワードラッパーで折り返し、行高 `row_h = max(cell_h)` を確定。セル枠線と `<th>` 背景を `DecorationItem`、テキストを `TextRunItem` として出力し、全セルテキストを `SpanRectMap` に登録（表セル内の選択・検索・トランスクルージョンがそのまま動作）。

#### 2. ミニ数式ボックスレンダラ（`libs/layout/src/math_layout.{hpp,cpp}`）
- **対象構文**:
  - HTML `<math>`（MathML サブセット: `<mi>`, `<mn>`, `<mo>`, `<mfrac>`, `<msup>`, `<msub>`, `<msubsup>`, `<msqrt>`, `<mrow>`）を `html_ingest.cpp` で正規化 TeX 文字列へ変換し、`AnnotationKind::MathInline` / `MathBlock` に格納。
  - 併せて本文／ノート内の `$$...$$`（ディスプレイ数式）および `<span class="math">` にも対応。
- **再帰下降 AST ＋ ベースライン付きボックス組版**:
  - ノード型: `Symbol`（ギリシャ文字 `\alpha..\omega`, `\Alpha..\Omega`, 演算子 `\pm`, `\times`, `\cdot`, `\le`, `\ge`, `\ne`, `\approx`, `\infty`, `\to`, `\partial`, `\nabla` を UTF-8 へ変換）、`Row`、`Frac{num, den}`（水平分数線を `DecorationItem` で描画）、`Script{base, sup, sub}`（上付き・下付きオフセット配置）、`Sqrt{body}`（`√`＋上線 `DecorationItem`）、`BigOp{∑/∫/∏, lower, upper}`（ブロック時は上下配置、インライン時は添字配置）。
  - 全ノードが `{ width, ascent, descent }` を `TextMeasurer` のみで算出し、`TextRunItem` + `DecorationItem` へ平坦化。数式全体の外接矩形も `SpanRectMap` に登録されるため数式ごとトランスクルージョン可能。

---

### 難所 6: Xanadu 時空 Diff（`libs/versioning`）と完全オフラインテスト＆コミット計画

#### 段落移動（Move）検出アルゴリズム（`libs/versioning/src/diff_engine.cpp`）
```cpp
enum class DiffKind : std::uint8_t { Unchanged, Inserted, Deleted, Modified, Moved };

struct DiffRibbonLink {
    core::SpanRef old_span;
    core::SpanRef new_span;
    DiffKind kind{DiffKind::Unchanged};
    float similarity{1.0f}; // 1.0 for exact/moved, [0.45..1.0) for modified
};

struct DocumentDiffResult {
    core::DocumentId old_doc_id;
    core::DocumentId new_doc_id;
    std::vector<DiffRibbonLink> ribbons;      // Moved & Modified pairs -> BridgeRenderer
    std::vector<core::LogicalRange> deleted_in_old;
    std::vector<core::LogicalRange> inserted_in_new;
};
```
1. **段落分割**: 両文書を `\n` 境界で非空段落へ分割し、正確な UTF-8 `LogicalRange` と正規化テキストの FNV-1a ハッシュを算出。
2. **Stage 1（完全一致＋LIS による Move 検出）**:
   - ハッシュ＆本文が完全一致する `(old_idx, new_idx)` ペアを抽出。
   - `old_idx` 昇順における `new_idx` 列の **最長増加部分列（LIS, $O(N \log N)$）** を計算：
     - LIS 上のペア → **`DiffKind::Unchanged`**（相対順序維持）。
     - LIS 外の一致ペア → **`DiffKind::Moved`**（段落の移動！）。
3. **Stage 2（UTF-8 トライグラム Jaccard 類似度による Modified 検出）**:
   - 未マッチの旧段落・新段落間で UTF-8 コードポイント 3-gram の Jaccard 係数を計算（日本語・英語両対応）。
   - 閾値 `>= 0.45` の最良ペアを貪欲に結合 → **`DiffKind::Modified`**。
   - 残余の旧段落 → **`Deleted`**、新段落 → **`Inserted`**。
4. **Stage 3（`BridgeRenderer` 可視化）**:
   - `Moved` を **琥珀/ゴールド**（`0xF0B429CC`）、`Modified` を **シアン**（`0x58A6FFBB`）のベジェリボンとして左右ペイン間に描画。左ペインの `Deleted` 段落に赤アクセント、右ペインの `Inserted` 段落に緑アクセントを描画。

#### 完全オフラインテスト戦略（4 ブランチすべて外部ネット接続ゼロ）
- **3A (`test_search`)**:
  - `:memory:` SQLite DB 上で HTML / Gopher / `xanadu://` ノートを混在インデックス。
  - 日本語 3 文字以上（`"トランスクルージョン"`, `"全文検索"`）の FTS5 `trigram` 検索、1 文字（`"光"`）・2 文字（`"検索"`, `"AI"`）のフォールバック検索、戻された `SpanRef` が元 `XanaduDocument::text_slice()` と完全一致すること、スニペットが有効 UTF-8 であることを検証。
  - Ephemeral Tor / `.onion` 文書がデフォルトでインデックス拒否（`SkippedEphemeralTor`）されることを検証。
- **3B (`test_net_gemini`, `test_protocols`)**:
  - `MockGeminiTransport` でステータス `10`/`11`/`20`/`30`/`31`/`40`/`50`/`60`、`.onion ↔ clearnet` リダイレクト遮断、TOFU 初回ピン → 一致 → 不一致（**リクエスト未送信の証明**）→ 明示承認再接続、および `.onion` RAM 限定ピン（SQLite 非書き込み）を決定論テスト。
  - 埋め込み X.509 PEM テストフィクスチャで `extract_pem_certificate_der` → `sha256` フィンガープリント算出を検証。
  - `tests/fixtures/` に `sample.gmi`（Gemtext）・`sample_rss.xml`（RSS 2.0）・`sample_atom.xml`（Atom 1.0）を配置し、`test_protocols` でオフライン検証。
- **3C (`test_media`, `test_layout`)**:
  - テストコード内で最小限の正当 PNG バイナリ（4×4 RGBA）および偽装 IHDR 画像ボム（`65535×65535` 宣言・数十バイト）を生成し、正常デコード・`ImageBombRejected`・LRU 追い出し・`purge_ephemeral()`・`MockSocks5Server` 経由の `ATYP=0x03` 画像取得＆トラッカー画像事前遮断を検証。
  - `test_layout` で `<table>`（列幅自動配分、`colspan=2`、セル折り返し、`SpanRectMap` ヒットテスト）、数式（`\frac{a+b}{c^2}`, `\sum_{i=1}^{n} \alpha_i`, `\sqrt{x^2 + y^2}` のボックス寸法＆ベースライン整列）、および `ImageSpanRef` 部分矩形ブリッジ座標をヘッドレス検証。
- **3D (`test_versioning`)**:
  - 同一 URI の v1 / v2 スナップショット保存・重複排除・Ephemeral Tor 拒否を検証。
  - 段落の「挿入・削除・変更・**上下入れ替え（Move）**」を含む日本語＋英語フィクスチャ文書で `DocumentDiffEngine` が正確に `Moved` / `Modified` / `Deleted` / `Inserted` と `DiffRibbonLink` を返すことを検証。

---

## Proposed Changes（ブランチ別・アトミックコミット計画）

`AGENTS.md` Rule 7・Rule 8 に厳格準拠し、**1 コミット = 1 論理単位**、各コミット単体で `cmake --build` & `ctest --output-on-failure` が通る順序で実装する。各ブランチ完了時に `main` へ `--no-ff` マージ＆ push し、ブランチは一切削除しない。

### Branch 1: `phase3a/search-fts5`（7 アトミックコミット）

| # | Conventional Commit メッセージ | 変更・新規ファイル |
| :-: | :--- | :--- |
| 3A-1 | `docs(adr): add Phase 3 (3A-3D) architecture plan and update SPEC for stb_image` | [NEW] `docs/adr/0002-phase3-search-protocols-media-diff.md`, [MODIFY] `docs/SPEC.md` |
| 3A-2 | `build(vcpkg): enable sqlite3 fts5 feature and add SchemaMigrator in libs/core` | [MODIFY] `vcpkg.json`, [NEW] `libs/core/include/xanadu/core/schema_migrator.hpp`, [NEW] `libs/core/src/schema_migrator.cpp`, [MODIFY] `libs/core/CMakeLists.txt`, [MODIFY] `libs/core/src/link_store.cpp`, [MODIFY] `libs/engine/src/session_store.cpp` |
| 3A-3 | `feat(privacy): add PersistenceGuard and StorageScope for ephemeral Tor disk isolation` | [NEW] `libs/privacy/include/xanadu/privacy/persistence_guard.hpp`, [NEW] `libs/privacy/src/persistence_guard.cpp`, [MODIFY] `libs/privacy/CMakeLists.txt`, [MODIFY] `libs/privacy/tests/test_privacy.cpp` |
| 3A-4 | `feat(search): implement libs/search SQLite FTS5 trigram index and short-CJK fallback` | [NEW] `libs/search/CMakeLists.txt`, [NEW] `libs/search/include/xanadu/search/search_index.hpp`, [NEW] `libs/search/src/search_index.cpp`, [MODIFY] `CMakeLists.txt` |
| 3A-5 | `test(search): add offline FTS5 Japanese 1-4 char, SpanRef accuracy, and Tor-skip tests` | [NEW] `libs/search/tests/test_search.cpp`, [MODIFY] `libs/search/CMakeLists.txt` |
| 3A-6 | `feat(engine): wire SearchIndex into Workspace and support xanadu://search navigation` | [MODIFY] `libs/engine/CMakeLists.txt`, [MODIFY] `libs/engine/include/xanadu/engine/workspace.hpp`, [MODIFY] `libs/engine/src/workspace.cpp`, [MODIFY] `libs/engine/tests/test_engine.cpp` |
| 3A-7 | `feat(desktop): add xanadu://search shortcut, Inspector search box, and CLI search subcommand` | [MODIFY] `apps/desktop/src/app.cpp`, [MODIFY] `apps/desktop/src/inspector_panel.cpp`, [MODIFY] `apps/cli/src/main.cpp` |

---

### Branch 2: `phase3b/protocols-gemini-rss`（8 アトミックコミット）

| # | Conventional Commit メッセージ | 変更・新規ファイル |
| :-: | :--- | :--- |
| 3B-1 | `feat(foundation): add Base64 decoder and X.509 PEM-to-DER extractor` | [NEW] `libs/foundation/include/xanadu/foundation/base64.hpp`, [NEW] `libs/foundation/src/base64.cpp`, [MODIFY] `libs/foundation/CMakeLists.txt`, [MODIFY] `libs/foundation/tests/test_foundation.cpp` |
| 3B-2 | `feat(core): add SchemaMigrator v3 tofu_certs table and Gemini/Feed DocumentOriginKind` | [MODIFY] `libs/core/src/schema_migrator.cpp`, [MODIFY] `libs/core/include/xanadu/core/document.hpp` |
| 3B-3 | `feat(net): add gemini:// URI scheme and SQLite/RAM TofuCertStore` | [MODIFY] `libs/net/CMakeLists.txt`, [MODIFY] `libs/net/include/xanadu/net/uri.hpp`, [MODIFY] `libs/net/src/uri.cpp`, [NEW] `libs/net/include/xanadu/net/tofu_store.hpp`, [NEW] `libs/net/src/tofu_store.cpp` |
| 3B-4 | `feat(net): implement libcurl CONNECT_ONLY Gemini TLS client with pre-send TOFU and Tor routing` | [NEW] `libs/net/include/xanadu/net/gemini_transport.hpp`, [NEW] `libs/net/src/gemini_client.cpp`, [MODIFY] `libs/net/include/xanadu/net/fetcher.hpp`, [MODIFY] `libs/net/src/fetcher.cpp`, [MODIFY] `libs/net/CMakeLists.txt` |
| 3B-5 | `test(net): add offline MockGeminiTransport tests for statuses 10-69, TOFU mismatch, and Tor isolation` | [NEW] `libs/net/tests/test_net_gemini.cpp`, [MODIFY] `libs/net/CMakeLists.txt` |
| 3B-6 | `feat(protocols): implement Gemtext and RSS 2.0 / Atom 1.0 ingesters` | [NEW] `libs/protocols/include/xanadu/protocols/gemtext_ingest.hpp`, [NEW] `libs/protocols/src/gemtext_ingest.cpp`, [NEW] `libs/protocols/include/xanadu/protocols/feed_ingest.hpp`, [NEW] `libs/protocols/src/feed_ingest.cpp`, [MODIFY] `libs/protocols/src/ingest_router.cpp`, [MODIFY] `libs/protocols/CMakeLists.txt` |
| 3B-7 | `test(protocols): add offline Gemtext, RSS 2.0, and Atom 1.0 fixture tests` | [NEW] `tests/fixtures/sample.gmi`, [NEW] `tests/fixtures/sample_rss.xml`, [NEW] `tests/fixtures/sample_atom.xml`, [MODIFY] `libs/protocols/tests/test_protocols.cpp` |
| 3B-8 | `feat(desktop): add GEMINI badge, TOFU mismatch approval banner, and status 10/11 input prompt` | [MODIFY] `libs/engine/include/xanadu/engine/tab_manager.hpp`, [MODIFY] `libs/engine/include/xanadu/engine/workspace.hpp`, [MODIFY] `libs/engine/src/workspace.cpp`, [MODIFY] `apps/desktop/src/theme.hpp`, [MODIFY] `apps/desktop/src/app.cpp` |

---

### Branch 3: `phase3c/media-table-math`（9 アトミックコミット）

| # | Conventional Commit メッセージ | 変更・新規ファイル |
| :-: | :--- | :--- |
| 3C-1 | `feat(core): add ImageSpanRef, Table/Math/Image AnnotationKinds, and SchemaMigrator v4` | [MODIFY] `libs/core/include/xanadu/core/span.hpp`, [MODIFY] `libs/core/include/xanadu/core/annotation.hpp`, [MODIFY] `libs/core/include/xanadu/core/link_store.hpp`, [MODIFY] `libs/core/src/link_store.cpp`, [MODIFY] `libs/core/src/schema_migrator.cpp`, [MODIFY] `libs/core/tests/test_core.cpp` |
| 3C-2 | `feat(media): implement libs/media stb_image decoder, image-bomb guard, and Tor-aware RAM LRU cache` | [MODIFY] `CMakeLists.txt`, [NEW] `libs/media/CMakeLists.txt`, [NEW] `libs/media/include/xanadu/media/image_cache.hpp`, [NEW] `libs/media/src/stb_image_impl.cpp`, [NEW] `libs/media/src/image_cache.cpp` |
| 3C-3 | `test(media): add offline PNG decode, image-bomb rejection, LRU eviction, and Tor proxy tests` | [NEW] `libs/media/tests/test_media.cpp`, [MODIFY] `libs/media/CMakeLists.txt` |
| 3C-4 | `feat(protocols): extract HTML <table>, <img> (U+FFFC anchor), and <math>/TeX annotations` | [MODIFY] `libs/protocols/src/html_ingest.cpp`, [NEW] `tests/fixtures/table_math_img.html`, [MODIFY] `libs/protocols/tests/test_protocols.cpp` |
| 3C-5 | `feat(layout): implement headless 2-pass HTML table layout with colspan and SpanRectMap` | [NEW] `libs/layout/src/table_layout.hpp`, [NEW] `libs/layout/src/table_layout.cpp`, [MODIFY] `libs/layout/include/xanadu/layout/layout_engine.hpp`, [MODIFY] `libs/layout/src/layout_engine.cpp`, [MODIFY] `libs/layout/CMakeLists.txt` |
| 3C-6 | `feat(layout): implement headless mini-math TeX/MathML box renderer and ImageSizeProvider` | [NEW] `libs/layout/src/math_layout.hpp`, [NEW] `libs/layout/src/math_layout.cpp`, [MODIFY] `libs/layout/include/xanadu/layout/layout_engine.hpp`, [MODIFY] `libs/layout/src/layout_engine.cpp`, [MODIFY] `libs/layout/CMakeLists.txt` |
| 3C-7 | `test(layout): add headless unit tests for tables, mini-math boxes, and image crop bridge rects` | [MODIFY] `libs/layout/tests/test_layout.cpp` |
| 3C-8 | `feat(engine): integrate ImageCache and rectangular image transclusion into Workspace` | [MODIFY] `libs/engine/CMakeLists.txt`, [MODIFY] `libs/engine/include/xanadu/engine/workspace.hpp`, [MODIFY] `libs/engine/src/workspace.cpp`, [MODIFY] `libs/engine/tests/test_engine.cpp` |
| 3C-9 | `feat(desktop): add SDL_Texture GPU cache, image crop drag-transclusion, and table/math rendering` | [NEW] `apps/desktop/src/texture_cache.hpp`, [NEW] `apps/desktop/src/texture_cache.cpp`, [MODIFY] `apps/desktop/CMakeLists.txt`, [MODIFY] `apps/desktop/src/app.cpp`, [MODIFY] `apps/desktop/src/bridge_renderer.cpp` |

---

### Branch 4: `phase3d/versioning-diff`（6 アトミックコミット）

| # | Conventional Commit メッセージ | 変更・新規ファイル |
| :-: | :--- | :--- |
| 3D-1 | `feat(core): add SchemaMigrator v5 document_snapshots table` | [MODIFY] `libs/core/src/schema_migrator.cpp` |
| 3D-2 | `feat(versioning): implement SnapshotStore with deduplication and ephemeral Tor exclusion` | [NEW] `libs/versioning/CMakeLists.txt`, [NEW] `libs/versioning/include/xanadu/versioning/snapshot_store.hpp`, [NEW] `libs/versioning/src/snapshot_store.cpp`, [MODIFY] `CMakeLists.txt` |
| 3D-3 | `feat(versioning): implement paragraph Move/Modify/Insert/Delete diff engine with LIS and Jaccard` | [NEW] `libs/versioning/include/xanadu/versioning/diff_engine.hpp`, [NEW] `libs/versioning/src/diff_engine.cpp`, [MODIFY] `libs/versioning/CMakeLists.txt` |
| 3D-4 | `test(versioning): add offline tests for snapshot dedup, Tor exclusion, and paragraph move diff` | [NEW] `libs/versioning/tests/test_versioning.cpp`, [MODIFY] `libs/versioning/CMakeLists.txt` |
| 3D-5 | `feat(engine): wire SnapshotStore and side-by-side DiffView into Workspace` | [MODIFY] `libs/engine/CMakeLists.txt`, [MODIFY] `libs/engine/include/xanadu/engine/workspace.hpp`, [MODIFY] `libs/engine/src/workspace.cpp`, [MODIFY] `libs/engine/tests/test_engine.cpp` |
| 3D-6 | `feat(desktop): render DiffRibbonLinks in BridgeRenderer, Inspector timeline, and CLI diff command` | [MODIFY] `apps/desktop/src/bridge_renderer.hpp`, [MODIFY] `apps/desktop/src/bridge_renderer.cpp`, [MODIFY] `apps/desktop/src/inspector_panel.cpp`, [MODIFY] `apps/desktop/src/app.cpp`, [MODIFY] `apps/cli/src/main.cpp` |

---

## Verification Plan

### Automated Tests（全ブランチ・全コミットで実行）
1. **ビルド＆オフライン全テスト実行**:
   ```bash
   cmake --build --preset linux-system-debug
   ctest --preset linux-system-debug --output-on-failure
   ```
   - 完了時のテストスイート数: **14 スイート**（既存 10 + `test_search`, `test_net_gemini`, `test_media`, `test_versioning`）。
2. **ヘッドレス UI 隔離検証（`AGENTS.md` Rule 2）**:
   ```bash
   ! rg -n "SDL3|imgui" libs/
   ```
3. **CMake DAG ランク検証**:
   - `cmake --preset linux-system-debug` が循環・逆方向依存エラーゼロで完了すること。
4. **CLI スモークテスト**:
   - `xanadu-cli search <tmp.sqlite3> "検索"` が日本語ヒットとバイト区間を返すこと。
   - `xanadu-cli diff <tmp.sqlite3> <uri>` が `MOVED` / `MODIFIED` サマリーを出力すること。

### Manual Verification
1. **Desktop UI 確認（任意のローカル GUI 環境）**:
   - `xanadu://search` から日本語 1 文字・3 文字クエリを検索し、ヒットクリックで対象ペインへスクロール＆ハイライトされること。
   - `gemini://` 接続時に紫/ティール系 `GEMINI` バッジが表示され、証明書変更時に TOFU 警告バナーが出ることを確認。
   - HTML の `<table>`・数式・`<img>` が破綻なく表示され、画像の一部矩形をドラッグして `xanadu://` ノートへトランスクルージョンするとベジェリボンが繋がること。
   - Inspector の Time-Travel Snapshots から過去版比較を開き、移動した段落が金色リボンで結ばれること。
