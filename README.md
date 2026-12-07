# Web API プラグイン

TVTest を LAN 内のスマートフォンや PC のブラウザから操作するためのプラグインです。
チャンネル切替・音量・消音・BonDriver(チューナー)の切替に加え、
ウィンドウの表示倍率・全画面表示と字幕表示のオン/オフを REST API と
Server-Sent Events (SSE) で提供します。

外部ライブラリには依存せず、Winsock による最小限の HTTP/1.1 サーバーを
プラグイン内に実装しています。

リポジトリ: <https://github.com/klm923/TVTest-WebAPI>

## 主な機能

- ブラウザ用の操作画面 (`http://<PC の IP>:8765/`)
- チャンネル一覧の取得と選択 (UHF / BS / CS の切替に対応)
- BonDriver の列挙と切替
- 音量の取得・設定、消音の切替
- 表示倍率 (25% / 50% / 100%) の切替と全画面表示
- 字幕プラグイン (TVCaptionMod2) の有効/無効による字幕表示の切替
- チャンネル・サービス・BonDriver・音量・表示倍率の変更を SSE で通知
- トークン認証 (Bearer / `X-Api-Token` / クエリ `token`)

## 対応環境

- TVTest (Win32 / x64)
- Windows 10 / 11
- 最新のブラウザ (iPhone Safari / Chrome / Edge など)

## ビルド

`WebAPI.sln` を Visual Studio で開くか、同梱の `build.ps1` を使用します。
TVTest 本体と同じビット数 (Win32 / x64) でビルドしてください。
出力は `bin\<Platform>\Release\WebAPI.tvtp` です。

### 必要なもの

- Visual Studio 2017 以降 (C++ によるデスクトップ開発)
- Windows 10 SDK

### PowerShell

```powershell
# Win32 と x64 の両方をビルド
.\build.ps1

# 片方だけビルド
.\build.ps1 -Platform x64
```

### Visual Studio

`WebAPI.sln` を開き、`Release` / `Win32` または `Release` / `x64` を選択してビルドします。

## インストール

1. `WebAPI.tvtp` を TVTest のプラグインフォルダ (`Plugins`) にコピーします。
   - x64 版 TVTest: `bin\x64\Release\WebAPI.tvtp`
   - 32bit 版 TVTest: `bin\Win32\Release\WebAPI.tvtp`
2. TVTest を起動し、プラグインメニューから `Web API` を有効にします。
3. プラグインの設定ダイアログでバインドアドレス・ポート・API トークンを確認します。

既定では `127.0.0.1` にバインドするため、同じ PC のブラウザからのみ接続できます。
LAN 内のスマートフォンなどから操作する場合は、バインドアドレスを `0.0.0.0` に変更してください。

設定は `WebAPI.tvtp` と同じフォルダの `WebAPI.ini` に保存されます。
プラグインは既定では無効です。一度有効にすると、その状態が `WebAPI.ini` の
`Enabled` に保存され、次回起動時は自動的に有効に戻ります。
TVTest 側のプラグイン一覧の保存に失敗した場合でも、この設定から復元されます。

### 設定項目

| 項目 | 既定値 | 説明 |
| --- | --- | --- |
| バインドアドレス | `127.0.0.1` | 同じ PC からのみ接続する場合は既定のまま。LAN 内の機器から接続する場合は `0.0.0.0` に変更します。 |
| ポート番号 | `8765` | 1〜65535。 |
| API トークン | 初回に自動生成 | 32 桁の 16 進数。設定ダイアログの「生成」で再生成できます。 |

字幕連携の設定は `WebAPI.ini` にのみ存在します。

| 項目 | 既定値 | 説明 |
| --- | --- | --- |
| `Enabled` | `0` | 前回終了時のプラグイン有効状態。有効にすると `1` が保存され、次回起動時に自動で有効になります。 |
| `CaptionPlugin` | `TVCaptionMod2.tvtp` | 字幕のオン/オフに使用するプラグインのファイル名。 |
| `CaptionWindowClass` | `TVTest TVCaption2` | 字幕プラグインが有効なときに作成するウィンドウのクラス名。通常は変更不要です。 |

初回起動時にトークンが自動生成され、`WebAPI.ini` に保存されます。
`0.0.0.0` にバインドした場合は、必要に応じて Windows ファイアウォールの受信規則を追加してください。

## ブラウザからの利用

同じ PC から使う場合は、次の URL を開きます。

```
http://127.0.0.1:8765/
```

