# IQS9151 Driver Kconfig Reference

この文書は `drivers/input/Kconfig` の内容を、ドライバ全体の設定一覧として整理したものです。

## 1. Driver Core

|Symbol|Type|Default|役割|
| - | - | - | - |
|`CONFIG_INPUT_IQS9151`|bool|`y`|IQS9151ドライバ有効化|
|`CONFIG_INPUT_IQS9151_LOG_LEVEL`|int|`INPUT_LOG_LEVEL` (LOG有効時), それ以外 `0`|ドライバログレベル|
|`CONFIG_INPUT_IQS9151_INIT_PRIORITY`|int|`80`|ドライバ初期化優先度|

## 2. Rotation

`CONFIG_INPUT_IQS9151_ROTATE` choice により以下のいずれか1つを選択します（既定: `ROTATE_0`）。

|Symbol|Type|Default|役割|
| - | - | - | - |
|`CONFIG_INPUT_IQS9151_ROTATE_0`|bool|`y` (choice既定)|回転なし|
|`CONFIG_INPUT_IQS9151_ROTATE_90`|bool|`n`|90度回転|
|`CONFIG_INPUT_IQS9151_ROTATE_180`|bool|`n`|180度回転|
|`CONFIG_INPUT_IQS9151_ROTATE_270`|bool|`n`|270度回転|

## 3. IC Parameter Overrides

|Symbol|Type|Default|役割|
| - | - | - | - |
|`CONFIG_INPUT_IQS9151_RESOLUTION_X`|int|`0`|X解像度設定（有効域 `0..4095`）。0はパッドの形から決める：`rx-channels`/`tx-channels` があれば `RESOLUTION_Y × Rx本数 ÷ Tx本数`（90°/270°回転でXYを入れ替えるときは `× Tx本数 ÷ Rx本数`）（電極ピッチがほぼ正方形の前提）、なければ従来の2457。XとYの1mmあたりの座標数がそろわないと、カーソル速度・辺の幅・辺に沿うかの判定が片方の軸に偏る。ピッチが正方形でない基板は実寸から指定する（例: 4Rx×3.0mm、10Tx×3.2mm、Y=3072 なら 3072×12÷32＝1152）|
|`CONFIG_INPUT_IQS9151_RESOLUTION_Y`|int|`3072`|Y解像度設定（有効域 `0..4095`）|
|`CONFIG_INPUT_IQS9151_X_TRIM` / `Y_TRIM`|int|`20` / `20`|X/Y Trim（0x11F2/0x11F3、0〜255）。指が届かない両端をIC側で切り詰め、残りを0〜解像度に広げる。1軸に1つの値で両端に効くので、両端の届かない量が違うときは少ない側に合わせ、残りは `EDGE_MIN_X` などで補う。切り詰めすぎると端の手前の帯で座標が0や解像度に張り付き、指を動かしても変わらなくなる（LisM Proの実測: Trim 80で下端がY=3072に張り付いた）|
|`CONFIG_INPUT_IQS9151_ATI_TARGETCOUNT`|int|`400`|Trackpad ATIターゲット（0x1196）。感度は 目標値÷ベース値 に比例する。オーバーレイが厚く SET を下げても足りないときに上げる。上げすぎると補償値が上限1023に届き ATI Error になる。実行時の `ati_target`（100〜1000）の既定値|
|`CONFIG_INPUT_IQS9151_DYNAMIC_FILTER_BOTTOM_SPEED`|int|`30`|Dynamic Filter Bottom Speed（有効域 `0..2047`）|
|`CONFIG_INPUT_IQS9151_DYNAMIC_FILTER_TOP_SPEED`|int|`511`|Dynamic Filter Top Speed（有効域 `0..2047`）|
|`CONFIG_INPUT_IQS9151_DYNAMIC_FILTER_BOTTOM_BETA`|int|`20`|Dynamic Filter Bottom Beta|
|`CONFIG_INPUT_IQS9151_DYNAMIC_FILTER_STATIC_BETA`|int|`20`|Dynamic Filter Static Beta|
|`CONFIG_INPUT_IQS9151_TOUCH_SET_THRESHOLD`|int|`30`|IC側タッチ検出のセット閾値（0x11CC）。カウントが 基準値×(1＋値/128) を超えるとタッチ（30で約+23%）。小さいほど敏感。実行時の `touch_set` の既定値|
|`CONFIG_INPUT_IQS9151_TOUCH_CLEAR_THRESHOLD`|int|`26`|IC側タッチ検出のクリア閾値（0x11CD）。SET 以下にする。実行時の `touch_clear` の既定値|
|`CONFIG_INPUT_IQS9151_ALP_THRESHOLD`|int|`8`|IC側低消費電力検出の閾値|
|`CONFIG_INPUT_IQS9151_TAP_DISTANCE`|int|`50`|IC側タップ距離|
|`CONFIG_INPUT_IQS9151_SWIPE_X_DISTANCE`|int|`300`|IC側Xスワイプ距離|
|`CONFIG_INPUT_IQS9151_SWIPE_Y_DISTANCE`|int|`150`|IC側Yスワイプ距離|

