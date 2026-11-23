# frontend_src —— 前端源码（拆分后的日常用法）

`frontend.html` 现在是**生成物**，不要直接改它。

    frontend_src/
      manifest.json         拼接顺序（顺序即最终文件顺序）
      css/main.css          全部样式
      html/00-head.html     文件头
      html/10-shell-top.html  侧栏 / 顶栏 / 锁定层
      html/pages/*.html     15 个页面，一页一个文件
      html/90-shell-bottom.html  强制改密弹窗 + <script> 开始
      js/NN-*.js            脚本模块（按功能分，顺序即 manifest 顺序，不要调换：它们共享同一个全局作用域）
      js/NN-xxx/01-*.js     较大的模块再分成子文件夹，每个子文件约 6–13 KB
      html/99-tail.html     </script></body></html>

日常：
1. 改 `frontend_src` 里对应的文件（例如报警页 `html/pages/alarm.html` + `js/20-alarms.js`；AI 工作室在 `js/12-ai-studio/`）。
2. `py -3.12 tools\build_frontend.py` 生成 frontend.html。
3. `BUILD.bat` 的打包前检查会确认两者一致，不一致就不让打包。

如果有人直接改了 frontend.html：`py -3.12 tools\split_frontend.py --force` 把改动拆回源码（以 frontend.html 为准）。

规则：新增 JS 文件要在 `manifest.json` 里登记位置；片段必须在"顶层"切开（每个 js 文件单独能通过 `node --check`）。

已知不能再细分的两个文件：`js/04-i18n-translations.js`（一个大的文案对象）和 `js/05-i18n-static-pairs/01-pairs-table.js`（一张大的配对表），它们本质是数据，切开会破坏语法。
