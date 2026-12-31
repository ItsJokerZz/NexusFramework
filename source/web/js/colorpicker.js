(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  function toHsv(hex) {
    var n = parseInt(hex.slice(1), 16) || 0;
    var r = (n >> 16 & 255) / 255, g = (n >> 8 & 255) / 255, b = (n & 255) / 255;
    var max = Math.max(r, g, b), range = max - Math.min(r, g, b);
    var hue = !range ? 0 : max === r ? (g - b) / range : max === g ? 2 + (b - r) / range : 4 + (r - g) / range;
    return { h: (hue * 60 + 360) % 360, s: max ? range / max : 0, v: max };
  }

  function toHex(color) {
    return '#' + [5, 3, 1].map(function (n) {
      var k = (n + color.h / 60) % 6;
      var part = Math.round(255 * color.v * (1 - color.s * Math.max(0, Math.min(k, 4 - k, 1))));
      return (part < 16 ? '0' : '') + part.toString(16);
    }).join('');
  }

  function parse(text) {
    var m = /^#?([0-9a-f]{3}|[0-9a-f]{6})$/i.exec(text.trim());
    if (!m) return null;
    var digits = m[1].length === 3 ? m[1].replace(/./g, '$&$&') : m[1];
    return '#' + digits.toLowerCase();
  }

  function clamp(n) {
    return Math.max(0, Math.min(1, n));
  }

  function draggable(el, onMove) {
    function move(e) {
      var point = e.touches ? e.touches[0] : e;
      var box = el.getBoundingClientRect();
      onMove(clamp((point.clientX - box.left) / box.width), clamp((point.clientY - box.top) / box.height));
      e.preventDefault();
    }

    function drag(start, moving, end) {
      el.addEventListener(start, function (e) {
        if (e.button) return;

        function stop() {
          document.removeEventListener(moving, move);
          document.removeEventListener(end, stop);
        }

        document.addEventListener(moving, move, { passive: false });
        document.addEventListener(end, stop);
        move(e);
      });
    }

    drag('mousedown', 'mousemove', 'mouseup');
    drag('touchstart', 'touchmove', 'touchend');
  }

  ui.colorPicker = function (value, onChange) {
    var color = toHsv(value);
    var knob = h('div.color-knob');
    var area = h('div.color-area', knob);
    var marker = h('div.color-knob');
    var strip = h('div.color-hue', { tabindex: '0', role: 'slider', 'aria-label': 'Hue', 'aria-valuemin': '0', 'aria-valuemax': '360' }, marker);
    var preview = h('span.color-preview');
    var hex = ui.input({ mono: true });
    hex.maxLength = 7;
    hex.setAttribute('aria-label', 'Hex colour');

    function draw(keepText) {
      var now = toHex(color);
      var pure = toHex({ h: color.h, s: 1, v: 1 });
      area.style.backgroundColor = pure;
      knob.style.left = color.s * 100 + '%';
      knob.style.top = (1 - color.v) * 100 + '%';
      knob.style.backgroundColor = now;
      marker.style.left = color.h / 360 * 100 + '%';
      marker.style.backgroundColor = pure;
      strip.setAttribute('aria-valuenow', String(Math.round(color.h)));
      preview.style.backgroundColor = now;
      if (!keepText) hex.value = now;
    }

    function change(keepText) {
      draw(keepText);
      onChange(toHex(color));
    }

    draggable(area, function (x, y) {
      color.s = x;
      color.v = 1 - y;
      change();
    });

    draggable(strip, function (x) {
      color.h = x * 359.9;
      change();
    });

    strip.addEventListener('keydown', function (e) {
      var step = e.keyCode === 37 ? -5 : e.keyCode === 39 ? 5 : 0;
      if (!step) return;
      e.preventDefault();
      color.h = (color.h + step + 360) % 360;
      change();
    });

    hex.addEventListener('input', function () {
      var typed = parse(hex.value);
      if (!typed) return;
      color = toHsv(typed);
      change(true);
    });
    hex.addEventListener('blur', function () { draw(); });

    var el = h('div.color-picker', area, strip, h('div.row', preview, hex));

    el.set = function (next) {
      if (next === toHex(color)) return;
      color = toHsv(next);
      draw();
    };

    draw();
    return el;
  };
})();