## 4. Gesture Detection and Thresholds

|Symbol|Type|Default|役割|
| - | - | - | - |
|`CONFIG_INPUT_IQS9151_1F_TAP_ENABLE`|bool|`y`|1F Tap 有効/無効|
|`CONFIG_INPUT_IQS9151_1F_TAP_MAX_MS`|int|`250`|1F Tap/2回目Tap 判定の最大時間|
|`CONFIG_INPUT_IQS9151_1F_TAP_MOVE`|int|`50`|1F Tap 移動しきい値|
|`CONFIG_INPUT_IQS9151_1F_PRESSHOLD_ENABLE`|bool|`y`|1F deferred-click/drag 有効/無効|
|`CONFIG_INPUT_IQS9151_1F_TAPDRAG_GAP_MAX_MS`|int|`160`|1F Tap後にBTN0を保持して2回目タッチを待つ最大時間|
|`CONFIG_INPUT_IQS9151_2F_TAP_ENABLE`|bool|`y`|2F Tap 有効/無効|
|`CONFIG_INPUT_IQS9151_2F_TAP_MAX_MS`|int|`250`|2F Tap 最大時間|
|`CONFIG_INPUT_IQS9151_2F_TAP_MOVE`|int|`50`|2F Tap 移動しきい値（重心/距離）|
|`CONFIG_INPUT_IQS9151_2F_PRESSHOLD_ENABLE`|bool|`y`|2F deferred-click/drag 有効/無効|
|`CONFIG_INPUT_IQS9151_2F_TAPDRAG_GAP_MAX_MS`|int|`200`|2F Tap後にBTN1を保持して2回目2Fタッチを待つ最大時間|
|`CONFIG_INPUT_IQS9151_SCROLL_X_ENABLE`|bool|`y`|2F 横スクロール有効/無効|
|`CONFIG_INPUT_IQS9151_SCROLL_Y_ENABLE`|bool|`y`|2F 縦スクロール有効/無効|
|`CONFIG_INPUT_IQS9151_2F_SCROLL_START_MOVE`|int|`50`|2F Scroll 開始しきい値|
|`CONFIG_INPUT_IQS9151_2F_PINCH_ENABLE`|bool|`y`|2F Pinch の既定のオン/オフ。オンなら既定はホイール（`INPUT_BTN_7` を押したまま `REL_WHEEL`）。実行時は `iqs9151_gesture_config` の `pinch_mode`（`IQS9151_PINCH_MODE_OFF` / `WHEEL` / `ACTION`）と `pinch_start`|
|`CONFIG_INPUT_IQS9151_2F_PINCH_ACTION`|bool|`n`|既定を ACTION にする：ピンチ中はピンチキー（`IQS9151_EDGE_KEY_PINCH`）を押したまま、指の間隔の変化を `REL_Y`（広げると負）で送り、辺の Input Processor の `IQS9151_EDGE_ZONE_PINCH` の操作（例: ズームのショートカットを段階的に）を実行する|
|`CONFIG_INPUT_IQS9151_2F_PINCH_START_DISTANCE`|int|`100`|2F Pinch 開始しきい値|
|`CONFIG_INPUT_IQS9151_2F_PINCH_WHEEL_GAIN_X10`|int|`40`|2F Pinch `REL_WHEEL` ゲイン（x10）|
|`CONFIG_INPUT_IQS9151_3F_TAP_ENABLE`|bool|`y`|3F Tap 有効/無効|
|`CONFIG_INPUT_IQS9151_3F_TAP_MAX_MS`|int|`200`|3F Tap 最大時間|
|`CONFIG_INPUT_IQS9151_3F_TAP_MOVE`|int|`35`|3F Tap 移動しきい値|
|`CONFIG_INPUT_IQS9151_3F_PRESSHOLD_ENABLE`|bool|`y`|3F deferred-click/drag 有効/無効|
|`CONFIG_INPUT_IQS9151_3F_TAPDRAG_GAP_MAX_MS`|int|`200`|3F Tap後にBTN2を保持して2回目3Fタッチを待つ最大時間|
|`CONFIG_INPUT_IQS9151_3F_SWIPE_THRESHOLD`|int|`200`|3F Swipe しきい値|

