#pragma once

namespace logging_control {

// Attach the WebSocket log sink once the board has enough default heap for its
// 3 KB consumer task and queue. The classic board with a registered lock keeps
// that memory for BLE/MQTT/HTTP instead; .90 (unregistered) and the S3 boards
// still get live logs.
void startWsLogSink() noexcept;

// Detach the async WebSocket log sink (its 3 KB consumer task and queue) while
// an OTA upload runs. Console logging remains active. Idempotent: returns true
// when the sink is already detached or was detached now.
bool suspendWsLogSink() noexcept;

// Re-attach the WebSocket log sink after a failed OTA upload. Idempotent:
// returns true when the sink is already attached or was re-attached now.
bool resumeWsLogSink() noexcept;

}  // namespace logging_control
