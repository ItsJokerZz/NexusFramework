(function () {
  'use strict';

  var NX = window.NX;
  var root = document.documentElement;
  var rainbow = null;

  var SECOND_HUE = 32;
  var RAINBOW_STEP = 4;
  var RAINBOW_MS = 200;

  function toRgb(hex) {
    var n = parseInt(String(hex).replace('#', ''), 16) || 0;
    return [n >> 16 & 255, n >> 8 & 255, n & 255];
  }

  function toHsl(rgb) {
    var r = rgb[0] / 255, g = rgb[1] / 255, b = rgb[2] / 255;
    var max = Math.max(r, g, b), min = Math.min(r, g, b), range = max - min;
    var light = (max + min) / 2;

    if (!range) return [0, 0, light];

    var hue = max === r ? (g - b) / range : max === g ? 2 + (b - r) / range : 4 + (r - g) / range;
    return [(hue * 60 + 360) % 360, range / (1 - Math.abs(2 * light - 1)), light];
  }

  function fromHsl(hue, saturation, light) {
    var spread = saturation * Math.min(light, 1 - light);
    return [0, 8, 4].map(function (n) {
      var k = (n + hue / 30) % 12;
      return Math.round(255 * (light - spread * Math.max(-1, Math.min(k - 3, 9 - k, 1))));
    });
  }

  function brightness(rgb) {
    var parts = rgb.map(function (v) {
      v /= 255;
      return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4);
    });
    return 0.2126 * parts[0] + 0.7152 * parts[1] + 0.0722 * parts[2];
  }

  function paint(rgb) {
    var hsl = toHsl(rgb);
    var second = fromHsl((hsl[0] + SECOND_HUE) % 360, hsl[1], hsl[2]);
    root.style.setProperty('--accent-rgb', rgb.join(', '));
    root.style.setProperty('--accent-2-rgb', second.join(', '));
    root.style.setProperty('--on-accent', brightness(rgb) > 0.36 ? '#0b0c0e' : '#fff');
  }

  function apply() {
    clearInterval(rainbow);
    root.setAttribute('data-theme', NX.settings.get('theme'));

    if (!NX.settings.get('rainbow')) {
      paint(toRgb(NX.settings.get('accent')));
      return;
    }

    var hue = toHsl(toRgb(NX.settings.get('accent')))[0];
    rainbow = setInterval(function () {
      hue = (hue + RAINBOW_STEP) % 360;
      paint(fromHsl(hue, 0.85, 0.6));
    }, RAINBOW_MS);
  }

  NX.ACCENTS = [['#4f7cff', 'Blue'], ['#8b5cff', 'Purple'], ['#ec4899', 'Pink'], ['#ef4444', 'Red'],
    ['#f97316', 'Orange'], ['#eab308', 'Yellow'], ['#22c55e', 'Green'], ['#14b8a6', 'Teal']];

  NX.on('settings', function (change) {
    if (['theme', 'accent', 'rainbow'].indexOf(change.key) !== -1) apply();
  });

  apply();
})();
