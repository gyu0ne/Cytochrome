#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

// Chromium154 b859317 Tween/ThreePointCubicBezier control points; independently
// evaluated here. Copyright 2024,2026 The Chromium Authors. BSD license:
// docs/governance/licenses/CHROMIUM-UI-LICENSE.txt.
namespace shell_motion {
inline std::uint64_t now_ms() {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
}
constexpr int frame_delay_ms(std::uint64_t work_ms) {
  return work_ms >= 16 ? 1 : 16 - static_cast<int>(work_ms);
}
static_assert(frame_delay_ms(0) == 16 && frame_delay_ms(4) == 12 && frame_delay_ms(15) == 1 &&
              frame_delay_ms(16) == 1 && frame_delay_ms(~std::uint64_t{0}) == 1);
enum class Curve { Emphasized, Out, FastOutSlowIn, FastOutLinearIn };
constexpr double cubic(double t, double a, double b) {
  const double u = 1 - t;
  return 3 * u * u * t * a + 3 * u * t * t * b + t * t * t;
}
constexpr double bezier(double x, double x1, double y1, double x2, double y2) {
  double lo = 0, hi = 1;
  for (int i = 0; i < 20; ++i) {
    const double mid = (lo + hi) / 2;
    if (cubic(mid, x1, x2) < x)
      lo = mid;
    else
      hi = mid;
  }
  return cubic((lo + hi) / 2, y1, y2);
}
constexpr double ease(double t, Curve curve) {
  if (t <= 0 || t >= 1)
    return std::clamp(t, 0.0, 1.0);
  switch (curve) {
    case Curve::Emphasized:
      return t < 0.166666
                 ? 0.4 * bezier(t / 0.166666, 0.05 / 0.166666, 0, 0.133333 / 0.166666, 0.15)
                 : 0.4 + 0.6 * bezier((t - 0.166666) / (1 - 0.166666),
                                      (0.208333 - 0.166666) / (1 - 0.166666), 0.7,
                                      (0.25 - 0.166666) / (1 - 0.166666), 1);
    case Curve::Out:
      return 1 - (1 - t) * (1 - t);
    case Curve::FastOutSlowIn:
      return bezier(t, 0.4, 0, 0.2, 1);
    case Curve::FastOutLinearIn:
      return bezier(t, 0.4, 0, 1, 1);
  }
  return t;
}
struct Value {
  double from = 0, target = 0;
  std::uint64_t started = 0;
  int duration = 0;
  Curve curve = Curve::Out;
  constexpr bool moving(std::uint64_t now) const {
    return duration > 0 &&
           (now <= started || now - started < static_cast<std::uint64_t>(duration)) &&
           from != target;
  }
  constexpr double at(std::uint64_t now) const {
    return moving(now)
               ? from + (target - from) *
                            ease(static_cast<double>(now > started ? now - started : 0) / duration,
                                 curve)
               : target;
  }
  constexpr void finish(double value) {
    from = target = value;
    duration = 0;
  }
  constexpr void retarget(double value, int ms, Curve next, std::uint64_t now) {
    if (value == target)
      return;
    from = at(now);
    target = value;
    started = now;
    duration = ms;
    curve = next;
  }
};
static_assert([] {
  Value v;
  v.retarget(200, 200, Curve::Out, 100);
  const double middle = v.at(150);
  v.retarget(200, 200, Curve::Out, 150);
  if (v.started != 100 || middle <= 0 || middle >= 200)
    return false;
  v.retarget(0, 200, Curve::Emphasized, 150);
  if (v.at(149) != middle || v.at(150) != middle || v.at(350) != 0 || v.moving(350))
    return false;
  v.retarget(200, 0, Curve::Out, 360);
  if (v.at(360) != 200 || v.moving(360))
    return false;
  v.finish(48);
  return v.at(361) == 48 && !v.moving(361) && ease(0, Curve::Emphasized) == 0 &&
         ease(1, Curve::Emphasized) == 1 && ease(0.166666, Curve::Emphasized) > 0.399 &&
         ease(0.166666, Curve::Emphasized) < 0.401 && ease(0.5, Curve::FastOutSlowIn) > 0.5;
}());
}  // namespace shell_motion
