# 第2章　構成

## 2.1 レイヤ構成

TessronOSはBTRONのレイヤ構成を採用している。下から、モニタ層、中心核、周辺核、外核、アプリケーションの5つである。レイヤの名前はそのままソースツリーの最上位のディレクトリ名になっており、どのファイルがどのレイヤに属するかはディレクトリで分かる。

```text
 アプリケーション   デスクトップ(カーネル内) / プロセスの小物とアプリ       application/  lib/
 ─────────────── SVCゲートウェイ(機能コード表) ───────────────
 外核              描画 dp_  ウインドウ wm_  フォント fn_  仮身 om_  xmlTADの表示  outer_kernel/
                   画像 img_  印刷
 周辺核            システム管理  プロセス  ファイル fs_  TSFS  カレンダ dt_  peripheral_kernel/
                   ネットワーク so_  実身 ob_  ファイル変換 xf_
 中心核            μT-Kernel 3.0(64bit・SMP化)                          kernel/tkernel/
 モニタ層          機種依存部  デバイスドライバ  T-Monitor互換          kernel/sysdepend/  device/  lib/libtm/
 ハードウェア      Raspberry Pi 5、4 / QEMU virt / x64のPC(UEFI)
```

呼び出しは上位から下位への一方向とする。下位のレイヤが上位のレイヤを直接呼ぶことは、理由を付けて一覧に残した例外(下記)を除いて認めない。ただし、上位のレイヤが登録した関数を下位のレイヤがコールバックとして呼ぶことはある。たとえば実身マネージャはウインドウの実身を扱う関数をウインドウマネージャから登録してもらい、ウインドウに対する実身の操作が来たときにそれを呼ぶ。また、実身の名前や内容が変わったことを外核へ知らせるときも、登録された関数を呼ぶ。登録する関数は原則として用途ごとの構造体にまとめ、上位のレイヤが起動時に1回だけ登録する。

