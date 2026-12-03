#pragma once
// Copyright 2024 The Chromium Authors
// BSD terms: docs/governance/licenses/CHROMIUM-UI-LICENSE.txt.
// Chromium154 b859317: reload_chrome_refresh_old.icon / navigate_stop_chrome_refresh_old.icon.
// Filled 20DIP paths. SVG circular arcs converted to cubic segments (<=90 degrees).
// These helpers require the existing GDI+ drawing context.
namespace toolbar_icons {
inline void Reload(Gdiplus::GraphicsPath& p) {
  p.SetFillMode(Gdiplus::FillModeWinding);
  p.StartFigure();
  p.AddBezier(10.000000f, 16.000000f, 8.330000f, 16.000000f, 6.920000f, 15.420000f, 5.750000f,
              14.250000f);
  p.AddBezier(5.750000f, 14.250000f, 4.580000f, 13.080000f, 4.000000f, 11.670000f, 4.000000f,
              10.000000f);
  p.AddBezier(4.000000f, 10.000000f, 4.000000f, 8.330000f, 4.580000f, 6.920000f, 5.750000f,
              5.750000f);
  p.AddBezier(5.750000f, 5.750000f, 6.920000f, 4.580000f, 8.330000f, 4.000000f, 10.000000f,
              4.000000f);
  p.AddBezier(10.000000f, 4.000000f, 10.900000f, 4.000000f, 11.740000f, 4.190000f, 12.510000f,
              4.560000f);
  p.AddBezier(12.510000f, 4.560000f, 13.280000f, 4.940000f, 13.940000f, 5.440000f, 14.500000f,
              6.060000f);
  p.AddLine(14.500000f, 6.060000f, 14.500000f, 4.000000f);
  p.AddLine(14.500000f, 4.000000f, 16.000000f, 4.000000f);
  p.AddLine(16.000000f, 4.000000f, 16.000000f, 9.000000f);
  p.AddLine(16.000000f, 9.000000f, 11.000000f, 9.000000f);
  p.AddLine(11.000000f, 9.000000f, 11.000000f, 7.500000f);
  p.AddLine(11.000000f, 7.500000f, 13.730000f, 7.500000f);
  p.AddBezier(13.730000f, 7.500000f, 13.330979f, 6.891172f, 12.788387f, 6.389788f, 12.150000f,
              6.040000f);
  p.AddBezier(12.150000f, 6.040000f, 11.492331f, 5.676490f, 10.751382f, 5.490391f, 10.000000f,
              5.500000f);
  p.AddBezier(10.000000f, 5.500000f, 8.750000f, 5.500000f, 7.690000f, 5.940000f, 6.810000f,
              6.810000f);
  p.AddBezier(6.810000f, 6.810000f, 5.930000f, 7.680000f, 5.500000f, 8.750000f, 5.500000f,
              10.000000f);
  p.AddBezier(5.500000f, 10.000000f, 5.500000f, 11.250000f, 5.940000f, 12.310000f, 6.810000f,
              13.190000f);
  p.AddBezier(6.810000f, 13.190000f, 7.690000f, 14.060000f, 8.750000f, 14.500000f, 10.000000f,
              14.500000f);
  p.AddBezier(10.000000f, 14.500000f, 11.170000f, 14.500000f, 12.170000f, 14.110000f, 13.000000f,
              13.340000f);
  p.AddBezier(13.000000f, 13.340000f, 13.815393f, 12.604521f, 14.328572f, 11.592419f, 14.440000f,
              10.500000f);
  p.AddLine(14.440000f, 10.500000f, 15.980000f, 10.500000f);
  p.AddBezier(15.980000f, 10.500000f, 15.860000f, 12.060000f, 15.220000f, 13.360000f, 14.080000f,
              14.420000f);
  p.AddBezier(14.080000f, 14.420000f, 12.950000f, 15.470000f, 11.580000f, 16.000000f, 10.000000f,
              16.000000f);
  p.CloseFigure();
}
inline void Stop(Gdiplus::GraphicsPath& p) {
  p.SetFillMode(Gdiplus::FillModeWinding);
  p.StartFigure();
  p.AddLine(6.060000f, 15.000000f, 5.000000f, 13.940000f);
  p.AddLine(5.000000f, 13.940000f, 8.940000f, 10.000000f);
  p.AddLine(8.940000f, 10.000000f, 5.000000f, 6.060000f);
  p.AddLine(5.000000f, 6.060000f, 6.060000f, 5.000000f);
  p.AddLine(6.060000f, 5.000000f, 10.000000f, 8.940000f);
  p.AddLine(10.000000f, 8.940000f, 13.940000f, 5.000000f);
  p.AddLine(13.940000f, 5.000000f, 15.000000f, 6.060000f);
  p.AddLine(15.000000f, 6.060000f, 11.060000f, 10.000000f);
  p.AddLine(11.060000f, 10.000000f, 15.000000f, 13.940000f);
  p.AddLine(15.000000f, 13.940000f, 13.940000f, 15.000000f);
  p.AddLine(13.940000f, 15.000000f, 10.000000f, 11.060000f);
  p.CloseFigure();
}
// Chromium154 b859317 split_scene{,_left,_right}_old.icon, Copyright2025.
inline void SplitNone(Gdiplus::GraphicsPath& p) {
  p.SetFillMode(Gdiplus::FillModeWinding);
  p.StartFigure();
  p.AddBezier(5.0f, 20.0f, 4.45f, 20.0f, 3.98f, 19.8f, 3.59f, 19.41f);
  p.AddBezier(3.59f, 19.41f, 3.2f, 19.02f, 3.0f, 18.55f, 3.0f, 18.0f);
  p.AddLine(3.0f, 18.0f, 3.0f, 6.0f);
  p.AddBezier(3.0f, 6.0f, 3.0f, 5.45f, 3.2f, 4.98f, 3.59f, 4.59f);
  p.AddBezier(3.59f, 4.59f, 3.98f, 4.2f, 4.45f, 4.0f, 5.0f, 4.0f);
  p.AddLine(5.0f, 4.0f, 9.0f, 4.0f);
  p.AddLine(9.0f, 4.0f, 9.0f, 6.0f);
  p.AddLine(9.0f, 6.0f, 5.0f, 6.0f);
  p.AddLine(5.0f, 6.0f, 5.0f, 18.0f);
  p.AddLine(5.0f, 18.0f, 9.0f, 18.0f);
  p.AddLine(9.0f, 18.0f, 9.0f, 20.0f);
  p.AddLine(9.0f, 20.0f, 5.0f, 20.0f);
  p.CloseFigure();
  p.StartFigure();
  p.AddLine(11.0f, 22.0f, 11.0f, 2.0f);
  p.AddLine(11.0f, 2.0f, 13.0f, 2.0f);
  p.AddLine(13.0f, 2.0f, 13.0f, 4.0f);
  p.AddLine(13.0f, 4.0f, 19.0f, 4.0f);
  p.AddBezier(19.0f, 4.0f, 19.55f, 4.0f, 20.02f, 4.2f, 20.41f, 4.59f);
  p.AddBezier(20.41f, 4.59f, 20.8f, 4.98f, 21.0f, 5.45f, 21.0f, 6.0f);
  p.AddLine(21.0f, 6.0f, 21.0f, 18.0f);
  p.AddBezier(21.0f, 18.0f, 21.0f, 18.55f, 20.8f, 19.02f, 20.41f, 19.41f);
  p.AddBezier(20.41f, 19.41f, 20.02f, 19.8f, 19.55f, 20.0f, 19.0f, 20.0f);
  p.AddLine(19.0f, 20.0f, 13.0f, 20.0f);
  p.AddLine(13.0f, 20.0f, 13.0f, 22.0f);
  p.AddLine(13.0f, 22.0f, 11.0f, 22.0f);
  p.CloseFigure();
  p.StartFigure();
  p.AddLine(13.0f, 18.0f, 19.0f, 18.0f);
  p.AddLine(19.0f, 18.0f, 19.0f, 6.0f);
  p.AddLine(19.0f, 6.0f, 13.0f, 6.0f);
  p.AddLine(13.0f, 6.0f, 13.0f, 18.0f);
  p.CloseFigure();
  p.StartFigure();
  p.AddLine(5.0f, 18.0f, 5.0f, 6.0f);
  p.AddLine(5.0f, 6.0f, 5.0f, 18.0f);
  p.CloseFigure();
  p.StartFigure();
  p.AddLine(19.0f, 18.0f, 19.0f, 6.0f);
  p.AddLine(19.0f, 6.0f, 19.0f, 18.0f);
  p.CloseFigure();
  p.StartFigure();
  p.CloseFigure();
}
inline void SplitLeft(Gdiplus::GraphicsPath& p) {
  p.SetFillMode(Gdiplus::FillModeWinding);
  p.StartFigure();
  p.AddLine(15.0f, 20.0f, 15.0f, 18.0f);
  p.AddLine(15.0f, 18.0f, 19.0f, 18.0f);
  p.AddLine(19.0f, 18.0f, 19.0f, 6.0f);
  p.AddLine(19.0f, 6.0f, 15.0f, 6.0f);
  p.AddLine(15.0f, 6.0f, 15.0f, 4.0f);
  p.AddLine(15.0f, 4.0f, 19.0f, 4.0f);
  p.AddBezier(19.0f, 4.0f, 19.55f, 4.0f, 20.02f, 4.2f, 20.41f, 4.59f);
  p.AddBezier(20.41f, 4.59f, 20.8f, 4.98f, 21.0f, 5.45f, 21.0f, 6.0f);
  p.AddLine(21.0f, 6.0f, 21.0f, 18.0f);
  p.AddBezier(21.0f, 18.0f, 21.0f, 18.55f, 20.8f, 19.02f, 20.41f, 19.41f);
  p.AddBezier(20.41f, 19.41f, 20.02f, 19.8f, 19.55f, 20.0f, 19.0f, 20.0f);
  p.AddLine(19.0f, 20.0f, 15.0f, 20.0f);
  p.CloseFigure();
  p.StartFigure();
  p.AddLine(11.0f, 22.0f, 11.0f, 20.0f);
  p.AddLine(11.0f, 20.0f, 5.0f, 20.0f);
  p.AddBezier(5.0f, 20.0f, 4.45f, 20.0f, 3.98f, 19.8f, 3.59f, 19.41f);
  p.AddBezier(3.59f, 19.41f, 3.2f, 19.02f, 3.0f, 18.55f, 3.0f, 18.0f);
  p.AddLine(3.0f, 18.0f, 3.0f, 6.0f);
  p.AddBezier(3.0f, 6.0f, 3.0f, 5.45f, 3.2f, 4.98f, 3.59f, 4.59f);
  p.AddBezier(3.59f, 4.59f, 3.98f, 4.2f, 4.45f, 4.0f, 5.0f, 4.0f);
  p.AddLine(5.0f, 4.0f, 11.0f, 4.0f);
  p.AddLine(11.0f, 4.0f, 11.0f, 2.0f);
  p.AddLine(11.0f, 2.0f, 13.0f, 2.0f);
  p.AddLine(13.0f, 2.0f, 13.0f, 22.0f);
  p.AddLine(13.0f, 22.0f, 11.0f, 22.0f);
  p.CloseFigure();
  p.StartFigure();
  p.AddLine(19.0f, 6.0f, 19.0f, 18.0f);
  p.AddLine(19.0f, 18.0f, 19.0f, 6.0f);
  p.CloseFigure();
  p.StartFigure();
  p.CloseFigure();
}
inline void SplitRight(Gdiplus::GraphicsPath& p) {
  p.SetFillMode(Gdiplus::FillModeWinding);
  p.StartFigure();
  p.AddBezier(5.0f, 20.0f, 4.45f, 20.0f, 3.98f, 19.8f, 3.59f, 19.41f);
  p.AddBezier(3.59f, 19.41f, 3.2f, 19.02f, 3.0f, 18.55f, 3.0f, 18.0f);
  p.AddLine(3.0f, 18.0f, 3.0f, 6.0f);
  p.AddBezier(3.0f, 6.0f, 3.0f, 5.45f, 3.2f, 4.98f, 3.59f, 4.59f);
  p.AddBezier(3.59f, 4.59f, 3.98f, 4.2f, 4.45f, 4.0f, 5.0f, 4.0f);
  p.AddLine(5.0f, 4.0f, 9.0f, 4.0f);
  p.AddLine(9.0f, 4.0f, 9.0f, 6.0f);
  p.AddLine(9.0f, 6.0f, 5.0f, 6.0f);
  p.AddLine(5.0f, 6.0f, 5.0f, 18.0f);
  p.AddLine(5.0f, 18.0f, 9.0f, 18.0f);
  p.AddLine(9.0f, 18.0f, 9.0f, 20.0f);
  p.AddLine(9.0f, 20.0f, 5.0f, 20.0f);
  p.CloseFigure();
  p.StartFigure();
  p.AddLine(11.0f, 22.0f, 11.0f, 2.0f);
  p.AddLine(11.0f, 2.0f, 13.0f, 2.0f);
  p.AddLine(13.0f, 2.0f, 13.0f, 4.0f);
  p.AddLine(13.0f, 4.0f, 19.0f, 4.0f);
  p.AddBezier(19.0f, 4.0f, 19.55f, 4.0f, 20.02f, 4.2f, 20.41f, 4.59f);
  p.AddBezier(20.41f, 4.59f, 20.8f, 4.98f, 21.0f, 5.45f, 21.0f, 6.0f);
  p.AddLine(21.0f, 6.0f, 21.0f, 18.0f);
  p.AddBezier(21.0f, 18.0f, 21.0f, 18.55f, 20.8f, 19.02f, 20.41f, 19.41f);
  p.AddBezier(20.41f, 19.41f, 20.02f, 19.8f, 19.55f, 20.0f, 19.0f, 20.0f);
  p.AddLine(19.0f, 20.0f, 13.0f, 20.0f);
  p.AddLine(13.0f, 20.0f, 13.0f, 22.0f);
  p.AddLine(13.0f, 22.0f, 11.0f, 22.0f);
  p.CloseFigure();
  p.StartFigure();
  p.AddLine(5.0f, 18.0f, 5.0f, 6.0f);
  p.AddLine(5.0f, 6.0f, 5.0f, 18.0f);
  p.CloseFigure();
  p.StartFigure();
  p.CloseFigure();
}
}  // namespace toolbar_icons