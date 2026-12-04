# xanadu-browser 詳細アーキテクチャ設計書 & Step 1〜6 実装計画

## Goal Description

[AGENTS.md](file:///home/antigravity/stu2230085-maker/xanadu-browser/AGENTS.md)、[docs/SPEC.md](file:///home/antigravity/stu2230085-maker/xanadu-browser/docs/SPEC.md)、[vcpkg.json](file:///home/antigravity/stu2230085-maker/xanadu-browser/vcpkg.json) に基づき、**WWW (`https://`, `http://`)** と **Gopher (`gopher://`, `gophers://`)**、およびローカル合成ノート (**`xanadu://`**) を単一の **Project Xanadu 型スタンドオフ文書モデル** 上で統合する軽量 C++20 デスクトップブラウザの完全設計と実装計画を定義する。

本設計の最優先目的は以下の 3 点である：
1. **ヘッドレス検証可能性のコンパイル時強制**：Layer 1〜5（`net/`, `core/`, `ingest/`, `js/`, `layout/`）の CMake ターゲットから `SDL3` / `Dear ImGui` のインクルードパス自体を遮断し、全ロジックの 85% 以上をオフライン `ctest` で決定論的に検証可能にする。
2. **座標系・所有権・文字コード境界の無矛盾化**：I-space（不変オリジン座標）と V-space（論理文書座標）の二層分離、世代付きハンドル（SlotMap）による QuickJS-ng GC と C++ コアの完全疎結合、UTF-8 コードポイント／書記素クラスタ境界の不変条件を型レベルで確立する。
3. **Windows (MSVC + Ninja) / Linux (GCC/Clang + Ninja) 一発ビルド**：上流の CMake 実装差異（`lexbor` の静的/動的ターゲット名分岐、`SDL3` のコンポーネント罠、`quickjs-ng` `v0.18.0` の `EXCLUDE_FROM_ALL` 必須構成や `JSInterruptHandler` の新シグネチャ、MSVC `/utf-8` とスタックサイズ上限）を事前にすべて吸収する。

```mermaid
flowchart TD
    subgraph UI_Layer["Layer 6: src/ui/ (Main Thread Only - SDL3 + Dear ImGui)"]
        UI["AppShell / Omnibar / PaneView / BridgeRenderer / Inspector / CommandPalette"]
    end

    subgraph Headless_Layers["Layers 1-5: 100% Headless C++20 (Zero SDL3 / ImGui Headers)"]
        LAYOUT["Layer 5: src/layout/ (LayoutEngine, LineBreaker, SpanRectMap, BridgeGeometry)"]
        JS["Layer 4: src/js/ (JsSandboxContext, DomProxy, XanaduApi - quickjs-ng v0.18.0)"]
        INGEST["Layer 3: src/ingest/ (EncodingNormalizer, HtmlIngest [lexbor], GopherIngest)"]
        CORE["Layer 2: src/core/ (Result, Utf8, BufferStore, PieceTable, AnnotationSet, XanaduDocument, LinkStore [SQLite3])"]
        NET["Layer 1: src/net/ (Uri, Fetcher [libcurl], AsyncFetchPool)"]
    end

    UI --> LAYOUT
    UI --> JS
    UI --> INGEST
    UI --> CORE
    UI --> NET
    LAYOUT --> CORE
    JS --> CORE
    JS --> INGEST
    INGEST --> CORE
    INGEST --> NET
```

---

## User Review Required

> [!IMPORTANT]
> **設計上の主要決定事項（実装着手前の確認ポイント）**
> 1. **C++20 エラー型 (`xanadu::Result<T, E>`)**：C++20 標準には `std::expected`（C++23）が存在しないため、[vcpkg.json](file:///home/antigravity/stu2230085-maker/xanadu-browser/vcpkg.json) に外部依存を増やさず `src/core/result.hpp`（Step 1 時点では `src/common/result.hpp` または `src/core/result.hpp` 共有ヘッダ）に軽量な値セマンティクス `Result<T, E>` を定義し、全レイヤーのエラー処理を例外レス（境界でのみ安全捕捉）に統一します。
> 2. **`xanadu://` ローカル合成ノートの永続化先（Step 6）**：新規ファイルフォーマットのパーサ複雑化とクラッシュ時の不整合を防ぐため、`LinkStore` と同一の SQLite データベース（WAL モード）内の `local_documents` / `local_pieces` / `local_annotations` テーブルにトランザクション保存する設計を採用しています（これによりノート保存と双方向リンク更新が単一 ACID トランザクションで完結します）。
> 3. **非 UTF-8 ページ（Shift_JIS / EUC-JP / ISO-2022-JP / Windows-1252）のデコード**：[AGENTS.md](file:///home/antigravity/stu2230085-maker/xanadu-browser/AGENTS.md) Rule 5 に従い `icu` や `iconv` は追加せず、`vcpkg.json` 既存の `lexbor`（v3.0.1）に標準内蔵されている WHATWG Encoding 実装（`lexbor/encoding/encoding.h`）を利用して UTF-8 へ正規化します。
> 4. **Dear ImGui バックエンド選択**：`imgui` は Docking 必須のため公式タグ `v1.93.1-docking` にピン留めし、レンダラバックエンドには Windows（自動で Direct3D 11/12 選択）と Linux（OpenGL / Vulkan / CI ソフトウェアレンダラ自動フォールバック）の双方でボイラープレート最小かつ動的 CJK フォントアトラス（`ImGuiBackendFlags_RendererHasTextures`）に対応する `imgui_impl_sdl3` + `imgui_impl_sdlrenderer3` を採用します。

---

## Open Questions

> [!NOTE]
> 現時点で仕様の矛盾はなく上記の推奨決定で Step 1 から直ちに実装可能ですが、もし以下のデフォルト値を変更したい場合はお知らせください：
> - **レスポンス上限サイズ**：`10 MiB`（`FetchOptions::max_body_bytes` デフォルト）、接続タイムアウト `10秒`、全体タイムアウト `30秒`
> - **QuickJS-ng 実行ポリシー**：HTML 内の `<script>` 自動実行をデフォルト `ON`（UI トグルで `OFF` 可）とするか、ユーザースクリプト／明示実行中心にするか（設計上は `JsPolicy { AutoRunPageScripts, UserScriptsOnly, Disabled }` の 3 モードすべてをサポートします）

---

## 1. 6つの設計上の難所に対する決定案（トレードオフと採用理由）

### 難所 1：PieceTable と StandoffAnnotation（および LinkStore）の整合性・UTF-8 境界保証

#### 根本課題とトレードオフ
編集可能な `xanadu://` 文書に「原文（不変）」「ローカル追記バッファ」「他文書からのトランスクルージョン片」が混在するとき、単一のバイトオフセット空間だけで「文書内装飾」と「文書間リンク」の両方を表現しようとすると破綻する（文頭への 1 文字入力のたびに SQLite 上の全リンクレコードを `UPDATE` する必要が生じるため）。

| アプローチ | メリット | デメリット | 判定 |
|---|---|---|---|
| A. 全アノテーション・全リンクを論理 V-space オフセットのみで保持 | 構造が単純 | 1 文字入力ごとに SQLite 更新が走り、閉じた別文書からのリンク座標が壊れる | 不採用 |
| B. 全アノテーションを Piece 内の I-space オフセットのみで保持 | 挿入に強い | 複数 Piece を跨ぐ範囲選択ハイライトや DOM 要素置換が分裂・爆発する | 不採用 |
| **C. 二層座標モデル（I-space `SpanRef` × V-space `StandoffAnnotation`）＋ SlotMap 差分補正** | トランスクルージョンは不変 I-space で永久不変、文書内装飾と DOM 要素は V-space で正確に伸縮 | V-space ↔ I-space 変換ヘルパが必要（Piece 数 $P$ に対し $O(\log P)$ / $O(P)$ で軽量） | **採用** |

#### 具体的な C++20 データ構造・アルゴリズム決定
1. **I-space（Origin Content Space — 不変バッファ絶対座標）**：
   - `BufferStore` が `ImmutableBuffer`（`https://` や `gopher://` の正規化済み UTF-8 原文）を `std::shared_ptr<const std::string>` として保持し、編集用には文書ごとの append-only `std::string append_buffer_` を持つ。
   - `PieceTable` の各 `Piece` は `{ BufferKind kind, DocumentId origin_doc, uint32_t byte_offset, uint32_t byte_length }` を保持し、さらに累積論理オフセット配列（または Piece 列走査＋二分探索）で論理オフセット $\leftrightarrow$ オリジン `SpanRef` を相互変換する。
   - 他文書 `A` の範囲 `[100, 150)` を文書 `X` にトランスクルージョンするときは、文字列コピーを一切行わず `Piece{ BufferKind::ExternalOrigin, A.id, 100, 50 }` を 1 個挿入するだけ（**O(1) ゼロコピー**）。仮にユーザーが引用文の途中に `"[注]"` を割り込み入力しても、Piece が `A[100..125)` + `X_append[..]` + `A[125..150)` に自動分割され、両方の Piece が元の `A` の正確な I-space 座標を保持し続ける。
2. **V-space（Logical Document Space — 差分補正アルゴリズム）**：
   - `StandoffAnnotation` は論理 UTF-8 バイト区間 `[start_byte, end_byte)` と境界粘着ポリシー `SpanStickiness`（デフォルト `Exclusive`、DOM コンテナ要素更新時は対象要素を明示指定）を持つ。
   - 任意の編集を単一プリミティブ `apply_edit(uint32_t P, uint32_t D, uint32_t I, std::optional<AnnotationId> target_element)`（位置 $P$ から $D$ バイト削除し $I$ バイト挿入、$Q = P + D, \Delta = I - D$）に正規化し、全アクティブ `StandoffAnnotation [S, E)` を以下の **6 ケース完全分岐** で O(N) 一括補正する（常に $0 \le S' \le E' \le \text{new\_len}$ を保証）：
     1. **前方非重複 ($E \le P$)**：そのまま `[S, E)`（ただし $D=0, S=E=P$ かつ `id == target_element` の空要素への `textContent` 代入時のみ `[P, P + I)` に拡張；それ以外の $S=E=P$ は `[P + I, P + I)` へシフト）。
     2. **後方非重複 ($S \ge Q$)**：`[S + \Delta, E + \Delta)`（ただし $D=0, S=P < E$ で `Exclusive` なら挿入はスパン直前とみなし `[P + I, E + I)`）。
     3. **編集区間を内包 ($S \le P \land Q \le E$)**：
        - 厳密内包（$S < P \lor Q < E$）、または `id == target_element`（`el.textContent = "..."` の対象自身）もしくはその祖先コンテナ要素の場合：`[S, E + \Delta)` へ伸縮。
        - $D > 0$ かつ $[S, E) == [P, Q)$ で対象要素の子孫だった場合（親要素の `textContent` 全書き換えで潰された子タグ）：`alive = false`（Tombstone 化、世代番号インクリメント）。これは W3C DOM の `Node.textContent` 代入仕様（子要素破棄＋親要素維持）と完全に一致する。
     4. **編集区間に完全包含 ($P < S \land E < Q$、または非対象要素の完全削除)**：対象テキストが消滅したため Tombstone 化（幅 0 のゴースト装飾の残留を防止）。
     5. **左側部分重複 ($P \le S < Q < E$)**：先頭側が削られるため `[P + I, E + \Delta)`。
     6. **右側部分重複 ($S < P < E \le Q$)**：末尾側が削られるため `[S, P)`。
3. **`LinkStore` との同期ルール**：
   - `https://` / `gopher://` / `file://` スナップショットは不変（`DocumentId = sha256_or_fnv(canonical_uri + content_hash)`）のため、`LinkStore` 内の座標は永久に不変。
   - 可変な `xanadu://notes/<slug>` 文書は安定 URI ベースの `DocumentId` を持ち、編集時はメモリ上の `PieceTable`（トランスクルージョン元 `SpanRef` を保持）および `AnnotationKind::LinkAnchor`（双方向カスタムリンク端点を保持）がリアルタイム追従する。そのため **UI のブリッジ線描画はキー入力ごとに SQLite を一切叩かずメモリ上の I-space/Anchor 一致だけで即座に追従**し、保存／デバウンスタイミングで `DocumentLinkSync::commit(doc, link_store)` が単一 SQLite トランザクションで該当文書のリンク行を更新する。
4. **UTF-8 マルチバイト境界保証**：
   - すべてのバッファ登録時に `utf8::sanitize_valid_utf8()` を通し、内部文字列が 100% 正当な UTF-8 であることを事前条件とする。
   - その上で `utf8::is_codepoint_boundary(sv, idx)` は `idx == 0 || idx == sv.size() || (uint8_t(sv[idx]) & 0xC0) != 0x80` の **O(1) ビット演算** で判定できる。
   - `PieceTable::insert / erase / transclude` および `AnnotationSet::add` は境界違反オフセットを受け取った場合、黙って文字を破壊せず `Result::err(CoreError::InvalidUtf8Boundary)` を返す。
   - UI のマウス選択・カーソル移動・JS からの UTF-16/コードポイントインデックス変換には `utf8::snap_to_grapheme_boundary(sv, byte_idx, SnapDirection)` を通し、日本語の結合濁点（`か` + `U+3099`）や絵文字 ZWJ シーケンスの途中分断も防止する。

---

### 難所 2：WWW（HTML/CSS）と Gopher の共通化スキーマ & フォールバック方針

#### 共通スキーマ設計（プロトコル非依存化）
`layout/` と `ui/` に `if (protocol == Gopher)` を一切書かせないため、`src/ingest/` が HTML5 も RFC 1436 Gophermap も Gopher テキスト (`0`) もすべて同一の `XanaduDocument`（UTF-8 テキスト＋`StandoffAnnotation` 列）へ正規化する。

| プロトコル要素 | 抽出される UTF-8 テキスト | 生成される `AnnotationKind` | 主要属性 (`AnnotationAttrs`) |
|---|---|---|---|
| HTML `<h1>`〜`<h6>` | 見出しテキスト + `\n` | `Heading` (Layer: `Original`) | `heading_level = 1..6`, `dom_id`, `classes` |
| HTML `<p>` | 段落テキスト（連続空白正規化）+ `\n` | `Paragraph` | `dom_id`, `classes` |
| HTML `<pre>`, Gopher Type `0` 本文 | 改行・空白完全保持テキスト + `\n` | `Preformatted` | `font_role = Monospace`, `preserve_whitespace = true` |
| HTML `<a href="...">` | アンカー文字列 | `Link` | `href`（`<base>` 考慮で絶対 URI 解決済み）, `link_badge = ""` |
| HTML `<ul>/<ol>/<li>` | 項目テキスト + `\n` | `List`, `ListItem` | `list_depth`, `marker = "• "` or `"1. "` |
| HTML `<nav>/<header>/<footer>/<aside>` | 内部構造そのまま | `Container` | `semantic_role = Chrome`（`Reader` レイヤ ON 時に非表示化可能） |
| HTML `[hidden]`, `style="display:none"` | テキスト保持（JS 参照用） | `Container` | `hidden = true`（`layout/` がスキップ、JS `getElementById` は取得可能） |
| Gopher `i` (Info line) | `<display>\n` | `Paragraph` | `font_role = Monospace`, `preserve_whitespace = true`, `compact_margin = true`（ASCII アート崩れ防止） |
| Gopher `1` (Submenu) / `0` (Text) / `7` (Search) | `<display>\n` | `ListItem` + `Link` | `marker = "[DIR]"` / `"[TXT]"` / `"[?]"`, `href = "gopher://host:port/<type><selector>"` |
| Gopher `h` (`URL:https://...`) | `<display>\n` | `ListItem` + `Link` | `marker = "[WEB]"`, `href = "https://..."`（**Gopher↔WWW クロスプロトコル接続！**） |
| Gopher `3` (Error) / `4,5,6,9,g,I,s` (Binary) | `<display>\n` | `ListItem` (+ 非遷移 `Link`) | `marker = "[ERR]"` / `"[BIN]"` / `"[IMG]"`, `navigable = false` |

> [!TIP]
> **Gopher URL パス判定の落とし穴対策**：RFC 1436 では URL パス先頭 1 文字が Gopher Item Type を表す（例：`gopher://floodgap.com/1/overbite` は `1`=Menu、`gopher://floodgap.com/0/gopher/relevance.txt` は `0`=PlainText、パス空 `gopher://floodgap.com/` はデフォルト `1`=Menu）。`GopherIngest` はこの Item Type を見て `Menu`（タブ区切りパース＋末尾 `.\r\n` 除去）と `TextFile`（生テキストをそのまま `Preformatted` 文書化）を切り替えるため、タブを含むテキスト記事が誤って Gophermap として破壊されることがない。

#### 属性マップのメモリ効率設計
`std::map<std::string, std::string>` を全アノテーションに持たせると数万ノードの HTML でヒープ確保が多発するため、`StandoffAnnotation` は **頻出フィールドの固定構造体＋希少属性の `SmallAttrList`（`std::vector< std::pair<std::string, std::string> >`）** のハイブリッドにする：
- 固定フィールド：`AnnotationKind kind`, `AnnotationLayer layer`, `uint8_t level_or_depth`, `FontRole font_role`, `bool hidden`, `bool preserve_whitespace`, `bool navigable`, `std::string dom_id`, `std::vector<std::string> classes`, `std::string href`, `std::string marker_or_note`, `StyleOverrides style`。

#### 壊れた HTML・巨大ページ・非 UTF-8 への多段フォールバック方針
1. **巨大ページ・バイナリ防御（2 段階キャップ）**：
   - **Layer 1 (`src/net/`)**：`CURLOPT_MAXFILESIZE_LARGE` と `WriteCallback` のバイトカウンタで上限 `10 MiB` を超えた瞬間に通信を中断し `NetError::ResponseTooLarge` を返す。さらに先頭 `4 KiB` の MIME / マジックバイト / NUL バイト比率検査により、PDF・画像・ZIP 等のバイナリを `NetError::UnsupportedBinaryContent` として `ingest/` の手前で安全に弾く。
   - **Layer 3 (`src/ingest/`)**：DOM 走査は **C++ 再帰呼び出しを禁止し、`std::vector` による明示的スタックの反復 DFS** で実装する（`<div>` 50,000 段ネストの悪意ある HTML でも絶対にスタックオーバーフローしない）。訪問ノード上限 `200,000`・生成アノテーション上限 `100,000`・抽出テキスト上限 `8 MiB` を設け、超過時は途中までの有効な文書＋`IngestWarning::Truncated` を返す。
2. **壊れた HTML**：`lexbor` の WHATWG HTML5 準拠状態機械が未閉じタグ・不正ネストを修復し、`UniqueLexborDoc`（RAII デリータ）が例外・早期リターン時の C メモリリークをゼロにする。
3. **非 UTF-8（Shift_JIS, EUC-JP, ISO-2022-JP, Windows-1252, UTF-16）**：
   - `EncodingNormalizer` が ① BOM 判定 → ② HTTP `Content-Type` の `charset` → ③ HTML 先頭 1024 バイトの `<meta charset>` / `<meta http-equiv>` プリスキャン → ④ `utf8::is_valid` 高速パス → ⑤ 日本語バイト列スコアリング（Shift_JIS / EUC-JP 状態遷移検証）→ ⑥ `windows-1252` フォールバック の優先順位でエンコーディングを決定。
   - `lexbor/encoding/encoding.h` のストリーミングデコーダで UTF-8 へ変換し、不正シーケンスは `U+FFFD`（``）へ置換する。

---

### 難所 3：QuickJS-ng (`v0.18.0+`) と Xanadu コア間の寿命管理（DOM プロキシ）& サンドボックス

```mermaid
sequenceDiagram
    participant UI as "PaneController (Main Thread)"
    participant JS as "JsSandboxContext (quickjs-ng v0.18.0)"
    participant Proxy as "DomElementOpaque {doc_instance_id, AnnotationId}"
    participant Doc as "XanaduDocument (AnnotationSet SlotMap)"
    participant Layout as "LayoutEngine"

    UI->>JS: eval_script(code, timeout=500ms)
    Note over JS: Set deadline = now() + 500ms<br/>Reset interrupt flag
    JS->>Proxy: document.getElementById("title").textContent = "New"
    Proxy->>Doc: find_mut(ann_id {slot, generation})
    alt Slot alive & generation matches
        Doc->>Doc: replace_annotation_content(ann_id, "New")<br/>++doc.revision_
        Doc-->>Proxy: Ok
    else Detached / Tombstoned / Navigated
        Doc-->>Proxy: NotFound (Safe No-Op, zero UAF)
    end
    JS->>JS: Drain microtasks (JS_ExecutePendingJob under same deadline)
    JS-->>UI: JsTurnResult {dom_mutated=true, heap_bytes, elapsed_ms}
    UI->>Layout: if (doc.revision() != cached_rev) relayout()
```

1. **ダングリングポインタ & 循環参照を根絶する世代付きハンドル設計**：
   - **C++ コアに JS 依存を持ち込まない**：`XanaduDocument` や `StandoffAnnotation` は `JSValue` を一切保持しない。
   - **世代付き SlotMap (`AnnotationId { uint32_t slot_index; uint32_t generation; }`)**：`std::vector` の再確保が起きても `slot_index` は不変。親要素の `textContent` 書き換え等で子要素が消滅した際は `slot.alive = false; slot.generation++;` となる。
   - **POD 16 バイト `DomElementOpaque`**：QuickJS の `JSClassID` オブジェクトが `JS_SetOpaque` で持つのは `{ uint64_t doc_instance_id; AnnotationId ann_id; }` の **値のみ（生ポインタゼロ）**。`JSClassDef::finalizer` はこの 16 バイト構造体を `js_free_rt` するだけで、`XanaduDocument*` に一切触れないため、`JSRuntime` と `XanaduDocument` の破棄順序がどうなっても Use-After-Free が原理的に起きない。
   - **イベントリスナの循環参照遮断**：`el.addEventListener("click", fn)` で登録される `JSValue fn` は、`JsSandboxContext` 内の `std::unordered_map<AnnotationId, std::vector<OwnedJsCallback>>` で一元保持する。ページ遷移または `~JsSandboxContext()` 時に、`JS_FreeContext` を呼ぶ前に全コールバックを明示的に `JS_FreeValue` で解放してから `JS_FreeContext` → `JS_FreeRuntime` の順で破棄する。これによりクロージャが `el` をキャプチャしていてもリーク・循環残留がゼロになる（QuickJS の `gc_obj_list` 空アサーションを完全通過）。
   - **同一要素への JS オブジェクトキャッシュ（任意参照同一性）**：同一ターン／コンテキスト内で `getElementById("x")` を 2 回呼んだ際の利便性のため、`AnnotationId` を持つ軽量ラッパを生成し、検索は `XanaduDocument` 内の `id_index_: unordered_map<string, AnnotationId>` で **O(1)**、`querySelector` は `#id`, `.class`, `tag`, `tag.class`, `tag#id` の軽量セレクタマッチャで上から順に最初の一致 `AnnotationId` を返す。
2. **厳格サンドボックス（`quickjs-ng` `v0.18.0` 実機仕様準拠）**：
   - **メモリ上限**：`JS_SetMemoryLimit(rt_, 32 * 1024 * 1024)`（32 MiB）。`v0.18.0`（PR #1810）では OOM 例外が JS の `try/catch` で捕捉不能化されているため、メモリボムは確実に即座終了する。
   - **スタック上限**：`JS_SetMaxStackSize(rt_, 512 * 1024)`（512 KiB）。無限再帰 `function f(){f();} f();` を OS スレッドスタック枯渇（Windows SEH `0xC00000FD`）より手前で安全に JS 例外終了させる。
   - **500ms 実行打ち切り**：`v0.18.0`（PR #1802）の新シグネチャ `int interrupt_handler(JSContext* ctx, void* opaque)` で `steady_clock::now() >= deadline` を監視し、`1` を返して中断させる。Promise マイクロタスクの無限連鎖（`Promise.resolve().then(loop)`）を防ぐため、`JS_ExecutePendingJob` ループでも毎回同じ `deadline` を検査する。
   - **OS API 完全遮断**：CMake で `QJS_BUILD_LIBC=OFF` とし `quickjs-libc.c` 自体をバイナリにリンクしない（`os`, `std`, ファイル I/O, ソケット, プロセス生成コードが実行ファイル内に物理的に存在しない）。さらに公開ヘッダ `js_runtime.hpp` は **Pimpl イディオム** で `<quickjs.h>` を `.cpp` 内に完全隠蔽する。

---

### 難所 4：ヘッドレスな `layout/` と `ImGui` のブリッジ線描画の接続

1. **`TextMeasurer` 抽象化と日本語禁則処理対応の折り返し**：
   - `layout/` は純粋仮想インターフェース `TextMeasurer`（`font_metrics`, `measure_width`, `find_break_offset`）のみを受け取る。
   - オフライン単体テストでは `FixedWidthTextMeasurer`（ASCII 半角 `8px`、CJK 全角コードポイント `16px`）を注入することで、GPU もフォントファイルも一切使わずに折り返し座標・`SpanRectMap`・ベジェ端点クランプを 1 ピクセル単位で決定論テストできる。
   - 本番 UI では `ImGuiTextMeasurer` が `ImFont` のグリフ幅テーブルを参照して実装する。`LineBreaker` は英語の空白折り返しに加え、CJK 文字境界での折り返しと行頭禁則文字（`、。，．・：；？！）」』】〉》`）の追い出し／ぶら下げを処理する。
2. **3 段階座標系と独立スクロール下のベジェリボン描画設計**：
   - **座標系 1（`DocRect` — スクロール非依存）**：`LayoutEngine` は文書先頭 `(0, 0)` 基準の `DocRect` のみを出力する。**スクロール操作では再レイアウトは一切走らない**。複数行に折り返されたスパンは行ごとの `std::vector<DocRect>` として `SpanRectMap` に記録され、さらに `PieceTable` 内の外部オリジン `SpanRef` も同時にインデックスされる。
   - **座標系 2（Screen 変換）**：各ペインの可視矩形 `[vp_min, vp_max]` と `scroll_y` から `screen_y = vp_min.y + (doc_y - scroll_y)` で O(1) 変換する。
   - **座標系 3（画面外はみ出し時の 4 状態クリッピング／端吸着アルゴリズム — `BridgeGeometry` でヘッドレス計算）**：
     - まず `ForegroundDrawList` 全体に `canvas_clip_rect`（Omnibar 下端〜StatusBar 上端、左右ペイン領域内）を設定し、UI ツールバーやモーダルへの描画はみ出しを 100% 防止する。
     - 各端点を `Visible`（可視領域と交差 → 交差帯 `[vy0, vy1]` をアンカー化し、ペイン内 `WindowDrawList` で該当テキスト行を半透明ハイライト）、`PinnedTop`（上端外 → `vp_min.y + [3..6]px` のエッジピンに吸着）、`PinnedBottom`（下端外 → `vp_max.y - [6..3]px` のエッジピンに吸着）に分類する。
     - **両端とも画面外（`!left.visible && !right.visible`）の組は横断ベジェ曲線をカリング**（控えめな端ピン表示のみ）し、少なくとも片方が可視の組だけリボンを描画することで、大量リンク時の画面上下端スパゲッティ化を防ぐ。さらに端ピンをクリックすると対象スパン位置へスムーズスクロールする。
     - **S 字ベジェの非凸ポリゴン破綻対策**：上下 2 本の 3 次ベジェ曲線で挟まれたリボン領域は S 字で非凸になるため、`ImDrawList::PathFillConvex` は使用禁止とし、パラメータ $t \in [0, 1]$ を $M=24$ 分割した微小四角形列 `AddQuadFilled` ＋ 上下輪郭の `AddBezierCubic` で破綻ゼロの滑らかな半透明リボンを描画する。

---

### 難所 5：スレッドモデル（非同期通信と UI の分離）

```mermaid
flowchart LR
    subgraph MainThread["Main Thread (Single Owner of UI, Docs, SQLite, QuickJS)"]
        FrameStart["begin_frame(): Drain TaskResultQueue"]
        DocReg["DocumentRegistry & XanaduDocument"]
        DB["LinkStore (SQLite3 WAL)"]
        QJS["JsSandboxContext (<=500ms)"]
        Lay["LayoutEngine + ImGui Render"]
        FrameStart --> DocReg --> DB --> QJS --> Lay
    end

    subgraph WorkerPool["AsyncFetchPool (2-4 std::jthread Workers)"]
        Curl["Thread-local CURL* (HTTPS / Gopher / Cancel via stop_token)"]
        IngestW["EncodingNormalizer + HtmlIngest / GopherIngest"]
        Curl --> IngestW
    end

    MainThread -- "FetchJob {req_id, nav_seq, uri, stop_token}" --> WorkerPool
    WorkerPool -- "MPSC Queue: FetchCompletion {req_id, nav_seq, Result<IngestPackage>}" --> FrameStart
```

- **厳格な単一スレッド所有（ロック競合・データ競合の根絶）**：
  - **`Main Thread` 専有**：`SDL3`、`ImGui`、アクティブな `XanaduDocument` 群、`LinkStore`（SQLite WAL モード：ローカルインデックス検索は数十マイクロ秒で完結）、および **`JsSandboxContext`**（**重要**：`quickjs-ng` の `JSRuntime` は生成時スレッドのスタックアドレスを内部記録するため、別スレッドから呼ぶと偽のスタックオーバーフローを起こす仕様がある。したがって `JSRuntime` の生成・実行・破棄をすべて Main Thread に固定する）。
  - **`Background Worker Pool` (`std::jthread` × 2〜4) 専有**：スレッドローカルな `CURL*` ハンドルによるネットワーク取得に加え、**文字コード正規化と `lexbor` / Gopher パース（`IngestPackage` 生成）までをワーカースレッド側で完了**させる。これにより数 MB のページを開いても UI は 1 フレームもブロックしない。
  - **グローバル初期化と即時キャンセル**：`main()` 冒頭（スレッド起動前）で RAII `CurlGlobalGuard` が `curl_global_init(CURL_GLOBAL_DEFAULT)` を 1 回だけ呼ぶ。各ペインは C++20 `std::stop_source` と単調増加 `navigation_seq` を持ち、連打・再遷移時は `request_stop()` が `CURLOPT_XFERINFOFUNCTION` 経由で `libcurl` 通信を数ミリ秒以内に中断し、古い `navigation_seq` の完了通知は `begin_frame()` で自動破棄される。

---

### 難所 6：CMake + vcpkg（Windows MSVC + Ninja / Linux）のビルド地雷回避

上流ソース調査で特定した **7 つの実在地雷** とその完全回避構成：

| # | 地雷の内容 | `CMakeLists.txt` での確定対策 |
|---|---|---|
| 1 | `vcpkg` の `lexbor` は Windows 動的ビルドで `lexbor::lexbor`、Linux 静的ビルドで `lexbor::lexbor_static` と別名のターゲットをエクスポートする | `if(TARGET lexbor::lexbor)` / `elseif(TARGET lexbor::lexbor_static)` で `XANADU_LEXBOR_TARGET` に正規化する |
| 2 | `SDL3` で `COMPONENTS SDL3-shared` を書くと Linux の静的トリプレットで Configure が失敗する | `find_package(SDL3 CONFIG REQUIRED)` のみ記述し、`SDL3::SDL3` をリンクする |
| 3 | `sqlite3` で標準 `FindSQLite3` を使うと Windows で見つからないか Linux で古いシステム版を誤リンクする | `find_package(unofficial-sqlite3 CONFIG REQUIRED)` と `unofficial::sqlite3::sqlite3` を使用する |
| 4 | **`quickjs-ng` `v0.18.0` には `QJS_BUILD_CLI` オプションが存在せず**、そのまま `FetchContent_MakeAvailable` すると `qjsc`, `qjs_exe`, `run-test262`, `api-test` と `qjs-libc` が無条件ビルドされる。さらに Windows で `qjs.dll` になると `ctest` 実行時に DLL 未発見で落ちる | `QJS_ENABLE_INSTALL=OFF`, `QJS_BUILD_LIBC=OFF`, `QJS_BUILD_EXAMPLES=OFF`, ローカル `BUILD_SHARED_LIBS=OFF` をセットした上で **`FetchContent_Declare(... EXCLUDE_FROM_ALL)`**（CMake 3.28+ 対応、3.25〜3.27 フォールバックも併記）を使い、静的ライブラリ `qjs` ターゲットのみをビルドする |
| 5 | `quickjs-ng` の Windows `/STACK:8388608` 設定はサブディレクトリスコープ内に閉じるため、親スコープの `xanadu-browser.exe` / `test_js.exe` が MSVC 既定 1MB スタックのままになる | `MSVC` 時に実行ターゲットへ `/STACK:8388608` を付与し、さらにランタイム側でも `JS_SetMaxStackSize(rt, 512 * 1024)` を設定する |
| 6 | `Dear ImGui` は上流に `CMakeLists.txt` を持たず、また `master` タグには Docking API が存在しない | タグ **`v1.93.1-docking`** を `FetchContent` で取得し、自前の `xanadu_imgui` 静的ライブラリ（本体 4 ファイル + `imgui_stdlib.cpp` + `imgui_impl_sdl3.cpp` + `imgui_impl_sdlrenderer3.cpp`）を定義する |
| 7 | MSVC が既定で日本語 Windows の CP932 としてソースを解釈し UTF-8 文字列リテラルを破壊する＋`<windows.h>` の `min`/`max` マクロ汚染＋`curl[non-http]` のリダイレクト SSRF | 全ターゲット共通の `xanadu_compiler_flags` に MSVC `/utf-8 /Zc:__cplusplus /permissive- /W4 /DNOMINMAX /DWIN32_LEAN_AND_MEAN` を設定。`Fetcher` では `CURLOPT_PROTOCOLS_STR` と `CURLOPT_REDIR_PROTOCOLS_STR` を `"https,http,gopher,gophers"` に明示制限する |

---

## 2. 各レイヤーの公開ヘッダ一覧と主要型・関数シグネチャ案

### 共通基盤（Step 1 で導入、全レイヤー共有・外部依存ゼロ）
#### [NEW] `src/core/result.hpp`
```cpp
#pragma once
#include <utility>
#include <variant>

namespace xanadu {

template <typename E>
struct Err {
    E error;
};
template <typename E>
constexpr Err<std::decay_t<E>> make_err(E&& e) { return {std::forward<E>(e)}; }

template <typename T, typename E>
class [[nodiscard]] Result {
public:
    Result(T value) : storage_(std::in_place_index<0>, std::move(value)) {}
    Result(Err<E> err) : storage_(std::in_place_index<1>, std::move(err.error)) {}

    [[nodiscard]] constexpr bool is_ok() const noexcept { return storage_.index() == 0; }
    [[nodiscard]] constexpr bool is_err() const noexcept { return storage_.index() == 1; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return is_ok(); }

    [[nodiscard]] constexpr T& value() & { return std::get<0>(storage_); }
    [[nodiscard]] constexpr const T& value() const& { return std::get<0>(storage_); }
    [[nodiscard]] constexpr T&& value() && { return std::get<0>(std::move(storage_)); }
    [[nodiscard]] constexpr E& error() & { return std::get<1>(storage_); }
    [[nodiscard]] constexpr const E& error() const& { return std::get<1>(storage_); }

private:
    std::variant<T, E> storage_;
};

} // namespace xanadu
```

---

### Layer 1: `src/net/`（SDL3/ImGui/Lexbor/SQLite 非依存）

- **`src/net/uri.hpp`**：URI 解析・正規化・相対パス解決・Gopher セレクタ分解
- **`src/net/fetcher.hpp`**：同期取得エンジン（`https`, `http`, `gopher`, `gophers`, `file`, `xanadu` スキーム対応）＋ RAII `CurlGlobalGuard`
- **`src/net/async_fetch_pool.hpp`**：ワーカースレッドプールとキャンセル制御（Step 4 で UI と接続、または Step 1〜3 からヘッドレス検証可能）

```cpp
// src/net/uri.hpp
namespace xanadu::net {

enum class Scheme : std::uint8_t { Https, Http, Gopher, Gophers, File, Xanadu };

enum class GopherItemKind : char {
    TextFile = '0', SubMenu = '1', CsoPhoneBook = '2', Error = '3',
    BinHex = '4', DosArchive = '5', Uuencoded = '6', Search = '7',
    Telnet = '8', Binary = '9', Gif = 'g', Image = 'I', HtmlUrl = 'h',
    Info = 'i', Sound = 's'
};

struct ParsedUri {
    Scheme scheme{Scheme::Https};
    std::string host;
    std::uint16_t port{0};          // Default resolved: https=443, http=80, gopher=70, gophers=70
    std::string path;               // Percent-normalized; for file:// holds UTF-8 path
    std::string query;
    std::string fragment;
    GopherItemKind gopher_type{GopherItemKind::SubMenu}; // Parsed from leading /<type><selector>
    std::string gopher_selector;

    [[nodiscard]] std::string canonical_str(bool include_fragment = false) const;
};

enum class UriError : std::uint8_t { Empty, UnsupportedScheme, MalformedAuthority, InvalidPort, RelativeWithoutBase };

Result<ParsedUri, UriError> parse_uri(std::string_view raw_uri);
Result<ParsedUri, UriError> resolve_uri(const ParsedUri& base, std::string_view href);

} // namespace xanadu::net

// src/net/fetcher.hpp
namespace xanadu::net {

struct FetchOptions {
    std::size_t max_body_bytes{10 * 1024 * 1024}; // 10 MiB
    std::uint32_t connect_timeout_ms{10'000};
    std::uint32_t total_timeout_ms{30'000};
    std::filesystem::path xanadu_storage_root;    // Optional local resolver hook
};

struct FetchResponse {
    ParsedUri final_uri;
    int status_code{200};                         // 200 for Gopher/file success
    std::string mime_type;                        // Lowercased, e.g. "text/html", "text/gopher-menu", "text/plain"
    std::string header_charset;                   // From Content-Type charset=..., if present
    std::vector<std::uint8_t> raw_bytes;
    bool is_valid_utf8{false};
};

enum class NetErrorKind : std::uint8_t {
    InvalidUri, ConnectionFailed, TlsError, Timeout, Cancelled,
    ResponseTooLarge, UnsupportedBinaryContent, FileNotFound, LocalXanaduNotFound, HttpError
};

struct NetError {
    NetErrorKind kind;
    std::string message;
    int os_or_curl_code{0};
};

class CurlGlobalGuard {
public:
    CurlGlobalGuard();
    ~CurlGlobalGuard();
    CurlGlobalGuard(const CurlGlobalGuard&) = delete;
    CurlGlobalGuard& operator=(const CurlGlobalGuard&) = delete;
};

class Fetcher {
public:
    explicit Fetcher(FetchOptions defaults = {});
    ~Fetcher();
    Fetcher(Fetcher&&) noexcept;
    Fetcher& operator=(Fetcher&&) noexcept;

    using LocalXanaduLoader = std::function<Result<FetchResponse, NetError>(const ParsedUri&)>;
    void set_xanadu_loader(LocalXanaduLoader loader);

    Result<FetchResponse, NetError> fetch(
        const ParsedUri& uri,
        std::stop_token stop_token = {},
        std::optional<FetchOptions> override_opts = std::nullopt);
};

} // namespace xanadu::net
```

---

### Layer 2: `src/core/`（Xanadu Core & SQLite LinkStore）

- **`src/core/utf8.hpp`**：UTF-8 検証・サニタイズ・コードポイント／書記素クラスタ境界ユーティリティ
- **`src/core/span.hpp`**：`DocumentId`, `SpanRef`, `LogicalRange`, `CoreError`
- **`src/core/buffer_store.hpp`**：不変オリジンバッファ共有レジストリ（ゼロコピー参照基盤）
- **`src/core/piece_table.hpp`**：`Piece`, `PieceTable`（I-space スライス連結・挿入・削除・トランスクルージョン・座標逆引き）
- **`src/core/annotation.hpp`**：`AnnotationId`（世代付き SlotMap ID）, `AnnotationKind`, `AnnotationLayer`, `StandoffAnnotation`, `AnnotationSet`（6 ケース差分補正内蔵）
- **`src/core/document.hpp`**：`XanaduDocument`（`PieceTable` + `AnnotationSet` + `revision` + DOM `id` インデックス）
- **`src/core/link_store.hpp`**：SQLite3 双方向リンクグラフ＋`xanadu://` ローカルノート永続化ストア

```cpp
// src/core/span.hpp
namespace xanadu::core {

struct DocumentId {
    std::string value; // Immutable: "<canonical_uri>#sha256:<16hex>", Mutable xanadu://: "<canonical_uri>"
    auto operator<=>(const DocumentId&) const = default;
};

struct SpanRef {
    DocumentId doc_id;
    std::uint32_t byte_offset{0};
    std::uint32_t byte_length{0};
    [[nodiscard]] constexpr std::uint32_t end_offset() const noexcept { return byte_offset + byte_length; }
    auto operator<=>(const SpanRef&) const = default;
};

struct LogicalRange {
    std::uint32_t start_byte{0};
    std::uint32_t end_byte{0};
    [[nodiscard]] constexpr std::uint32_t length() const noexcept { return end_byte - start_byte; }
    auto operator<=>(const LogicalRange&) const = default;
};

enum class CoreError : std::uint8_t {
    OutOfRange, InvalidUtf8Boundary, UnknownSourceBuffer, ImmutableDocument, DatabaseError, NotFound
};

} // namespace xanadu::core

// src/core/piece_table.hpp
namespace xanadu::core {

enum class BufferSource : std::uint8_t { OriginalSnapshot, LocalAppend, ExternalTransclusion };

struct Piece {
    BufferSource source{BufferSource::OriginalSnapshot};
    DocumentId origin_doc_id;
    std::uint32_t byte_offset{0};
    std::uint32_t byte_length{0};
};

class PieceTable {
public:
    PieceTable(DocumentId self_id, std::shared_ptr<BufferStore> store);

    [[nodiscard]] std::uint32_t byte_length() const noexcept;
    [[nodiscard]] std::span<const Piece> pieces() const noexcept;

    Result<std::monostate, CoreError> insert_utf8(std::uint32_t logical_offset, std::string_view utf8_text);
    Result<std::monostate, CoreError> erase_range(LogicalRange range);
    Result<std::monostate, CoreError> transclude(std::uint32_t logical_offset, const SpanRef& foreign_span);

    [[nodiscard]] Result<std::string, CoreError> materialize_slice(LogicalRange range) const;
    [[nodiscard]] std::string materialize_all() const;

    // Maps an external I-space SpanRef to all live V-space LogicalRanges currently transcluding any overlap of it.
    [[nodiscard]] std::vector<std::pair<LogicalRange, SpanRef>> locate_origin_span(const SpanRef& query) const;
    // Decomposes a V-space LogicalRange into exact constituent I-space SpanRefs (for creating transclusions!).
    [[nodiscard]] Result<std::vector<SpanRef>, CoreError> resolve_to_origin_spans(LogicalRange range) const;
};

} // namespace xanadu::core

// src/core/annotation.hpp
namespace xanadu::core {

struct AnnotationId {
    std::uint32_t slot_index{0};
    std::uint32_t generation{0};
    auto operator<=>(const AnnotationId&) const = default;
};

enum class AnnotationLayer : std::uint8_t { Original = 0, Reader = 1, UserNotes = 2 };

enum class AnnotationKind : std::uint8_t {
    Heading, Paragraph, Preformatted, Blockquote, List, ListItem, HorizontalRule, Container,
    Link, Strong, Emphasis, InlineCode,
    UserHighlight, UserNote, LinkAnchor
};

enum class SpanStickiness : std::uint8_t { Exclusive, Inclusive };

struct StyleOverrides {
    std::optional<std::uint32_t> fg_rgba;
    std::optional<std::uint32_t> bg_rgba;
    bool underline{false};
};

struct StandoffAnnotation {
    AnnotationId id;
    LogicalRange range;
    AnnotationKind kind{AnnotationKind::Paragraph};
    AnnotationLayer layer{AnnotationLayer::Original};
    SpanStickiness stickiness{SpanStickiness::Exclusive};
    std::uint8_t level_or_depth{0};
    bool hidden{false};
    bool preserve_whitespace{false};
    bool navigable{true};
    std::string tag_name;
    std::string dom_id;
    std::vector<std::string> classes;
    std::string href;
    std::string marker_or_note;
    StyleOverrides style;
    std::vector<std::pair<std::string, std::string>> extra_attrs;
};

class AnnotationSet {
public:
    Result<AnnotationId, CoreError> add(StandoffAnnotation ann, std::string_view doc_utf8_for_validation);
    bool remove(AnnotationId id) noexcept;
    [[nodiscard]] const StandoffAnnotation* get(AnnotationId id) const noexcept;
    [[nodiscard]] StandoffAnnotation* get_mut(AnnotationId id) noexcept;

    void rebase_on_edit(std::uint32_t edit_pos, std::uint32_t deleted_len, std::uint32_t inserted_len,
                        std::optional<AnnotationId> target_element = std::nullopt);

    [[nodiscard]] std::vector<const StandoffAnnotation*> query_overlapping(
        LogicalRange range, std::uint8_t active_layer_mask = 0xFF) const;
    [[nodiscard]] std::optional<AnnotationId> find_by_dom_id(std::string_view dom_id) const;
    [[nodiscard]] std::optional<AnnotationId> query_selector_first(std::string_view selector) const;
};

} // namespace xanadu::core

// src/core/link_store.hpp
namespace xanadu::core {

enum class LinkType : std::uint8_t { Hyperlink, Transclusion, UserSpanLink };

struct LinkRecord {
    std::int64_t link_id{0};
    SpanRef source;
    SpanRef target;
    LinkType type{LinkType::Hyperlink};
    std::int64_t created_at_unix_ms{0};
};

class LinkStore {
public:
    static Result<LinkStore, CoreError> open(const std::filesystem::path& db_path); // ":memory:" for tests
    ~LinkStore();
    LinkStore(LinkStore&&) noexcept;
    LinkStore& operator=(LinkStore&&) noexcept;

    Result<std::int64_t, CoreError> put_link(const SpanRef& source, const SpanRef& target, LinkType type);
    Result<std::monostate, CoreError> replace_document_outbound_links(
        const DocumentId& source_doc, std::span<const std::pair<SpanRef, std::pair<SpanRef, LinkType>>> links);

    [[nodiscard]] Result<std::vector<LinkRecord>, CoreError> get_forward_links(const DocumentId& source_doc) const;
    [[nodiscard]] Result<std::vector<LinkRecord>, CoreError> get_backlinks(const DocumentId& target_doc) const;
    [[nodiscard]] Result<std::vector<LinkRecord>, CoreError> get_backlinks_overlapping(const SpanRef& target_span) const;

    // Step 6 persistence for local xanadu:// synthesis documents & user annotations
    Result<std::monostate, CoreError> save_xanadu_document(const class XanaduDocument& doc);
    Result<std::unique_ptr<class XanaduDocument>, CoreError> load_xanadu_document(
        std::string_view canonical_xanadu_uri, std::shared_ptr<BufferStore> store) const;
    [[nodiscard]] Result<std::vector<std::string>, CoreError> list_xanadu_documents() const;
};

} // namespace xanadu::core
```

---

### Layer 3: `src/ingest/`（HTML5 `lexbor` + Gophermap RFC 1436 正規化）

- **`src/ingest/encoding_normalizer.hpp`**：BOM / HTTP header / `<meta>` / Shift_JIS ヒューリスティック判定＋`lexbor/encoding` UTF-8 デコーダ
- **`src/ingest/html_ingest.hpp`**：`lexbor` 反復 DFS トラバーサ＋最小 CSS 解析＋`<script>` 抽出
- **`src/ingest/gopher_ingest.hpp`**：RFC 1436 Gophermap (`1`) および Gopher テキスト (`0`) パーサ
- **`src/ingest/ingest_router.hpp`**：`FetchResponse` からプロトコル・MIME に応じて `IngestOutput` を構築する統一ファサード

```cpp
// src/ingest/ingest_router.hpp
namespace xanadu::ingest {

enum class IngestWarning : std::uint8_t { NonUtf8Converted, LossyReplacementOccurred, DomNodeLimitReached, AnnotationLimitReached };

struct OutboundHrefRecord {
    core::LogicalRange source_range;
    std::string target_canonical_uri;
};

struct IngestOutput {
    std::unique_ptr<core::XanaduDocument> document;
    std::vector<OutboundHrefRecord> outbound_links;
    std::vector<std::string> inline_scripts; // Extracted <script> blocks in document order for Step 5
    std::string detected_encoding{"UTF-8"};
    std::vector<IngestWarning> warnings;
};

enum class IngestError : std::uint8_t { ParserInitFailed, EmptyDocument, UnsupportedFormat };

Result<IngestOutput, IngestError> ingest_response(
    const net::FetchResponse& response,
    std::shared_ptr<core::BufferStore> buffer_store);

} // namespace xanadu::ingest
```

---

### Layer 4: `src/js/`（QuickJS-ng `v0.18.0` サンドボックス & DOM Proxy）

- **`src/js/js_runtime.hpp`**：Pimpl 化された `JsSandboxContext`（`<quickjs.h>` を公開ヘッダから完全隔離）
- **`src/js/dom_proxy.hpp`**：内部バインディング登録（`console.log`, `document.getElementById`, `querySelector`, `textContent`, `setAttribute`, `getAttribute`, `addEventListener`）
- **`src/js/xanadu_api.hpp`**：`window.xanadu` ネイティブ拡張（`getBacklinks()`, `transclude(spanRef)`, `annotate(start, end, tag)`）

```cpp
// src/js/js_runtime.hpp
namespace xanadu::js {

struct SandboxConfig {
    std::size_t memory_limit_bytes{32 * 1024 * 1024}; // 32 MiB
    std::size_t max_stack_bytes{512 * 1024};          // 512 KiB
    std::chrono::milliseconds timeout{500};           // 500 ms per turn
};

struct JsExecStats {
    std::size_t memory_used_bytes{0};
    std::size_t memory_limit_bytes{0};
    double last_exec_ms{0.0};
    bool timed_out{false};
    bool out_of_memory{false};
};

struct JsTurnResult {
    bool ok{true};
    bool dom_mutated{false};
    bool links_mutated{false};
    std::string return_value_or_error;
    std::vector<std::string> console_logs;
    JsExecStats stats;
};

class JsSandboxContext {
public:
    explicit JsSandboxContext(SandboxConfig config = {});
    ~JsSandboxContext();
    JsSandboxContext(JsSandboxContext&&) noexcept;
    JsSandboxContext& operator=(JsSandboxContext&&) noexcept;

    void bind_document(core::XanaduDocument* doc, core::LinkStore* link_store);
    void unbind_document() noexcept;

    JsTurnResult eval_script(std::string_view code, std::string_view filename = "<inline>");
    JsTurnResult dispatch_event(core::AnnotationId target_element, std::string_view event_type);
    [[nodiscard]] JsExecStats current_stats() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::js
```

---

### Layer 5: `src/layout/`（ヘッドレスブロック／インラインレイアウト & ブリッジ幾何計算）

- **`src/layout/text_measurer.hpp`**：`FontRole`, `FontMetrics`, `TextMeasurer`, テスト用 `FixedWidthTextMeasurer`
- **`src/layout/line_breaker.hpp`**：UTF-8 / CJK 禁則対応行折り返しエンジン
- **`src/layout/layout_engine.hpp`**：`DisplayList`, `PositionedGlyphRun`, `DecorationBox`, `SpanRectMap`, `LayoutEngine`
- **`src/layout/bridge_geometry.hpp`**：独立スクロール 2 ペイン間の端吸着・カリング・24 分割四角形ストリップ座標生成

```cpp
// src/layout/layout_engine.hpp
namespace xanadu::layout {

struct Rect {
    float x{0.0f}, y{0.0f}, w{0.0f}, h{0.0f};
    [[nodiscard]] constexpr float right() const noexcept { return x + w; }
    [[nodiscard]] constexpr float bottom() const noexcept { return y + h; }
};

struct TextRunItem {
    Rect doc_rect;
    core::LogicalRange logical_range;
    FontRole font_role{FontRole::Body};
    std::uint32_t rgba_color{0xE6EDF3FF};
    bool underline{false};
    std::optional<core::AnnotationId> interactive_link_id;
    std::optional<core::AnnotationId> interactive_element_id;
};

struct DecorationItem {
    Rect doc_rect;
    std::uint32_t fill_rgba{0};
    std::uint32_t border_rgba{0};
    float border_thickness{0.0f};
    bool left_accent_bar{false}; // For blockquote / transclusion margin bar
};

class SpanRectMap {
public:
    [[nodiscard]] std::vector<Rect> rects_for_logical_range(core::LogicalRange range) const;
    [[nodiscard]] std::vector<Rect> rects_for_origin_span(const core::SpanRef& origin_span) const;
    [[nodiscard]] std::optional<std::uint32_t> hit_test_byte_offset(float doc_x, float doc_y) const;
};

struct LayoutOutput {
    std::uint64_t doc_revision{0};
    float viewport_width{0.0f};
    float total_height{0.0f};
    std::vector<DecorationItem> decorations;
    std::vector<TextRunItem> text_runs;
    SpanRectMap span_rects;
};

struct LayoutConfig {
    float viewport_width{640.0f};
    float page_padding{16.0f};
    float paragraph_gap{10.0f};
    std::uint8_t visible_layer_mask{0x07}; // Bitmask of AnnotationLayer (Original | Reader | UserNotes)
    bool reader_hide_chrome{false};
};

class LayoutEngine {
public:
    [[nodiscard]] LayoutOutput layout_document(
        const core::XanaduDocument& doc,
        const TextMeasurer& measurer,
        const LayoutConfig& config) const;
};

} // namespace xanadu::layout

// src/layout/bridge_geometry.hpp
namespace xanadu::layout {

enum class EndpointPinState : std::uint8_t { Visible, PinnedTop, PinnedBottom };

struct PaneViewportGeometry {
    Rect screen_rect;
    float scroll_y{0.0f};
};

struct BridgeRibbonVisual {
    EndpointPinState left_state{EndpointPinState::Visible};
    EndpointPinState right_state{EndpointPinState::Visible};
    bool draw_cross_curve{true}; // false when both endpoints are off-screen & unhovered
    float left_x{0.0f}, left_y0{0.0f}, left_y1{0.0f};
    float right_x{0.0f}, right_y0{0.0f}, right_y1{0.0f};
    float target_left_doc_y{0.0f};
    float target_right_doc_y{0.0f};
    core::LinkType link_type{core::LinkType::Transclusion};
};

[[nodiscard]] BridgeRibbonVisual compute_bridge_ribbon(
    std::span<const Rect> left_doc_rects,
    const PaneViewportGeometry& left_vp,
    std::span<const Rect> right_doc_rects,
    const PaneViewportGeometry& right_vp,
    core::LinkType link_type,
    bool force_show_when_both_offscreen = false);

} // namespace xanadu::layout
```

---

### Layer 6: `src/ui/`（SDL3 + Dear ImGui `v1.93.1-docking`）

- **`src/ui/font_manager.hpp`**：日本語フォント検出・フォールバックロード（バンドル `NotoSansJP` → Windows `C:\Windows\Fonts\YuGothM.ttc` / `meiryo.ttc` → Linux `/usr/share/fonts/.../NotoSansCJK-Regular.ttc`）＋ `ImGuiTextMeasurer`
- **`src/ui/theme.hpp`**：プロトコルバッジ配色（HTTPS = Mint `#3FB984`, Gopher = Amber `#E3B341`, Xanadu = Cyan `#58A6FF`）とダーク読書テーマ
- **`src/ui/pane_controller.hpp`**：各ペインの状態（履歴スタック、`navigation_seq`、`stop_source`、テキスト選択区間、レイアウトキャッシュ、`JsSandboxContext`）
- **`src/ui/bridge_renderer.hpp`**：隣接ペイン間の共有 I-space `SpanRef`・`LinkStore` 双方向リンクを照合し、`ImDrawList` に 24 分割半透明ベジェリボン＋ホバー発光＋端ピンクリックジャンプを描画
- **`src/ui/inspector_panel.hpp`**：右折りたたみインスペクタ（Backlinks 一覧、Original/Reader/UserNotes レイヤ切替、アクティブ Span 詳細）
- **`src/ui/command_palette.hpp`**：`Ctrl+K` モーダル（URL 遷移、ペイン 2/3 分割、新規 `xanadu://` 合成ノート作成、バックリンクジャンプ）
- **`src/ui/app.hpp`** / **`src/main.cpp`**：SDL3 イベントループ、非同期結果キュー回収、ドラッグ＆ドロップ・トランスクルージョン統合

---

## 3. Step 1〜6 ファイル作成リスト・オフラインテスト項目・完了条件 (DoD)

### Step 1: Project Skeleton & Headless Network Layer (`src/net/`)
- **作成ファイル**:
  - [NEW] `CMakeLists.txt`, `CMakePresets.json`, `.gitignore`
  - [NEW] `src/core/result.hpp`
  - [NEW] `src/net/uri.hpp`, `src/net/uri.cpp`
  - [NEW] `src/net/fetcher.hpp`, `src/net/fetcher.cpp`
  - [NEW] `src/net/async_fetch_pool.hpp`, `src/net/async_fetch_pool.cpp`
  - [NEW] `src/cli_fetch_main.cpp`（最小ヘッドレス CLI ランナー `xanadu-fetch`）
  - [NEW] `tests/test_net.cpp`
  - [NEW] `tests/fixtures/hello.html`, `tests/fixtures/sample.gophermap`, `tests/fixtures/sample_binary.bin`（先頭に NUL バイトを含むバイナリ拒否検証用）
- **オフラインテスト項目 (`tests/test_net.cpp`)**:
  1. `https://`, `http://`, `gopher://`（ポート省略時 70・Item Type 抽出・デフォルト `'1'`）、`gophers://`、`file://`（Windows ドライブレター `file:///C:/...` と POSIX `file:///home/...` の両方）、`xanadu://notes/test` の URI パース・正規化・相対 URI 解決テスト。
  2. `file://` フィクスチャ読み込みによる正常 UTF-8 判定・MIME 推定テスト。
  3. `max_body_bytes` 上限超過時の `NetErrorKind::ResponseTooLarge` 中断テスト。
  4. `sample_binary.bin` 読み込み時の `NetErrorKind::UnsupportedBinaryContent` 拒否テスト。
  5. `std::stop_source` キャンセル済みトークン渡し時の即時 `NetErrorKind::Cancelled` テスト。
  6. `AsyncFetchPool` で複数 `file://` ジョブを並列投入し完了通知を回収するスレッド安全性テスト。
  7. 環境変数 `XANADU_RUN_LIVE_TESTS=1` 設定時のみ走る opt-in ライブ通信テスト（既定ではスキップされ完全オフライン通過）。
- **完了条件 (DoD)**:
  - Windows (MSVC + Ninja) および Linux で CMake Configure & Build が警告エラーなく通る。
  - ネットワーク遮断環境で `ctest --output-on-failure` が 100% パスする。

---

### Step 2: Xanadu Core & SQLite Link Graph (`src/core/`)
- **作成ファイル**:
  - [NEW] `src/core/utf8.hpp`, `src/core/utf8.cpp`
  - [NEW] `src/core/span.hpp`
  - [NEW] `src/core/buffer_store.hpp`, `src/core/buffer_store.cpp`
  - [NEW] `src/core/piece_table.hpp`, `src/core/piece_table.cpp`
  - [NEW] `src/core/annotation.hpp`, `src/core/annotation.cpp`
  - [NEW] `src/core/document.hpp`, `src/core/document.cpp`
  - [NEW] `src/core/link_store.hpp`, `src/core/link_store.cpp`
  - [NEW] `tests/test_core.cpp`
- **オフラインテスト項目 (`tests/test_core.cpp`)**:
  1. 日本語 UTF-8 文字列（3 バイト漢字・かな、4 バイト絵文字 `🌐`、結合文字 `か`+`U+3099`）に対する `is_codepoint_boundary` と途中バイト指定時の `CoreError::InvalidUtf8Boundary` 拒否テスト。
  2. 文書 A から文書 B へのゼロコピー `transclude`（`BufferStore` 内の原文メモリ番地不変確認）および、トランスクルージョン文の真ん中へのテキスト割り込み挿入後の `locate_origin_span` 分割追従テスト。
  3. `AnnotationSet::rebase_on_edit` の全 6 ケース（前方・後方・内包・完全削除 Tombstone 化・左重複・右重複）網羅テスト＋ランダム編集ファズテスト（1,000 回の挿入/削除後も全アノテーションが正当な UTF-8 境界かつ $0 \le S \le E \le \text{len}$ を満たす不変条件検証）。
  4. `LinkStore`（`:memory:` および一時ファイル DB 再オープン永続性）の前方リンク・バックリンク・範囲重複バックリンククエリ検証。
- **完了条件 (DoD)**:
  - `test_net`, `test_core` がともにオフラインで全件グリーン。`src/core/` に UI/ネットワーク依存ゼロ。

---

### Step 3: Unified WWW & Gopher Ingest (`src/ingest/`)
- **作成ファイル**:
  - [NEW] `src/ingest/encoding_normalizer.hpp`, `src/ingest/encoding_normalizer.cpp`
  - [NEW] `src/ingest/html_ingest.hpp`, `src/ingest/html_ingest.cpp`
  - [NEW] `src/ingest/gopher_ingest.hpp`, `src/ingest/gopher_ingest.cpp`
  - [NEW] `src/ingest/ingest_router.hpp`, `src/ingest/ingest_router.cpp`
  - [NEW] `tests/fixtures/wiki_article.html`（見出し `h1-h3`、段落、`<a href>` 相対/絶対、`<code>/<pre>`、`<ul>/<li>`、`<blockquote>`、`<nav>`、`<script>`、`id`/`class` を含む日本語混じり記事）
  - [NEW] `tests/fixtures/malformed_deep.html`（未閉じタグ、`<table>` 破壊、深い `<div>` ネストを含む異常系 HTML）
  - [NEW] `tests/fixtures/shift_jis_page.html`（`<meta charset="Shift_JIS">` 付き実 CP932 バイト列フィクスチャ）
  - [NEW] `tests/fixtures/floodgap_style.gophermap`（`i` アスキーアート行、`0` テキスト、`1` サブメニュー、`7` 検索、`h` の `URL:https://...` クロスプロトコルリンク、`3` エラー、末尾 `.` 行を含む RFC 1436 フィクスチャ）
  - [NEW] `tests/fixtures/gopher_article.txt`（タブ文字を含む Gopher Type `0` プレーンテキスト記事）
  - [NEW] `tests/test_ingest.cpp`
- **オフラインテスト項目 (`tests/test_ingest.cpp`)**:
  1. `wiki_article.html` から抽出された UTF-8 本文、各 `AnnotationKind` 区間、`<base>` 相対 URL 解決済み `outbound_links`、`<script>` 抽出順序の検証。
  2. `floodgap_style.gophermap` が HTML と全く同じ `XanaduDocument` 型へ変換され、`h` 行（`URL:https://...`）が正規化された HTTPS リンクになること・末尾 `.` が本文に混入しないことの検証。
  3. `gopher_article.txt`（Item Type `0`）が誤ってタブ区切りメニュー扱いされず `Preformatted` 全文として取り込まれる検証。
  4. `shift_jis_page.html` が文字化けせず正当な UTF-8 日本語へ変換される検証。
  5. `malformed_deep.html` および 5,000 段ネスト生成 HTML でクラッシュ・スタックオーバーフロー・メモリリークが起きない検証。
- **完了条件 (DoD)**:
  - `test_net`, `test_core`, `test_ingest` 全通過。HTML と Gopher が単一の `XanaduDocument` 出力契約を満たす。

---

### Step 4: Headless Layout + SDL3/ImGui Shell & Transpointing Ribbons (`src/layout/`, `src/ui/`)
- **作成ファイル**:
  - [NEW] `src/layout/text_measurer.hpp`
  - [NEW] `src/layout/line_breaker.hpp`, `src/layout/line_breaker.cpp`
  - [NEW] `src/layout/layout_engine.hpp`, `src/layout/layout_engine.cpp`
  - [NEW] `src/layout/bridge_geometry.hpp`, `src/layout/bridge_geometry.cpp`
  - [NEW] `tests/test_layout.cpp`
  - [NEW] `src/ui/theme.hpp`, `src/ui/font_manager.hpp`, `src/ui/font_manager.cpp`
  - [NEW] `src/ui/pane_controller.hpp`, `src/ui/pane_controller.cpp`
  - [NEW] `src/ui/bridge_renderer.hpp`, `src/ui/bridge_renderer.cpp`
  - [NEW] `src/ui/app.hpp`, `src/ui/app.cpp`, `src/main.cpp`
- **オフラインテスト項目 (`tests/test_layout.cpp`)**:
  1. `FixedWidthTextMeasurer` を用いた英語単語折り返し・日本語 CJK 文字折り返し・行頭禁則文字（`、` `。` `」`）追い出しテスト。
  2. 複数行に跨るスパンおよび外部トランスクルージョン `SpanRef` に対する `SpanRectMap` の複数行矩形取得・`hit_test_byte_offset` 逆引きテスト。
  3. `compute_bridge_ribbon` の全スクロール状態テスト（両端可視、片側上端はみ出し `PinnedTop`、片側下端はみ出し `PinnedBottom`、両端画面外時のカリング判定）。
- **完了条件 (DoD)**:
  - `test_layout` が GPU/ディスプレイ無し環境で 100% パスする。
  - `xanadu-browser` 実行ファイルが起動し、日本語フォント表示・Omnibar（プロトコル色バッジ付き）・左右 2 ペイン分割・独立スクロールにリアルタイム追従する半透明ベジェリボンとホバーハイライトが動作する。

---

### Step 5: QuickJS-ng Sandbox & Minimal DOM Proxy (`src/js/`)
- **作成ファイル**:
  - [NEW] `src/js/js_runtime.hpp`, `src/js/js_runtime.cpp`
  - [NEW] `src/js/dom_proxy.hpp`, `src/js/dom_proxy.cpp`
  - [NEW] `src/js/xanadu_api.hpp`, `src/js/xanadu_api.cpp`
  - [NEW] `tests/fixtures/interactive_dom.html`
  - [NEW] `tests/test_js.cpp`
  - [MODIFY] `src/ui/pane_controller.{hpp,cpp}`, `src/ui/app.cpp`（ページスクリプト実行・クリック時の `dispatch_event("click")` → `revision` 変化検知 → 再レイアウト接続、ステータスバーへの JS ヒープ/実行時間表示）
- **オフラインテスト項目 (`tests/test_js.cpp`)**:
  1. 無限ループ `while (true) {}` および Promise 無限マイクロタスク連鎖が設定タイムアウト（テストでは高速化のため `50ms` および標準 `500ms`）以内に確実中断し `stats.timed_out == true` を返すテスト。
  2. メモリボム `const a = []; try { while(true) a.push("x".repeat(1024*1024)); } catch(e) { while(true){} }` が `32 MiB` 上限でキャッチ不能終了しプロセスがクラッシュしないテスト。
  3. 無限再帰 `function f(){ return f(); } f();` が `512 KiB` スタック上限で安全に例外終了するテスト。
  4. OS アクセス遮断検証（`typeof std === "undefined" && typeof os === "undefined" && typeof fetch === "undefined"`）。
  5. `document.getElementById`, `document.querySelector`, `textContent` 読み書き、`setAttribute`、`addEventListener("click", ...)`、および親要素書き換えで破棄された古い DOM 参照を触ってもクラッシュしない世代付きハンドル安全性テスト（＋コンテキスト破棄時の JS オブジェクトリークゼロ検証）。
  6. `window.xanadu.getBacklinks()`, `window.xanadu.transclude(...)`, `window.xanadu.annotate(start, end, tag)` が `XanaduDocument` と `LinkStore` に反映され `dom_mutated == true` となるテスト。
- **完了条件 (DoD)**:
  - `test_js` を含む全ヘッドレステストがパスし、UI 上で DOM 書き換えによる再レイアウトとステータスバーの QuickJS 統計表示が動作する。

---

### Step 6: End-to-End Xanadu Workflow Polish
- **作成ファイル**:
  - [NEW] `src/ui/inspector_panel.hpp`, `src/ui/inspector_panel.cpp`
  - [NEW] `src/ui/command_palette.hpp`, `src/ui/command_palette.cpp`
  - [NEW] `tests/test_e2e_workflow.cpp`（ヘッドレス E2E ワークフロー検証！）
  - [MODIFY] `src/ui/pane_controller.{hpp,cpp}`, `src/ui/bridge_renderer.{hpp,cpp}`, `src/ui/app.{hpp,cpp}`（ドラッグ＆ドロップ・トランスクルージョン、`xanadu://` 自動保存／起動時復元、3 ペイン分割対応）
- **オフラインテスト項目 (`tests/test_e2e_workflow.cpp`)**:
  1. フィクスチャ HTML（Pane 1 相当）とフィクスチャ Gophermap（Pane 2 相当）を取り込み、両者から部分スパンを `xanadu://notes/research` 文書へ `transclude` ＋ ユーザーメモ追記 ＋ `UserHighlight` 付与を実行。
  2. 一時ファイル SQLite DB へ永続化して全メモリインスタンスを破棄後、DB を再オープンして `xanadu://notes/research` をロードし、原文コピーなしでトランスクルージョン本文・スタンドオフ装飾・双方向バックリンク・`BridgeGeometry` リボン接続が 1 バイトの狂いもなく完全復元されることを検証。
- **完了条件 (DoD)**:
  - `docs/SPEC.md` Section 4 Step 6 の全受け入れ条件（HTTPS ペイン＋Gopher ペインから `xanadu://` ノートへの D&D トランスクルージョン、再起動後の復元、Backlinks インスペクタ、Original/Reader/UserNotes レイヤ切替、`Ctrl+K` コマンドパレット）を達成し、全 `ctest` スイートがクリーンに通過する。

---

## 4. 実装エージェントへ 1 ステップずつ渡せる作業単位（サブタスク分割）

各ステップは [AGENTS.md](file:///home/antigravity/stu2230085-maker/xanadu-browser/AGENTS.md) の **One Step, One Module** 原則に従い、前のステップの `cmake --build` と `ctest --output-on-failure` が 100% パスしてから次へ進む独立 PR / コミット単位になっている。

| サブタスク ID | 対象モジュール | 実装スコープ要約 | ゲート条件（次へ進む条件） |
|---|---|---|---|
| **Task 1** | Build Skeleton & `src/net/` | ルート `CMakeLists.txt`（vcpkg ターゲット正規化・`doctest`・コンパイラ警告/UTF-8 フラグ）、`Result<T,E>`、`uri.{hpp,cpp}`、`fetcher.{hpp,cpp}`（`CURLOPT_PROTOCOLS_STR` 制限・サイズ/バイナリ防御・`file://` 対応）、`async_fetch_pool.{hpp,cpp}`、`tests/test_net.cpp` | `cmake --build` 成功 ＆ オフライン `ctest -R test_net --output-on-failure` 全件パス |
| **Task 2** | `src/core/` | `utf8.{hpp,cpp}`、`span.hpp`、`buffer_store.{hpp,cpp}`、`piece_table.{hpp,cpp}`、世代付き SlotMap `annotation.{hpp,cpp}`（6 ケース差分補正）、`document.{hpp,cpp}`、SQLite WAL `link_store.{hpp,cpp}`、`tests/test_core.cpp` | `test_net` + `test_core` 全件パス（1,000 回ランダム編集ファズテスト含む） |
| **Task 3** | `src/ingest/` | `encoding_normalizer.{hpp,cpp}`（`lexbor/encoding` による Shift_JIS 等 → UTF-8 正規化）、反復 DFS `html_ingest.{hpp,cpp}`、RFC 1436 `gopher_ingest.{hpp,cpp}`、`ingest_router.{hpp,cpp}`、HTML/Gopher フィクスチャ群、`tests/test_ingest.cpp` | `test_net` + `test_core` + `test_ingest` 全件パス（壊れた HTML・Shift_JIS・Gopher Type `0`/`1`/`h` 検証） |
| **Task 4A** | `src/layout/` (Headless) | `text_measurer.hpp`、CJK 禁則対応 `line_breaker.{hpp,cpp}`、`layout_engine.{hpp,cpp}`（`DisplayList` + `SpanRectMap`）、4 状態端吸着 `bridge_geometry.{hpp,cpp}`、`tests/test_layout.cpp` | UI コードを書く前にヘッドレス `test_layout` が単体で 100% パス |
| **Task 4B** | `src/ui/` Shell & Bridge | `FetchContent` で `imgui` (`v1.93.1-docking`) 追加、日本語フォントローダ、Omnibar、2 ペイン `PaneController`、`AsyncFetchPool` フレーム統合、24 分割四角形＋ベジェ輪郭 `BridgeRenderer`、`xanadu-browser` 実行ファイル | 全既存テスト維持＋`xanadu-browser` で 2 ペイン並置スクロール追従リボン描画確認 |
| **Task 5** | `src/js/` | `FetchContent` (`EXCLUDE_FROM_ALL`, `QJS_BUILD_LIBC=OFF`) で `quickjs-ng` (`v0.18.0`) 追加、Pimpl `js_runtime.{hpp,cpp}`（32MB / 512KB stack / 500ms interrupt）、世代付き `dom_proxy.{hpp,cpp}`、`xanadu_api.{hpp,cpp}`、`tests/test_js.cpp`、UI イベント＆ステータスバー接続 | 無限ループ・メモリボム・スタックボム・リーク検証を含む `test_js` 全件パス |
| **Task 6** | E2E Polish (`src/ui/` + Persistence) | D&D トランスクルージョン、`LinkStore` への `xanadu://` 合成ノート保存・起動時自動復元、右 `InspectorPanel`（Backlinks / 3 レイヤ切替 / Span 座標）、`Ctrl+K` `CommandPalette`、`tests/test_e2e_workflow.cpp` | 全 6 テストスイート（`test_net`, `test_core`, `test_ingest`, `test_layout`, `test_js`, `test_e2e_workflow`）がオフラインで完全パス |

---

## Verification Plan

### Automated Tests
各ステップ完了ごとに以下のコマンドを実行し、ゼロ警告エラー・全テスト通過を確認する：

```bash
# Configure (vcpkg manifest mode + Ninja)
cmake -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_TOOLCHAIN_FILE="${VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake"

# Build all targets
cmake --build build

# Run full offline test suite
ctest --test-dir build --output-on-failure
```

Linux CI / 開発環境では加えて AddressSanitizer + UndefinedBehaviorSanitizer ビルド（`-DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"`）を Step 2・Step 3・Step 5 で実行し、`lexbor` や `quickjs-ng` C バインディング境界でのメモリリーク・UAF がゼロであることを機械的に証明する。

### Manual Verification (Step 4B〜Step 6)
1. `xanadu-browser` を起動し、Pane 1 で `https://`（またはローカル HTML フィクスチャ）、Pane 2 で `gopher://`（またはローカル Gophermap フィクスチャ）を開き、Omnibar のプロトコルバッジ色（Mint / Amber / Cyan）と日本語グリフ描画を確認する。
2. Pane 3（または新規ペイン）で `xanadu://notes/demo` を開き、Pane 1 と Pane 2 からそれぞれ文章をドラッグ＆ドロップしてトランスクルージョンを作成、各ペインを独立に上下スクロールさせてベジェリボンが Omnibar にはみ出さず滑らかに追従・上下端へピン吸着し、ピンクリックで該当箇所へジャンプすることを確認する。
3. アプリを一度終了して再起動し、`xanadu://notes/demo` と双方向バックリンク、およびブリッジリボンが欠損なく復元されることを確認する。