| 登録するもの | 登録する側 | 呼ぶ側 | 内容 |
| --- | --- | --- | --- |
| `T_DEVHOOK` | 周辺核(`dev/devreg.c`) | ドライバと機種依存部(`device/devhook.h`の`knl_dev_`の関数を通す) | 利用者への通知、デバイスの実身の追加と変化の通知、ネットワークアダプタの管理、ファームウェアの実身の読み込み、電源ボタン、ファイルの書き出し |
| `T_DEVUSER` | 周辺核(`dev/devreg.c`) | 同上 | デバイスを使うプロセスの番号、状態、名前とプログラム、プロセスのセッション、アクティブなセッション |
| `T_USBPRC` | 周辺核(`dev/uusb.c`) | USBの管理タスク(`device/usb/usbman.c`) | プロセスが開くUSBデバイスの管理の準備、デバイスが抜かれたときの後始末、ストリームが開いているかの確認 |
| `T_NETDRV` | 周辺核(`dev/netadp.c`) | ネットワークのカードの選択(`device/net/netsel.c`の`knl_netsel_wifi`) | Wi-Fiのアドレス、送信、受信、状態 |
| `T_BOOTLOGFS` | 周辺核(`dev/bootlogfs.c`) | x64の起動の記録(`kernel/sysdepend/x64/bootlog.c`) | 記録を書くボリュームのマウントと、ファイルの書き込み |
| `T_BTHOOK` | 周辺核(`bt/bt.c`) | Bluetoothのコントローラのドライバ(`device/bt/`) | コントローラの使用の開始と終了、利用者への通知(6.8) |
| `SNDHW` | 周辺核(`bt/bt.c`) | サウンドデバイス(`device/snd/snd.c`の`knl_snd_bt_regist`) | Bluetoothの機器への音の出力と、機器のマイクからの入力 |
| 時刻の変換の関数 | 周辺核(`sysman/rtclocal.c`) | x64のRTC(`rtc.c`の`knl_rtc_wall_def`) | RTCの時刻とUTCの変換(9.5.1) |
| 機能コードの表 | 外核(`svc/svc_dp.c`、`svc/svc_wm.c`) | SVCゲートウェイ(`svc_gate.c`の`knl_svc_regist`) | プロセスから呼ばれる`dp_`と`wm_`の関数 |
| `T_OBWIN` | 外核(`wm/wm.c`) | 実身マネージャ(`obname.c`、`obsvc.c`)、POSIXのファイル層(`objfs.c`)、プロセス管理(`proc.c`)、SVCゲートウェイ(`svc_gate.c`) | ウインドウと部品の観察の許可、制限のあるプロセスに付与した実身の確認、プロセスが終わったときのウインドウと描画環境の後始末 |
| `T_OBVIEW` | 外核(`om/om_store.c`) | 実身マネージャ(`oblink.c`、`obsvc.c`) | 新しい仮身の幅、箱のウインドウの幅、仮身の表示に使う名前、見出し、用紙の色、状態、アイコン |
| `T_OBCHG` | 外核(`om/om_store.c`) | 実身マネージャ(`obmeta.c`、`obcopy.c`)、POSIXのファイル層(`objfs.c`) | 名前の変更、メタデータの変更、削除、レコードの書き換えの通知。外核はこれを受けて、表示用に持つ情報を更新する |
| `T_SESWIN` | 外核(`wm/wm.c`) | セッションの管理(`obsess.c`) | アクティブなセッションの切り替え、セッションごとのトレーの作成と削除 |
| `T_SYSLOOK` | 外核(`wm/uconf.c`) | システムの実身(`obsys.c`) | 配色、壁紙、システムの音 |
| `T_HIDHOOK` | 外核(`wm/wm.c`) | 入力のドライバ(`device/usb/hid.c`) | ポインタの移動と入力イベントの通知、キー配列の割り当ての変更 |
| `T_DISPHOOK` | 外核(`wm/wm.c`) | 画面のドライバ(`device/disp/disp.c`) | 画面の大きさを変える前後の通知 |
| ロックを取る関数 | 外核(`wm/wm.c`) | ウインドウの合成(`lib/libcompose/compose.c`の`cp_hold_set`) | 合成の作業領域の排他。起動時の確認で合成を使うGPUのドライバも、`cp_hold`でこのロックを取る |
| 図形を描く関数 | アプリケーション(`application/app_main.c`) | 外核の`dp_draw_tad`(`svc/svc_dp.c`の`knl_svc_figdraw_regist`) | プロセスが渡した図形の描画`tv_fig_draw` |

登録は、登録した関数を下位のレイヤが使い始める前に行う。`peripheral_kernel/dev/`の登録は、デバイスを初期化する前に`kernel/sysinit/sysinit.c`が呼ぶ`knl_devhook_start`でまとめて行う。Bluetoothの登録は、入力、サウンド、USBなどのドライバを初期化する前に呼ばれる`knl_bt_init`で行う。外核は`knl_wm_init`で、アプリケーションは`usermain`の先頭で登録する。

登録される前に呼ぶ必要が生じたときは、登録がないものとして処理を続ける。ウインドウを使わない構成でも、実身とセッションの管理は同じように動く。

起動と終了の手順(`kernel/inittask/`、`kernel/sysinit/`、`kernel/usermain/`)はどのレイヤにも属さず、すべてのレイヤを下から順に呼ぶ。順番はどの機種でも同じで、`kernel/sysinit/startup.c`にある。機種ごとに違うドライバの初期化と、起動に使うボリュームは、機種の`devinit.c`が表`knl_startup`(`T_STARTUP`、`kernel/knlinc/startup.h`)で渡す。

