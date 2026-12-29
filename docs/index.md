# TessronOS

TessronOSは、μT-Kernel 3.0を中心核に採用した、64bit、マルチプロセッサ(SMP)対応のBTRON仕様を継承したOSです。UEFIで起動するx64のPC、Raspberry Pi 4/5、qemuで動作します。

BTRON2の仕様を継承して全てのコンピュータリソースを実身/仮身として扱い、BTRON3の見た目を持ったデスクトップUIになっています。

BTRONの階層構造を継承し、中心核にμT-Kernel 3.0、周辺核にT2EX相当+α、外核にはBTRON3相当の機能を実装しています。

TADはxmlTADを採用し、実身/仮身のIDはUUIDv7で扱っているため、BTRON3の実身数16bit制限を解消しています。ファイル、デバイス、プロセス、ウインドウを、UUIDv7で識別する「実身」として同じ操作で扱います。

## 特徴

- 64bit、SMP: AArch64とx86-64の両方で動き、すべてのコアを使います。
- スケジューリング: 優先度を実時間の層と時分割の層に分け、RTOSの決定性を保ったまま一般のアプリを公平に動かします。
- プロセス: 固有のアドレス空間を持つプロセスと、パイプ、擬似端末、シグナルなどのPOSIXの層を持ちます。
- 実身/仮身、xmlTAD: すべての資源を実身と仮身で扱います。実身を格納するファイルシステムTSFSは、BTRON3のTAD、TADjs DesktopのxmlTAD形式のファイル群と相互に変換できます。
- デスクトップ: BTRON3の操作に合わせたデスクトップ、かな漢字変換、実身アプリ、小物アプリ、タッチパネル用ソフトウェアキーボードがあります。
- アプリ： キャビネット、基本文章編集、基本図形編集、基本表計算、画像・音声・動画再生、Webブラウザ、ネットワーク通信、ファイル変換、マイクロスクリプト、TACLなどのアプリがあります。
- マルチユーザ: ログイン画面を持ち、複数の人が同時にログインできます。
- TACL: JavaScriptの台本で、実身の操作と、ほかのアプリのウインドウの部品とメニューの操作ができます。台本は、宣言した権限の範囲でだけ動きます。
- ブラウザ: ChromiumのBlinkとV8を移植したブラウザを持ちます(別のリポジトリ[tessron-chromium](https://github.com/satromi/tessron-chromium))。
- Linuxのプログラム: Linux互換レイヤで、Alpine Linuxのパッケージのプログラムを動かせます。
- デバイス: SDカード、NVMe、USB HID、Serial、Ethernet、Wi-Fi、Bluetooth、サウンド、タッチパネル、カメラ、GPUに対応しています。
- ネットワーク: IPv4、IPv6、TCP、UDP、HTTP/HTTPS、WebSocketに対応しています。
- ファイルシステム: TSFS（独自ファイルシステム）、FAT32、ext4、exFAT、NTFS、ISO9660に対応しています。
- BTRON1/3のマイクロスクリプトを移植し、HTTP通信に対応しています。MQTT、MCP通信のサンプルを提供しています。


## 動作を確認した機種

- Raspberry Pi 4/5
- Lenovo ThinkPad X1 Yoga 第3世代
- Microsoft Surface Go 2
- QEMU(Raspberry Pi 5の代わりの`virt`マシンと、x64の`q35`マシン)

## 入手と試し方

- Raspberry Pi 5、Raspberry Pi 4系、x64のPC用のイメージは、GitHubの[リリース](https://github.com/satromi/TessronOS/releases)で配布しています。
- 配布のイメージの書き込みと起動、WindowsとMacのQEMUでの試し方、ソースからのビルドは、[ビルドと実行](build-and-run.md)にまとめています。
- ThinkPad X1 YogaとSurface Go 2で、USBから起動して試す手順は、[x64の実機で試す手順](x64-hw-test.md)にあります。
- バージョンごとの変更は、[CHANGELOG](https://github.com/satromi/TessronOS/blob/main/CHANGELOG.md)にあります。

## 仕様書

TessronOSの設計と実装は、[仕様書](design.md)にまとめています。

- [はじめに](design/00-preface.md)
- [第1章　概要](design/01-overview.md)
- [第2章　構成](design/02-structure.md)
- [第3章　動作環境](design/03-platform.md)
- [第4章　カーネル](design/04-kernel.md)
- [第5章　プロセスとシステムコール](design/05-process.md)
- [第6章　デバイス](design/06-device.md)
- [第7章　ファイルシステム](design/07-filesystem.md)
- [第8章　実身](design/08-object.md)
- [第9章　ネットワークとカレンダ](design/09-network.md)
- [第10章　表示とウインドウ](design/10-display.md)
- [第11章　デスクトップとアプリケーション](design/11-desktop.md)
- [第12章　開発とテスト](design/12-development.md)
- [第13章　GPU](design/13-gpu.md)
- [第14章　ブラウザ](design/14-browser.md)
- [第15章　実時間制御TAD](design/15-realtime.md)
- [付録A　SVCの一覧](design/A-svc.md)
- [付録B　用語](design/B-glossary.md)

## ソースコード

ソースコードは、GitHubの[satromi/TessronOS](https://github.com/satromi/TessronOS)にあります。

## ライセンス

μT-Kernel 3.0に由来する部分と、新しく書いた部分は、どちらもT-License 2.2に従います。同梱している第三者のソフトウェアとリソースのライセンスは、[THIRD_PARTY_NOTICES](https://github.com/satromi/TessronOS/blob/main/THIRD_PARTY_NOTICES.md)にまとめています。

TessronOSは、μT-Kernel 3.0のソースコードを利用し改変した派生物として、トロンフォーラムのトレーサビリティサービスに登録しています(ディストリビューション ucode: 0007006A)。
