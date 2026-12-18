// Host tests for HttpAsyncRequest (L16): after httpd_req_async_handler_begin(),
// a failed async task launch must release the in-flight guard, destroy the
// task parameters, send the error on the async request copy and complete that
// copy exactly once (never the original request).

#include "HttpAsyncRequest.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(x) do { \
  ++g_checks; \
  if (!(x)) { \
    ++g_failures; \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
  } \
} while (0)

struct FakeRequest {
  int id = 0;
};

struct FakeParams {
  FakeRequest *req = nullptr;
  int *deleted = nullptr;
  ~FakeParams() { ++*deleted; }
};

void testFailLaunchOwnsAsyncCopy() {
  FakeRequest original{1};
  FakeRequest copy{2};
  int deleted = 0;
  int guardReleases = 0;
  int sends = 0;
  int completes = 0;
  std::vector<std::string> events;

  FakeParams *params = new FakeParams{&copy, &deleted};
  const int result = httpasync::failLaunch(
      &copy, params,
      [&]() {
        ++guardReleases;
        events.push_back("guard");
      },
      [&](FakeRequest *req) {
        ++sends;
        CHECK(req == &copy);
        CHECK(req != &original);
        CHECK(deleted == 1);  // params are gone before the response is sent
        events.push_back("send");
        return -7;
      },
      [&](FakeRequest *req) {
        ++completes;
        CHECK(req == &copy);
        CHECK(req != &original);
        CHECK(sends == 1);  // response went out before complete
        events.push_back("complete");
      });

  CHECK(result == -7);
  CHECK(guardReleases == 1);
  CHECK(deleted == 1);
  CHECK(sends == 1);
  CHECK(completes == 1);
  CHECK((events == std::vector<std::string>{"guard", "send", "complete"}));
}

void testFailLaunchCompletesWhenSendFails() {
  FakeRequest copy{2};
  int deleted = 0;
  int guardReleases = 0;
  int completes = 0;
  std::vector<std::string> events;

  FakeParams *params = new FakeParams{&copy, &deleted};
  const int result = httpasync::failLaunch(
      &copy, params,
      [&]() {
        ++guardReleases;
        events.push_back("guard");
      },
      [&](FakeRequest *req) {
        CHECK(req == &copy);
        events.push_back("send");
        return -1;
      },
      [&](FakeRequest *req) {
        ++completes;
        CHECK(req == &copy);
        events.push_back("complete");
      });

  CHECK(result == -1);
  CHECK(guardReleases == 1);
  CHECK(deleted == 1);
  CHECK(completes == 1);
  CHECK((events == std::vector<std::string>{"guard", "send", "complete"}));
}

void testVoidSendStillCompletesOnce() {
  FakeRequest copy{3};
  int sends = 0;
  int completes = 0;
  std::vector<std::string> events;

  httpasync::sendErrorAndComplete(
      &copy,
      [&](FakeRequest *req) {
        CHECK(req == &copy);
        ++sends;
        events.push_back("send");
      },
      [&](FakeRequest *req) {
        CHECK(req == &copy);
        ++completes;
        CHECK(sends == 1);
        events.push_back("complete");
      });

  CHECK(sends == 1);
  CHECK(completes == 1);
  CHECK((events == std::vector<std::string>{"send", "complete"}));
}

}  // namespace

int main() {
  testFailLaunchOwnsAsyncCopy();
  testFailLaunchCompletesWhenSendFails();
  testVoidSendStillCompletesOnce();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
