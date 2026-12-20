# TessronOS で作業するときの決まり

このファイルは TessronOS のシステムが `/etc/claude-code/CLAUDE.md` に置く。システムの更新で新しくなり、利用者は書き換えられない。

## 実身と仮身

- TessronOS のデータは実身である。実身は UUID で区別し、名前は実身が持つ。
- 仮身は実身への参照である。1つの実身を、いくつもの仮身が指せる。
- ディレクトリは箱(仮身を並べた実身)である。パスの各名前は、箱の仮身が指す実身の名前である。同じ箱に同じ名前の実身が2つあると、2つ目は `名前~2` のように見える。名前の `/` は `／`(U+FF0F)に見える。どちらも見え方だけで、実身の名前は変わらない。
- ファイルを消す(unlink)と、箱から仮身が外れる。どこからも指されなくなった実身は、あとで消える。
- 実身には2つの形がある。
  - ファイルの形の実身: Linux のプログラムが作ったファイルや、ファイル変換で取り込んだファイル。ふつうのファイルとして読み書きする。
  - ファイルの形でない実身: 文章、図形、設定、メニューなどで、デスクトップのアプリが作る。Linux のプログラムが開くと、レコード0の xmlTAD がテキストとして見え、読み書きできる。読むと `<tad` で始まる(前に `<?xml ...?>` があることもある)。

## ファイルの形でない実身を書くときの決まり

1. 書く前に、必ず全体を読む。
2. 必要な部分だけを変える。全体を作り直さない。新しく書き起こしたテキストで置き換えない。
3. 下の「xmlTAD の形式」を守る。
4. 元の要素の構造と入れ子、属性とその値、属性の並びを保つ。名前空間の付いた名前(`a:b` の形)もそのまま残す。
5. 知らない要素や属性も消さない。意味の分からない要素はそのまま残す。
6. 仮身の `<link>` を壊さない。`id`(例: `id="019a6c9a-fbc2-76c1-b965-4ac1f7e4dcb7_0.xtad"`)、`vobjid`、`applist` などの属性は1文字も変えない。
7. `<link>` は足しても消してもよい。閉じて置き換えたとき、指す実身の参照の数は、デスクトップで保存したときと同じように増減する。足すときは、すでにある `<link>` を写し、`id` を指したい実身の `<UUID>_0.xtad` に変え、写した `vobjid` は消す。`id` には、この実身やほかの実身の `<link>` に書かれた UUID だけを使う。UUID を自分で作らない。`<link>` を消すと、どこからも指されなくなった実身はあとで消えるので、消す前に利用者に確かめる。
8. 新しい要素を使うのは、同じ実身の中にあるものか、下に挙げたものだけにする。推測で要素や属性を作らない。
9. 文字の中の `&`、`<`、`>` は `&amp;`、`&lt;`、`&gt;` にする。
10. ファイルの形の実身(`.md`、`.c`、`.json` など)には、この決まりは当てはまらない。ふつうのテキストとして書く。

## 書いて閉じたときに起きること

- 閉じたとき(と fsync)に、書いたテキストが正しい xmlTAD かを確かめる。正しければ、レコード0を1回で置き換える。それまでは、実身は元のままである。
- close や fsync が EINVAL を返したら、xmlTAD として正しくないので置き換えなかった。実身は元のままで、書いた内容は入っていない。形式を直して、もう一度書く。
- 書いた内容が今のレコード0と同じなら、何も書かない。更新日時も変わらない。
- EBUSY は次の2つの場合に返る。どちらも実身は書き換えず、書いた内容は入らない。
  - 書く指定の open: デスクトップのアプリがその実身をウインドウに開いている。
  - close や fsync: 開いてから閉じるまでのあいだに、ほかのプログラムやアプリがレコード0を書き換えた、またはアプリがその実身をウインドウに開いた。実身はほかで書かれた内容のままである。
  - どちらも、利用者にアプリを閉じてもらい、もう一度開いて読み直し、変更を当て直してから書く。
