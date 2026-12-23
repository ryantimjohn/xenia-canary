/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <string>

#include "third_party/catch/include/catch.hpp"
#include "xenia/base/cvar.h"
#include "xenia/gpu/command_processor.h"

namespace xe {
namespace gpu {
namespace test {

TEST_CASE("A session value of the resolve watch fallback is never saved",
          "[gpu][readback]") {
  const cvar::IConfigVar* var =
      cvar::ConfigVars->at("readback_resolve_watch_fallback");
  const std::string saved =
      std::to_string(kReadbackResolveWatchFallbackDefault);
  // Fails if upstream changes the default, which is how the skeletal tracker
  // tells a value nobody chose from one somebody did.
  REQUIRE(GetReadbackResolveWatchFallback() ==
          kReadbackResolveWatchFallbackDefault);
  REQUIRE(var->config_value() == saved);

  SetReadbackResolveWatchFallbackForSession(1024);
  CHECK(GetReadbackResolveWatchFallback() == 1024);
  CHECK(var->config_value() == saved);

  SetReadbackResolveWatchFallbackForSession(
      kReadbackResolveWatchFallbackDefault);
  CHECK(GetReadbackResolveWatchFallback() ==
        kReadbackResolveWatchFallbackDefault);
  CHECK(var->config_value() == saved);
}

}  // namespace test
}  // namespace gpu
}  // namespace xe