LAN 内のスマートフォンなどから使う場合は、設定でバインドアドレスを `0.0.0.0` に変更し、
PC の IP アドレスを確認して次の URL を開きます。

```
http://192.168.0.10:8765/
```

初回は API トークンの入力画面が表示されます。設定ダイアログに表示されている
トークンを入力すると、以降はブラウザの `localStorage` に保存されます。

画面では次の操作ができます。

- BonDriver の選択と更新
- 放送波 (地デジ / BS / CS) の切替
- チャンネル一覧からの選択
- 前後のチャンネルへの移動
- 音量スライダーとミュート
- 表示倍率 25 / 50 / 100 (%) と全画面表示
- 字幕 ON / OFF

### 画面例

iPhone の Safari で表示した例です。

<p align="center">
  <img src="docs/screenshot.png" alt="iPhone での操作画面" width="320">
</p>

## 字幕の切り替えについて

字幕のオン/オフは、字幕プラグイン `TVCaptionMod2.tvtp` の有効/無効を切り替えることで
実現しています。そのため、TVTest のプラグインメニューで字幕プラグインを手動で
有効/無効にした場合も、その状態がそのまま反映されます。

TVTest は終了時に有効なプラグインの一覧を保存するため、API で字幕をオフにしたまま
終了すると、次回起動時も字幕プラグインは無効になります。再び字幕を表示するには、
API で ON にするか、TVTest のプラグインメニューから有効にしてください。

字幕プラグインを使用しない場合は、`WebAPI.ini` の `[Settings]` セクションで
`CaptionPlugin` を空にしてください。字幕関連の API は失敗しますが、他の機能は
そのまま利用できます。

## API

### 認証

`/` と `/favicon.ico` 以外のすべての API でトークンが必要です。
次のいずれかの方法で指定します。

```
Authorization: Bearer <token>
X-Api-Token: <token>
GET /api/v1/status?token=<token>
```

トークンが一致しない場合は `401 Unauthorized` を返します。

### エンドポイント一覧

| メソッド | パス | 説明 |
| --- | --- | --- |
| GET | `/api/v1/status` | 現在の状態を取得 |
| GET | `/api/v1/drivers` | BonDriver の一覧を取得 |
| GET | `/api/v1/channels?driver=<name>` | 指定 BonDriver のチャンネル一覧を取得 |
| POST | `/api/v1/channel` | チャンネルを選択、または前後のチャンネルへ移動 |
| GET | `/api/v1/volume` | 音量と消音状態を取得 |
| PUT / POST | `/api/v1/volume` | 音量を設定 |
| POST | `/api/v1/mute` | 消音を設定 |
| GET | `/api/v1/window` | 表示倍率・全画面状態を取得 |
| PUT / POST | `/api/v1/window` | 表示倍率・全画面表示を設定、または全画面表示をトグル |
| GET | `/api/v1/caption` | 字幕の表示状態を取得 |
| PUT / POST | `/api/v1/caption` | 字幕のオン/オフを設定、またはトグル |
| GET | `/api/v1/events` | SSE で状態変更を受信 |

### GET /api/v1/status

現在の BonDriver、チューニング空間、チャンネル、サービス、音量、ウィンドウ状態、
字幕状態を返します。

```json
{
  "driver": "BonDriver_Spike.dll",
  "driverConnected": true,
  "space": 0,
  "numSpaces": 3,
  "spaces": [
    { "index": 0, "name": "地上デジタル", "type": "terrestrial" },
    { "index": 1, "name": "BS", "type": "bs" },
    { "index": 2, "name": "CS", "type": "cs" }
  ],
  "channel": {
    "space": 0,
    "index": 12,
    "name": "TOKYO MX1",
    "physicalChannel": 16,
    "remoteControlKeyId": 9,
    "networkId": 32391,
    "transportStreamId": 16400,
    "serviceId": 23608,
    "disabled": false
  },
  "service": { "name": "TOKYO MX1", "serviceId": 23608 },
  "volume": 50,
  "mute": false,
  "window": { "maximized": false, "fullscreen": false, "zoom": 100 },
  "caption": { "enabled": true, "plugin": "TVCaptionMod2.tvtp" }
}
```

チャンネル未選択の場合は `channel` と `service` が `null` になります。

### GET /api/v1/drivers

BonDriver のファイル名一覧と現在使用中の BonDriver を返します。

