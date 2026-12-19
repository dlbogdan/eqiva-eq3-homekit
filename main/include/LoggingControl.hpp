#pragma once

namespace logging_control {

// Detach the async WebSocket log sink (its 3 KB consumer task and queue) while
// an OTA upload runs. Console logging remains active. Idempotent: returns true
// when the sink is already detached or was detached now.
bool suspendWsLogSink() noexcept;

// Re-attach the WebSocket log sink after a failed OTA upload. Idempotent:
// returns true when the sink is already attached or was re-attached now.
bool resumeWsLogSink() noexcept;

}  // namespace logging_control