この規則はビルドで検査する。カーネルをリンクした直後に`tools/layer_check.py`が、オブジェクトファイルの未定義シンボルと、それを定義するオブジェクトファイルのレイヤを突き合わせ、下位から上位への参照のうち`tools/layer_allow.txt`にないものが1つでもあればビルドをエラーにする(12.2)。中心核のタスク、同期、メモリの機能は、ドライバと機種依存部も使うので、どのレイヤから呼んでもよい。`lib/`のライブラリはどのレイヤからも呼べるものとして扱う。ただし、画面に描く`libtv`、`librtad`、`libshc`は外核と同じ、`libtm`はモニタ層の扱いである。ウインドウの合成を計算する`libcompose`は、GPUのドライバも使うので、上位のレイヤを呼ばないモニタ層の扱いとする。関数ポインタを通した呼び出しは検査の対象にならない。

`tools/layer_allow.txt`は、今も残っている例外を、呼ぶ側と呼ばれる側のファイルの組で、理由ごとにまとめた一覧である。例外は次の4種類である。

| 例外 | 理由 |
| --- | --- |
| `KTEST=1`のビルドのテスト | 起動した後にテストを実行する。また、テストのためにカーネルに組み込んだアプリケーションのソースが、テストの側にあるメモリの関数を使う |
| リセット直後の処理(`reset_main.c`) | 機種依存部の処理を終えた後、カーネルの主処理(`sysinit.c`)に進む |
| システムコールを受ける最初の処理(`vector.S`、x64は`syscall.c`) | システムコールのたびに通るので、登録した関数を通さず、SVCゲートウェイ(`svc_gate.c`)を直接呼ぶ |
| カーネルの例外、プロセスへの復帰、停止の検出 | 実行中のプロセスの終了と報告(`proc.c`)、Linuxのプログラムのシグナルの処理(`lx_sig.c`)を呼ぶ |

新しいコードのために一覧へ行を足すことはせず、上位のレイヤが関数を登録する形にする。

## 2.2 保護レベルと例外レベル

| 保護レベル | EL | 空間 | 主な実行主体 | 下位レイヤの呼び出し方 |
| --- | --- | --- | --- | --- |
| 0 | EL1 | 共有空間 | カーネル、ドライバ、システムのタスク | 関数呼出し |
| 1 | EL1 | 共有空間 | カーネル内で動くアプリケーション(デスクトップなど) | 関数呼出し |
| 2 | EL0 | 共有空間 | プロセスに属さないユーザレベルのタスク | SVC |
| 3 | EL0 | 固有空間 | プロセスのタスク | SVC |

AArch64にはEL1が1つしかないので、保護レベル0と1は同じ権限で動く。0と1の区別は用途の区別として残している。保護レベル2と3の違いは固有空間を持つかどうかだけで、3のタスクは必ずどれかのプロセスに属する。

EL0からカーネルを呼ぶ手段はSVC命令だけである。プログラムは機能コードを`x8`に置いて`svc #0`を実行し、カーネルは機能コードからクラスと番号を取り出してテーブルを参照する(第5章)。

x64のPCでは、表のEL1がリング0、EL0がリング3に当たる。プロセスは`syscall`命令でカーネルを呼び、機能コードを`rax`に置く。機能コードの表と、その先の処理はAArch64と同じである(4.8)。

## 2.3 主なコンポーネント

