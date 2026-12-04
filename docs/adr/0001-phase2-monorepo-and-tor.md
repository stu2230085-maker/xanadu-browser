# Phase 2A & Phase 2B 詳細アーキテクチャ設計書・アトミック実装計画

## Goal Description

[AGENTS.md](file:///home/antigravity/stu2230085-maker/xanadu-browser/AGENTS.md)、[docs/SPEC.md](file:///home/antigravity/stu2230085-maker/xanadu-browser/docs/SPEC.md)、[docs/PLAN.md](file:///home/antigravity/stu2230085-maker/xanadu-browser/docs/PLAN.md)、[docs/ROADMAP.md](file:///home/antigravity/stu2230085-maker/xanadu-browser/docs/ROADMAP.md) に基づき、既存のフラットな `src/` 構成から将来の Phase 3〜4 まで破綻なくスケールする **`libs/` + `apps/` モジュラーモノレポ構成（Phase 2A）** へ移行し、続けて **DNS リーク・クリアネットフォールバック・回路相関を構造的に封じる Tor プライバシー層（Phase 2B）** を実装する。

```mermaid
flowchart TD
    subgraph Apps["apps/ (Thin Presentation & CLI Shells)"]
        DESKTOP["apps/desktop (SDL3 + Dear ImGui ONLY)"]
        CLI["apps/cli (Headless Fetch & Diagnostics)"]
    end

    subgraph EngineLayer["Rank 60: Headless Browser Orchestrator"]
        ENGINE["Xanadu::engine (Workspace, TabManager, NavigationHistory, SessionStore, CommandBus)"]
    end

    subgraph FeatureLayers["Ranks 30-45: Protocol, Layout & Sandboxed JS"]
        JS["Rank 45: Xanadu::js (QuickJS-ng v0.18.0 + 100ms Timer Quantization)"]
        LAYOUT["Rank 40: Xanadu::layout (LayoutEngine, LineBreaker, SpanRectMap, BridgeGeometry)"]
        PROTO["Rank 40: Xanadu::protocols (HTML5 lexbor, Shift_JIS, Gopher RFC 1436)"]
        NET["Rank 30: Xanadu::net (libcurl, Manual Hop Redirects, socks5h, Fail-Closed)"]
    end

    subgraph BaseLayers["Ranks 10-25: Privacy, Core & Foundation"]
        PRIV["Rank 25: Xanadu::privacy (TorPolicy, StreamIsolation, TrackerBlocker, ControlPort)"]
        CORE["Rank 20: Xanadu::core (PieceTable, SpanRef, AnnotationSet, LinkStore)"]
        FOUND["Rank 10: Xanadu::foundation (Result, Utf8, SHA256/HMAC, Config, EventBus)"]
    end

    DESKTOP --> ENGINE
    CLI --> ENGINE
    ENGINE --> JS
    ENGINE --> LAYOUT
    ENGINE --> PROTO
    ENGINE --> NET
    ENGINE --> PRIV
    ENGINE --> CORE
    JS --> CORE
    LAYOUT --> CORE
    PROTO --> NET
    PROTO --> CORE
    NET --> PRIV
    NET --> FOUND
    PRIV --> FOUND
    CORE --> FOUND
```

---

## User Review Required

> [!IMPORTANT]
> **実装着手前の主要設計決定（確認ポイント）**
> 1. **ゼロ外部暗号依存での `SAFECOOKIE` 認証**：[AGENTS.md](file:///home/antigravity/stu2230085-maker/xanadu-browser/AGENTS.md) Rule 5（Windows で OpenSSL を引かない・不要な外部依存を増やさない）を守るため、`libs/foundation` に RFC 6234 / RFC 4231 テストベクタ検証済みの純 C++20 `sha256` / `hmac_sha256`（約 130 行）＋ OS 標準 CSPRNG（Windows `BCryptGenRandom` / Linux `getrandom`）を実装し、Tor `SAFECOOKIE` 認証と Stream Isolation ハッシュの双方に共用します。
> 2. **デフォルト Tor ルーティングモードとポートプリセット**：初期モードは `RoutingMode::AutoOnion`（クリアネットは通常接続、`.onion` は自動的に `socks5h://127.0.0.1:9050` 経由かつ未起動時は **Fail-Closed** で即時エラー停止）とし、UI からワンクリックで `TorOnly`（全通信 Tor 強制）やポート `9150`（Tor Browser 同梱 SOCKS ポート）へ切り替え可能にします。
> 3. **Tor セッションのディスク痕跡防止（プライバシー安全側デフォルト）**：`SessionStore`（SQLite タブ復元）において、`.onion` タブおよび `TorOnly` モード中の閲覧履歴はデフォルトでディスク保存対象から除外（`persist_tor_history = false`、設定で変更可）し、ユーザーが明示的に `xanadu://` 合成ノートへトランスクルージョンしたものだけを永続化します。

---

## Open Questions

> [!NOTE]
> 設計上の未解決矛盾はありませんが、以下のデフォルト値を変更したい場合はお知らせください：
> - **タイマー丸め粒度（Tor / Privacy Hardening 有効時）**：`100 ms`（Tor Browser の `privacy.resistFingerprinting` と同等の丸め幅）
> - **手動リダイレクト最大ホップ数**：`5 ホップ`（各ホップで `.onion` ↔ クリアネット境界チェック・トラッカー照合・`Referer` 除去を実施）

---

## 1. 6つの難所に対する詳細設計決定

### 難所 1：大規模モノレポ化（`cmake/XanaduTargets.cmake` と依存 DAG 強制・`libs/engine` 境界）

#### 1-A. インクルード空間の物理分離と CMake レベルの DAG 強制
各モジュール `libs/<mod>/` を以下の統一レイアウトに分離する：
- **公開ヘッダ**：`libs/<mod>/include/xanadu/<mod>/*.hpp`（利用側は常に `#include <xanadu/core/document.hpp>` のように名前空間付きパスでインクルードする）
- **非公開実装**：`libs/<mod>/src/*.{hpp,cpp}`（`dom_proxy.hpp` 等の `<quickjs.h>` を含む内部ヘッダは `src/` に閉じ込め、`PUBLIC` インクルードパスから物理的に不可視化する）
- **単体テスト**：`libs/<mod>/tests/test_<mod>.cpp`

`cmake/XanaduTargets.cmake` の `xanadu_add_library()` マクロ内で **Configure 時の機械的ガード** を実行する：
```cmake
# cmake/XanaduTargets.cmake (抜粋)
function(xanadu_add_library)
    cmake_parse_arguments(XLIB "" "NAME;DAG_RANK" "SOURCES;PUBLIC_DEPS;PRIVATE_DEPS" ${ARGN})
    set(_target "xanadu_${XLIB_NAME}")
    add_library(${_target} STATIC ${XLIB_SOURCES})
    add_library(Xanadu::${XLIB_NAME} ALIAS ${_target})
    set_target_properties(${_target} PROPERTIES XANADU_DAG_RANK "${XLIB_DAG_RANK}")

    # 1. Headless UI 混入禁止チェック + 2. 厳格トポロジカル順序（循環依存・逆流の物理遮断）
    foreach(_dep IN LISTS XLIB_PUBLIC_DEPS XLIB_PRIVATE_DEPS)
        if(_dep MATCHES "^(SDL3|.*imgui.*)$")
            message(FATAL_ERROR "Headless violation: libs/${XLIB_NAME} must NOT depend on UI target '${_dep}'")
        endif()
        if(TARGET "${_dep}")
            get_target_property(_dep_rank "${_dep}" XANADU_DAG_RANK)
            if(_dep_rank AND NOT (_dep_rank LESS XLIB_DAG_RANK))
                message(FATAL_ERROR
                    "DAG violation: Xanadu::${XLIB_NAME} (rank ${XLIB_DAG_RANK}) cannot depend on "
                    "${_dep} (rank ${_dep_rank}). Dependencies must flow strictly upward.")
            endif()
        endif()
    endforeach()

    target_include_directories(${_target}
        PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_link_libraries(${_target}
        PUBLIC  xanadu_compiler_flags ${XLIB_PUBLIC_DEPS}
        PRIVATE ${XLIB_PRIVATE_DEPS}
    )
endfunction()
```
さらに `SDL3` と `Dear ImGui` の `FetchContent` / `find_package` 自体をルート `CMakeLists.txt` から剥がして **`apps/desktop/CMakeLists.txt` のローカルスコープ内のみに移動** するため、`libs/` 配下からはターゲット名すら見えない構造になる。

#### 1-B. `app.cpp` から `libs/engine` への完全状態剥離
現在 [app.cpp](file:///home/antigravity/stu2230085-maker/xanadu-browser/src/ui/app.cpp) が抱えている状態管理をすべて `libs/engine` へ移し、`apps/desktop` を純粋な描画・入力アダプタに薄層化する：

| 責務 | 移行先クラス (`libs/engine`) | `apps/desktop` に残る処理 |
|---|---|---|
| ペイン分割（1〜3 ペイン）と各ペイン内の複数タブ管理 | `Workspace`, `PaneModel`, `TabManager`, `TabState` | タブバー描画、ペイン矩形計算、`ImDrawList` 描画 |
| 戻る／進む履歴スタックとキャンセル制御 (`stop_source`, `nav_seq`) | `NavigationHistory`, `Workspace::navigate()` | `<` / `>` ボタンと Omnibar `InputText` イベント発火 |
| 非同期取得結果の回収 → `protocols::ingest` → `LinkStore` 登録 → JS 実行 | `Workspace::tick()` | フレーム冒頭で `workspace_.tick()` を 1 回呼ぶだけ |
| ドラッグ＆ドロップ選択スパンからのゼロコピートランスクルージョン＋保存 | `Workspace::transclude_span()` | ImGui DragDrop ペイロード受け渡しのみ |
| 起動時の開いていたペイン・タブ・設定・ノートの保存／復元 | `SessionStore`（SQLite テーブル群） | 起動時 `restore_session()` / 終了時 `save_session()` 呼び出し |
| `Ctrl+K` アクション登録・フィルタ・実行 | `CommandBus` | モーダルポップアップ表示と選択時の `execute(id)` 呼び出し |

---

### 難所 2：Tor プロキシの「絶対漏らさない」トランスポート設計（`libs/privacy` × `libs/net`）

#### 2-A. 型レベルでの `socks5h://` 強制と `.onion` 自動強制・Fail-Closed
1. **`Socks5hEndpoint` 値オブジェクト**：
   - `Socks5hEndpoint::parse(std::string_view)` はスキームが厳密に `socks5h://`（大文字小文字正規化後）である場合のみ成功する。`socks5://`（ローカル DNS 解決による漏洩危険あり）・`socks4://`・`http://` は `PrivacyError::InsecureProxySchemeRejected` として構築時点で拒否する。
   - `libcurl` 設定時には `CURLOPT_PROXY`（`"socks5h://host:port"`）と `CURLOPT_PROXYTYPE`（`CURLPROXY_SOCKS5_HOSTNAME`）を二重指定し、さらに `CURLOPT_DNS_CACHE_TIMEOUT = 0L` でプロセス内 DNS キャッシュ汚染を無効化する。
2. **ルーティング判定表と Fail-Closed 保証**：
   - ホスト末尾が `.onion`（または単体 `onion` 誤指定防止正規化後 `.onion` サフィックス）であるリクエストは、`RoutingMode` が `AutoOnion` / `TorOnly` のときは必ず `RouteAction::ProxySocks5h` を返し、万一 `RoutingMode::Direct` で Tor 無効設定の場合でもクリアネットへは絶対に出さず **`RouteAction::BlockFailClosed`（`NetErrorKind::OnionRequiresTor`）** を返す。
   - `RouteAction::ProxySocks5h` の通信でプロキシ接続失敗（`CURLE_COULDNT_CONNECT`, `CURLE_PROXY` 等）が発生した際、`libs/net` は即座に `NetErrorKind::TorProxyUnavailable` を返して終了する（**クリアネットへのフォールバック経路そのものがコード上に存在しない**）。

#### 2-B. Stream Isolation（`IsolateSOCKSAuth` 分離キー設計と `NEWNYM` 回路ローテーション）
- Tor の `SOCKSPort` はデフォルトで `IsolateSOCKSAuth` が有効であり、SOCKS5 認証の `(username, password)` ペアが異なる通信を必ず別回路（別 Exit / Rendezvous）に分離する。
- RFC 1929 の 255 バイト長制限を絶対に超えないよう、以下の決定論的かつ短い資格情報を生成し、`CURLOPT_PROXYUSERNAME` / `CURLOPT_PROXYPASSWORD`（コロン区切りバグのない個別オプション）で渡す：
  - `IsolationContext { uint64_t tab_id; std::string first_party_domain; }`
  - `username = "xnd-" + std::to_string(tab_id) + "-" + hex16(hmac_sha256(session_salt_, first_party_domain))`（最大約 40 バイト）
  - `password = "ep-" + std::to_string(epoch)`（`epoch` は `StreamIsolationManager::rotate_circuits()` 呼び出しのたびにインクリメント）
- **重要エッジケース対策（Keep-Alive ソケット再利用の防止）**：`NEWNYM` 実行時に `epoch` をインクリメントするだけでなく、各ワーカースレッドの `Fetcher` が `last_seen_epoch != current_epoch` を検知した瞬間に保持中の `CURL*` ハンドルを `curl_easy_cleanup` + `curl_easy_init` で再生成し、古い Tor 回路に紐づいた HTTP Keep-Alive ソケットを 100% 破棄する。

#### 2-C. 手動ホップ検証によるクロス境界リダイレクト遮断と `Referer` ストリップ
- `libcurl` の自動追従（`CURLOPT_FOLLOWLOCATION`）を **`0L`（無効）** に変更し、`Fetcher::fetch` 内で最大 `5 ホップ` の手動リダイレクトループを回す：
  1. `301/302/303/307/308` 応答時、`Location` ヘッダを `resolve_uri(current_uri, location)` で解決。
  2. `PrivacyPolicy::validate_redirect(from_uri, to_uri)` を実行：
     - **`is_onion(from_uri) != is_onion(to_uri)`**（クリアネット → `.onion` または `.onion` → クリアネット）：自動追跡による匿名性剥奪・DNS 漏洩を防ぐため **`NetErrorKind::CrossBoundaryRedirectBlocked` で即時遮断**。
     - 非ネットワークスキーム（`file://`, `xanadu://`）へのリダイレクト：**即時遮断**。
     - Hardened/Tor モードでのクリアネット `https://` → `http://` ダウングレード：**即時遮断**。
  3. 遷移先 `to_uri` に対しても再度 `TrackerBlocker` と `evaluate_route` を通し、`Referer` ヘッダはオリジン変化時および Tor/Hardened モード時は完全に送出しない。

```cpp
// libs/privacy/include/xanadu/privacy/tor_policy.hpp
namespace xanadu::privacy {

enum class RoutingMode : std::uint8_t { Direct, AutoOnion, TorOnly };
enum class RouteAction : std::uint8_t { DirectClearnet, ProxySocks5h, BlockTracker, BlockFailClosed };

enum class PrivacyError : std::uint8_t {
    EmptyEndpoint, InsecureProxySchemeRejected, InvalidHostOrPort,
    OnionRequiresTor, CrossBoundaryRedirectBlocked, InsecureDowngradeBlocked
};

class Socks5hEndpoint {
public:
    static Result<Socks5hEndpoint, PrivacyError> parse(std::string_view uri); // Accepts ONLY socks5h://host:port
    [[nodiscard]] const std::string& host() const noexcept { return host_; }
    [[nodiscard]] std::uint16_t port() const noexcept { return port_; }
    [[nodiscard]] std::string canonical_url() const; // "socks5h://127.0.0.1:9050"
private:
    std::string host_{"127.0.0.1"};
    std::uint16_t port_{9050};
};

struct RouteDecision {
    RouteAction action{RouteAction::DirectClearnet};
    std::optional<Socks5hEndpoint> proxy;
    std::string socks_username;
    std::string socks_password;
    std::uint64_t isolation_epoch{0};
    bool strip_referer{true};
    bool normalize_headers{false};
    bool ephemeral_no_cookies{false};
    std::string block_reason;
};

[[nodiscard]] bool is_onion_host(std::string_view host) noexcept;

} // namespace xanadu::privacy
```

---

### 難所 3：Tor ControlPort (9051) クライアントと任意プロセス管理

#### 3-A. 非ブロッキング・タイムアウト付きソケット & `SAFECOOKIE` 認証
- Windows (`Winsock2`: `WSAPoll`) / Linux (`POSIX`: `poll`) を薄い内部ラッパ `ControlSocket`（RAII クローズ、読み書きタイムアウト既定 `2000 ms`）で抽象化する。
- `TorControlClient` がサポートするプロトコルフロー：
  1. `PROTOCOLINFO 1\r\n` → `METHODS` と `COOKIEFILE` パスを解析。
  2. `SAFECOOKIE` 対応かつクッキーファイル（32 バイト）読込可の場合：
     - OS CSPRNG で 32 バイト `client_nonce` を生成し `AUTHCHALLENGE SAFECOOKIE <Hex(client_nonce)>\r\n` を送信。
     - 応答の `SERVERHASH` を定数時間比較で検証（鍵 `"Tor safe cookie authentication server-to-client hash"`、メッセージ `cookie || client_nonce || server_nonce` の HMAC-SHA256）。不一致なら即座にソケット切断（MITM 防止）。
     - 鍵 `"Tor safe cookie authentication client-to-server hash"` で `client_hash` を計算し `AUTHENTICATE <Hex(client_hash)>\r\n` を送信。
  3. パスワード設定時は `AUTHENTICATE "<escaped>"\r\n`、テスト用 `NULL` 時は `AUTHENTICATE\r\n` にフォールバック。
  4. `request_newnym()`：`SIGNAL NEWNYM\r\n` を送信しつつ、Tor 側の 10 秒レート制限に合わせたクールダウン残り時間（`cooldown_remaining_ms`）を返し、`StreamIsolationManager::rotate_circuits()` と連動させる。
  5. `query_bootstrap_phase()` / `query_circuits()`：`GETINFO status/bootstrap-phase` と `GETINFO circuit-status` を構造体へパースする。

#### 3-B. 任意 `tor` 子プロセス管理（ゾンビ・孤児プロセス完全防止）
- ブラウザ本体に Tor バイナリは同梱せず、ユーザーが設定で `tor_executable_path` を指定した場合のみ `TorProcessManager` が起動する：
  - 共通引数として Tor 標準の親プロセス死活監視オプション **`__OwningControllerProcess <browser_pid>`** を付与。
  - **Linux**：シェルを介さない `fork()` + `execv()` を用い、子プロセス側で `prctl(PR_SET_PDEATHSIG, SIGTERM)` を設定。停止時は `SIGTERM` → `waitpid(..., WNOHANG)` ポーリング → タイムアウト時 `SIGKILL` + `waitpid` 回収で `<defunct>` ゾンビプロセスを確実にゼロにする。
  - **Windows**：`CreateProcessW(..., CREATE_NO_WINDOW, ...)` で起動直後に `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` 付き Win32 Job Object に割り当て、ブラウザ異常終了時でも OS カーネルが確実に子 `tor.exe` を回収する。

---

### 難所 4：軽量トラッカー遮断＆指紋正規化（`libs/privacy` × `libs/js`）

#### 4-A. 省メモリ・ゼロアロケーション `TrackerBlocker`
- 逆順文字列の単純ソートでは ASCII コード順 `' - ' (0x2D) < ' . ' (0x2E)` に起因する境界バグが起きうるため、**単一連続アリーナ文字列 (`std::string arena_`) ＋ ソート済みスライス配列 (`std::vector<DomainSlice>`) に対するラベル単位二分探索** を採用する：
  - ドメイン 50,000 件でもメモリ使用量は約 `1.1 MB`（ヒープ確保はロード時の 2 回のみ）。
  - 照合時は `sub.ad.tracker.example` に対し `std::string_view` のドット位置を先頭から進めながら（`sub.ad.tracker.example` → `ad.tracker.example` → `tracker.example`）ソート済み配列を `std::binary_search` する。**クエリ時のヒープ確保 0 回・約 100ns** で完全一致＋全サブドメイン一致を正確に判定できる。
  - 標準 `/etc/hosts` 形式（`0.0.0.0 host` / `127.0.0.1 host`）、プレーンドメインリスト、および簡易 Adblock 形式（`||domain.example^`）のパーサと、同一ファーストパーティ通信を誤遮断しないルールを備える。

#### 4-B. HTTP ヘッダ統一と QuickJS-ng タイマー精度丸め
- **HTTP ヘッダ統一 (`PrivacyHeaders`)**：Tor / Hardened モード時は OS 種別を漏らさない統一 `User-Agent`（Firefox ESR 128 互換定数）、`Accept-Language: en-US,en;q=0.5`、`Referer` 無効、Cookie 無効を強制する。
- **QuickJS-ng タイマー丸め (`libs/js`)**：
  - `quickjs-ng` `v0.18.0` の `quickjs.c` 実コード調査により、`performance.now` プロパティ単体は `configurable: false, writable: false` だが、**`globalThis.performance` オブジェクト自体は `configurable: true, writable: true`** であることを確認済み。
  - `SandboxConfig::timer_granularity_ms`（Tor / Hardened 時は `100`、通常時は `0`）が `> 0` のとき、コンテキスト初期化時（ページスクリプト実行前）に：
    1. `globalThis.performance`（および `window.performance`）を丸め済み C 関数ベースの `{ now(), timeOrigin }` オブジェクトへ丸ごと差し替えて `Object.freeze` する。
    2. `Date.now()` だけでなく **`new Date()`（引数なし）および `Date()` 関数呼び出し** もクロージャ内に隠蔽したネイティブ `OrigDate` を使って `Math.floor(OrigDate.now() / G) * G` を返すラッパコンストラクタに置換し、`new Date().getTime()` 経由のバイパスも完全に塞ぐ。

---

### 難所 5：完全オフライン自動テスト戦略（ループバック モックサーバー群）

外部ネットワークや実機 `tor` デーモンに一切依存せず `ctest` で 100% 検証するため、`tests/support/`（テスト専用ヘルパライブラリ）にエフェメラルポート（`127.0.0.1:0` → OS 自動割当で並列テスト競合ゼロ）で動作する 2 つの軽量モックサーバーを実装する：

1. **`MockSocks5Server`（RFC 1928 + RFC 1929 準拠）**：
   - 受信した SOCKS5 ネゴシエーションと `CONNECT` リクエストを全件記録：
     - **`atyp == 0x03`（DOMAINNAME）の検証**：`.onion` やホスト名がローカル DNS 解決（`0x01` IPv4 / `0x04` IPv6）されず、ドメイン文字列のまま SOCKS5 トンネルへ渡されたことをバイト単位で証明する。
     - **Stream Isolation 検証**：Tab 1 (`example.com`) と Tab 2 (`example.com`)、および Tab 1 (`other.org`) で SOCKS5 の `(username, password)` がすべて異なること、さらに `NEWNYM` 後に新しい接続と新しいパスワードが使われることを検証する。
     - **クロス境界リダイレクト検証**：モックサーバーから `HTTP/1.1 302 Found\r\nLocation: http://evil.onion/\r\n\r\n`（または `.onion` から `https://clearnet.example/`）を返し、`Fetcher` が 2 ホップ目を送信する前に `CrossBoundaryRedirectBlocked` で遮断することを検証する。
     - **Fail-Closed 検証**：閉じたポートを指定した状態で `.onion` や `TorOnly` リクエストを実行し、クリアネットへ一切接続せず `TorProxyUnavailable` になることを検証する。
2. **`MockTorControlServer`（`control-spec.txt` 準拠）**：
   - 一時 32 バイト Cookie ファイルを生成し、`PROTOCOLINFO 1` → `AUTHCHALLENGE SAFECOOKIE`（本物の HMAC-SHA256 計算）→ `AUTHENTICATE` → `SIGNAL NEWNYM` → `GETINFO status/bootstrap-phase` / `circuit-status` を応答する。偽の `SERVERHASH` を返した際にクライアントが即切断する異常系もテストする。

---

## 2. Proposed Changes（モジュール・ファイル一覧）

### Phase 2A (`phase2a/modular-monorepo`)
- **Build & CMake**:
  - [NEW] `cmake/XanaduTargets.cmake`
  - [MODIFY] `CMakeLists.txt`
- **`libs/foundation`** (`DAG_RANK = 10`):
  - [NEW] `libs/foundation/CMakeLists.txt`
  - [NEW] `libs/foundation/include/xanadu/foundation/{result.hpp,utf8.hpp,crypto_sha256.hpp,config.hpp,event_bus.hpp}`
  - [NEW] `libs/foundation/src/{utf8.cpp,crypto_sha256.cpp,config.cpp}`
  - [NEW] `libs/foundation/tests/test_foundation.cpp`
- **`libs/core`** (`DAG_RANK = 20`):
  - [NEW] `libs/core/CMakeLists.txt`
  - [NEW] `libs/core/include/xanadu/core/{span.hpp,buffer_store.hpp,piece_table.hpp,annotation.hpp,document.hpp,link_store.hpp}`
  - [NEW] `libs/core/src/{buffer_store.cpp,piece_table.cpp,annotation.cpp,document.cpp,link_store.cpp}`
  - [NEW] `libs/core/tests/test_core.cpp`
- **`libs/net`** (`DAG_RANK = 30`):
  - [NEW] `libs/net/CMakeLists.txt`
  - [NEW] `libs/net/include/xanadu/net/{uri.hpp,fetcher.hpp,async_fetch_pool.hpp}`
  - [NEW] `libs/net/src/{uri.cpp,fetcher.cpp,async_fetch_pool.cpp}`
  - [NEW] `libs/net/tests/test_net.cpp`
- **`libs/protocols`** (`DAG_RANK = 40`, 旧 `src/ingest/`):
  - [NEW] `libs/protocols/CMakeLists.txt`
  - [NEW] `libs/protocols/include/xanadu/protocols/{encoding_normalizer.hpp,html_ingest.hpp,gopher_ingest.hpp,ingest_router.hpp}`
  - [NEW] `libs/protocols/src/{encoding_normalizer.cpp,html_ingest.cpp,gopher_ingest.cpp,ingest_router.cpp}`
  - [NEW] `libs/protocols/tests/test_protocols.cpp`
- **`libs/layout`** (`DAG_RANK = 40`):
  - [NEW] `libs/layout/CMakeLists.txt`
  - [NEW] `libs/layout/include/xanadu/layout/{text_measurer.hpp,line_breaker.hpp,layout_engine.hpp,bridge_geometry.hpp}`
  - [NEW] `libs/layout/src/{line_breaker.cpp,layout_engine.cpp,bridge_geometry.cpp}`
  - [NEW] `libs/layout/tests/test_layout.cpp`
- **`libs/js`** (`DAG_RANK = 45`):
  - [NEW] `libs/js/CMakeLists.txt`
  - [NEW] `libs/js/include/xanadu/js/js_runtime.hpp`
  - [NEW] `libs/js/src/{dom_proxy.hpp,dom_proxy.cpp,xanadu_api.hpp,xanadu_api.cpp,js_runtime.cpp}`
  - [NEW] `libs/js/tests/test_js.cpp`
- **`libs/engine`** (`DAG_RANK = 60`):
  - [NEW] `libs/engine/CMakeLists.txt`
  - [NEW] `libs/engine/include/xanadu/engine/{navigation_history.hpp,tab_manager.hpp,command_bus.hpp,session_store.hpp,workspace.hpp}`
  - [NEW] `libs/engine/src/{navigation_history.cpp,tab_manager.cpp,command_bus.cpp,session_store.cpp,workspace.cpp}`
  - [NEW] `libs/engine/tests/test_engine.cpp`
- **`apps/cli` & `apps/desktop`** (+ 旧 `src/` 削除):
  - [NEW] `apps/cli/CMakeLists.txt`, `apps/cli/src/main.cpp`
  - [NEW] `apps/desktop/CMakeLists.txt`, `apps/desktop/src/{main.cpp,app.hpp,app.cpp,theme.hpp,font_manager.hpp,font_manager.cpp,bridge_renderer.hpp,bridge_renderer.cpp,inspector_panel.hpp,inspector_panel.cpp,command_palette.hpp,command_palette.cpp}`
  - [DELETE] `src/*`, `tests/test_*.cpp`（`tests/fixtures/*` は共通フィクスチャとして維持）

---

### Phase 2B (`phase2b/tor-privacy`)
- **`libs/privacy`** (`DAG_RANK = 25`):
  - [NEW] `libs/privacy/CMakeLists.txt`
  - [NEW] `libs/privacy/include/xanadu/privacy/{tor_policy.hpp,stream_isolation.hpp,tracker_blocker.hpp,tor_control_client.hpp,tor_process_manager.hpp,privacy_manager.hpp}`
  - [NEW] `libs/privacy/src/{tor_policy.cpp,stream_isolation.cpp,tracker_blocker.cpp,builtin_blocklist.inc,tor_control_client.cpp,tor_process_manager.cpp,privacy_manager.cpp}`
  - [NEW] `libs/privacy/tests/test_privacy.cpp`
- **Offline Mock Tor Servers (`tests/support/`)**:
  - [NEW] `tests/support/CMakeLists.txt`
  - [NEW] `tests/support/include/xanadu/test_support/{mock_socks5_server.hpp,mock_tor_control_server.hpp}`
  - [NEW] `tests/support/src/{mock_socks5_server.cpp,mock_tor_control_server.cpp}`
- **Transport / JS / Engine / UI Integration**:
  - [MODIFY] `libs/net/include/xanadu/net/fetcher.hpp`, `libs/net/src/fetcher.cpp`, [NEW] `libs/net/tests/test_net_tor.cpp`
  - [MODIFY] `libs/js/include/xanadu/js/js_runtime.hpp`, `libs/js/src/js_runtime.cpp`, `libs/js/tests/test_js.cpp`
  - [MODIFY] `libs/engine/include/xanadu/engine/workspace.hpp`, `libs/engine/src/{workspace.cpp,session_store.cpp}`, `libs/engine/tests/test_engine.cpp`
  - [MODIFY] `apps/desktop/src/{theme.hpp,app.cpp,inspector_panel.cpp}` & `apps/cli/src/main.cpp`

---

## 3. Git 運用・アトミックコミット計画表（厳守）

すべてのコミットで `cmake --build` と `ctest --output-on-failure` が通る状態を維持し、各フェーズ完了時に `--no-ff` で `main` にマージ、**ブランチはローカル・リモートとも一切削除しない**。

### Branch 1: `phase2a/modular-monorepo`（全 11 アトミックコミット）

| # | コミットメッセージ (Conventional Commits) | 含まれる論理単位 | 単体ビルド/テスト確認 |
|---|---|---|---|
| 2A-1 | `docs(adr): add Phase 2A monorepo and Phase 2B Tor privacy architecture plan` | `docs/adr/0001-phase2-monorepo-and-tor.md` 保存 | 既存全テスト通過 |
| 2A-2 | `build(cmake): add XanaduTargets.cmake with DAG rank and headless UI guards` | `cmake/XanaduTargets.cmake` 導入 | 既存全テスト通過 |
| 2A-3 | `feat(foundation): extract libs/foundation with Result, UTF-8, SHA-256/HMAC, Config, and EventBus` | `libs/foundation` + `test_foundation` 追加 | `test_foundation` + 既存通過 |
| 2A-4 | `refactor(core): migrate Xanadu core and LinkStore into libs/core` | `libs/core` (`Xanadu::core`) 移行 + `test_core` | 全テスト通過 |
| 2A-5 | `refactor(net): migrate URI parser, Fetcher, and AsyncFetchPool into libs/net` | `libs/net` (`Xanadu::net`) 移行 + `test_net` | 全テスト通過 |
| 2A-6 | `refactor(protocols): migrate HTML5 lexbor and Gopher ingest into libs/protocols` | `libs/protocols` (`Xanadu::protocols`) 移行 + `test_protocols` | 全テスト通過 |
| 2A-7 | `refactor(layout): migrate headless LayoutEngine and BridgeGeometry into libs/layout` | `libs/layout` (`Xanadu::layout`) 移行 + `test_layout` | 全テスト通過 |
| 2A-8 | `refactor(js): migrate QuickJS-ng sandbox into libs/js with private header isolation` | `libs/js` (`Xanadu::js`) 移行 + `test_js` | 全テスト通過 |
| 2A-9 | `feat(engine): add headless Workspace, multi-tab TabManager, SessionStore, and CommandBus` | `libs/engine` (`Xanadu::engine`) 新設 + `test_engine` | `test_engine` 追加・全通過 |
| 2A-10 | `refactor(apps): move CLI and thin SDL3/ImGui multi-tab shell into apps/ and remove legacy src/` | `apps/cli`, `apps/desktop` 移行、旧 `src/` 撤去 | `xanadu-browser`, `xanadu-cli`, 全 7 テスト通過 |
| 2A-11 | `docs(agents): update README and AGENTS.md paths for libs/ and apps/ monorepo` | ドキュメント整合更新 | 全 7 テスト通過 → `main` へ `--no-ff` マージ＆push |

---

### Branch 2: `phase2b/tor-privacy`（全 10 アトミックコミット）

| # | コミットメッセージ (Conventional Commits) | 含まれる論理単位 | 単体ビルド/テスト確認 |
|---|---|---|---|
| 2B-1 | `feat(privacy): add Socks5hEndpoint, RoutingMode, fail-closed policy, and redirect guards` | `libs/privacy` 基本ポリシー・ヘッダ正規化 + `test_privacy` | `test_privacy` 新設・全通過 |
| 2B-2 | `feat(privacy): implement StreamIsolationManager with per-tab/origin SOCKS5 credentials` | `stream_isolation.{hpp,cpp}` + エポックローテーション単体テスト | `test_privacy` 全通過 |
| 2B-3 | `feat(privacy): implement flat-arena TrackerBlocker suffix matcher and baseline rules` | `tracker_blocker.{hpp,cpp}`, `builtin_blocklist.inc` + 単体テスト | `test_privacy` 全通過 |
| 2B-4 | `feat(privacy): implement TorControlClient (SAFECOOKIE/NEWNYM/GETINFO) and TorProcessManager` | ControlPort ソケットクライアント＋子プロセス管理実装 | ビルド＆既存全通過 |
| 2B-5 | `test(privacy): add offline MockTorControlServer tests for SAFECOOKIE, MITM reject, and NEWNYM` | `tests/support/mock_tor_control_server.*` + ControlPort 決定論テスト | `test_privacy` 全通過 |
| 2B-6 | `feat(net): enforce socks5h, stream isolation, manual redirect guard, and fail-closed in Fetcher` | `libs/net` への `Xanadu::privacy` 統合・エポック連動ハンドル刷新 | ビルド＆既存全通過 |
| 2B-7 | `test(net): add offline MockSocks5Server tests proving ATYP=0x03, isolation, and redirect blocking` | `tests/support/mock_socks5_server.*` + `test_net_tor` 新設 | `test_net_tor` 含む全通過 |
| 2B-8 | `feat(js): quantize Date and performance.now timers in privacy hardening mode` | `libs/js` の 100ms タイマー丸め＋`new Date()` ラッパ＋`test_js` 追加 | `test_js` 全通過 |
| 2B-9 | `feat(engine): integrate PrivacyManager, NEWNYM command, and ephemeral Tor session rules` | `libs/engine` 統合（`.onion` 履歴非保存保護、`CommandBus` 連携）+ `test_engine` | `test_engine` 全通過 |
| 2B-10 | `feat(desktop): add .onion badge, Tor status/circuit UI, NEWNYM button, and CLI --tor flags` | `apps/desktop`（紫 `.onion` バッジ・Tor インスペクタ・`Ctrl+K`）＋ `apps/cli` | 全バイナリ＆全テスト通過 → `main` へ `--no-ff` マージ＆push |

---

## Verification Plan

### Automated Tests
各アトミックコミットごとに以下を実行し、1 件の失敗も許さず次コミットへ進む：

```bash
cmake --preset linux-system-debug
cmake --build --preset linux-system-debug
ctest --preset linux-system-debug --output-on-failure

# Headless UI-isolation mechanical check
! rg -n "SDL3|imgui" libs/
```

Phase 2B 完了時点で以下の全 9 テストターゲットが完全オフラインでパスすることをゲート条件とする：
1. `test_foundation`（UTF-8 境界、SHA-256 / HMAC-SHA256 RFC 4231 ベクタ、Config、EventBus）
2. `test_core`（PieceTable ゼロコピートランスクルージョン、6 ケース差分補正、1,000 回ファズ、LinkStore）
3. `test_privacy`（`socks5://` 拒否、`socks5h://` 強制、Stream Isolation キー分離、`TrackerBlocker`、`MockTorControlServer` による `SAFECOOKIE`・不正サーバハッシュ拒否・`NEWNYM`）
4. `test_net`（URI 解析・解決、`file://`、サイズ上限、バイナリ拒否、`AsyncFetchPool`）
5. `test_net_tor`（`MockSocks5Server` による `ATYP == 0x03` DNS 非漏洩証明、タブ別 SOCKS 認証分離、プロキシ停止時の Fail-Closed、クリアネット↔`.onion` リダイレクト遮断、`Referer` 除去）
6. `test_protocols`（HTML5 `lexbor`、Shift_JIS 正規化、RFC 1436 Gophermap / Type `0`、異常系 3,000 段ネスト）
7. `test_layout`（英語/日本語禁則折り返し、`SpanRectMap`、`BridgeGeometry` 端吸着＆カリング）
8. `test_js`（タイムアウト・OOM・スタック上限、世代付きハンドル DOM Proxy、`Date.now()` / `new Date()` / `performance.now()` 100ms 丸め）
9. `test_engine`（マルチタブ・ペイン操作、トランスクルージョン、SQLite セッション復元、`.onion` エフェメラル非保存保護、`CommandBus`）

### Manual / Opt-In Live Verification
- 手元に Tor デーモン（9050/9051）または Tor Browser（9150）がある環境では、`XANADU_RUN_TOR_TESTS=1 ctest -R test_net_tor -V` または `xanadu-cli --tor socks5h://127.0.0.1:9050 https://check.torproject.org/` で実 Tor 通信を確認可能。