## 5. Inertia

|Symbol|Type|Default|役割|
| - | - | - | - |
|`CONFIG_INPUT_IQS9151_LIFT_DELAY_MS`|int|`33`|指を離すときのカーソル飛び対策。1本指の移動をこのms遅らせて順に送り、指が離れた時点で未送信の分を捨てる。長いほど飛びは減るが反応が遅れる。0で無効。実行時の `lift_delay_ms`（0〜60）の既定値|
|`CONFIG_INPUT_IQS9151_CURSOR_NARROW_PERCENT`|int|`100`|1本指カーソルの、パッドの狭い方向（縦長ならX、横長ならY。回転後の向き）の速さ（もう一方に対する%、50〜300）。慣性にも適用、辺の操作には効かない。狭い方向の移動量が足りないときに上げる。実行時の `cursor_narrow_percent` の既定値|
|`CONFIG_INPUT_IQS9151_CURSOR_INERTIA_ENABLE`|bool|`y`|1Fカーソル慣性 有効/無効|
|`CONFIG_INPUT_IQS9151_CURSOR_INERTIA_DECAY`|int|`950`|1Fカーソル慣性 減衰率|
|`CONFIG_INPUT_IQS9151_CURSOR_INERTIA_RECENT_WINDOW_MS`|int|`60`|1Fカーソル慣性の recent-window 判定時間|
|`CONFIG_INPUT_IQS9151_CURSOR_INERTIA_STALE_GAP_MS`|int|`35`|最終1F移動から release までの最大許容時間|
|`CONFIG_INPUT_IQS9151_CURSOR_INERTIA_MIN_SAMPLES`|int|`2`|1Fカーソル慣性に必要な直近移動サンプル数|
|`CONFIG_INPUT_IQS9151_CURSOR_INERTIA_MIN_AVG_SPEED`|int|`10`|1Fカーソル慣性に必要な平均速度|
|`CONFIG_INPUT_IQS9151_SCROLL_INERTIA_ENABLE`|bool|`y`|2Fスクロール慣性 有効/無効|
|`CONFIG_INPUT_IQS9151_SCROLL_INERTIA_DECAY`|int|`980`|2Fスクロール慣性 減衰率|

タッチ感度（SET/CLEAR）とATIターゲットは `zmk/iqs9151_touch.h` の `iqs9151_touch_config_set()` で実行時に変更できます。値はICに書くまで待たずに返り、システムワークキューで書き込みます。ATIターゲットを変えるとトラックパッドのATIをやり直し（約0.3秒は入力なし、指を離しておく）、結果（成功 / ATI Error / 応答なし）と補償値の最大を `iqs9151_touch_status_get()` で返します。イベントモードではRDYが来ないため、窓の外で再試行しながら書き込みます。ICはリセットで値を失うので、値を保存する側は起動のたびにもう一度設定します（今と同じ値なら何もしません）。`iqs9151_touch_signal_monitor()` を呼んでいる間は、指が触れている間100msごとにチャネルのカウントと基準値を読み、基準値に対する最大の増加（‰）を `iqs9151_touch_signal_get()` で返します（その間はフレームが少し減ります）。

