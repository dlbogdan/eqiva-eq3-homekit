#pragma once

// Ownership helpers for ESP-IDF async HTTP requests, free of ESP-IDF types so
// the failure sequence is host-tested (test/host/src/async_http_request_test.cpp).
//
// Once httpd_req_async_handler_begin() succeeds, only the returned request copy
// may be used to send the response; the original request belongs to the httpd
// task. The copy must be sent on and completed exactly once, and the response
// must be sent before complete (complete frees the copy and releases the
// socket).

#include <type_traits>
#include <utility>

namespace httpasync {

template <typename Request, typename SendError, typename Complete>
auto sendErrorAndComplete(Request reqCopy, SendError &&sendError, Complete &&complete)
    -> decltype(std::forward<SendError>(sendError)(reqCopy)) {
  using Result = decltype(std::forward<SendError>(sendError)(reqCopy));
  if constexpr (std::is_void_v<Result>) {
    std::forward<SendError>(sendError)(reqCopy);
    std::forward<Complete>(complete)(reqCopy);
  } else {
    Result result = std::forward<SendError>(sendError)(reqCopy);
    std::forward<Complete>(complete)(reqCopy);
    return result;
  }
}

/**
 * @brief Unwind a failed async task launch after async_handler_begin().
 *
 * Releases the in-flight guard, destroys the task parameters, then sends the
 * error response on the async request copy and completes that copy exactly
 * once. The original request is never touched.
 */
template <typename Request, typename Params, typename ReleaseGuard, typename SendError,
          typename Complete>
auto failLaunch(Request reqCopy, Params *params, ReleaseGuard &&releaseGuard,
                SendError &&sendError, Complete &&complete) {
  std::forward<ReleaseGuard>(releaseGuard)();
  delete params;
  return sendErrorAndComplete(reqCopy, std::forward<SendError>(sendError),
                              std::forward<Complete>(complete));
}

}  // namespace httpasync