| レイヤ | コンポーネント | 役割 | ソース |
| --- | --- | --- | --- |
| 中心核 | μT-Kernel 3.0 | タスク、同期と通信、メモリプール、時間管理、割込み、スケジューラ、プロセッサ間の排他 | `kernel/tkernel/` |
| 中心核 | メモリの基礎 | 物理ページの割当て(`pfalloc.c`)、カーネルの可変領域(`vmap.c`)、アドレス空間とMMU(`space.c`) | `kernel/tkernel/` |
| 中心核 | 停止の検出 | プロセッサの監視とウォッチドッグ(`lockup.c`、4.7)、マシンの終了にかける時間の上限(`offlimit.c`、4.9) | `kernel/tkernel/` |
| 中心核 | 乱数 | 暗号論的疑似乱数生成器(`rng.c`) | `kernel/tkernel/` |
| 周辺核 | システム管理 | 共有メモリ、パーティションテーブルの書き込み(`gpt.c`)、SVCゲートウェイ(`svc_gate.c`)と`tk_`、`ts_`、`fs_`、`dt_`の呼び出しの処理(`svc_tk.c`、`svc_ts.c`、`svc_fs.c`、`svc_dt.c`) | `peripheral_kernel/sysman/` |
| 周辺核 | プロセス管理 | プロセスの生成と終了、ELFのロード、プロセス間メッセージ、終了時のリソースの回収 | `peripheral_kernel/sysman/proc.c`、`elf.c` |
| 周辺核 | ファイル管理 | T2EX互換の`fs_`とFAT(FAT12/16/32)、実身を格納するTSFS | `peripheral_kernel/fs/` |
| 周辺核 | 実身マネージャ | 実身の基本操作`ob_`。名前の解決、実身キー、保護、ユーザと資格情報、種類ごとのマネージャ。メタデータとレコードの読み書き、箱の中のリンク、実身のロック、複製、削除、名前の変更`knl_obj_` | `peripheral_kernel/obj/` |
| 周辺核 | ファイル変換 | ファイルと実身の相互変換`xf_` | `peripheral_kernel/obj/xf.c` |
| 周辺核 | ネットワーク | NetBSDのTCP/IP(rumpカーネル)とソケット`so_`、DHCP、名前解決、設定の反映、SNTP。`NETSTACK=lwip`ではlwIP | `peripheral_kernel/network/` |
| 周辺核 | Wi-Fiの管理 | 走査、接続、鍵の交換(第9章) | `peripheral_kernel/network/wifi/` |
| 周辺核 | Bluetooth | プロトコルスタックとプロファイル(6.8) | `peripheral_kernel/bt/` |
| 周辺核 | デバイスと上位のレイヤの接続 | ドライバへの関数の登録(`devreg.c`)、GPUの実身と`gp_`、シリアルポートの`sr_`、USBデバイスの`us_`の呼び出しの処理、ネットワークアダプタの管理(`netadp.c`) | `peripheral_kernel/dev/` |
| 周辺核 | Linux互換のレイヤ | Linuxのプログラムのシステムコール(5.10) | `peripheral_kernel/lx/` |
| 周辺核 | カレンダ | 時刻と暦`dt_` | `peripheral_kernel/sysman/datetime.c`、`rtclocal.c`(x64のRTC) |
| 外核 | ウインドウマネージャ | 描画`dp_`、フォント`fn_`(FreeType)、ウインドウ、部品、パネル、メニュー、データボックス、外観設定テーブル、ポインタ、メッセージ行 | `outer_kernel/dp/`、`font/`、`wm/` |
| 外核 | 描画とウインドウのSVC | プロセスから呼ばれる`dp_`、`wm_`の処理。引数の確認とコピー、描画環境の許可の確認 | `outer_kernel/svc/` |
| 外核 | 実身/仮身マネージャ | 仮身の描画と登録テーブル`om_`、表示用に持つ実身の情報(`om_store.c`)、xmlTADの編集と表示`tad_` | `outer_kernel/om/`、`tad/` |
| 外核 | 画像 | PNG、JPEG、BMP、GIF、ICOのデコード`img_` | `outer_kernel/img/` |
| 外核 | かな漢字変換 | 入力中の文字列の変換、辞書と学習の管理 | `outer_kernel/kconv/` |
| 外核 | 印刷 | プログラムのページを印刷用紙に配置し、PDFのファイルに書き出す | `outer_kernel/print/` |
| モニタ層 | 機種依存部 | 起動、例外ベクタ、ディスパッチャ、MMUとキャッシュの操作、GIC、Generic Timer、PSCI。x64ではUEFIのローダから受け取る起動、x2APICとIOAPIC、HPETとTSC、ACPI(表とACPICAの解釈系) | `kernel/sysdepend/` |
| モニタ層 | ドライバ | PCIe(`pci/`)、パーティションテーブルの読み込み(`blk/`)、シリアル、SD、GPIO、virtio、Ethernet、画面、USB、サウンド、カメラ、GPU、Wi-FiとBluetoothのカード。x64ではNVMe、SATA、PS/2、I2CのHID、IntelのLANとHDAのサウンド | `device/` |
| アプリ | デスクトップ | 操作環境、仮身一覧、基本文章編集、基本図形編集、スライド、実時間制御TADの実行系`rt_`と再生部(第15章)。カーネル内で動く | `application/desktop/`、`lib/librtad/`ほか |
| アプリ | プロセスのプログラム | 小物、書庫管理、バックアップ、ファイル変換、予定表、かな入力練習、実時間メディアなど | `application/` |
| ライブラリ | xmlTAD | xmlTADの解析と書き出し、仮身の属性の読み書き`tad_`。カーネルとプロセスのプログラムの両方がリンクする | `lib/libtad/` |
| ライブラリ | ウインドウの合成 | ウインドウを画面に重ねる計算と領域の計算`dp_rgn_`。ウインドウマネージャとGPUのドライバが使う | `lib/libcompose/` |
| ライブラリ | ユーザ側 | SVCのスタブ`libts`、JSON、書庫、文字コード、C++ランタイム、スレッドなど | `lib/` |