```json
{
  "current": "BonDriver_Spike.dll",
  "drivers": [
    { "name": "BonDriver_Spike.dll", "current": true },
    { "name": "BonDriver_PT3.dll", "current": false }
  ]
}
```

### GET /api/v1/channels

指定した BonDriver のチューニング空間とチャンネルを返します。
`driver` を省略した場合は現在の BonDriver を使用します。

```json
{
  "driver": "BonDriver_Spike.dll",
  "spaces": [
    {
      "index": 0,
      "name": "地上デジタル",
      "type": "terrestrial",
      "channels": [
        {
          "index": 12,
          "name": "TOKYO MX1",
          "physicalChannel": 16,
          "remoteControlKeyId": 9,
          "networkId": 32391,
          "transportStreamId": 16400,
          "serviceId": 23608,
          "disabled": false
        }
      ]
    }
  ]
}
```

`index` は BonDriver のチャンネルインデックスです。
`spaces[].index` はチューニング空間のインデックスです。

チャンネルファイル (`.ch2`) が存在しない BonDriver では、一覧取得のために
BonDriver を一時的に読み込むことがあります。この処理には時間がかかり、
チューナー使用中は失敗することがあります。

### POST /api/v1/channel

チャンネルを選択します。BonDriver を同時に切り替えることもできます。

```json
{
  "driver": "BonDriver_Spike.dll",
  "space": 0,
  "channel": 12,
  "serviceId": 23608
}
```

| フィールド | 必須 | 説明 |
| --- | --- | --- |
| `driver` | 任意 | BonDriver のファイル名。省略時は現在の BonDriver。 |
| `space` | 必須 | チューニング空間のインデックス。 |
| `channel` | 必須 | BonDriver のチャンネルインデックス。 |
| `serviceId` | 任意 | 選択するサービスの ID。省略時は最初のサービス。 |
| `strict` | 任意 | `true` にすると指定サービスが存在しない場合に失敗します。 |

前後のチャンネルへ移動する場合は `direction` を指定します。

```json
{ "direction": "up" }
```

`up` / `next` で次のチャンネル、`down` / `prev` / `previous` で前のチャンネルへ移動します。
レスポンスは更新後の `/api/v1/status` と同じ形式です。

### GET /api/v1/volume

```json
{ "volume": 50, "mute": false }
```

### PUT /api/v1/volume

```json
{ "volume": 30 }
```

音量は 0〜100 に丸められます。消音状態の場合は消音が解除されます。

### POST /api/v1/mute

```json
{ "mute": true }
```

### GET /api/v1/window

```json
{ "maximized": false, "fullscreen": false, "zoom": 100 }
```

`fullscreen` は全画面表示の状態です。
`zoom` は表示倍率 (% 単位) で、TVTest の [倍率] メニューと同じ値です。
再生していない場合は `0` になります。
`maximized` は画面全体を覆っている状態で、全画面表示中も `true` になります。

### PUT / POST /api/v1/window

表示倍率を指定します。TVTest の [倍率] メニューと同じ動作で、
放送画面のサイズに対する倍率になります。全画面表示中でも指定した倍率に切り替わります。

```json
{ "scale": 50 }
```

`scale` は `25` / `50` / `100` のいずれかです。それ以外の値は `400` になります。

全画面表示 (Alt+Enter 相当) にする場合は `fullscreen` を指定します。

```json
{ "fullscreen": true }
```

`maximized` は以前のバージョンとの互換用で、`fullscreen` と同じ全画面表示を設定します。
全画面表示中の `fullscreen` / `maximized` の指定は、状態を維持します。

パラメータを省略した場合は全画面表示をトグルします。
レスポンスは更新後の `/api/v1/status` と同じ形式です。

### GET /api/v1/caption

```json
{ "enabled": true, "plugin": "TVCaptionMod2.tvtp" }
```

`enabled` は字幕プラグインが有効かどうかを表します。
TVCaptionMod2 が導入されていない場合は `false` になります。

### PUT / POST /api/v1/caption

```json
{ "enabled": false }
```

パラメータを省略した場合は字幕表示をトグルします。
`enabled` を省略する以外の値 (`"abc"` など) は `400` になります。
レスポンスは更新後の `/api/v1/status` と同じ形式です。

字幕の切り替えは字幕プラグインの有効/無効で行うため、結果は TVTest の
プラグイン設定にも保存されます。

### GET /api/v1/events

