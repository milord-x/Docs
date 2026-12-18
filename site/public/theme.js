(function () {
  try {
    var r = document.documentElement, t = localStorage.getItem('docs-theme');
    if (t === 'light' || t === 'dark') r.dataset.theme = t;
    if (localStorage.getItem('docs-font') === 'pixel') r.dataset.font = 'pixel';
    var v = JSON.parse(localStorage.getItem('docs-lv') || '{}'), ok = { size: ['150', '200'], color: ['bw', 'wb', 'yb', 'cream'], space: ['1', '2'], motion: ['off'] }, on = false;
    for (var k in ok) if (ok[k].indexOf(v[k]) >= 0) { r.dataset['lv' + k.charAt(0).toUpperCase() + k.slice(1)] = v[k]; on = true; }
    if (on) r.dataset.lv = 'on';
  } catch (e) {}
})();
