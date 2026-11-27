/* application/javascript —— 能执行就说明 JS 的 MIME 没有发错 */
(function () {
  "use strict";
  var el = document.getElementById("status");
  if (!el) return;

  var key = "minihttpd_visits";
  var n = 0;
  try {
    n = parseInt(window.localStorage.getItem(key) || "0", 10) + 1;
    window.localStorage.setItem(key, String(n));
  } catch (e) {
    n = 1;
  }

  function tick() {
    var d = new Date();
    el.textContent = "✓ JavaScript 已由 MiniHttpd 返回并成功执行 · 本地访问计数 " +
                     n + " · 当前时间 " + d.toLocaleString("zh-CN");
  }
  tick();
  window.setInterval(tick, 1000);
})();
