# TvtTape プラグイン

IEEE1394 (i.LINK) で接続した D-VHS デッキを操作し、テープの TS を BonDriver_Pipe へ出力して TVTest で見るプラグインです。PC にある TS ファイルをテープへ書き込むこともできます。

動作を確認したデッキは MITSUBISHI HV-HD500 です。

このリポジトリには、放送をテープに録画する保存プラグイン [Write_Dvhs](#放送をテープに録画するwrite_dvhs) も含まれます。

## 使い方

1. `TvtTape.tvtp` を TVTest のプラグインフォルダー(`Plugins`)に置く
2. TVTest で BonDriver_Pipe(TvtPlay に付属の `BonDriver_Pipe.dll`)を選び、TvtTape を有効にする
3. ステータス行のボタンでデッキを操作する

デッキを開くのは、BonDriver_Pipe を選んでいる間だけです。

## 機能

- ステータス行の操作ボタン(操作が効かないボタンは灰色で表示)
  - VCR デバイス選択
  - 電源 ON/OFF
  - 巻き戻し(REW -> PLAY の切り替え)
  - 再生／一時停止
  - 停止
  - 早送り(FF -> PLAY の切り替え)
  - 録画開始／停止(**テープから PC への取り込み**。TVTest の録画を使います)
- 走行状態(再生 / 一時停止 / 停止 / 巻き戻し / 早送り など)とタイムコード(`HH:MM:SS`)の表示
- 早送り再生／巻き戻し再生時のプレビュー表示
  - TVTest の映像表示領域に、コマ送りの映像を重ねて表示します。縦横比を保ち、余白は黒になります
  - 通常再生に戻るときは、映像が届くまで最後のコマを残します
  - TVTest のフォルダー直下に `TVTestVideoDecoder.ax` が必要です
- BonDriver_Pipe との連携(一時停止／再開の同期、停止時のバッファ消去)
- 録画中に入力が 5 秒以上途切れると、録画を自動で停止
- デバイスの選択は、左端のビデオアイコンから行います。選択は `TvtTape.ini` に保存します

## ファイルからテープへの書き込み

1. 左端のビデオアイコンから「ファイルをテープに書き込む...」を選ぶ
2. ファイルを選び、確認画面で OK を押す

**テープの現在位置から上書きします。** TVTest で録画中は実行できません。

- 対応ファイル: 188 バイトまたは 192 バイトの MPEG-2 TS(`.ts`、`.m2ts`、`.mts`)
  - PCR を含む TS が必要です。複数のサービスを含む TS も書き込めます
- 進み具合はステータス行に表示します。開始の直後は、短い間「書込準備中...」です
- 書き込み中は、送っている映像を TVTest で再生し、タイムコードも表示します
  - 映像は PC から送っている内容です。テープに録れた内容の確認にはなりません
- 中止するには、停止ボタンかメニューの「テープへの書き込みを中止...」を使います
- テープの終端やデッキ本体の停止操作で録画が止まると、書き込みを終了して知らせます
- テープの冒頭には、ファイルの先頭部分が繰り返して録画されることがあります
- コマンド「ファイルをテープに書き込む/中止」をキーなどに割り当てられます

## トラブルシューティング

### アプリが落ちて、再度 TVTest を開いても映像が見られない

- デバイスが不安定になったときにアプリが落ちることがあります
- デバイスがリンクしたままになり、他のアプリからアクセスできなくなることがあります
- ケーブルを抜いて差し直すか、デバイスマネージャーで IEEE1394 のホストコントローラーを一旦無効化して再び有効化してください

## 放送をテープに録画する(Write_Dvhs)

TvtTape とは別の、TVTest の保存プラグイン `Write_Dvhs.dll` です。放送を見ながら、TVTest の録画操作でテープに録画します(録画の書き出し先が、ファイルからテープに変わります)。TvtTape を有効にする必要はありません。

### 使い方

1. `Write_Dvhs.dll` を TVTest のフォルダー(`TVTest.exe` と同じ場所)に置く
2. TVTest の設定の「録画」で、「保存プラグイン」に `Write_Dvhs.dll` を選ぶ
3. デッキが複数ある場合は、「設定...」ボタンで録画先を選ぶ
4. TVTest の録画ボタンで録画を開始・停止する

**テープの現在位置から上書きします。** 選んでいる間の放送の録画はすべてテープに入り、ファイルは作られません。放送をファイルに録画するときは、「使用しない (TS出力)」に戻してください。

BonDriver_Pipe(テープの映像)の録画は取り込みなので、選んだままでも通常どおりファイルに保存します。

### 録画の動き

- 録画を開始した場面から録れます。テープには 1 秒ほど遅れて送り続けます
- テープの冒頭には、録画の開始直後の部分が繰り返して録画されることがあります
- 停止ボタンを押したあとも、遅れているぶんを裏でテープに送ります。TVTest はそのまま操作できます
  - 送り終わるまで、次のテープへの録画は開始できません
  - 送り終わる前に TVTest を終了すると、送り終わってから終了します
- テープの位置や「準備中」などの状態は表示しません

### 放送の録画で気をつけること

- ハイビジョン放送は、デッキを HS モードにしてください
- 1 番組だけを録画するには、TVTest の「現在のサービスのみ保存する」を有効にします。BS/CS は、有効にしないとデッキの上限(HS モードで約 28Mbps)を超える可能性があります
- 字幕やデータ放送を含めるかは、TVTest の録画の設定に従います

### 録画を開始できないとき

理由をメッセージで表示します。別の TVTest の TvtTape など、ほかのアプリがデッキを使っていないか確認してください。

詳しく調べるときは、`Write_Dvhs.dll` と同じ場所の `Write_Dvhs.ini` に次を書きます。`Write_Dvhs.log` に録画の開始・終了と失敗を記録します(既定は記録しません)。

```ini
[Log]
Enable=1
```

## 開発者向け

### ビルド

```powershell
msbuild .\TvtTape.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild .\Write_Dvhs\Write_Dvhs.vcxproj /p:Configuration=Release /p:Platform=x64
```

`msbuild` が PATH にない場合は Visual Studio Developer Command Prompt から実行してください。

### 構成

TvtTape だけで使うもの:

- `TvtTape.cpp` / `TvtTape.h`
  - メインプラグインクラス(`CTvtTape`)。TvtPlay 風ステータス行 UI、タイマー更新、コマンド分岐
- `PipeControl.cpp` / `PipeControl.h`
  - BonDriver_Pipe 制御チャネルアダプタ(`CPipeControl`)。`PAUSE`、`PURGE`、`GET_READY_STATE`
- `PipeMonitor.cpp` / `PipeMonitor.h`
  - 書き込み中の映像を BonDriver_Pipe へ流す(`CPipeMonitor`)
- `StatusView.cpp` / `StatusView.h`
  - ステータス項目レイアウト／入力処理
- `DrawUtil.cpp` / `DrawUtil.h`
  - テーマ色単色描画に使う BMP 描画ヘルパ
- `VideoDecoder.cpp` / `VideoDecoder.h`
  - プレビュー用の映像デコード

Write_Dvhs だけで使うもの:

- `Write_Dvhs/`
  - 保存プラグイン本体

両方で使うもの:

- `VcrDevice.cpp` / `VcrDevice.h`
  - VCR デバイス制御(`CVcrDevice`)。デバイス列挙、トランスポート制御、タイムコード取得
- `TapeWriter.cpp` / `TapeWriter.h`
  - TS をデッキの入力ピンへ送り、録画を指示する(`CTapeWriter`)
- `TapeWriteJob.cpp` / `TapeWriteJob.h`
  - 書き込みを作業スレッドで実行(`CTapeWriteJob`)
- `TsInput.cpp` / `TsInput.h`
  - 送り出す TS の入力(ファイル `CFileTsInput`、放送 `CLiveTsInput`)
- `SourcePacketizer.cpp` / `SourcePacketizer.h`
  - TS を IEEE1394 用の 192 バイトのソースパケットへ変換し、PCR から時刻を付ける
- `DeckLock.h`
  - テープへの録画中であることを TvtTape に伝えるミューテックス名

### TvtTape のボタン画像(BMP 要件)

- 形式: 非圧縮 BMP
- カラーモデル: 1bit モノクロ、または単色化しやすい 32bit BMP
- レイアウト: 横一列 10 アイコン（順序固定）
  - VCR
  - 電源
  - 巻き戻し（REW）
  - 再生／一時停止（PLAY/PAUSE）
  - 停止（STOP）
  - 早送り（FF）
  - 録画（REC）
- サイズ: 正方形アイコン（推奨 16x16 または 20x20）
- 画像サイズ例:
  - 16x16 の場合: 160x16 BMP
  - 20x20 の場合: 200x20 BMP
- 背景: アイコン色と区別できる単色背景
  - 描画時に TVTest の文字色へ再着色されます
- 参照先:
  - 既定は埋め込みリソース `IDB_TVTAPE_BUTTONS`
  - 外部ファイル運用する場合は `TvtTape.ini` の `UI > IconBitmapPath`

### SDK・参考元

- TVTest https://github.com/DBCTRADO/TVTest から `TVTestPlugin.h` を使用し、`StatusView.*`、`DrawUtil.*` を参考にしています。
