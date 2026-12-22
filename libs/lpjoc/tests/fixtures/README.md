# lpjoc 测试夹具（真实样片切片，非人工合成）

来源：`dolby_official_test_tones_7_1_4_TFL_30s_excerpt.mp4` 的 E-AC-3 裸流（`ffmpeg -c:a copy -f eac3` 抽出，946 AU × 1792 B）。
切片依据：`openjoc diagnose-oamd --au 0..1`（黑盒取证 JSON：`D:\LPWork\scratch\oamd\oamd_forensics.json`）给出的
EMDF payload body 位区间（Bounded skip-field 坐标，MSB-first）：

| 文件 | AU | payload_id | 位数 | 字节 | 校验 |
|---|---|---|---|---|---|
| `au000000_p11.bin` | 0 | 11 (OAMD) | 400 | 50 | SHA-256 `67c6a78e2f6dd62b6c9f79bb8903daf130230624b4e5195d9daee18d0502556d`（= 取证 `payload_11_sha256`） |
| `au000000_p14.bin` | 0 | 14 (JOC) | 872 | 109 | 起始 `65 08 03 e3 53…`；头 3 bit `011`=dmx_idx 3，后 6 bit `001010`=10→num_objects 11，再 3 bit `000`=ext 0 |
| `au000001_p11.bin` | 1 | 11 (OAMD) | 400 | 50 | 与 AU0 相同 SHA-256 |
| `au000001_p14.bin` | 1 | 14 (JOC) | 920 | 115 | 起始 `65 08 03 e7 53…` |

切取脚本（可复跑）：`D:\LPWork\scratch\extract_payloads.py`。