カーソル慣性と2Fスクロール慣性の有効/無効・減衰率、2Fスクロールの有効/無効は既定値で、`zmk/iqs9151_gesture.h` の `iqs9151_gesture_config_set()` で実行時に変更できます（減衰率は500〜999。範囲外のKconfig値は既定値にするときこの範囲に丸めます）。2Fスクロールを無効にすると、`SCROLL_X/Y_ENABLE` に関わらず2本指はタップとピンチだけになります。
|`CONFIG_INPUT_IQS9151_SCROLL_INERTIA_RECENT_WINDOW_MS`|int|`60`|2Fスクロール慣性の recent-window 判定時間|
|`CONFIG_INPUT_IQS9151_SCROLL_INERTIA_STALE_GAP_MS`|int|`35`|最終2Fスクロールから release までの最大許容時間|
|`CONFIG_INPUT_IQS9151_SCROLL_INERTIA_MIN_SAMPLES`|int|`1`|2Fスクロール慣性に必要な直近スクロールサンプル数|
|`CONFIG_INPUT_IQS9151_SCROLL_INERTIA_MIN_AVG_SPEED`|int|`4`|2Fスクロール慣性に必要な平均速度|

## 5.1 辺のジェスチャー

|Symbol|Type|Default|役割|
| - | - | - | - |
|`CONFIG_INPUT_IQS9151_CIRCLE_SCROLL`|bool|`n`|1本指で円を描くとスクロール（円の操作）。同じ向きに `CIRCLE_START_DEG` 回るまではカーソルが動き、その後は指を離すまでカーソルを止めて、円キー（`IQS9151_EDGE_KEY_CIRCLE`）を押したまま回転を `REL_Y`（度、時計回りが＋）で送る。listener に辺の Input Processor が必要。実行時は `iqs9151_gesture_config` の `circle_enable` / `circle_start_deg` / `circle_roundness` / `circle_max_ms`|
|`CONFIG_INPUT_IQS9151_CIRCLE_START_DEG`|int|`300`|円とみなすまでに同じ向きへ回る角度（`90..1080`）。LisM Proの実測では、普段のカーソル操作は最大217°、スクロールのつもりの円は最小362°|
|`CONFIG_INPUT_IQS9151_CIRCLE_ROUNDNESS`|int|`40`|円とみなすのに必要な丸さ（%、`0..100`、0で判定なし）。回る間の軌跡の 4π×面積÷長さ² で、真円が100、縦横比5:1の楕円が約45。上下に往復する動きは2回の折り返しで360°回るが、丸さが小さいので円にならない。実行時は `iqs9151_gesture_config` の `circle_roundness`|
|`CONFIG_INPUT_IQS9151_CIRCLE_MAX_MS`|int|`1000`|`CIRCLE_START_DEG` まで回すのにかけてよい時間（ms、`0..3000`、0で制限なし）。ゆっくり曲がるカーソル操作を円とみなさない。時間内に回りきれなかった分は、その時点から数え直す。実行時は `iqs9151_gesture_config` の `circle_max_ms`|
|`CONFIG_INPUT_IQS9151_CIRCLE_SAMPLE_DISTANCE`|int|`30`|進む向きを測る間隔（座標、`5..500`）。センサーの揺れを回転として数えないため|
|`CONFIG_INPUT_IQS9151_EDGE_DIAGNOSTICS`|bool|`n`|1本指の触れ始め位置・候補の辺・なぞった座標をINFOログに出す診断用。出力（カーソル・タップ・スクロール）は変えない。[端操作ビューア](edge-gesture-viewer.md)で読む|
|`CONFIG_INPUT_IQS9151_EDGE_DIAGNOSTICS_SAMPLE_MS`|int|`50`|`edge sample` ログの最小間隔（ms、`0..1000`）。`0` で毎フレーム出し、ビューアがログの時刻から払いの速さと回転量を測れるようにする|
|`CONFIG_INPUT_IQS9151_EDGE_GESTURES`|bool|`n`|1本指の辺ジェスチャーを有効化。辺で触れ始めたらカーソルを保留し、辺に沿ってなぞると辺キー（`IQS9151_EDGE_KEY_*`、`<dt-bindings/zmk/iqs9151_edge.h>`）を押して移動はREL_X/REL_Yのまま送る。横切る方向なら保留分を通常移動として送る|
|`CONFIG_INPUT_IQS9151_EDGE_ZONE_PERCENT_SIDES`|int|`EDGE_ZONE_PERCENT`|左右の辺の幅（パッドの横幅に対する%）|
|`CONFIG_INPUT_IQS9151_EDGE_ZONE_PERCENT_ENDS`|int|`EDGE_ZONE_PERCENT`|上下の辺の幅（パッドの縦の長さに対する%）|
|`CONFIG_INPUT_IQS9151_EDGE_ZONE_PERCENT`|int|`12`|上の2つの既定値（両方に同じ幅を使う場合はこれだけ設定）|
|`CONFIG_INPUT_IQS9151_EDGE_MIN_X` / `EDGE_MAX_X`|int|`0` / `0`（Xの解像度）|指が実際に届くXの範囲。辺の幅と辺に沿った有効範囲はこの範囲から測り、外側は範囲の端として扱う|
|`CONFIG_INPUT_IQS9151_EDGE_MIN_Y` / `EDGE_MAX_Y`|int|`0` / `0`（Yの解像度）|指が実際に届くYの範囲（同上）|
|`CONFIG_INPUT_IQS9151_EDGE_START_MOVE_SIDES`|int|`EDGE_START_MOVE`|左右の辺：ジェスチャー開始に必要な辺に沿った移動量（Y座標単位）。上下の辺から横切って通常移動になる量にも使う|
|`CONFIG_INPUT_IQS9151_EDGE_START_MOVE_ENDS`|int|`EDGE_START_MOVE`|上下の辺：ジェスチャー開始に必要な辺に沿った移動量（X座標単位）。左右の辺から横切って通常移動になる量にも使う|
|`CONFIG_INPUT_IQS9151_EDGE_START_MOVE`|int|`80`|上の2つの既定値。XとYは1mmあたりの座標数が違うことが多いので、分けて設定する|
|`CONFIG_INPUT_IQS9151_EDGE_LEFT_ENABLE`〜`BOTTOM_ENABLE`|bool|`y`|各辺の既定のオン/オフ|
|`CONFIG_INPUT_IQS9151_EDGE_LEFT_SWIPE`〜`BOTTOM_SWIPE`|bool|`n`|各辺の内側へのスワイプの既定のオン/オフ。オンの辺から内側へ動かすと、カーソルは動かさずにスワイプとして扱う|
|`CONFIG_INPUT_IQS9151_EDGE_SWIPE_DISTANCE`|int|`300`|スワイプキー（`IQS9151_EDGE_KEY_SWIPE_*`）を送るまでに内側へ動く距離（座標、`1..4095`）。1回の接触で1回|

幅・辺に沿った有効範囲・開始距離・オン/オフは `zmk/iqs9151_edge_config.h` の `iqs9151_edge_config_set()` で実行時に変更できます。ボタンを押したまま（タップ後ドラッグ中）の接触は辺ジェスチャーになりません。ジェスチャー終了後のカーソル慣性は止めます。

## 6. Test

|Symbol|Type|Default|役割|
| - | - | - | - |
|`CONFIG_INPUT_IQS9151_TEST`|bool|`n`|ZTEST用の内部テストフック有効化（`depends on ZTEST`）|
