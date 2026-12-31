(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;

  var MASK = '••••••••';
  var SHORTEST_VALUE = 3;
  var ORDINARY = ['none', 'unknown', '--'];

  var PATTERNS = [
    '\\b(?!(?:0|10|127|169\\.254|192\\.168|172\\.(?:1[6-9]|2\\d|3[01])|255)\\.)\\d{1,3}(?:\\.\\d{1,3}){3}\\b',
    '\\b[0-9a-f]{2}(?:[:-][0-9a-f]{2}){5}\\b',
    '\\b[0-9a-f]{32}\\b',
    '[\\w.+-]+@[\\w-]+(?:\\.[\\w-]+)+'
  ];

  var known = [];
  var matcher = null;

  function learn(value) {
    value = String(value === undefined || value === null ? '' : value).trim();
    if (value.length < SHORTEST_VALUE || ORDINARY.indexOf(value.toLowerCase()) !== -1 || known.indexOf(value) !== -1) return;
    known.push(value);
    matcher = null;
  }

  function pattern() {
    if (!matcher) {
      var values = known.slice().sort(function (a, b) { return b.length - a.length; })
        .map(function (v) { return v.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'); });
      matcher = new RegExp(values.concat(PATTERNS).join('|'), 'gi');
    }
    matcher.lastIndex = 0;
    return matcher;
  }

  function hidden(text, mask) {
    return h('bdi.secret', h('bdi.secret-value', text), h('bdi.secret-mask', mask || MASK));
  }

  NX.isPrivate = function () {
    return !!NX.settings.get('private');
  };

  NX.learnSecrets = function (values) {
    values.forEach(learn);
  };

  NX.secret = function (text, mask) {
    if (text === undefined || text === null || text === '') return '';
    learn(text);
    return hidden(text, mask);
  };

  NX.conceal = function (text) {
    text = String(text);
    var out = [];
    var at = 0;

    text.replace(pattern(), function (match) {
      var start = arguments[arguments.length - 2];
      if (start > at) out.push(text.slice(at, start));
      out.push(hidden(match));
      at = start + match.length;
      return match;
    });

    if (at < text.length) out.push(text.slice(at));
    return out;
  };

  NX.redact = function (text) {
    return NX.isPrivate() ? String(text).replace(pattern(), MASK) : text;
  };

  function learnMore() {
    NX.api('get_net_info').then(function (n) {
      [n.SSID, n.MAC, n.BSSID].forEach(learn);
    }).catch(function () { });

    NX.api('get_sys_ids').then(function (i) {
      [i.PSID, i.IDPS].forEach(learn);
    }).catch(function () { });
  }

  function apply() {
    document.body.classList.toggle('private', NX.isPrivate());
    if (NX.isPrivate()) learnMore();
  }

  NX.on('settings', function (change) {
    if (change.key === 'private') apply();
  });

  apply();
})();
