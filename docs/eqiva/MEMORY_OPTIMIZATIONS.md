# RAM and flash savings on TinyS3 and classic ESP32

The TinyS3 door board had **50,720 more bytes of free internal RAM** after a
read-only lock poll. Most of that gain came from putting data in its 8 MB of
external PSRAM. The classic ESP32 has no PSRAM, so its gains come from a
different source: fewer heap allocations and a smaller firmware image.
Both builds retain the same features, task stack sizes, queue depths and
partition layouts. These results are for commit `2e3c848` (2026-12-09).

| Target | App before | App after | Flash saved | Free in existing OTA slot |
|---|---:|---:|---:|---:|
| TinyS3 | 1,851,232 B | 1,845,088 B | 6,144 B | 1,300,640 B |
| Classic ESP32 (`pico32`) | 1,860,720 B | 1,852,496 B | 8,224 B | 48,048 B |

## What changed on both targets

| Area | How it saves memory | Where |
|---|---|---|
| Ethernet and NFC presets | Names and pin assignments are immutable. They now live in compile-time tables in flash. Previously the Ethernet tables were `static const std::map`/`std::vector` in a header, which means internal linkage: every translation unit that referenced them got its own copy, each one built by a constructor at startup and heap-allocating its `std::string` names. The NFC preset array was a single `inline` object but still had `std::string` names, so it still cost five allocations at boot. Preset order and IDs stay the same, so saved configurations still select the same boards. The tables are still present and still served per target: `eth_config_ns::supportedChips` is 108 B on the classic and 36 B on the TinyS3, `boardPresets` 252 B and 48 B, `nfcGpioPinsPresets` 60 B on both. | [Ethernet tables](../../main/include/eth_structs.hpp), [NFC tables](../../main/include/config.hpp) |
| WebSocket queue | A queued recipient used to reserve a 128-byte inline payload even when a large frame already had separate storage. Now recipients of a broadcast share one immutable payload. Replies and backlog entries move their existing strings into the send queue, and a broadcast with no listeners and no backlog returns without allocating a send payload. Savings depend on frame size and queue occupancy. | [Frame definition](../../main/include/WebServerManager.hpp), [send and backlog paths](../../main/WebServerManager.cpp) |
| Access codes and reader credentials | The MessagePack output buffer starts at 256 B instead of 8,192 B: **7,936 B less temporary allocation** for a save that fits in 256 B. It still grows for larger records. If growth fails, the writer remembers the error and the caller leaves the previous NVS blob intact. Access-code decoding also starts with a 1 KiB arena chunk instead of 4 KiB. The on-flash format is unchanged. | [PackedBlob](../../main/include/PackedBlob.hpp), [access codes](../../main/AccessCodeManager.cpp), [reader credentials](../../main/ReaderDataManager.cpp) |
| Formatting code | `fmt` uses `FMT_OPTIMIZE_SIZE=1` with the existing `FMT_USE_LOCALE=0` setting. This selects smaller formatting routines while retaining the format features used by the firmware. The image sizes above are for the combined changes; there was no separate size measurement for `fmt`. | [Build flags](../../main/CMakeLists.txt) |

## What changed only on TinyS3

The [TinyS3 profile](../../sdkconfig.defaults.tinys3) uses ESP-IDF's placement
rules to keep internal memory available for allocations that require it:

| Setting | What moves to PSRAM |
|---|---|
| `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y` | Eligible zero-initialized network and radio data selected by IDF's linker rules. |
| `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` | Eligible Wi-Fi and TCP/IP allocations prefer PSRAM. The driver uses static TX buffers under this configuration; DMA buffers still need internal memory. |
| `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` | mbedTLS heap allocations. |
| `CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y` | NimBLE host allocations. This mode requires working PSRAM; it is not a fallback for boards without it. |

The classic profile was built with `CONFIG_SPIRAM` disabled. None of its
savings depend on external memory.

## What was verified

The TinyS3 ran the same read-only BLE status poll before and after an app-only
OTA. Both polls returned `75:01:0B:00` from the registered lock without sending
a bolt command.

| TinyS3 heap metric after the poll | Before | After |
|---|---:|---:|
| Free internal RAM | 86,103 B | 136,823 B |
| Largest contiguous free internal block | 31,744 B | 63,488 B |
| Free PSRAM | 8,376,908 B | 8,324,004 B |
| Internal low-water mark since boot | 39,828 B | 92,452 B |

The largest internal allocation the board could satisfy doubled. Free PSRAM
fell by 52,904 B, so the 50,720 B gain is **internal headroom**, not a reduction
of that size in total memory use. The low-water marks cover different boot
durations; the post-poll free values are the comparable samples.

Two concurrent WebSocket clients received device info, metrics and pong
replies after OTA. The Ethernet and NFC preset endpoints returned the same
JSON as before. The classic firmware built and its filesystem image passed
offline verification; its runtime heap was not measured in this run.

For the original measurements, see the [build record](BUILD_RECORD.md#tinys3-psram-placement-and-shared-firmware-savings--2026-12-09).
To repeat the comparison, check the resolved defaults with
`scripts/check-sdkconfig-layers.sh build-tinys3 build-pico32`, then run
`scripts/request-eq3.sh --host <board-ip> poll` on a board with a registered
lock and read `memory` from `GET /eqiva/status`.