SSE のストリームを開きます。接続直後に `status` イベントとして現在の状態が送信されます。
以降はチャンネル・サービス・BonDriver・音量の変更時と、API で表示倍率・
全画面表示・字幕を変更したときに `status` イベントが送信されます。

```
event: status
data: {"driver":"BonDriver_Spike.dll", ...}

```

30 秒ごとにコメント行 (`: ping`) を送信して接続を維持します。

JavaScript の例:

```js
const es = new EventSource(
  "http://192.168.0.10:8765/api/v1/events?token=" + encodeURIComponent(token)
);
es.addEventListener("status", (e) => {
  const status = JSON.parse(e.data);
  console.log(status);
});
```

### curl の例

```bash
TOKEN=0123456789abcdef0123456789abcdef

# 状態取得
curl -H "X-Api-Token: $TOKEN" http://192.168.0.10:8765/api/v1/status

# BonDriver 一覧
curl -H "X-Api-Token: $TOKEN" http://192.168.0.10:8765/api/v1/drivers

# チャンネル一覧
curl -H "X-Api-Token: $TOKEN" \
  "http://192.168.0.10:8765/api/v1/channels?driver=BonDriver_Spike.dll"

# チャンネル選択
curl -X POST -H "X-Api-Token: $TOKEN" -H "Content-Type: application/json" \
  -d '{"space":0,"channel":12}' \
  http://192.168.0.10:8765/api/v1/channel

# 次のチャンネル
curl -X POST -H "X-Api-Token: $TOKEN" -H "Content-Type: application/json" \
  -d '{"direction":"up"}' \
  http://192.168.0.10:8765/api/v1/channel

# 音量設定
curl -X PUT -H "X-Api-Token: $TOKEN" -H "Content-Type: application/json" \
  -d '{"volume":30}' \
  http://192.168.0.10:8765/api/v1/volume

# 表示倍率を 50% に変更
curl -X POST -H "X-Api-Token: $TOKEN" -H "Content-Type: application/json" \
  -d '{"scale":50}' \
  http://192.168.0.10:8765/api/v1/window

# 全画面表示にする
curl -X POST -H "X-Api-Token: $TOKEN" -H "Content-Type: application/json" \
  -d '{"fullscreen":true}' \
  http://192.168.0.10:8765/api/v1/window

# 字幕をオフ
curl -X POST -H "X-Api-Token: $TOKEN" -H "Content-Type: application/json" \
  -d '{"enabled":false}' \
  http://192.168.0.10:8765/api/v1/caption

# SSE
curl -N -H "X-Api-Token: $TOKEN" http://192.168.0.10:8765/api/v1/events
```

## セキュリティ上の注意

- 本プラグインは LAN 内での利用を想定しています。インターネットには公開しないでください。
- 既定では `127.0.0.1` にバインドされるため、同じ PC からのみ接続できます。
  LAN 内に公開する場合は、必要性を確認したうえで `0.0.0.0` に変更してください。
- トークンを知っていれば誰でも操作できます。第三者に知られないよう管理してください。
- 通信は HTTP (暗号化なし) です。信頼できるネットワークでのみ使用してください。
- 外出先から操作したい場合は、ルーターのポート転送ではなく VPN (Tailscale / WireGuard など) を使用してください。
- API トークンは `WebAPI.ini` に平文で保存されます。ファイルのアクセス権限に注意してください。

## 制限事項

- HTTPS には対応していません。
- API の同時実行数は接続ごとのスレッドで処理されます。大量の同時接続は想定していません。
- SSE の同時接続数は 32 です。
- チャンネル一覧の取得は UI スレッドで実行されるため、BonDriver の読み込み中は
  TVTest の操作が一時的に固まる場合があります。
- 録画関連の操作、EPG、映像表示などの API は提供していません。
- 表示倍率の変更は TVTest の [倍率] メニューと同じ動作のため、映像を再生していないときは
  ウィンドウサイズは変わりません。
- 字幕のオン/オフは `TVCaptionMod2.tvtp` の有効/無効で実現しています。
  字幕プラグインが導入されていない場合、字幕関連の API は利用できません。

## ライセンス

MIT License です。詳細は [LICENSE](LICENSE) を参照してください。

`sdk/TVTestPlugin.h` と `sdk/TVTestInterface.h` は TVTest SDK に含まれるヘッダーで、
TVTest SDK のライセンス条件に従います。詳細は `sdk/TVTestSDK.txt` を参照してください。

TVCaptionMod2 は本リポジトリには含まれません。別途、配布元から入手してください。
