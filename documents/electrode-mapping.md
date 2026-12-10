# IQS9151 電極マッピング

プロパティ名は `rx-channels` / `tx-channels` を使います。当初の
`rx-map` / `tx-map` はZephyrのedtlibが `*-map` を特殊なマッピングとして
除外するため、生成ヘッダに渡らず、従来基板設定へフォールバックしていました。
同じ理由でALPも `alp-rx-channels` / `alp-tx-channels` とします。
旧名が残っている場合はCMakeでエラーにし、無言のフォールバックを防止します。
変更後はpristine buildを行い、生成ヘッダの `rx_channels_LEN` / `tx_channels_LEN`
と各 `IDX_*` の値まで確認してください。`zephyr.dts` に値があるだけでは不十分です。

`rx-channels` と `tx-channels` は利用側のDevicetree overlayで同時に指定します。値はQFNのピン番号ではなく、IC内部のRx/Txチャンネル番号です。配列順がそれぞれ列・行の走査順となり、配列長から電極数が決まります。両方を省略すると従来基板の12Rx×13Tx設定、ALP設定、チャネル無効化、ATI補償値をそのまま使用します。

今回のLisM PCB用の設定例は [`examples/lism-iqs9151-4rx7tx.overlay`](../examples/lism-iqs9151-4rx7tx.overlay) にあります。PCBの電極パッド座標ではRX0→RX3が左→右、TX0→TX6が上→下です。U1への接続はRX `[3, 0, 11, 12]`、TX `[7, 6, 5, 2, 45, 42, 36]` です。`CONFIG_INPUT_IQS9151_ROTATE_0=y` が座標の初期候補ですが、組み込み時の表示方向と実機操作で最終確認してください。例のI2CバスとDR GPIOは利用側基板に合わせて置き換えます。I2Cピン設定も利用側で行います。

現行PCBのJ1は 1=GND、2=+3V3、3=RST、4=SDA、5=SCL、6=DR。SDA/SCL/DRには基板上に各4.7 kΩのプルアップがあります。古い `firmware-requirements.md` のFFC配列やDRプルアップの記述は、このPCBには適用しません。

カスタムマップでは、ALPのRx/Tx使用電極をマップ内の全電極から生成します。旧基板のALP ATI補償値は書き込まず、起動時のFull ATIで再調整します。ALPの電極を絞る場合は、`alp-rx-channels` と `alp-tx-channels` にそれぞれマップ内のチャンネル番号の部分集合を指定できます。ALPの自己容量方式・フィルター・有効化・アクティブシールドは従来の初期値を維持します。長方形でない電極形状の欠けた交点は `disabled-channels` で指定します。交点番号は `Tx行番号 × Rx数 + Rx列番号` で、今回の完全な4×7配列では指定不要です。従来基板の無効チャネル4点はカスタムマップに引き継ぎません。

ドライバはRx 0–12、Tx 0–12/33–43/45のみ受け付けます。Rx/Tx兼用端子の同番号競合、重複、Tx44、13Rx・22Tx・合計25電極・156交点の上限超過を検出します。両マップ片方だけ、または従来モードへのALP・無効チャネル指定はビルドエラーです。値の不正はデバイス初期化前に `-EINVAL` で検出します。

感度は `CONFIG_INPUT_IQS9151_TOUCH_SET_THRESHOLD`（初期30）、`CONFIG_INPUT_IQS9151_TOUCH_CLEAR_THRESHOLD`（初期26）、`CONFIG_INPUT_IQS9151_ALP_THRESHOLD`（初期8）で調整できます。ATI目標、座標解像度、Dynamic Filterは既存のKconfigを利用し、Static Betaのみ追加しました。IC側ジェスチャのタップ距離とX/Yスワイプ距離もKconfigで調整できます。ドライバ側の指ジェスチャ閾値は既存のKconfigに残しています。初期値は旧設定に合わせたもので、4×7 PCBでの感度・消費電力・ジェスチャ精度を実測した値ではありません。

根拠: [Azoteq IQS9150/IQS9151 Datasheet v1.1](https://www.azoteq.com/images/stories/pdf/IQS9150_IQS9151_datasheet.pdf) の2.2（ピン配置）、5.2.1（交点番号）、5.3（ALP）、7.1（電極数・マップ）、A.15/A.16（ALP）、A.22（マッピング）。

電極設定のホスト側テストはリポジトリルートから `cc -std=c11 -Wall -Wextra -Werror tests/iqs9151_electrodes/main.c -o /tmp/iqs9151-electrodes-test && /tmp/iqs9151-electrodes-test` で実行できます。
