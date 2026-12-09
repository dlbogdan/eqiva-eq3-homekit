# EQIVA HomeKit proxy

## Goal and scope

Give each EQIVA eQ-3 lock reliable remote lock and unlock in Apple Home over the existing Apple Home hub. The two user actions are standard bolt lock and unlock. The ESP32 owns the BLE session and reports the state it reads from the lock. The EQIVA iOS app remains independently paired and can connect directly between ESP32 sessions. The default installation is one USB-powered ESP32 inside per lock. An optional PN532 can sit in the door frame on a short shielded SPI cable. Optional MQTT publishes Home Assistant telemetry.

The first release is usable with the NFC reader unplugged and MQTT disabled.
EQ3 started from `rednblkx/HomeKey-ESP32` `v0.9` and reused its HomeKit,
optional NFC, web portal, configuration storage, and MQTT infrastructure.
See the [build record](docs/eqiva/BUILD_RECORD.md#project-origin-and-initial-build)
for the base commit and the [README](README.md#git-submodule-pins) for current
dependency pins.

## ESP32 choice and radio policy

**Use an ESP32-S3 with PSRAM for a new build.** The ESP32-S3-DevKitC-1-N16R8 is a concrete starting board with 16 MB flash and 8 MB PSRAM. That is useful for the portal, optional MQTT and firmware image space. A classic dual-core ESP32 is a valid prototype or deployment target if the chosen build fits and passes the same tests. Espressif documents the same coexistence ratings for the relevant BLE operations on both chips. There is no documented radio advantage for either in this workload. Actual behaviour depends on the board, antenna placement, firmware configuration and traffic. [S3 board guide](https://documentation.espressif.com/esp-dev-kits/en/latest/esp32s3/esp-dev-kits-en-master-esp32s3.pdf#page=9) · [ESP32 RF coexistence](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/coexist.html) · [ESP32-S3 RF coexistence](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/coexist.html)

| Wi-Fi mode | Original ESP32 and ESP32-S3 | Project decision |
| --- | --- | --- |
| Station connected to the home network | Both support stable BLE scanning and connected operation in Espressif's matrix | Keep Wi-Fi up through every status read and command. |
| Setup hotspot with a phone joining or connected | Both mark BLE scan and connection coexistence as supported with unstable performance | Collect the setup inputs on the hotspot, then close it before BLE registration. |
| Station scanning or reconnecting | Both support BLE coexistence, with a different RF time allocation than steady state | Avoid deliberate Wi-Fi scans during a BLE job. Defer background polls during Wi-Fi recovery. |

Both chips time-share a single 2.4 GHz radio. Verify `CONFIG_ESP_COEX_SW_COEXIST_ENABLE` in the resolved build. On dual-core targets, follow the version-matched SDK guidance for placing the Wi-Fi task on one core and the BLE controller and host on the other. Start with a single BLE host stack and one client connection. Use ESP-IDF NimBLE for a new BLE layer if the selected base has no BLE host. Start with bounded, target-filtered scan windows and tune them from measurements. Keep the BLE host running between jobs while releasing the GATT connection after each job. [ESP32 RF coexistence](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/coexist.html) · [ESP32-S3 RF coexistence](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/coexist.html)

Measure internal free heap, its low-water mark, largest free internal block and task stack headroom. Sample during BLE connect, Apple Home traffic, portal transfers and MQTT reconnects. PSRAM helps allocations that can live there. Radio, DMA and other internal-memory allocations still need internal headroom. [External RAM](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/external-ram.html) · [Heap diagnostics](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/heap_debug.html)

## Firmware boundaries

```mermaid
flowchart TD
    Home["Apple Home via HomeKit"] --> Controller["Lock controller"]
    NFC["Optional Home Key reader"] --> Controller
    Wizard["Setup wizard"] --> Controller
    Controller <-->|Commands and results| BLE["EQIVA BLE worker"]
    BLE <-->|Short GATT sessions| Lock["EQIVA lock"]
    Lock <-->|Direct BLE| App["EQIVA iOS app"]
    Controller --> MQTT["Optional MQTT telemetry"]
```

| Component | Responsibility |
| --- | --- |
| HomeKit adapter | Expose one standard lock accessory. Submit target changes without blocking the HomeKit callback. Publish verified current state through the existing HomeKit update mechanism. |
| Lock controller | Own the queue, command deadlines, polling schedule and state cache. Keep requested target, last observed state and freshness distinct. |
| EQIVA BLE worker | Own all BLE callbacks and the single connection. Implement identify, register, read status, lock and unlock with the existing EQIVA protocol. Report a result with its stage and error category. |
| Setup and storage | Collect Wi-Fi and Key Card inputs, resume setup across the network change, and store the device's registration separately from HomeKit pairing data. |
| Optional adapters | Route authenticated NFC taps to an explicit unlock request. Publish confirmed state and health to MQTT through the upstream publisher. |

Use the digaus ESPHome component as the ESP32 pairing and protocol reference. Cross-check the session lifecycle against upstream Keyble. Use the older ESP32 Keyble port as a reference for short sessions and result reporting. Check licenses before copying code. [digaus ESPHome EQIVA component](https://github.com/digaus/esphome-components-eqiva) · [Keyble](https://github.com/oyooyo/keyble/blob/master/keyble.js) · [ESP32 Keyble port](https://github.com/mccoy88f/esp32-keyble-ha)

## Phone setup flow

1. **Collect inputs.** Open a password-protected setup hotspot and start the existing captive portal. In one wizard, enter Wi-Fi details, name the door, then photograph the EQIVA Key Card, pick an image, or type or paste the long code. Ship the QR decoder as a local asset and decode the image on the phone. For plain HTTP use the photo picker with camera capture where supported. Provide the same page in Safari if the iOS captive window limits the picker. [Camera API requirements](https://developer.mozilla.org/en-US/docs/Web/API/MediaDevices/getUserMedia) · [File capture](https://developer.mozilla.org/en-US/docs/Web/HTML/Reference/Attributes/capture)
2. **Resolve the lock.** Parse the full QR payload into address, card key and serial. Verify the printed manual code format against the owner's cards. If the printed code contains only the card key, use BLE discovery and require confirmation of the correct lock before registration. One field should accept the supported printed forms. Validate before starting a BLE attempt. [Keyble parser and registration](https://github.com/oyooyo/keyble/blob/master/keyble.js)
3. **Switch to the LAN.** Join the requested Wi-Fi and validate association and IP assignment. If it fails, leave the wizard reachable to correct the credentials. If it succeeds, close the setup hotspot, retain the card data in RAM for the setup session, and resume the wizard on the LAN using the same UI and an expiring setup session. Show the local hostname and a usable fallback address before closing the hotspot where possible. Give clear instructions for rejoining home Wi-Fi and resuming in Safari. A lost browser connection can resume the same attempt. Keep secrets out of URLs and logs.
4. **Register and verify.** Prompt the owner to put the EQIVA in pairing mode on the resumed page. Register the ESP32 under its own name using a free slot, persist the returned credential as pending as soon as it is known, close the registration link, then verify it with a fresh status session. Activate on success. Clear the card secret when the session finishes or expires. Deduplicate repeated submissions. If registration may have succeeded before the reply was lost, surface that ambiguity and guide recovery without automatically consuming another slot. Surface wrong card, expired pairing mode, busy or unreachable lock, and no free slot as distinct outcomes where the protocol provides evidence. [Keyble registration workflow](https://github.com/oyooyo/keyble#keyble-registeruser)
5. **Add to Apple Home.** Show the existing HomeKit setup code for same-phone setup and a QR for a second screen. Close the setup session afterward. Use the existing physical setup entry point to reopen Wi-Fi or lock provisioning. Make Wi-Fi reconfiguration independent of EQIVA registration and HomeKit pairing. Keep durable lock credentials in encrypted storage. [HomeKey-ESP32 setup](https://rednblkx.github.io/HomeKey-ESP32/setup/) · [ESP-IDF secure storage](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/security/security.html)

## BLE runtime and state

One worker runs both polls and commands. Queue work from HomeKit and NFC without blocking their callbacks. Serialize jobs, coalesce duplicate requests, and let user commands take priority over background work. A user command may wait for the in-flight poll to finish and release its link. Give accepted commands a short expiry and surface a busy result when they cannot be serviced in time. Keep command work ephemeral across resets and outages.

For each normal session, locate the registered peer, connect, discover the required GATT service and characteristics, subscribe for replies, and initialise fresh EQIVA session state. Run one status read or explicit lock/unlock command and wait for the corresponding result. Close cleanly when possible and require a BLE disconnect event before treating the slot as free. Clean up on all terminal paths. Associate callbacks with their connection or session so a late reply cannot complete a later job. Cache discovery data only if tests show it is safe across reconnects and lock firmware versions. The existing protocol already has a close operation and GATT-based status notifications. [Keyble transport and session code](https://github.com/oyooyo/keyble/blob/master/keyble.js)

- **Command result.** Confirm the final state with EQIVA. A successful GATT write or a Wallet tap authentication confirms only that stage. After a timeout following a possible motor write, reconcile with a fresh status read before considering another write. Require fresh evidence before skipping a command as already in the requested state. There is no toggle path in the normal controller.
- **State mapping.** Map EQIVA locked and unlocked to the HomeKit current state. Keep motion internal until a terminal state arrives. Map explicit mechanical faults only when the lock provides evidence. Start as `Unknown` after restart and record the time of each successful observation. When polling is enabled, mark a previously observed state stale after two missed poll windows as an initial policy. After an ambiguous command failure, mark it unknown promptly and attempt reconciliation. Never treat a link failure as a jam.
- **Connection policy.** Default to connect-on-demand, including for polls. The EQIVA supports one concurrent BLE connection. A phone using the original app may temporarily hold it, so back off on background jobs and report a bounded failure on user commands. A diagnostic persistent mode can provide a controlled comparison with the old ESPHome build. [Keyble concurrency notes](https://github.com/oyooyo/keyble#troubleshooting-and-known-issues)
- **Poll policy.** Default to 300 seconds per lock. Make the interval configurable and support `0` for command-only updates. Refresh on boot and after actuation. Count the post-command status as a fresh observation when scheduling the next poll. Cap retry work and stagger the units. Five-minute polling can produce 288 background sessions per day per lock. It adds BLE work on the battery-powered lock. The effect on runtime is unmeasured, so compare representative idle and polling periods before shortening the interval, and use the lock's low-battery flag without inventing a percentage.
- **Disconnected state changes.** Existing sources show GATT change notifications while connected. Disconnected state broadcasts are unverified. Observe advertisements on both units while idle and while pressing either lock button. If a repeatable motion-related change appears, use it only as a rate-limited trigger for a status read. Keep periodic reconciliation as the backstop. [Keyble status notification handling](https://github.com/oyooyo/keyble/blob/master/keyble.js)

## Optional features

- **NFC.** Reuse the proven reader and Home Key implementation. A valid tap submits the same explicit unlock intent as HomeKit. Make the reader optional at runtime and keep an absent or failed reader from delaying HomeKit startup. Validate the existing PN532 wiring with the actual shielded cable and frame before choosing the SPI clock and mounting position. [Supported reader hardware](https://rednblkx.github.io/HomeKey-ESP32/v0.9/prerequisites/)
- **Home Assistant MQTT.** Reuse the built-in MQTT publisher after the HomeKit/BLE path is stable. Publish availability, confirmed lock state, freshness and the low-battery flag. Leave MQTT disabled by default and enable it when the internal heap and reconnect tests pass. Keep firmware operation independent of broker availability. Use HomeKit as the command interface for the first release. [HomeKey-ESP32 MQTT configuration](https://rednblkx.github.io/HomeKey-ESP32/configuration/)

## Implementation order and acceptance

| Milestone | Work and exit condition |
| --- | --- |
| **1. Pairing and reconnect bench** | Add stage timings and error codes before tuning. On one lock, prove Key Card registration, persistence across a reboot, status reads and lock/unlock over fresh sessions with Wi-Fi associated. Compare persistent mode, short sessions in station mode, and short sessions with Wi-Fi temporarily off on the bench. If only short sessions fail, inspect teardown, discovery, subscription readiness, session initialisation, and the gap before reconnect. If failures track Wi-Fi activity, inspect radio coex and RSSI before changing protocol logic. Keep NFC and MQTT disabled for this milestone. |
| **2. Native HomeKit** | Wire HomeKit events and current-state reporting. Lock and unlock from an iPhone on cellular through the existing Apple Home hub. Test two rapid commands, a command arriving during a poll, a vendor-app connection held open, and an ambiguous motor timeout. Verify HomeKit remains reachable throughout BLE work, that a released busy link recovers on the next attempt, and that accepted writes never publish a guessed current state. |
| **3. Browser onboarding and soak** | Run photo and manual-code onboarding end to end on the owner's iPhone. Verify recovery after a failed Wi-Fi join, a dropped wizard page, a pairing-mode timeout and a power interruption after registration. Confirm an already-paired EQIVA app still controls either lock while the ESP32 is off and between idle sessions. Run at least 100 short status sessions with timestamps, including a real five-minute soak on both locks. Check for leaked BLE links, declining internal heap, and physical-button changes reflected at the next successful poll. Treat observed battery life and advertisement behaviour as open until measured. |
| **4. Optional adapters** | Add the NFC configuration and enable MQTT telemetry separately. Repeat the remote HomeKit and memory checks with each option on and with the broker unreachable. |

Record board and firmware revisions, Wi-Fi/BLE RSSI where available, result counts, connect/discovery/response/disconnect timings, and internal heap metrics. Report median and p95 from accepted command to verified state. An ESP32 comparison is meaningful only with equivalent placement and radio conditions, the same protocol code, and comparable Wi-Fi traffic.
