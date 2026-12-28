(function () {
  var root = document.documentElement;
  var btns = document.querySelectorAll('[data-set-theme]');
  function apply(t) {
    root.setAttribute('data-theme', t);
    try { localStorage.setItem('kf_theme', t); } catch (_) {}
    btns.forEach(function (b) {
      b.classList.toggle('active', b.getAttribute('data-set-theme') === t);
    });
  }
  var saved = 'mecha';
  try { saved = localStorage.getItem('kf_theme') || 'mecha'; } catch (_) {}
  apply(saved);
  btns.forEach(function (b) {
    b.addEventListener('click', function () { apply(b.getAttribute('data-set-theme')); });
  });
})();