## 2.4 名前の接頭辞

関数の接頭辞は、その関数が属するレイヤと仕様の出典を表す。

| 接頭辞 | 出典 | 例 |
| --- | --- | --- |
| `tk_` | T-Kernel標準とSMP T-Kernelの追加 | `tk_cre_tsk`、`tk_get_prc` |
| `ts_` | TessronOSで追加したもの | `ts_cre_prc`、`ts_map_mem` |
| `fs_` `dt_` `so_` | T2EX互換 | `fs_open`、`dt_localtime`、`so_socket` |
| `ob_` | 実身の基本操作 | `ob_opn_obj`、`ob_rea_rec` |
| `xf_` | 周辺核のファイル変換 | `xf_create` |
| `dp_` `wm_` `fn_` `om_` `mn_` | 外核 | `dp_fill_rect`、`wm_open`、`mn_pop_men` |
| `tad_` | xmlTAD。解析と書き出しは`lib/libtad/`、編集と表示は外核 | `tad_parse`、`tad_root` |
| `tm_` | T-Monitor互換 | `tm_printf` |
| `knl_` | カーネルの内部。`knl_obj_`は実身の操作のうち、SVCにせずカーネルの中だけで使うもの | `knl_dispatch`、`knl_obj_rename` |

カーネルの中で動くアプリケーション(デスクトップなど)は、公開の関数があればそれを使う。ない場合に限り、`include/ts/`のヘッダか、各レイヤが上のレイヤに見せるヘッダ(`*_ext.h`、`svclayer.h`など)で宣言された`knl_`の関数を呼んでよい。そのレイヤの中だけで使うヘッダ(`*_int.h`)と、`.c`の中に書く`IMPORT`の宣言は使わない。構成によって存在しない関数は、ヘッダでは普通に宣言し、呼ぶ側で`#pragma weak`を付け、関数があるかを確かめてから呼ぶ。

## 2.5 ソースツリー

