# TvtTape プラグイン
IEEE1394 で接続された D-VHS 機器を制御し、機器からの TS ストリームを BonDriver_Pipe.dll へ出力する TVTest プラグインです。TS ファイルを D-VHS のテープへ書き込むこともできます。放送中の番組は、同梱の保存プラグイン `Write_Dvhs.dll` を使うと TVTest の録画操作でテープに録画できます。

## 構成

- `TvtTape.cpp` / `TvtTape.h`
  - メインプラグインクラス（`CTvtTape`）
  - TvtPlay 風ステータス行 UI、タイマー更新、コマンド分岐
- `VcrDevice.cpp` / `VcrDevice.h`
  - VCR デバイス制御クラス（`CVcrDevice`）
  - デバイス列挙、トランスポート制御、タイムコード取得
- `TapeWriter.cpp` / `TapeWriter.h`
  - TS ファイルをデッキの入力ピンへ送り、録画を指示する（`CTapeWriter`）
- `PipeMonitor.cpp` / `PipeMonitor.h`
  - 書き込み中の映像を BonDriver_Pipe へ流す（`CPipeMonitor`）
- `TapeWriteJob.cpp` / `TapeWriteJob.h`
  - 書き込みを作業スレッドで実行（`CTapeWriteJob`）
- `TsInput.cpp` / `TsInput.h`
  - 送り出すTSの入力(ファイル `CFileTsInput`、放送 `CLiveTsInput`)
- `Write_Dvhs/`
  - TVTest の保存プラグイン(放送をテープに録画)
- `DeckLock.h`
  - テープへの録画中であることを TvtTape に伝えるミューテックス名
- `SourcePacketizer.cpp` / `SourcePacketizer.h`
  - TS を IEEE1394 用の 192 バイトのソースパケットへ変換し、PCR から時刻を付ける
- `PipeControl.cpp` / `PipeControl.h`
  - BonDriver_Pipe 制御チャネルアダプタ（`CPipeControl`）
  - `PAUSE`、`PURGE`、`GET_READY_STATE`
- `StatusView.cpp` / `StatusView.h`
  - ステータス項目レイアウト／入力処理
- `DrawUtil.cpp` / `DrawUtil.h`
  - テーマ色単色描画に使う BMP 描画ヘルパ

## 現在の機能