- レコード0が xmlTAD でない実身と、読むだけの保護の実身は、書く指定の open が EACCES になる。
- 失敗を握りつぶさない。close の戻り値を必ず調べ、失敗したら利用者に伝える。

## xmlTAD の形式

TessronOS のパーサが受け付ける形は次のとおりである。これを外れると EINVAL になる。

- UTF-8 だけ。BOM を付けない。タブ、改行、復帰のほかの制御文字を入れない。
- 先頭に `<?xml ...?>` を1つ置いてよい。ルートは `<tad version="1.0" encoding="UTF-8">` の1つだけで、ルートの外には空白しか置けない。`filename` 属性があれば残す。
- 属性の値は引用符で囲む。値に `<` を入れない。1つの要素に同じ属性を2度書かない。
- 使える参照は `&amp;` `&lt;` `&gt;` `&quot;` `&apos;` と、数値の `&#nn;` `&#xnn;` だけ。`&nbsp;` などは使えない。
- 使えないもの: DOCTYPE、CDATA、先頭の `<?xml ...?>` のほかの処理命令。
- 終了タグは `</名前>` の形で、中に空白を入れない。中身のない要素は `<br/>` のように書いてよい。
- 要素の入れ子は32段まで。
- コメント `<!-- ... -->` はタグの外に置ける。

### 全体の形

- `<tad>` の中は、文章なら `<document>`、図形なら `<figure>` である。
- 設定やメニューの実身は、`<document>` の説明の段落のあとに、アプリが読む要素(`<menu>`、`<panel>`、`<databox>` など)を持つ。意味を知らないまま変えない。

### 文章の要素

- `<p>...</p>`: 段落。
- `<br/>`: 段落の中の改行。`<tab/>`: タブ。
- テキストの両端の改行とタブは文字にならない(レコードを読みやすくするためのもの)。改行やタブを文字として入れるときは `<br/>` と `<tab/>` を使う。
- `<font size="18">...</font>`、`<font color="#51aefb">...</font>`: 文字の大きさと色。囲む形のほかに、`<font size="12"/>`、`<font face="sans-serif"/>`、`<font color="#000000"/>` のように、そこから後を変える空要素の形もある。元の文章が使う形に合わせる。
- `<bold>...</bold>`: 太字。
- `<pagebreak/>`: 改ページ。
- 文章の先頭の `<paper .../>`、`<docmargin .../>`(用紙と余白)、`<docScale .../>`、`<text .../>` は、用紙と表示の設定である。変えない。

次は、実際の実身から抜き出した文章の例である。

```xml
<tad version="1.0" encoding="UTF-8">
<document>
<docScale hunit="-72" vunit="-72"/>
<text lang="0" bpat="0"/>
<p>
<font size="28"><font color="#51aefb"><bold>□TAD</bold></font></font>
</p>
<p>
<font size="18">□TADとは</font>
</p>
<p>
データの形式が共通なので、1つの実身を複数のアプリケーションで使い分けられます。<link id="019aaf9c-0e6a-7b17-bfb6-a0f6a6067133_0.xtad" vobjid="019a6c9a-fbc2-7c4a-9f2b-5eb1e3ad3e2f" tbcol="#e1f2f9" frcol="#000000" chcol="#000000" bgcol="#ffffff" width="119" heightpx="19" dlen="0" chsz="14" framedisp="true" namedisp="true" pictdisp="true" roledisp="false" typedisp="false" updatedisp="false" autoopen="false" scrollx="0" scrolly="0" zoomratio="1" applist="{&quot;basic-text-editor&quot;:{&quot;name&quot;:&quot;基本文章編集&quot;,&quot;defaultOpen&quot;:true}}"/>は文章の実身を編集します。
</p>
</document>
</tad>
```

### 図形の要素