```text
tessronos/
├── config/              上限値と機能の切替え(config.h)
├── include/             tk/ sys/ tm/(上流由来) ts/(TessronOS) tsposix/ tscxx/(POSIXとC++の互換)
│                        posix/(コマンドとシェル用に、newlibのヘッダを拡張したもの)
├── kernel/              中心核とモニタ層の機種依存部
│   ├── tkernel/         μT-Kernel 3.0の本体(64bit・SMP化)
│   ├── sysinit/ inittask/ usermain/  起動と終了の手順
│   ├── knlinc/ tstdlib/ カーネルの中のヘッダと基本の関数
│   └── sysdepend/       cpu/core/armv8a/(AArch64共通、アーキテクチャの層は4.8) cpu/core/x86_64/(x86-64)
│                        rpi5/ rpi4/ qemu_virt/ x64/(マシンごと) rpi/(2つのRaspberry Piに共通) acpi/(ACPIの表)
├── peripheral_kernel/   sysman/ fs/ obj/ dev/(ドライバと上位のレイヤの接続) network/ bt/(Bluetooth) lx/(Linux互換) libc/
│   └── network/         so_prc.c so_sntp.c so_conf.c(両方のスタックで共通) netbsd/(NetBSDのスタックのホスト側。
│                        rumpcomp/はrumpカーネルの中に入る部品) wifi/(Wi-Fiの管理と鍵の交換)
│                        lwip/ port/ so_api.c(NETSTACK=lwip)
├── outer_kernel/        dp/ wm/ svc/(プロセスからの呼び出し) font/ om/ tad/ img/ print/ kconv/(かな漢字変換)
├── device/              ahci/ blk/(パーティションテーブル) bt/ cam/ disp/ gpio/ gpu/ hevc/ i2c/ net/ nvme/ pci/ ps2/ sd/
│                        ser/ snd/ usb/ vblk/ virtio/ vnet/ devhook.h(周辺核が登録する関数)
├── application/         desktop/ cab/ doc/ fig/ と各プログラム
├── lib/                 libts/ libjson/ libconf/ libui/ libbpk/ libbtbk/ libtxc/ libxfu/ libftp/
│                        libcxxrt/ libpthread/ libposix/ libgl/ libtls/ libtk/ libtm/ librtad/(実時間制御TADの実行系)
│                        librtplay/ libtad/(xmlTADの解析) libtv/ libbtfs/ libkbmap/ liblc3/ libsftp/ libudic/ mbedtls/
│                        libcompose/(ウインドウの合成) libuuid/(UUIDと文字列の変換) libshc/ libtacl/ libtts/ yescrypt/
├── etc/                 def/(定義実身) xtad/(サンプルの実身) font/ wall/(フォントと壁紙) linker/ boot/(config.txt)
│                        pkg/ pkgdef/(パッケージ)
├── tests/               ktest/(カーネル内の試験) uprog/(試験用のプロセス)
├── tools/               イメージの作成、TSFSのツール、試験の実行、netbsd/(NetBSDのスタックのビルド)、
│                        x64/(UEFIのローダ、x64のツールチェーン)
└── build_make/          makefile とマシンごとの定義
```

## 2.6 構成の切替え

構成は`config/config.h`の定数とmakeの変数で決める。主なmakeの変数を次に示す。

| 変数 | 意味 |
| --- | --- |
| `TARGET` | `_RPI5_`、`_RPI4_`、`_QEMU_VIRT_`、`_X64_`(x64のPC、3.10)のいずれか。省略すると`_QEMU_VIRT_` |
| `DESKTOP=1` | デスクトップが起動する構成でビルドする |
| `KTEST=1` | カーネル内の試験を組み込む。`KTONLY`、`KTGROUP`で実行する試験を絞り込む |
| `MOZC=1` | かな漢字変換にMozcの変換エンジンをリンクする。指定しなければローマ字からかなへの変換だけになる |
| `NETSTACK` | TCP/IPスタック。`netbsd`(デフォルト)はNetBSDのスタック、`lwip`は以前のlwIP(第9章) |
| `BUILD_ID` | 生成物と中間ファイルの出力先を分ける名前。`KTONLY`などを変えるときは必ず別の名前にする |
| `BROWSER=1`、`BROWSER_BLINK=1` | 別のリポジトリ`tessron-chromium`からブラウザを取り込む(第14章) |
| `GL=1` | MesaのOpenGL ESとEGLをプロセス用にビルドしてリンクする(第13章) |
| `WIFI` | Wi-Fiを入れるかどうか。Raspberry Pi 5とx64は既定で入れ(`WIFI=1`)、`WIFI=0`で除く(9.6) |
