#pragma once
#include "core/domain.h"

namespace browser {
// Services submit committed intents or non-mutating close requests. Implementations enqueue
// EngineEvent values for the owning sequence; they never mutate Domain directly.
class EngineAdapter {
 public:
  virtual ~EngineAdapter() = default;
  virtual void submit(const EngineRequest& request) = 0;
};
}  // namespace browser