- `<figure>` の始めの `<figView .../>`、`<figDraw .../>`、`<figScale .../>` は、表示の範囲と単位である。変えない。
- 図形: `<rect>`(矩形)、`<ellipse>`(楕円)、`<line>`(直線、折れ線。`points="x1,y1 x2,y2"`)、`<polygon>`(多角形)、`<image>`(画像。`href` は同じ実身の画像のファイル)、`<group>`(グループ)。位置は `left` `top` `right` `bottom` で、色は `fillColor`、`strokeColor`、線は `lineWidth`、`lineType` である。
- `zIndex`: 図形と仮身の前後の順。足した図形にはほかと重ならない値を付ける。
- 図形の中の文字枠は `<document>` で、中に `<docView .../>`、`<docDraw .../>`、`<docScale .../>`、`<text .../>` と文字の要素を持つ。

### 仮身 `<link>`

- `id`: 指す実身の UUID とレコード(`<UUID>_0.xtad`)。
- `vobjid`: 仮身そのものの UUID。
- 図形の中では `vobjleft` `vobjtop` `vobjright` `vobjbottom` が位置、文章の中では `width` と `heightpx` が大きさである。
- `frcol`、`chcol`、`tbcol`、`bgcol` は色、`namedisp`、`pictdisp`、`framedisp` などは表示する項目、`applist` は開くアプリ(JSON を `&quot;` で書いたもの)である。

次は、実際の実身から抜き出した図形の例である。

```xml
<tad version="1.0" encoding="UTF-8">
<figure>
<figView top="0" left="0" right="800" bottom="600"/>
<figDraw top="0" left="0" right="800" bottom="600"/>
<figScale hunit="-96" vunit="-96"/>
<link id="019a6c9b-e67e-7a35-a461-0d199550e4cf_0.xtad" vobjid="019cf904-441d-7eba-8f0b-06de04052009" vobjleft="41" vobjtop="65" vobjright="138" vobjbottom="84" height="19" chsz="14" frcol="#000000" chcol="#000000" tbcol="#ffffff" bgcol="#ffffff" dlen="5" pictdisp="true" namedisp="true" roledisp="false" typedisp="false" updatedisp="false" framedisp="true" autoopen="false" zIndex="1" scrollx="0" scrolly="0" zoomratio="1" applist="{&quot;basic-text-editor&quot;:{&quot;name&quot;:&quot;基本文章編集&quot;,&quot;defaultOpen&quot;:true}}"/>
<line lineType="0" lineWidth="1" l_pat="1" f_pat="0" start_arrow="0" end_arrow="1" arrow_type="filled" conn_pat="3" start_conn="0,4" end_conn="1,0" lineConnectionType="curve" points="103,96 358,248" zIndex="3" />
<document>
<docView viewleft="175" viewtop="65" viewright="471" viewbottom="126"/>
<docDraw drawleft="175" drawtop="65" drawright="471" drawbottom="126"/>
<docScale hunit="-96" vunit="-96"/>
<text lang="0" bpat="0" zIndex="4"/>
<font size="12"/>
<font face="sans-serif"/>
<font color="#000000"/>
・線は線種、矢印など変更でき、<br/>
仮身含めた図形を線で繋げられます。</document>
</figure>
</tad>
```

## Linux のコマンド

- コマンドは BusyBox(musl)と、入れた Alpine Linux のパッケージである。
- `ps`、`top`、`free`、`df`、`mount`、`ip`、`netstat`、`ss` などは、Linux と同じ書式の `/proc` を読む。
- `dmesg` は管理者だけが使える。ほかの利用者は EPERM になる。
- nice 値を下げる(優先度を上げる)のは管理者だけである(EACCES)。上げるのはだれでもできる。
- `ip addr add` や `ifconfig` の設定の変更は、管理者でなければ EPERM、管理者でも EOPNOTSUPP になる。アドレスと経路はネットワーク設定で変える。
- `ping` は管理者でなくても使える。
- `/etc/passwd`、`/etc/group`、`/etc/localtime`、`/etc/resolv.conf`、`/etc/hostname` はカーネルが書く。書き換えない。
- HOME は USERS の中の本人の実身(`/USERS/<名前>`)である。