- TVTest プラグイン出力: `TvtTape.tvtp`
- TVTest 保存プラグイン出力: `Write_Dvhs.dll`([放送のテープへの録画](#放送のテープへの録画))
- デッキを開くのは、BonDriver_Pipe を選んでいる間だけ
- ステータス行の操作ボタン:
  - VCR デバイス選択
  - 電源 ON/OFF トグル
  - 巻き戻し（トグル: REW -> PLAY）
  - 再生／一時停止トグル
  - 停止
  - 早送り（トグル: FF -> PLAY）
  - 録画開始／録画停止トグル
  - 操作が効かないボタンは灰色で表示
- TS ファイルのテープへの書き込み（[テープへの書き込み](#テープへの書き込み)）
- ステータス表示:
  - 走行状態（再生 / 一時停止 / 停止 / 巻き戻し / 早送り など）
  - タイムコード（`HH:MM:SS`）
- VCR デバイスの選択:
  - ステータス行左端のビデオアイコンをクリック
  - デバイスを選択
  - 選択結果は `TvtTape.ini` に保存
  - デバイスを開き直す
- ボタン BMP の読み込み:
  - まず埋め込みリソース `IDB_TVTAPE_BUTTONS` を使用
  - リソースが無効な場合は `TvtTape.ini` の `UI > IconBitmapPath` を使用
  - どちらも使えない場合はテキスト表示へフォールバック
- BonDriver_Pipe 連携:
  - Pause/Resume 同期
  - 停止時 Purge
- 早送り再生／巻き戻し再生時のプレビュー表示
  - TVTest の映像表示領域に枠なしのコマ送り映像を重ねて表示
  - 映像の縦横比を維持し、余白は黒で表示。リサイズ・全画面切り替えに追従
  - 通常再生への復帰時は、メイン映像ストリームの到着まで最後のコマを保持
  - 表示するにはTVTestフォルダー直下にTVTestVideoDecoder.axを用意する必要があります
- TS 入力断による自動録画停止:
  - 録画中の bitrate 0Mbps を監視
  - 5 秒以上 0 が続くと自動で録画停止

## テープへの書き込み

ステータス行の録画ボタンはテープから PC への録画です。PC のファイルをテープへ書き込むときは、次の操作をします。

1. 左端のビデオアイコンから「ファイルをテープに書き込む...」を選ぶ
2. ファイルを選び、確認画面で OK を押す

**テープの現在位置から上書きします。** TVTest で録画中は実行できません。

- 対応ファイル: 188 バイトまたは 192 バイトの MPEG-2 TS（`.ts`、`.m2ts`、`.mts`）
  - 番組が 1 つで、PCR を含む TS を想定しています
- 進み具合はステータス行に表示します
  - 開始の直後は、短い間「書込準備中...」です
- 書き込み中は、送っている映像を TVTest で再生し、タイムコードも表示します
  - 映像は PC から送っている内容です。テープに録れた内容の確認にはなりません
- 中止するには、停止ボタンかメニューの「テープへの書き込みを中止...」を使います
- テープの終端やデッキ本体の停止操作で録画が止まると、書き込みを終了して知らせます
- 映像を送り出してからデッキに録画を指示し、そのあとファイルを先頭から送ります。テープの冒頭には、ファイルの先頭部分が繰り返して録画されることがあります
- コマンド「ファイルをテープに書き込む/中止」をキーなどに割り当てられます
- 動作を確認した機器: MITSUBISHI HV-HD500

## 放送のテープへの録画

放送を見ながら、TVTest の録画ボタンでテープに録画します。TvtTape(`TvtTape.tvtp`)を有効にする必要はありません。

1. `Write_Dvhs.dll` を TVTest のフォルダー(`TVTest.exe` と同じ場所)に置く
2. TVTest の設定の「録画」で、「保存プラグイン」に `Write_Dvhs.dll` を選ぶ
3. デッキが複数ある場合は、「設定...」ボタンで録画先を選ぶ
4. TVTest の録画ボタンで録画を開始・停止する

**テープの現在位置から上書きします。** 選んでいる間の放送の録画はすべてテープに入り、ファイルは作られません。放送をファイルに録画するときは、「使用しない (TS出力)」に戻してください。

BonDriver_Pipe(テープの映像)の録画は取り込みなので、プラグインを選んだままでも通常どおりファイルに保存します。

- 録画を開始した場面から録れます。テープには1秒ほど遅れて送り続けます
- テープの冒頭には、録画の開始直後の部分が繰り返して録画されることがあります
- 停止ボタンを押したあとも、遅れているぶん(1秒ほど)をテープに送り続けます。TVTest はそのまま操作できます
  - 送り終わるまで、次のテープへの録画は開始できません
  - 送り終わる前に TVTest を終了すると、送り終わってから終了します
- 1番組だけを録画するには「現在のサービスのみ保存する」を有効にします。BS/CS は、有効にしないとデッキの上限(HSモードで約28Mbps)を超える可能性があります。ハイビジョン放送はデッキをHSモードにしてください
- テープの位置や「準備中」などの状態は表示しません
- 録画の失敗の理由を調べるときは、`Write_Dvhs.dll` と同じ場所の `Write_Dvhs.ini` に次を書きます。`Write_Dvhs.log` に録画の開始・終了と失敗を記録します(既定は記録しません)

  ```ini
  [Log]
  Enable=1
  ```

## SDK・参考元

- TVTest https://github.com/DBCTRADO/TVTest から `TVTestPlugin.h`を使用し、`StatusView.*`、`DrawUtil.*` を参考にしています。

## BMP 要件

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

## ビルド

```powershell
msbuild .\TvtTape.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild .\Write_Dvhs\Write_Dvhs.vcxproj /p:Configuration=Release /p:Platform=x64
```

`msbuild` が PATH にない場合は Visual Studio Developer Command Prompt から実行してください。

## トラブルシューティング

### アプリが落ちて、再度TVTestを開いても映像が見られない
- デバイスが不安定になったときにアプリが落ちることがあります。
- デバイスがリンクしたままになり、他のアプリからアクセスできなくなることがあります。
- ケーブルを抜いて差し直すか、デバイスマネージャーでIEEE1394のホストコントローラーを一旦無効化して再び有効化してください。