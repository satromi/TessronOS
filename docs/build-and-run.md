# ビルドと実行の手順

TessronOSを試す手順と、ソースからビルドする手順を説明する。対象の機種はRaspberry Pi 5とRaspberry Pi Compute Module 5(以下CM5)、Raspberry Pi 4 Model BとRaspberry Pi 400とCompute Module 4(以下CM4)、UEFIで起動するx64のPC、WindowsとMacのQEMUである。

- ビルドせずに試すときは、1章のとおり、GitHubのリリースのイメージを使う。
- ソースからビルドするときは、2章で開発環境を用意し、3章でビルドして、4章で試す。

設計の詳細は[TessronOS設計書](design.md)の第3章(機種)、第12章(開発と試験)、第14章(ブラウザ)にある。x64の実機で確認する項目と、ログの回収方法は[x64の実機で試す手順](x64-hw-test.md)にある。

## 1. 配布のイメージで試す

### 1.1 必要なもの

| 試す場所 | 必要なもの |
| --- | --- |
| Raspberry Pi 5、CM5 | Raspberry Pi 5(4GB以上)か、CM5(4GB以上)とCM5 IO Board。4GB以上のmicroSDカード(eMMC付きのCM5では要らない)。HDMIのディスプレイ、USBのキーボードとマウス |
| Raspberry Pi 4、400、CM4 | Raspberry Pi 4 Model B、Raspberry Pi 400、CM4とIOボードのどれか。4GB以上のmicroSDカード。HDMIのディスプレイ、USBのキーボードとマウス |
| x64のPC | UEFIで起動し、Secure Bootを無効にできるPC。4GB以上のUSBメモリ(またはUSBのアダプタに挿したSDカード)。中身はすべて消える |
| WindowsのQEMU | x64のCPUのPCのWindows 10か11(ARM版のWindowsは不可。1.7)。QEMU for Windows(11.0で確認)。メモリの空き2GB以上、ディスクの空き容量3GB以上 |
| MacのQEMU(未確認) | macOSとHomebrewのQEMU。メモリの空き2GB以上、ディスクの空き容量3GB以上 |
| 書き込み | WindowsかmacOSかLinuxのパソコンと、Raspberry Pi Imager(<https://www.raspberrypi.com/software/>)。x64のPC用はRufusでもよい |
| シリアルコンソール(なくてよい) | 3.3VのUSBシリアル変換アダプタ(Raspberry Pi Debug Probeなど)。起動ログとエラーはシリアルにだけ出る |

### 1.2 入手する

GitHubの[リリース](https://github.com/satromi/TessronOS/releases)から、機種に合ったzipをダウンロードして展開する。`R1.700`の部分はバージョンである。

| 機種 | イメージ(zipの中身) | バージョンアップのファイル |
| --- | --- | --- |
| Raspberry Pi 5、CM5 | `TessronOS-Pi5-R1.700.zip`(`TessronOS-Pi5-R1.700.img`) | `TessronOS-Pi5-R1.700.tpk` |
| Raspberry Pi 4、400、CM4 | `TessronOS-Pi4-R1.700.zip`(`TessronOS-Pi4-R1.700.img`) | `TessronOS-Pi4-R1.700.tpk` |
| x64のPCとWindows・MacのQEMU | `TessronOS-x64-R1.700.zip`(`TessronOS-x64-R1.700.img`) | `TessronOS-x64-R1.700.tpk` |

イメージは2.2〜2.6GBあるので、書き込むメディアは4GB以上にする。Raspberry Piのイメージは、Raspberry Pi 5とRaspberry Pi 4系で別のものである(CPUの命令セットが違う)。.tpkはTessronOSをインストール済みの機器を新しいバージョンにするときに使う(1.9)。

### 1.3 メディアに書き込む

Raspberry Pi Imagerで書き込む。

1. microSDカードかUSBメモリをパソコンに挿し、Raspberry Pi Imagerを起動する。
2. 「Raspberry Piデバイス」で機種を選ぶ。Raspberry Pi 5とCM5は「Raspberry Pi 5」、Raspberry Pi 4系は「Raspberry Pi 4」を選ぶ。x64のPC用は次の手順でイメージのファイルを直接指定するので、どれを選んでもよい。
3. 「OS」で一覧のいちばん下の「カスタムイメージを使う」(Use custom)を選び、展開した`.img`を指定する。
4. 「ストレージ」で書き込むメディアを選ぶ。ほかのディスクを選ばないよう、容量を確認する。
5. 「次へ」を押す。OSのカスタマイズを聞かれたら「いいえ」を選ぶ(TessronOSはこの設定を使わない)。
6. メディアの内容を消してよいかを聞かれるので「はい」を選ぶ。書き込みと検証が終わるまで待つ。
7. 書き込みの後、Windowsが「ドライブ X: を使うにはフォーマットする必要があります」と表示することがある。これはWindowsが読めないTSFSのパーティションについての表示なので、必ず「キャンセル」を選ぶ。フォーマットすると、システムボリュームが消える。
8. メディアを取り出す。

x64のPC用はRufusでも書ける。「デバイス」で書き込み先を選び、「ブートの種類」の「選択」で`.img`を選んで「スタート」を押す。書き込みの方式を聞かれたら「DDイメージモード」を選ぶ。

### 1.4 Raspberry Pi 5で起動する

書き込んだmicroSDカードを挿し、次のようにつないで電源を入れる。ファームウェアが`config.txt`を読んでカーネルを起動し、1.8の画面が出る。

| 端子 | つなぐもの |
| --- | --- |
| microSDスロット | 書き込んだカード |
| HDMI 0(USB-C端子に近い側) | ディスプレイ |
| USB | キーボードとマウス(USBメモリ、USBオーディオも使える) |
| Ethernet | ネットワーク(DHCPでアドレスを取得する) |
| UART(2つのHDMI端子の間の3ピン) | シリアルコンソール(4.2) |
| USB-C | 電源(5V 5Aを推奨) |

CM5はCM5 IO Board(CM5IO)に挿して使う。イメージはRaspberry Pi 5と同じものである。CM5 Lite(eMMCなし)では1.3の手順でmicroSDカードに書き込み、CM5IOのmicroSDスロットに挿す。eMMC付きのCM5にはrpibootでeMMCをUSBマスストレージとして認識させてから書き込む。

1. CM5IOのジャンパJ2の`nRPI_BOOT`(Disable eMMC Boot)にジャンパを付ける。
2. CM5IOのUSB-C端子(USB 2.0。書込みとUSBデバイス用)をパソコンにつなぎ、CM5IOに電源を入れる。
3. Windowsではrpibootのインストーラ(<https://github.com/raspberrypi/usbboot/releases>)でインストールし、スタートメニューの「rpiboot - Mass Storage Gadget」を実行する。Linuxでは`sudo rpiboot`(Ubuntu 24.04までのパッケージのバージョンは動かないことがあるので、そのときはソースからビルドする)。数秒でeMMCがディスクとして認識される。
4. Raspberry Pi Imagerで1.3と同じく「カスタムイメージを使う」を選び、イメージをそのディスクに書き込む。「Raspberry Piデバイス」は「Raspberry Pi 5」のままでよい。
5. 書込みが終わったら電源を切り、J2のジャンパを外し、USB-C端子のケーブルを外して電源を入れ直す。eMMCから起動する。

CM5IOでつなぐものは次のとおりである。eMMC付きのCM5はCM5IOのmicroSDスロットを使わない。

| 端子 | つなぐもの |
| --- | --- |
| HDMI 0 | ディスプレイ |
| USB 3.0(Type-A、2つ) | キーボードとマウス(USBメモリ、USBオーディオも使える) |
| Ethernet | ネットワーク(DHCPでアドレスを取得する) |
| 40ピンヘッダの8番(TXD)、10番(RXD)、6番(GND) | シリアルコンソール。3.3VのUSBシリアル変換アダプタをつなぐ(4.2) |
| USB-C(電源) | 電源(5V 5Aを推奨) |

### 1.5 Raspberry Pi 4、400、CM4で起動する

1.3の手順で、「Raspberry Piデバイス」に「Raspberry Pi 4」を選んでmicroSDカードに書き込む。パーティションテーブルはGPTなので、EEPROMのブートローダは2020年9月以降のバージョンにしておく(Raspberry Pi OSの`rpi-eeprom-update`か、Raspberry Pi Imagerの「Misc utility images」の「Bootloader」で更新する)。CM4はeMMC付きならCM5と同じくrpibootで(1.4)、LiteならIOボードのmicroSDスロットに挿したカードに書き込む。

| 端子 | つなぐもの |
| --- | --- |
| HDMI 0(USB-C端子に近い側) | ディスプレイ |
| USB 3.0、USB 2.0(Type-A) | キーボードとマウス(USBメモリ、USBオーディオも使える)。CM4ではIOボードのPCIeスロットに挿したxHCIのカードのポートだけが使える |
| Ethernet | ネットワーク(DHCPでアドレスを取得し、SNTPで時刻を同期する) |
| 40ピンヘッダの8番(TXD)、10番(RXD)、6番(GND) | シリアルコンソール。3.3VのUSBシリアル変換アダプタをつなぐ。設定は4.2と同じ115200bps |
| USB-C(Raspberry Pi 4)、電源端子 | 電源(5V 3Aを推奨) |

Raspberry Pi 4系にはRTCがないので、ネットワークにつながるまでは時刻を1985年から数える。

### 1.6 x64のPCで起動する

TessronOSは起動に使ったUSBストレージにだけ書き込み、内蔵のSSDには書き込まない(システム登録で内蔵ディスクにインストールしたときを除く)。

1. Windowsでデバイスの暗号化(BitLocker)を使っているときは、回復キーを控えておく。Secure Bootの設定を変えると、次にWindowsを起動したときに回復キーを求められることがある。
2. PCのUEFIの設定画面で、Secure Bootを無効にし、USBストレージから起動できることを確認する。設定画面の開き方は機種ごとに違う(ThinkPadは起動時にF1、Surfaceは音量を上げるボタンを押したまま電源を入れる)。
3. 1.3で書き込んだUSBメモリと、USBのキーボードとマウスをつなぐ。
4. 起動デバイスを選ぶ画面(ThinkPadは起動時にF12、Surfaceは音量を下げるボタンを押したまま電源を入れる)で、USBストレージを選ぶ。

確認した機種ごとの手順と、止まったときにログを回収する手順は、[x64の実機で試す手順](x64-hw-test.md)にある。起動の設定(画面モードなど)はUSBメモリのブートパーティションの`cmdline.txt`に書く(同じ文書の8章)。

### 1.7 WindowsとMacのQEMUで試す

x64のイメージはWindowsとMacのQEMUでも起動する。Raspberry PiのイメージはこのQEMUでは起動しない。Windowsでは起動用のバッチファイルを使えばダブルクリックで起動できる。

WindowsのQEMUを使えるのは、x64のCPUのPCのWindowsだけである。ARM版のWindows(Apple シリコンのMacのParallels Desktopの中のWindowsや、Snapdragonを搭載したPCなど)では、x64用のQEMU for WindowsがWindowsのエミュレーションの上で動き、その上でさらにx64のCPUをエミュレーションするので、QEMUのウインドウが「Guest has not initialized the display (yet).」のまま進まない。使っているWindowsの種類は、〈設定〉の〈システム〉の〈バージョン情報〉の「システムの種類」で確認できる(「ARMベースのプロセッサ」ならARM版)。MacではParallels Desktopの中のWindowsを使わずに、このあとの「Macで起動する」の手順でmacOS用のQEMUを使う。

#### 準備

1. QEMU for Windowsを<https://qemu.weilnetz.de/w64/>からダウンロードし、既定の`C:\Program Files\qemu`にインストールする。UEFIのファームウェア(`share\edk2-x86_64-code.fd`)も一緒にインストールされる。
2. TessronOSを置くフォルダを作る(例: `C:\TessronOS`)。イメージは2.3GBほどあり、デスクトップで保存した内容もこのファイルに書き込まれるので、空き容量が3GB以上あるドライブに作る。
3. 1.2の`TessronOS-x64-R1.700.zip`を、作ったフォルダに保存する。
4. 起動用のバッチファイルを、同じフォルダに保存する。<https://github.com/satromi/TessronOS/blob/main/tools/run_x64_qemu.bat>を開き、右上の「Download raw file」のボタンを押す。

フォルダの中は次のようになる。

```text
C:\TessronOS
  TessronOS-x64-R1.700.zip
  run_x64_qemu.bat
```

#### バッチファイルで起動する

1. エクスプローラで作ったフォルダを開き、`run_x64_qemu.bat`をダブルクリックする。ダウンロードしたファイルなので、Windowsが確認を求めることがある。そのときは〈詳細情報〉を押してから〈実行〉を押す。
2. コマンドプロンプトのウインドウが開く。フォルダに`.img`がなければ、zipを展開して`TessronOS-x64-R1.700.img`を作る(1分ほどかかる)。
3. QEMUのウインドウが開き、1.8の画面が出る。コマンドプロンプトのウインドウはQEMUを動かしているので、TessronOSを使っている間は閉じない。

2回目からは展開済みの`.img`をそのまま使う。最初の状態に戻すときは、`.img`を削除してから、もう一度ダブルクリックする。zipから展開し直したイメージで起動する。

バッチファイルの動作は次のとおりである。

- 使うイメージはバッチファイルにドラッグ&ドロップした`.img`か、同じフォルダの`TessronOS-x64-R*.img`である。同じフォルダに新しいバージョンがあれば、そちらを使う。
- 起動ログとエラーは、イメージと同じフォルダの`tessronos-serial.log`に書き込む。うまく動かないときは、このファイルを見る。
- QEMUが見つからないときや、起動に失敗したときは、コマンドプロンプトのウインドウに理由を表示して止まる。

次の環境変数で、既定の動作を変えられる。

| 環境変数 | 意味 |
| --- | --- |
| `TESSRONOS_QEMU` | QEMUのインストール先のフォルダ。既定は`C:\Program Files\qemu` |
| `TESSRONOS_MEM` | メモリの容量。既定は`2G` |
| `TESSRONOS_ARGS` | QEMUに追加するオプション |

#### PowerShellから起動する

バッチファイルを使わずに起動するときは、次のようにする。

1. zipを右クリックして〈すべて展開〉を選び、展開先に同じフォルダ(例: `C:\TessronOS`)を指定する。`TessronOS-x64-R1.700.img`ができる。
2. エクスプローラでそのフォルダを開き、何もないところを右クリックして〈ターミナルで開く〉を選ぶ。そのフォルダをカレントディレクトリにしてPowerShellが開く。〈ターミナルで開く〉がないWindows 10では、Shiftを押しながら右クリックして〈PowerShellウィンドウをここで開く〉を選ぶ。
3. `dir`を実行して、`TessronOS-x64-R1.700.img`が表示されることを確認する。表示されなければ、`cd C:\TessronOS`のようにイメージのあるフォルダに移動する。次のコマンドはイメージをカレントディレクトリから探すので、別のフォルダで実行すると起動できない。
4. 次のコマンドを貼り付けて実行する。QEMUのウインドウが開き、1.8の画面が出る。

```powershell
& "C:\Program Files\qemu\qemu-system-x86_64.exe" -M q35 -cpu max -smp 4 -m 2G -rtc base=localtime `
  -drive "if=pflash,format=raw,readonly=on,file=C:\Program Files\qemu\share\edk2-x86_64-code.fd" `
  -drive "file=TessronOS-x64-R1.700.img,format=raw" `
  -device qemu-xhci -device usb-kbd -device usb-tablet `
  -netdev user,id=net0 -device virtio-net-pci,netdev=net0
```

| 指定 | 意味 |
| --- | --- |
| `-m 2G` | メモリ。Windowsのメモリの空きが少ないと、大きくしたときに`cannot set up guest memory 'pc.ram'`で起動しない |
| `-drive file=...` | イメージをディスクとして接続する。デスクトップで保存した内容はこのファイルに書き込まれる。元に戻せるよう、zipを残しておく |
| `-device usb-kbd -device usb-tablet` | キーボードとマウス。マウスはタブレットとして接続するので、QEMUのウインドウにキャプチャされない |
| `-netdev user,id=net0 -device virtio-net-pci,netdev=net0` | ネットワーク(DHCPでWindowsを経由してインターネットにつながる)。要らなければ外す |
| `-serial stdio` | 追加すると、起動ログとエラーがPowerShellのウインドウに出る |

#### 終了する

終了するときはQEMUのウインドウを閉じる。デスクトップの状態は、閉じる前に保存したものだけがディスクに残る。QEMUはCPUをエミュレーションして動かすので、実機より遅い。

#### Macで起動する(未確認)

MacではmacOS用のQEMUを使う。この手順はまだMacで確認していない。Apple シリコンのMacではx64のCPUをエミュレーションして動かすので、どのくらいの速さで動くかは分からない。

1. Homebrew(<https://brew.sh/ja/>)をインストールし、ターミナルで`brew install qemu`を実行する。UEFIのファームウェア(`edk2-x86_64-code.fd`)も一緒にインストールされる。
2. TessronOSを置くフォルダを作り(例: ホームの`TessronOS`)、1.2の`TessronOS-x64-R1.700.zip`を保存して、Finderでダブルクリックして展開する。`TessronOS-x64-R1.700.img`ができる。Safariでダウンロードすると、zipが自動で展開されることがある。そのときは`.img`をそのフォルダに移動する。
3. ターミナルで、イメージのあるフォルダに移動する(例: `cd ~/TessronOS`)。`ls`を実行して、`TessronOS-x64-R1.700.img`が表示されることを確認する。
4. 次のコマンドを貼り付けて実行する。QEMUのウインドウが開き、1.8の画面が出る。オプションの意味はWindowsの場合と同じである。起動ログとエラーは、同じフォルダの`tessronos-serial.log`に出力される。

```sh
qemu-system-x86_64 -M q35 -cpu max -smp 4 -m 2G -rtc base=localtime \
  -drive if=pflash,format=raw,readonly=on,file="$(brew --prefix)/share/qemu/edk2-x86_64-code.fd" \
  -drive file=TessronOS-x64-R1.700.img,format=raw \
  -device qemu-xhci -device usb-kbd -device usb-tablet \
  -netdev user,id=net0 -device virtio-net-pci,netdev=net0 \
  -serial file:tessronos-serial.log
```

毎回コマンドを貼り付けずに済ませるには、次の内容のシェルスクリプトをイメージと同じフォルダに作る。

```sh
#!/bin/sh
# TessronOSのx64のイメージをmacOSのQEMUで起動する
cd "$(dirname "$0")" || exit 1
IMG=$(ls TessronOS-x64-R*.img 2>/dev/null | tail -n 1)
if [ -z "$IMG" ]; then
  echo "TessronOS-x64-R*.img がこのフォルダにない"
  exit 1
fi
exec qemu-system-x86_64 -M q35 -cpu max -smp 4 -m 2G -rtc base=localtime \
  -drive if=pflash,format=raw,readonly=on,file="$(brew --prefix)/share/qemu/edk2-x86_64-code.fd" \
  -drive file="$IMG",format=raw \
  -device qemu-xhci -device usb-kbd -device usb-tablet \
  -netdev user,id=net0 -device virtio-net-pci,netdev=net0 \
  -serial file:tessronos-serial.log
```

- `cd "$(dirname "$0")"`で、スクリプトのあるフォルダをカレントディレクトリにする。ほかのフォルダから実行しても、イメージを見つけられる。
- `ls TessronOS-x64-R*.img | tail -n 1`で、フォルダにあるイメージのうち名前順で最後のもの(新しいバージョン)を選ぶ。
- `$(brew --prefix)`は、コマンド置換でHomebrewのインストール先(Apple シリコンのMacでは`/opt/homebrew`、IntelのMacでは`/usr/local`)に展開される。
- `exec`で、シェルのプロセスをQEMUに置き換えて起動する。QEMUのウインドウを閉じると、スクリプトも終了する。

スクリプトは次のように作って実行する。

1. ターミナルでイメージのあるフォルダに移動し、`nano run_x64_qemu.sh`を実行する。
2. 上の内容を貼り付け、Control+Oを押してからReturnを押して保存し、Control+Xでnanoを終了する。
3. `chmod +x run_x64_qemu.sh`で実行権限を付ける。
4. `./run_x64_qemu.sh`で起動する。

### 1.8 最初の起動

最初に起動すると「最初の利用者の作成」のパネルが出る。名前とパスワード(確認のためにもう一度)を入れて〈作成〉を押すと、その人のデスクトップが開く。最初に作った人は管理者になる。次からは起動するとログインの画面が出る。

WindowsのQEMUでは、起動してからパネルが出るまで約1分、〈作成〉を押してからデスクトップが出るまで約1分かかる。操作の説明はデスクトップに開く「操作説明」と、小物メニューの「操作説明」にある。

### 1.9 新しいバージョンにする

TessronOSをインストールした機器は、新しいバージョンの.tpkで更新できる。機種に合った.tpkをUSBメモリなどに入れてTessronOSにつなぎ、.tpkの仮身をシステム環境設定の〈バージョン〉の一覧にドロップする。更新してよいかの確認と管理者のパスワードの入力のあと、システムの実身と起動のファイルを置き換え、「再起動すると、新しいバージョンになります。」と尋ねるので〈再起動〉を押す。利用者の実身と設定は残る。前のカーネルはブートパーティションに`.old`の付いた名前で残る(設計書11章)。

## 2. 開発環境の用意

### 2.1 必要なもの

| 用途 | 必要なもの |
| --- | --- |
| ビルド | Windows 11とWSL2のUbuntu(24.04で確認)。ディスクの空き容量は、TessronOSだけなら5GB、ブラウザも作るなら100GB以上(x64のブラウザも作るならさらに増える)。最初のビルドで、NetBSDのネットワークスタックのソース(約80MBのアーカイブ)をインターネットから取得する |
| ブラウザのビルド | WSLに割り当てるメモリ16GB以上(24GBを推奨)。Chromiumのチェックアウト(約22GB) |
| Windowsで試す | QEMU for Windows(11.0で確認)、Python 3 for Windows(ネットワークの試験とUIの試験に使う) |
| 実機で動かす | 1.1の表のもの |

リポジトリは次の2つで、同じディレクトリに置く。ブラウザを作らないなら`tessron-chromium`は要らない。

| リポジトリ | 置く場所の例 | 内容 |
| --- | --- | --- |
| TessronOS | `C:\home\TessronOS`(WSLでは`/mnt/c/home/TessronOS`) | OS本体 |
| tessron-chromium | `C:\home\tessron-chromium` | ブラウザ(Chromiumの移植) |

### 2.2 WSL2

PowerShellを管理者で開き、Ubuntuをインストールする。

```powershell
wsl --install -d Ubuntu-24.04
```

ブラウザを作るときは、`C:\Users\<ユーザ名>\.wslconfig`でWSLのメモリを増やし、`wsl --shutdown`で再起動する。

```ini
[wsl2]
memory=24GB
processors=20
swap=16GB
```

### 2.3 ツールチェーンとQEMU

WSLのUbuntuで、必要なパッケージをインストールしてから、リポジトリの`tools/setup_wsl.sh`を実行する。xPackのQEMU(9.2.4-1)をダウンロードし、GCC(aarch64-none-elf-gcc 15.2.0。binutils、newlib、GDBを含む)を`tools/toolchain/build_toolchain.sh`でソースからビルドして、どちらも`~/.local/xPacks`に置く。GCCのビルドには-j8で30分から1時間半ほどかかる(ほかの処理の負荷による)。root権限は要らない。

```sh
sudo apt install -y build-essential git curl python3 device-tree-compiler gdb-multiarch bison flex m4 gnupg xz-utils bzip2 file
cd /mnt/c/home/TessronOS
./tools/setup_wsl.sh
source tools/env.sh
```

`source tools/env.sh`は、ビルドする端末ごとに一度実行する(`~/.bashrc`に書いてもよい)。`aarch64-none-elf-gcc --version`で「TessronOS aarch64 GCC 15.2.0-1」と出れば準備ができている。

x64のツールチェーンは`tools/toolchain/build_toolchain.sh fetch x86_64 gdb mingw nasm`で作り、x64をビルドする端末では`source tools/x64/env.sh`も実行する(設計書12.1.1)。

### 2.4 Windows側

- QEMU for Windowsを<https://qemu.weilnetz.de/w64/>からダウンロードし、既定の`C:\Program Files\qemu`にインストールする。
- Python 3 for Windowsを<https://www.python.org/>からダウンロードし、インストールのときに「Add python.exe to PATH」を選ぶ。WSLから`python.exe --version`で呼べることを確認する。
- Raspberry Pi Imagerを<https://www.raspberrypi.com/software/>からダウンロードしてインストールする。

## 3. ビルド

makefileは`build_make/`にある。以下のコマンドはWSLで`build_make`に移動して実行する。生成物は`build_make/`の下にできる。

```sh
cd /mnt/c/home/TessronOS/build_make
```

### 3.1 主なmakeの変数

| 変数 | 意味 |
| --- | --- |
| `TARGET=_QEMU_VIRT_`、`TARGET=_RPI5_`、`TARGET=_RPI4_`、`TARGET=_X64_` | QEMU(ARMの`virt`)用、Raspberry Pi 5とCM5用、Raspberry Pi 4系用(3.7)、x64のPC用(3.8)。指定しなければ`_QEMU_VIRT_` |
| `DESKTOP=1` | デスクトップが起動する構成 |
| `KTEST=1` | カーネル内の試験を組み込む。試験用ディスクもこのときに作る |
| `MOZC=1` | かな漢字変換にMozcの変換エンジンと辞書を入れる(3.4) |
| `NETSTACK=lwip` | TCP/IPスタックを以前のlwIPにする。指定しなければNetBSDのスタックになる(3.9) |
| `BROWSER=1 BROWSER_BLINK=1` | ブラウザを入れる(3.5) |
| `GL=1` | OpenGL ES(Mesa)をビルドし、それを使う小物「歯車」と試験のプログラムを入れる。Mesaは`tools/mesa/build.sh`が`~/mesa`に取得し、`~/tsmesa`に静的ライブラリを作る。WSLにmeson(1.4以降)、ninja、Pythonのmakoとyamlが要る(第13章13.6.5) |
| `V3D=2` | Raspberry Pi 5のGPUを使えるようにし、起動の後でGPUの試験をまとめて行う(第13章、4.3) |
| `CMDS=1`、`SSH=1` | シェルのコマンド(grep、sed、tarなど)とLinuxのパッケージを入れる`lxpkg`を実身binに入れる。`SSH=1`はSSHのサーバとクライアントを入れる |
| `WIFI=1` | x64でWi-Fiを使えるようにする(3.8) |
| `BUILD_ID=<名前>` | 生成物の出力先を分ける。変数の組合せを変えるときは、別の名前にする |
| `STKWATCH=1` | 実行中でないタスクのスタックの戻りアドレスが書き換えられたら、ディスパッチャがそのタスクを実行する前に検出して止める。TCBが大きくなるので、試験で調べるときだけ使う(設計書4.7.6) |
| `KT_RUMP_S=<秒>` | 試験グループ`rump`がNetBSDのスタックに負荷を掛ける時間。既定は20秒(設計書9.1.2) |
| `KT_CHURN_N=<回数>` | プロセスやタスクを作っては終える試験(`proc`、`el0`、`prcobj`の群)の回数。既定は1000回(設計書4.6.2、5.5) |
| `-j<数>` | 並列にコンパイルする数。CPUのコア数にするとよい |

`BUILD_ID`を付けると、カーネルは`tessronos<名前>.elf`、中間ファイルとディスクのイメージは`obj/<TARGET><名前>/`にできる(`KTEST=1`のときは`obj/<TARGET>_ktest<名前>/`)。

| ターゲット | 作るもの |
| --- | --- |
| (なし) | カーネル(`tessronos<名前>.elf`) |
| `sdimg` | メディアに書き込むイメージ`obj/<TARGET><名前>/sd.img` |
| `sysup` | バージョンアップのファイル`obj/<TARGET><名前>/TessronOS-<機種>-<バージョン>.tpk`(1.9) |
| `sdzip` | 配布用のzip`obj/<TARGET><名前>/TessronOS-<機種>-<バージョン>.zip` |

### 3.2 QEMU用のカーネルと試験

```sh
make -j20 TARGET=_QEMU_VIRT_ KTEST=1 test                          # 全部の試験(30分ほど)
make -j20 TARGET=_QEMU_VIRT_ KTEST=1 KTONLY=wm,ob BUILD_ID=wo test # 試験グループを選ぶ
make TARGET=_QEMU_VIRT_ qemu                                       # 起動して、コンソールを端末に出す(Ctrl-A Xで終了)
```

試験は1件ごとに`KTEST <名前> PASS`か`FAIL`を出力し、最後に`KTEST SUMMARY <成功数>/<総数>`を出力する。試験グループの一覧は第12章にある。

`SD_EMMC=1`を付けると、試験用のSDカードのイメージをSDカードではなくeMMCとしてQEMUに接続し、CM5のeMMCと同じ初期化で`sd`の試験グループを実行する(`make -j20 TARGET=_QEMU_VIRT_ KTEST=1 KTONLY=sd SD_EMMC=1 BUILD_ID=em test`)。xPackのQEMU 9.2ではeMMCを接続できないので、このときはWindowsのQEMU(2.4)を使う。

### 3.3 デスクトップ

```sh
make -j20 TARGET=_QEMU_VIRT_ DESKTOP=1 BUILD_ID=desk               # tessronosdesk.elf
make -j20 TARGET=_QEMU_VIRT_ KTEST=1 obj/_QEMU_VIRT__ktest/test_disk.img   # デスクトップが使うディスク
```

デスクトップのディスクは試験用ディスクと同じものである。システムボリューム(システムの実身)と、プログラムや試験のファイルを置いたFATのパーティションを持つ。起動は4.5のとおり。

小物「文字検索」の辞書(漢字のよみ、部品、関連字)は、公開されているデータからビルドのときに作る。データは一度だけ次のように`~/chardic`に取得しておく(約14MB)。取得していなくてもビルドはでき、そのときの辞書はよみと部品を持たない(設計書11.19)。

```sh
python3 tools/gen_chardic.py fetch ~/chardic    # TessronOSの最上位のディレクトリで実行する
```

### 3.4 Mozc(かな漢字変換)

`MOZC=1`を付けないと、かな漢字変換はローマ字からかなへの変換だけになる。Mozcを入れるには、先に変換エンジンを1つのオブジェクトファイルにビルドしておく。

1. Mozcのソース(`~/mozc/src`)に、BTRON版の変換サーバのアダプタ(`src/btron`)を加えたものを用意し、ホストでビルドする。生成されるソース(protobufの出力)と辞書(`bazel-bin/data_manager/oss/mozc.data`)を使う。

   ```sh
   cd ~/mozc/src && bazelisk build --config oss_linux //btron:mozc_kserver
   ```

2. TessronOSのツールチェーンでビルドし直す。`~/tessronos-mozc/tsmozc.o`(約38MB)ができる。Raspberry Pi 4系用は3.7、x64用は`tools/x64/mozc/build.sh`で作る。

   ```sh
   cd /mnt/c/home/TessronOS/tools/mozc
   JOBS=8 bash build.sh all
   ```

3. makeに`MOZC=1`を付ける。変換エンジンがカーネルにリンクされ、辞書は辞書の実身のレコード1としてディスクに入る。

### 3.5 ブラウザ

ブラウザは`tessron-chromium`のリポジトリにある。Chromium本体はどちらのリポジトリにも含めず、WSLのホームのChromiumのチェックアウトをTessronOSのツールチェーンでコンパイルし直す(第14章)。最初から全部をコンパイルすると、20コア・メモリ24GBで3時間ほどかかる。2回目からは変わったファイルだけをコンパイルし直す。

前提として、次のものがWSLのホームに要る。場所は環境変数で変えられる。

| もの | 既定の場所 | 環境変数 |
| --- | --- | --- |
| Chromium 158.0.8127.99のチェックアウト(depot_toolsで取得し、DEPSの依存を含む) | `~/cr6/src` | `CR` |
| そのチェックアウトに合うgnとninja | `~/btron-upgrade/gnpkg158/` | `GN`、`NINJA` |
| ホストのライブラリの代わりのpkg-configのファイル | `~/btron-upgrade/pkgstub` | `PKGSTUB` |
| コンパイルし直した生成物の出力先 | `~/tessronos-obj` | `OBJ` |

手順は次のとおりである。`gngen`と`hostgen`は最初に一度だけ実行する。

```sh
cd /mnt/c/home/tessron-chromium/tools/browser
bash build.sh gngen                          # aarch64のビルドファイル(~/cr6/src/out/tessronos)
bash build.sh hostgen                        # ホストで作るもの(V8のスナップショット、ICUのデータなど)
JOBS=12 bash build.sh v8                     # V8(1ファイル1.5GB前後のメモリを使う)
JOBS=10 bash blink.sh all                    # Blinkとその依存(約16,000ファイル)
bash rust.sh build && bash rust.sh merge     # Rustで書かれた部分
cd /mnt/c/home/TessronOS/build_make
make -j20 TARGET=_QEMU_VIRT_ DESKTOP=1 BROWSER=1 BROWSER_BLINK=1 BUILD_ID=deskbr
```

並列の数は、メモリが足りる範囲で決める。WSLのメモリが24GBなら、V8は12、Blinkは10までにする。メモリが足りなくなるとスワップを使い始め、かえって遅くなる。

Raspberry Pi 4系(3.7)のブラウザは、ARMv8.0-A向けに別にコンパイルする。`build.sh`、`blink.sh`、`rust.sh`に環境変数`TS_ISA=v80`を付けて実行すると、出力先が`~/tessronos-obj-v80`になる。gnのビルドファイルとホストで作るものはRaspberry Pi 5と共通で使う。makeは`TARGET=_RPI4_`のとき、ARMv8.0-A向けの出力をリンクする。Blinkの全体のコンパイルには、Raspberry Pi 5向けと同じくらいの時間がかかる。

```sh
TS_ISA=v80 JOBS=12 bash build.sh v8
TS_ISA=v80 JOBS=5 bash blink.sh all
TS_ISA=v80 bash rust.sh build && TS_ISA=v80 bash rust.sh merge
```

`tessron-chromium`を別の場所に置いたときは、makeに`CHROMIUM=<場所>`を、スクリプトを直接実行するときは`TESSRONOS=<TessronOSのリポジトリ>`を与える。

### 3.6 Raspberry Pi 5とCM5のイメージ

```sh
make -j20 TARGET=_RPI5_ DESKTOP=1 BUILD_ID=pi sdimg
```

`build_make/obj/_RPI5_pi/sd.img`ができる。パーティション1(FAT32)にファームウェアの設定ファイル`config.txt`と`cmdline-cm5.txt`、デバイスツリー、カーネル`tessronos.img`、プログラムを、パーティション2にシステムボリューム(TSFS)を置く。デバイスツリー(Raspberry Pi 5の`bcm2712-rpi-5-b.dtb`、CM5の`bcm2712-rpi-cm5-cm5io.dtb`、CM5 Liteの`bcm2712-rpi-cm5l-cm5io.dtb`)は最初に一度だけRaspberry Piのファームウェアの配布ファイルから取得し、`build_make/obj/boot/`に置く。

同じイメージがRaspberry Pi 5、CM5、CM5 Liteのどれでも起動する。ファームウェアが`config.txt`の`[cm5]`と`[board-type=0x1a]`の条件でボードに合ったデバイスツリーを選び、カーネルは起動時にボードを判別する(設計書3.5)。

よく使う組合せは次のとおりである。

| 目的 | コマンド |
| --- | --- |
| デスクトップ | `make TARGET=_RPI5_ DESKTOP=1 BUILD_ID=pi sdimg` |
| デスクトップ、Mozc | `make TARGET=_RPI5_ DESKTOP=1 MOZC=1 BUILD_ID=pim sdimg` |
| デスクトップ、Mozc、ブラウザ、GPUの試験 | `make TARGET=_RPI5_ DESKTOP=1 MOZC=1 BROWSER=1 BROWSER_BLINK=1 V3D=2 BUILD_ID=pibr sdimg` |
| カーネル内の試験 | `make TARGET=_RPI5_ KTEST=1 BUILD_ID=pit sdimg` |

すでに書き込んだSDカードのカーネルだけを差し替えるときは、SDカードのパーティション1をWSLから見える場所にマウントして、`make TARGET=_RPI5_ sd SD=/mnt/e`とする(`tessronos.img`、`config.txt`、`cmdline-cm5.txt`、3つのデバイスツリーを上書きする)。

### 3.7 Raspberry Pi 4、400、CM4のイメージ

Raspberry Pi 4 Model B、Raspberry Pi 400、CM4は、CPUがARMv8.0-AのCortex-A72なので、Raspberry Pi 5とは別のカーネルのイメージを`TARGET=_RPI4_`で作る(設計書3.6)。NetBSDのスタックとMozcもARMv8.0-Aで別に作る。NetBSDのスタックは、なければmakeが作る。Mozcは前もって次のように作る(3.4の`~/mozc/src`のホストのビルドが済んでいること)。

```sh
cd /mnt/c/home/TessronOS
MARCH=armv8-a+crc OUT=~/tessronos-mozc-v80 JOBS=12 bash tools/mozc/build.sh all
MARCH=armv8-a+crc OUT=~/tessronos-netbsd-v80 bash tools/netbsd/build.sh all   # makeに任せてもよい
bash tools/chk_isa.sh ~/tessronos-mozc-v80/tsmozc.o ~/tessronos-netbsd-v80/rumpnet.o
```

`tools/chk_isa.sh`は、Cortex-A72にない命令(LSEのアトミック命令など)が残っていないかを調べる。見つからなければ何も出力しない(libgccのアトミック操作の関数は両方の形を持つので別に数える)。イメージは次のように作る。

```sh
make -j12 TARGET=_RPI4_ DESKTOP=1 MOZC=1 BUILD_ID=pi4 sdimg
```

`build_make/obj/_RPI4_pi4/sd.img`ができる。パーティション1にはRaspberry Pi 5のイメージと同じもののほか、Raspberry Pi 4系のファームウェア(`start4.elf`、`fixup4.dat`)、3つのデバイスツリー(`bcm2711-rpi-4-b.dtb`、`bcm2711-rpi-400.dtb`、`bcm2711-rpi-cm4.dtb`)、`overlays/disable-bt.dtbo`を置く。これらは最初に一度だけRaspberry Piのファームウェアの配布ファイルから`build_make/obj/boot/`に取得する。同じイメージがRaspberry Pi 4 Model B、400、CM4のどれでも起動する。ブラウザも`BROWSER=1 BROWSER_BLINK=1`で組み込める。ARMv8.0-A向けに別にコンパイルしたもの(3.5)を使い、GPUを使わずにCPUで描画する。プログラムと実身のレコードは、中間ファイルの出力先の`v80/`(`~/tessronos-obj-ts/<ツリー>/user_<BUILD_ID>/v80/`、12章12.2.1)にできる。

| 目的 | コマンド |
| --- | --- |
| デスクトップ、Mozc | `make TARGET=_RPI4_ DESKTOP=1 MOZC=1 BUILD_ID=pi4 sdimg` |
| カーネル内の試験 | `make TARGET=_RPI4_ KTEST=1 BUILD_ID=pi4t sdimg` |
| QEMUの`raspi4b`で起動する | `make TARGET=_RPI4_ DESKTOP=1 MOZC=1 BUILD_ID=pi4 qemu-rpi4` |
| QEMUの`raspi4b`でカーネル内の試験 | `make TARGET=_RPI4_ KTEST=1 KTGROUP=kernel BUILD_ID=pi4t test-rpi4` |

すでに書き込んだSDカードのカーネルだけを差し替えるときは`make TARGET=_RPI4_ sd SD=/mnt/e`とする(`tessronos.img`、`config.txt`、ファームウェア、デバイスツリー、`overlays/disable-bt.dtbo`を上書きする)。

### 3.8 x64のPCのイメージ

x64のPCは`TARGET=_X64_`で作る(設計書3.10)。2.3のx64のツールチェーンを使う。UEFIのブートローダ`BOOTX64.EFI`とカーネル`tessronos.elf`をEFIシステムパーティション(ESP)に置き、QEMUのq35とOVMF、ThinkPad、Surface Go 2などの実機を1つのイメージで起動する。ACPIのインタプリタ(ACPICA)とNetBSDのスタックのx64用のものは、なければmakeが作る。Wi-Fi(`WIFI=1`)に要るものも、なければmakeがそれぞれのスクリプトで作る(設計書12.1.1)。

```sh
source ../tools/x64/env.sh
make -j20 TARGET=_X64_ DESKTOP=1 MOZC=1 BUILD_ID=x64 sdimg
```

`build_make/obj/_X64_x64/sd.img`ができる。パーティション1(FAT32)がESP、パーティション2がシステムボリュームである。起動の設定はESPの`cmdline.txt`に書き、ビルドのときは`X64_CMDLINE=`で中身を指定する(既定は`video=1280x800`。空にすると、ブートローダが機種に合わせて画面モードを選ぶ)。

| 目的 | コマンド |
| --- | --- |
| デスクトップ、Mozc | `make TARGET=_X64_ DESKTOP=1 MOZC=1 BUILD_ID=x64 sdimg` |
| WindowsのQEMUで、ESPのフォルダから起動する | `make TARGET=_X64_ BUILD_ID=x64 qemu-x64` |
| WindowsのQEMUで、`sd.img`をNVMeとして接続して起動する | `make TARGET=_X64_ DESKTOP=1 BUILD_ID=x64 qemu-x64-disk` |

### 3.9 NetBSDのネットワークスタック

TCP/IPスタックはデフォルトではNetBSD 11.0のカーネルのものである。ソースはリポジトリに含めず、最初のビルドでmakefileが`tools/netbsd/build.sh`を実行し、NetBSDのソースアーカイブを取得して、スタックに必要な部分だけを`~/netbsd/netbsd-11.0`に展開し、`~/tessronos-netbsd/rumpnet.o`にビルドする。取得には`curl`を使い、SHA512でアーカイブを検証する。前もって、または作り直すときは、次のように実行する。

```sh
cd /mnt/c/home/TessronOS
bash tools/netbsd/build.sh all        # 取得、生成、コンパイル、リンク、著作権表示の一覧
bash tools/netbsd/build.sh clean      # 生成物を消す(ソースは残る)
```

ソースの置き場所は`NBSRC=<ディレクトリ>`、生成物の出力先は`OUT=<ディレクトリ>`で変えられる。makeで`NETBSD_OBJ=<ファイル>`を指定すると、そのオブジェクトをリンクする。イメージを配布するときは、生成された`~/tessronos-netbsd/NOTICE-netbsd.txt`(NetBSDの著作権表示とライセンス条件の一覧)を添付する(`THIRD_PARTY_NOTICES.md`)。

### 3.10 配布と同じ構成で作る

リリースのイメージは機種ごとに次の指定で作る。どれもMozcとブラウザなどの前もって作るもの(3.4、3.5、3.7)が要る。`sdimg sysup sdzip`で、イメージ、バージョンアップのファイル、配布用のzipを一度に作る。

| 機種 | コマンド |
| --- | --- |
| Raspberry Pi 5、CM5 | `make TARGET=_RPI5_ DESKTOP=1 MOZC=1 BROWSER=1 BROWSER_BLINK=1 GL=1 V3D=2 SNDTEST=1 HEVCTEST=1 CMDS=1 SSH=1 BUILD_ID=rel sdimg sysup sdzip` |
| Raspberry Pi 4、400、CM4 | `make TARGET=_RPI4_ DESKTOP=1 MOZC=1 BROWSER=1 BROWSER_BLINK=1 CMDS=1 SSH=1 BUILD_ID=rel4 sdimg sysup sdzip` |
| x64のPC | `make TARGET=_X64_ DESKTOP=1 MOZC=1 GL=1 WIFI=1 WIFI_NET80211=obsd BROWSER=1 BROWSER_BLINK=1 CMDS=1 SSH=1 BUILD_ID=relx X64_CMDLINE= sdimg sysup sdzip` |

前のビルドの中間ファイルが混ざらないよう、配布するイメージは新しい`BUILD_ID`か、その`BUILD_ID`の`obj/`の下を消してから作る。

## 4. 作ったイメージを試す

### 4.1 書き込む

3章で作った`sd.img`はWindowsからは`C:\home\TessronOS\build_make\obj\_RPI5_pi\sd.img`のように見える。1.3の手順で、「カスタムイメージを使う」にこの`sd.img`を指定して書き込む。起動とつなぐものは、Raspberry Pi 5とCM5は1.4、Raspberry Pi 4系は1.5、x64のPCは1.6と同じである。

### 4.2 シリアルコンソール

起動ログ、エラー、試験の結果は、シリアルコンソールに出力する。Raspberry Pi 5では3ピンのデバッグ用UARTに、Raspberry Pi Debug Probeなどの3.3VのUSBシリアル変換アダプタをつなぎ、Windowsのターミナルソフト(Tera Term、PuTTYなど)で次の設定で開く。

| 項目 | 値 |
| --- | --- |
| 速度 | 115200bps |
| データ | 8bit、パリティなし、ストップビット1 |
| フロー制御 | なし |

Raspberry Pi 5で40ピンヘッダのUART(GPIO14、15。8番がTXD、10番がRXD)に出したいときは、`RP1_CONSOLE=1`を付けてビルドする。ビルドし直さずに、パーティション1に`cmdline.txt`を作って`tessronos.console=rp1`と書き、`config.txt`の最後に`enable_rp1_uart=1`を足してもよい。この2つは必ず組にする。`enable_rp1_uart=1`がないとファームウェアがそのUARTにクロックを供給せず、カーネルがアクセスしたときに止まる。

CM5IOにはデバッグ用UARTの3ピンの端子がないので、`config.txt`の`[cm5]`の節と`cmdline-cm5.txt`で、コンソールを40ピンヘッダのUART0に移してある。コンソールが移るのはRP1の初期化の後なので、それより前の起動ログ(ファームウェアのログとカーネルの最初の数十行)は、CM5のモジュールのデバッグ用UART(コネクタを付ける場所とテストポイント)にだけ出る。起動ログの`TessronOS: board`の行に、判別したボードの名前(`Raspberry Pi Compute Module 5`か`Raspberry Pi Compute Module 5 Lite`)と、ファームウェアのボードのリビジョンが出る。システム環境設定の小物のバージョンの欄にもボードの名前が出る。

Raspberry Pi 4系では40ピンヘッダのUART(8番、10番)に出る。x64のPCでは起動ログをUSBメモリのログ用のパーティションにファイルとして残す([x64の実機で試す手順](x64-hw-test.md)の7章)。

### 4.3 起動の後の確認の出力

Raspberry Piのイメージは、起動の後でQEMUでは試せない部分を確認し、結果をシリアルコンソールに出す。どの確認にもタイムアウトがあり、失敗しても起動は止まらない。

GPUの試験(`V3D=2`): 起動の3秒後にGPUの試験をまとめて行い、`v3d test:`で始まる行を出力する。最後の`v3d test: summary <成功数>/<総数>`が結果である(第13章13.8.2)。

デバイスの実身の確認(`objtest:`): Raspberry Pi 5とCM5のイメージは、実身の層ができて4秒後に、QEMUでは試せないデバイスの実身を確認し、`objtest:`で始まる行を出力する(第8章8.4)。確認するのは、GPIOの5つのバンクの実身とピンの行の数、基板のLEDをバンクの実身で3回点滅させて行の値が変わること、カーネルやボードのピン(常時オンのGPIO 5。Raspberry Pi 5ではSDの挿抜検出、CM5ではアンテナの選択。それとEthernetのPHYのリセット)への書込みが`E_BUSY`になること、GPIO26のプルを上げてから下げると入力の変化が`OB_E_CHANGE`で届くこと(GPIO26は入力のまま元のプルに戻す)、システムの実身のレコード9にSoCの温度とARMとV3Dのクロックがあること、画面の実身のモードを読め、今の解像度を書き直せて(`E_OK`)、xのあるキーでピクセルを読めること、USBデバイスとキーボード、ポインタのそれぞれに実身があること、乱数の実身を読めることである。最後の`objtest: summary <成功数>/<総数>`が結果である。`OBJTEST=0`を付けてビルドすると行わない。Raspberry Pi 4系のデスクトップのイメージでは、これに、CPUの数、メモリ、SDカードの転送モード、PCIeとVL805、Ethernetのリンクを加えて確認する。実機で確認する項目の一覧は設計書3.6.6にある。

音の出力先の確認(`SNDTEST=1`、`sndtest:`): 起動の25秒後に音の出力先を順に鳴らして確認し、`sndtest:`で始まる行を出力する(第6章6.5.4)。それぞれの出力先で440Hzの小さな音が2秒ほど鳴るので、聞こえ方も確認できる。確認するのは、出力先の一覧、I2Sのclk_i2sの実測(3072kHz)とリングバッファの進み(毎秒187.5ブロック)、HDMI0とHDMI1のリングバッファの進み、USBオーディオの機能が毎秒48000フレームを取ること、再生中に出力先を切り替えてもチャネルが止まらないことである。音を出せないHDMI端子とUSBの機能がないときは`skipped`になる。最後に結果を1行ずつ`sndtest: result`で並べ直し、`sndtest: summary <成功数>/<総数>`を出す。確認の前に選ばれていた出力先は最後に選び直す。

### 4.4 x64の実機で試す

ThinkPad X1 Yoga(第3世代)、ThinkPad X1 Carbon(21CB)、Surface Go 2で確認する項目と、止まったときのログの回収方法は、[x64の実機で試す手順](x64-hw-test.md)にある。

### 4.5 WindowsのQEMUで試す

WSLのxPackのQEMUは画面を表示できず、ユーザモードのネットワークも持たない。画面とネットワークを使うときは、WindowsのQEMU(2.4)を使う。`"C:\Program Files\qemu\qemu-system-aarch64.exe" --version`でバージョンを確認する。

ARMの`virt`のデスクトップは3.3の手順でカーネルとディスクを作り、PowerShellでリポジトリの最上位のディレクトリに移動して次を実行する。

```powershell
cd C:\home\TessronOS
powershell -ExecutionPolicy Bypass -File tools\run_desktop.ps1
```

QEMUのウインドウにデスクトップが表示され、PowerShellのウインドウにコンソールが出力される。マシンは試験と同じ構成(CPU 4つ、メモリ2GB)で、画面、USBのキーボードとタブレット、ユーザモードのネットワーク(DHCPでWindowsを経由してインターネットにつながる)、USBオーディオを持つ。

| オプション | 意味 |
| --- | --- |
| `-Fresh` | ディスクのコピーで動かす。デスクトップで保存した内容は、元のディスクに残らない |
| `-NoNet`、`-NoSound` | ネットワーク、音を使わない |
| `-Elf <ファイル>`、`-Disk <ファイル>` | カーネルとディスクを指定する。ブラウザ入りなら`-Elf build_make\tessronosdeskbr.elf -Disk build_make\obj\_QEMU_VIRT__ktestbr\test_disk.img`のようにする |
| `-Display sdl` | 画面の表示にSDLを使う(既定はGTK) |

操作の注意は次のとおりである。

- マウスはタブレットとして接続しているので、QEMUのウインドウにキャプチャされない。
- 終了するときは、QEMUのウインドウを閉じる。デスクトップの状態は、閉じる前に保存したものだけがディスクに残る。
- 新しく作ったディスクで最初に起動したときは、フォントと壁紙を取り込むので、デスクトップが表示されるまで数分かかる。

ブラウザ入りのデスクトップを動かすときは、ディスクも`BROWSER=1 BROWSER_BLINK=1`で作る(システムボリュームにブラウザのプログラムが入る)。

```sh
make -j20 TARGET=_QEMU_VIRT_ DESKTOP=1 BROWSER=1 BROWSER_BLINK=1 BUILD_ID=deskbr
make -j20 TARGET=_QEMU_VIRT_ KTEST=1 BROWSER=1 BROWSER_BLINK=1 BUILD_ID=br obj/_QEMU_VIRT__ktestbr/test_disk.img
```

x64のイメージは3.8の`qemu-x64-disk`で起動するか、1.7の`run_x64_qemu.bat`に`build_make\obj\_X64_x64\sd.img`をドラッグ&ドロップして起動する。Raspberry Pi 4系のイメージは、3.7の`qemu-rpi4`でQEMUの`raspi4b`で起動する。

### 4.6 ネットワークを使う試験

`NET=user`を付けると、WSLのmakeが自動でWindowsのQEMUとWindowsのPythonを使い、試験用のFTPサーバとHTTPサーバをWindowsで起動する。

```sh
make -j20 TARGET=_QEMU_VIRT_ KTEST=1 KTONLY=net,so,ms NET=user BUILD_ID=net test
```

ブラウザの試験で外部のサイトを開くときも`NET=user`を付ける(第14章14.10)。`NET=user`のとき、`ktest_so`はDHCP、インターネットの名前解決、SNTPによる時刻同期も確認し、`ktest_so`と`ktest_svcio`はループバックとホストとの間のTCPの転送速度を測定して出力する。

### 4.7 デスクトップのUIの試験

`tools/ui_run.py`は、デスクトップを起動済みの状態から、キーとポインタの操作を数秒で再生して、スクリーンショットを撮る。WindowsのPythonからWindowsのQEMUで実行すると、ユーザモードのネットワークも使える。カーネルは`UITEST=1`を付けてビルドする。

操作は1行に1つずつ手順のファイルに書く。

```text
click 110 100
wait 500
shot first
```

```sh
make -j20 TARGET=_QEMU_VIRT_ DESKTOP=1 UITEST=1 BUILD_ID=desk
python.exe ../tools/ui_run.py --elf tessronosdesk.elf --net user --out shots first.steps
```

最初の1回だけマシンを起動し、デスクトップが起動した時点の状態を保存する。2回目からはその状態から再開するので、数秒で終わる。スクリーンショットは`--out`のディレクトリに`first.png`として保存される。コマンドの一覧は第12章12.4にある。x64では`tools/x64/ui_run64.py`を使う。

## 5. 困ったとき

| 症状 | 原因と対処 |
| --- | --- |
| Raspberry Pi 5の画面に何も出ない | シリアルコンソールで起動ログを見る。`config.txt`とデバイスツリーがパーティション1にあるか、ディスプレイをHDMI 0につないでいるかを確認する |
| Raspberry Pi 4系が起動しない | EEPROMのブートローダが古いと、GPTのカードから起動しない。2020年9月以降のバージョンに更新する(1.5) |
| 間違った機種のイメージを書いた | Raspberry Pi 5のイメージはRaspberry Pi 4系で、Raspberry Pi 4系のイメージはRaspberry Pi 5で起動しない。カーネルは、もう一方のボードのコンソールにどのボード向けかを1行書いて止まる。機種に合ったイメージを書き直す |
| CM5のシリアルコンソールに何も出ない | 40ピンヘッダの8番と10番につないでいるかを確認する。パーティション1に`cmdline-cm5.txt`と`config.txt`の`[cm5]`の節があるかを確認する。どちらかだけを消すとコンソールが移らないか、起動が止まる(4.2) |
| CM5がeMMCから起動しない | J2のジャンパ(`nRPI_BOOT`)を外したか、書込みの後に電源を入れ直したかを確認する。CM5 LiteにはeMMCがないので、microSDカードに書き込む |
| x64のPCがUSBメモリから起動しない | Secure Bootが有効のままになっていないか、起動デバイスの一覧でUSBストレージを選んだかを確認する(1.6) |
| 書き込んだメディアをWindowsがフォーマットしようとする | TSFSのパーティションを読めないための表示である。「キャンセル」を選ぶ |
| `run_x64_qemu.bat`がQEMUが見つからないと表示して止まる | QEMU for Windowsが`C:\Program Files\qemu`にない。インストールするか、環境変数`TESSRONOS_QEMU`にインストール先を設定する(1.7) |
| WindowsのQEMUが`cannot set up guest memory 'pc.ram'`で起動しない | Windowsのメモリの空きが足りない。`-m`(バッチファイルでは`TESSRONOS_MEM`)を小さくするか(2Gで動く)、ほかのアプリを閉じる |
| WindowsのQEMUのウインドウが「Guest has not initialized the display (yet).」のまま進まない | ARM版のWindows(MacのParallels Desktopの中のWindowsなど)で動かしている。x64のCPUのPCのWindowsで動かす(1.7)。`kbdprlus.dll`がないというエラーも、Parallels Desktopの中のWindowsで出ることがある |
| WindowsのQEMUでデスクトップが出るまで遅い | CPUをエミュレーションして動かしているためである。最初の起動でパネルが出るまで約1分かかる |
| Chromiumのコンパイルが極端に遅い | メモリが足りずスワップを使っている。`free -g`で確認し、並列の数(`JOBS`)を下げる |
| `make BROWSER=1`が`no .../browser.mk`で止まる | `tessron-chromium`が隣にない。`CHROMIUM=<場所>`を指定する |
| `NET=user`の試験がQEMUを起動できない | WindowsのQEMUが`C:\Program Files\qemu`にない、またはWSLから`python.exe`が呼べない |
| 変数を変えたのに反映されない | `BUILD_ID`を分けていない。組合せごとに別の`BUILD_ID`にする |
| 最初のビルドが`tools/netbsd/build.sh`の`fetch`で止まる | NetBSDのソースアーカイブを取得できない。インターネットにつながるか、`curl`があるかを確認する。スクリプトは通常の配布サーバ、アーカイブサーバ、ftp.netbsd.orgの順に試し(新しいバージョンが出るとNetBSD 11.0は通常の配布サーバから外される)、どこからも取れなければTessronOSのリリースに添付した`netbsd-11.0-rumpsrc.tgz`を使う。それも取れないときは、その添付ファイルを手で`tools/netbsd/`に置くか、`NB_SUB_URL`で置き場所を指定する。SHA512が合わないときは、取得した`~/netbsd/syssrc-11.0.tgz`を消してやり直す |
| ネットワークの処理が止まったように見える | `RUTRACE=1`を付けてビルドすると、NetBSDのスタックの中でロックを5秒以上待っているタスクがコンソールに出る |
