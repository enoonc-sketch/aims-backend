# ADR-010：分析仪表工具——已移出原版 AIMS 程序

- 状态：已作废（2026-11-20）
- 本文件原为「分析仪表工具」在原版 AIMS 程序（Python）内的实现设计。
  用户最终定：**工具单独做一个软件**——独立桌面程序，不做进原版
  AIMS 程序，不做 AIMS2 上，不要空间。
- 现行设计见独立工程：
  `workspace/analyser-tool/docs/adr/010-analytical-instrument-tool.md`
  （第四版，Go + Fyne 独立桌面软件）。
- 本文件只留这一则指向，不保留旧版设计内容，避免两处设计打架。
