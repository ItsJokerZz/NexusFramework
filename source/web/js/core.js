(function () {
  'use strict';

  var NX = (window.NX = window.NX || {});

  var DEFAULTS = {
    tempUnit: 'C',
    pollMs: 3000,
    theme: 'dark',
    accent: '#4f7cff',
    rainbow: false,
    private: false
  };

  NX.API_PORT = 2567;
  NX.KLOG_PORT = 7001;

  NX.settings = {
    get: function (key) {
      try {
        var raw = localStorage.getItem('nx.' + key);
        return raw === null ? DEFAULTS[key] : JSON.parse(raw);
      } catch (e) {
        return DEFAULTS[key];
      }
    },
    set: function (key, value) {
      try {
        localStorage.setItem('nx.' + key, JSON.stringify(value));
      } catch (e) { }
      NX.emit('settings', { key: key, value: value });
    }
  };

  var listeners = {};

  NX.on = function (name, fn) {
    (listeners[name] = listeners[name] || []).push(fn);
    return function () {
      listeners[name] = (listeners[name] || []).filter(function (f) { return f !== fn; });
    };
  };

  NX.emit = function (name, data) {
    (listeners[name] || []).slice().forEach(function (fn) {
      try { fn(data); } catch (e) { console.error(e); }
    });
  };

  NX.host = function () {
    return location.hostname;
  };

  NX.apiBase = function () {
    return 'http://' + location.hostname + ':' + NX.API_PORT;
  };

  function ApiError(code, message, detail, command) {
    this.name = 'ApiError';
    this.code = code;
    this.message = message || 'Request failed';
    this.detail = detail || '';
    this.command = command;
  }
  ApiError.prototype = Object.create(Error.prototype);
  NX.ApiError = ApiError;

  NX.ERR = {
    UNKNOWN: 0, NOT_CONNECTED: 1, INVALID_CMD: 2, INVALID_ARGS: 3, NO_OPEN_APP: 4,
    PS4_ONLY: 5, PS5_ONLY: 6, TARGET_BUSY: 7, NOT_ATTACHED: 8, NOT_STOPPED: 9,
    NOT_FOUND: 10, LIMIT_REACHED: 11, OPERATION_FAILED: 12
  };

  function query(params) {
    if (!params) return '';
    var parts = [];
    Object.keys(params).forEach(function (k) {
      var v = params[k];
      if (v === undefined || v === null || v === '') return;
      if (v === true) v = 1;
      if (v === false) v = 0;
      parts.push(encodeURIComponent(k) + '=' + encodeURIComponent(v));
    });
    return parts.length ? '?' + parts.join('&') : '';
  }

  function withTimeout(promise, ms, command) {
    return new Promise(function (resolve, reject) {
      var timer = setTimeout(function () {
        reject(new ApiError(-1, 'The console did not answer in time', '', command));
      }, ms);
      promise.then(function (v) { clearTimeout(timer); resolve(v); },
        function (e) { clearTimeout(timer); reject(e); });
    });
  }

  NX.api = function (command, params, opts) {
    opts = opts || {};
    var base = NX.apiBase();

    var init = { method: 'GET', mode: 'cors', cache: 'no-store' };
    var url = base + '/' + command + query(params);

    if (opts.file) {
      init.method = 'POST';
      init.headers = { 'Content-Type': 'application/octet-stream' };
      init.body = opts.file;
    } else if (opts.body) {
      init.method = 'POST';
      init.headers = { 'Content-Type': 'application/json' };
      init.body = JSON.stringify(opts.body);
    }

    var request = fetch(url, init).then(function (res) {
      var type = res.headers.get('Content-Type') || '';

      if (opts.raw && type.indexOf('application/json') === -1)
        return res.arrayBuffer();

      return res.json().then(function (json) {
        var r = json && json.RESPONSE;

        if (r && typeof r === 'object' && r.ERROR !== undefined)
          throw new ApiError(r.ERROR, r.MESSAGE, r.DETAIL, command);

        return r;
      });
    }, function () {
      throw new ApiError(-3, 'Cannot reach the console', base, command);
    });

    return withTimeout(request, opts.timeout || 15000, command);
  };

  NX.uploadPath = function (folder, name) {
    return '/data/NexusFramework/' + folder + '/' + String(name).replace(/[^A-Za-z0-9._-]/g, '_');
  };

  NX.upload = function (file, path) {
    if (file.size > 64 * 1024 * 1024)
      return Promise.reject(new ApiError(-4, file.name + ' is over the 64MB upload limit'));
    return NX.api('upload_file', { path: path }, { file: file, timeout: 120000 });
  };

  NX.apiUrl = function (command, params) {
    return NX.apiBase() + '/' + command + query(params);
  };

  NX.download = function (command, params) {
    var a = document.createElement('a');
    a.href = NX.apiUrl(command, params);
    a.rel = 'noopener';
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
  };

  NX.text = function (buf) {
    var bytes = new Uint8Array(buf);
    if (window.TextDecoder) return new TextDecoder('utf-8').decode(bytes);
    var s = '';
    for (var i = 0; i < bytes.length; i++) s += String.fromCharCode(bytes[i]);
    return s;
  };

  NX.saveText = function (name, text) {
    var url = URL.createObjectURL(new Blob([text], { type: 'text/plain' }));
    var a = document.createElement('a');
    a.href = url;
    a.download = name;
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
    setTimeout(function () { URL.revokeObjectURL(url); }, 10000);
  };

  NX.PAYLOAD_LOG = '/data/NexusFramework/log.txt';

  NX.canDownload = function () {
    return navigator.userAgent.indexOf('PlayStation') === -1;
  };

  NX.isMissingCommand = function (err) {
    return err && err.code === NX.ERR.INVALID_CMD;
  };

  NX.h = function (tag, attrs) {
    var parts = tag.split(/(?=[.#])/);
    var el = document.createElement(parts[0] || 'div');

    for (var i = 1; i < parts.length; i++) {
      if (parts[i][0] === '.') el.classList.add(parts[i].slice(1));
      else if (parts[i][0] === '#') el.id = parts[i].slice(1);
    }

    var start = 1;

    if (attrs && typeof attrs === 'object' && !(attrs instanceof Node) && !Array.isArray(attrs)) {
      start = 2;
      Object.keys(attrs).forEach(function (k) {
        var v = attrs[k];
        if (v === undefined || v === null || v === false) return;
        if (k.indexOf('on') === 0 && typeof v === 'function') el.addEventListener(k.slice(2), v);
        else if (k === 'style' && typeof v === 'object') Object.keys(v).forEach(function (s) { el.style[s] = v[s]; });
        else if (k === 'class') String(v).split(' ').forEach(function (c) { if (c) el.classList.add(c); });
        else if (k === 'html') el.innerHTML = v;
        else if (k in el && k !== 'list' && k !== 'type') el[k] = v;
        else el.setAttribute(k, v === true ? '' : v);
      });
    }

    for (var j = start; j < arguments.length; j++) append(el, arguments[j]);
    return el;
  };

  function append(el, child) {
    if (child === null || child === undefined || child === false) return;
    if (Array.isArray(child)) return child.forEach(function (c) { append(el, c); });
    el.appendChild(child instanceof Node ? child : document.createTextNode(String(child)));
  }

  NX.clear = function (el) {
    while (el.firstChild) el.removeChild(el.firstChild);
    return el;
  };

  NX.$ = function (sel, root) { return (root || document).querySelector(sel); };

  NX.fmt = {
    bytes: function (n) {
      n = Number(n) || 0;
      var units = ['B', 'KB', 'MB', 'GB', 'TB'];
      var i = 0;
      while (n >= 1024 && i < units.length - 1) { n /= 1024; i++; }
      return (i === 0 ? n : n.toFixed(n < 10 ? 2 : 1)) + ' ' + units[i];
    },
    hex: function (n, pad) {
      var s = (typeof n === 'string' ? n.replace(/^0x/i, '') : Number(n).toString(16)).toUpperCase();
      while (pad && s.length < pad) s = '0' + s;
      return '0x' + s;
    },
    num: function (n) {
      return Number(n || 0).toLocaleString();
    },
    duration: function (us) {
      var s = Math.floor((Number(us) || 0) / 1e6);
      if (s < 60) return s + 's';
      var m = Math.floor(s / 60);
      if (m < 60) return m + 'm ' + (s % 60) + 's';
      var h = Math.floor(m / 60);
      return h + 'h ' + (m % 60) + 'm';
    },
    temp: function (c) {
      if (c === undefined || c === null || c === '') return '--';
      c = Number(c);
      return NX.settings.get('tempUnit') === 'F' ? Math.round(c * 9 / 5 + 32) + '°F' : c + '°C';
    },
    prot: function (p) {
      p = Number(p) || 0;
      return (p & 1 ? 'r' : '-') + (p & 2 ? 'w' : '-') + (p & 4 ? 'x' : '-');
    }
  };

  NX.platformOf = function (model) {
    model = String(model || '').toUpperCase();
    if (model.indexOf('CFI') === 0 || model.indexOf('DFI') === 0) return 'PS5';
    if (model.indexOf('CUH') === 0 || model.indexOf('DUH') === 0) return 'PS4';
    var ua = navigator.userAgent;
    if (ua.indexOf('PlayStation 5') !== -1) return 'PS5';
    if (ua.indexOf('PlayStation 4') !== -1) return 'PS4';
    return '';
  };

  var ICONS = {
    menu: '<path d="M4 7h16M4 12h16M4 17h16"/>',
    dashboard: '<rect x="3" y="3" width="7" height="9" rx="1.5"/><rect x="14" y="3" width="7" height="5" rx="1.5"/><rect x="14" y="12" width="7" height="9" rx="1.5"/><rect x="3" y="16" width="7" height="5" rx="1.5"/>',
    apps: '<rect x="3" y="3" width="7" height="7" rx="2"/><rect x="14" y="3" width="7" height="7" rx="2"/><rect x="3" y="14" width="7" height="7" rx="2"/><rect x="14" y="14" width="7" height="7" rx="2"/>',
    process: '<rect x="4" y="4" width="16" height="16" rx="2"/><path d="M9 9h6v6H9z"/><path d="M9 2v2M15 2v2M9 20v2M15 20v2M2 9h2M2 15h2M20 9h2M20 15h2"/>',
    memory: '<path d="M6 19V5a2 2 0 012-2h8a2 2 0 012 2v14"/><path d="M4 19h16v2H4z"/><path d="M9 7h6M9 11h6M9 15h3"/>',
    log: '<path d="M4 17l6-5-6-5"/><path d="M12 19h8"/>',
    settings: '<circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.7 1.7 0 00.3 1.8l.1.1a2 2 0 11-2.8 2.8l-.1-.1a1.7 1.7 0 00-1.8-.3 1.7 1.7 0 00-1 1.5V21a2 2 0 11-4 0v-.1a1.7 1.7 0 00-1.1-1.5 1.7 1.7 0 00-1.8.3l-.1.1a2 2 0 11-2.8-2.8l.1-.1a1.7 1.7 0 00.3-1.8 1.7 1.7 0 00-1.5-1H3a2 2 0 110-4h.1a1.7 1.7 0 001.5-1.1 1.7 1.7 0 00-.3-1.8l-.1-.1a2 2 0 112.8-2.8l.1.1a1.7 1.7 0 001.8.3H9a1.7 1.7 0 001-1.5V3a2 2 0 114 0v.1a1.7 1.7 0 001 1.5 1.7 1.7 0 001.8-.3l.1-.1a2 2 0 112.8 2.8l-.1.1a1.7 1.7 0 00-.3 1.8V9a1.7 1.7 0 001.5 1H21a2 2 0 110 4h-.1a1.7 1.7 0 00-1.5 1z"/>',
    temp: '<path d="M14 14.8V5a2 2 0 10-4 0v9.8a4 4 0 104 0z"/>',
    cpu: '<rect x="5" y="5" width="14" height="14" rx="2"/><path d="M9 1v3M15 1v3M9 20v3M15 20v3M20 9h3M20 14h3M1 9h3M1 14h3"/>',
    disk: '<ellipse cx="12" cy="5" rx="8" ry="3"/><path d="M4 5v14c0 1.7 3.6 3 8 3s8-1.3 8-3V5"/><path d="M4 12c0 1.7 3.6 3 8 3s8-1.3 8-3"/>',
    ram: '<rect x="2" y="7" width="20" height="10" rx="2"/><path d="M6 11v2M10 11v2M14 11v2M18 11v2"/>',
    gamepad: '<path d="M6 11h4M8 9v4"/><circle cx="15" cy="12" r="1"/><circle cx="18" cy="10" r="1"/><path d="M17.3 5H6.7a4 4 0 00-3.9 3.2L1.6 14a3 3 0 005.3 2.4L8.5 15h7l1.6 1.4a3 3 0 005.3-2.4l-1.2-5.8A4 4 0 0017.3 5z"/>',
    power: '<path d="M18.4 6.6a9 9 0 11-12.8 0"/><path d="M12 2v10"/>',
    bell: '<path d="M18 8a6 6 0 10-12 0c0 7-3 9-3 9h18s-3-2-3-9"/><path d="M13.7 21a2 2 0 01-3.4 0"/>',
    play: '<path d="M6 4l14 8-14 8z"/>',
    stop: '<rect x="5" y="5" width="14" height="14" rx="2"/>',
    pause: '<rect x="6" y="4" width="4" height="16" rx="1"/><rect x="14" y="4" width="4" height="16" rx="1"/>',
    x: '<path d="M18 6L6 18M6 6l12 12"/>',
    refresh: '<path d="M21 12a9 9 0 11-3-6.7L21 8"/><path d="M21 3v5h-5"/>',
    search: '<circle cx="11" cy="11" r="7"/><path d="M21 21l-4.3-4.3"/>',
    link: '<path d="M10 13a5 5 0 007.5.5l3-3a5 5 0 00-7-7l-1.7 1.7"/><path d="M14 11a5 5 0 00-7.5-.5l-3 3a5 5 0 007 7l1.7-1.7"/>',
    alert: '<path d="M10.3 3.9L1.8 18a2 2 0 001.7 3h17a2 2 0 001.7-3L13.7 3.9a2 2 0 00-3.4 0z"/><path d="M12 9v4M12 17h.01"/>',
    info: '<circle cx="12" cy="12" r="10"/><path d="M12 16v-4M12 8h.01"/>',
    clock: '<circle cx="12" cy="12" r="10"/><path d="M12 6v6l4 2"/>',
    user: '<path d="M20 21v-2a4 4 0 00-4-4H8a4 4 0 00-4 4v2"/><circle cx="12" cy="7" r="4"/>',
    wifi: '<path d="M5 12.6a11 11 0 0114 0"/><path d="M8.5 16.1a6 6 0 017 0"/><path d="M2 8.8a16 16 0 0120 0"/><path d="M12 20h.01"/>',
    fan: '<circle cx="12" cy="12" r="2"/><path d="M12 10c0-4 1-7 4-7 2 0 3 2 2 4-1 1.5-3 2.5-6 3zM14 12c4 0 7 1 7 4 0 2-2 3-4 2-1.5-1-2.5-3-3-6zM12 14c0 4-1 7-4 7-2 0-3-2-2-4 1-1.5 3-2.5 6-3zM10 12c-4 0-7-1-7-4 0-2 2-3 4-2 1.5 1 2.5 3 3 6z"/>',
    send: '<path d="M22 2L11 13"/><path d="M22 2l-7 20-4-9-9-4z"/>',
    trash: '<path d="M3 6h18"/><path d="M8 6V4a2 2 0 012-2h4a2 2 0 012 2v2M19 6l-1 14a2 2 0 01-2 2H8a2 2 0 01-2-2L5 6"/>',
    layers: '<path d="M12 2l10 5-10 5L2 7z"/><path d="M2 17l10 5 10-5M2 12l10 5 10-5"/>',
    thread: '<path d="M4 6h16M4 12h10M4 18h13"/>',
    chip: '<rect x="7" y="7" width="10" height="10" rx="1"/><path d="M4 9h3M4 15h3M17 9h3M17 15h3M9 4v3M15 4v3M9 17v3M15 17v3"/>',
    bug: '<rect x="8" y="6" width="8" height="14" rx="4"/><path d="M19 7l-3 2M5 7l3 2M19 19l-3-2M5 19l3-2M20 13h-4M4 13h4M12 6V3M9 3h6"/>',
    eye: '<path d="M1 12s4-7 11-7 11 7 11 7-4 7-11 7S1 12 1 12z"/><circle cx="12" cy="12" r="3"/>',
    hidden: '<path d="M9.9 5.2A11 11 0 0112 5c7 0 11 7 11 7a18 18 0 01-2.6 3.3M6.6 6.6A18 18 0 001 12s4 7 11 7a11 11 0 005.4-1.4"/><path d="M9.9 9.9a3 3 0 004.2 4.2"/><path d="M2 2l20 20"/>',
    check: '<path d="M5 12.5l4.5 4.5L19 7.5"/>',
    plus: '<path d="M12 5v14M5 12h14"/>',
    step: '<path d="M5 4v16"/><path d="M9 12h11"/><path d="M16 8l4 4-4 4"/>',
    code: '<path d="M16 18l6-6-6-6"/><path d="M8 6l-6 6 6 6"/>',
    shield: '<path d="M12 22s8-4 8-10V5l-8-3-8 3v7c0 6 8 10 8 10z"/>',
    lock: '<rect x="4" y="11" width="16" height="10" rx="2"/><path d="M8 11V7a4 4 0 018 0v4"/>',
    snow: '<path d="M12 2v20M4.9 4.9l14.2 14.2M2 12h20M4.9 19.1L19.1 4.9"/>',
    target: '<circle cx="12" cy="12" r="10"/><circle cx="12" cy="12" r="6"/><circle cx="12" cy="12" r="2"/>',
    upload: '<path d="M21 15v4a2 2 0 01-2 2H5a2 2 0 01-2-2v-4"/><path d="M17 8l-5-5-5 5"/><path d="M12 3v12"/>',
    copy: '<rect x="9" y="9" width="12" height="12" rx="2"/><path d="M5 15H4a1 1 0 01-1-1V4a1 1 0 011-1h10a1 1 0 011 1v1"/>',
    folder: '<path d="M3 7a2 2 0 012-2h4l2 2h8a2 2 0 012 2v8a2 2 0 01-2 2H5a2 2 0 01-2-2z"/>',
    file: '<path d="M14 3H7a2 2 0 00-2 2v14a2 2 0 002 2h10a2 2 0 002-2V8z"/><path d="M14 3v5h5"/>',
    download: '<path d="M21 15v4a2 2 0 01-2 2H5a2 2 0 01-2-2v-4"/><path d="M7 10l5 5 5-5"/><path d="M12 15V3"/>',
    edit: '<path d="M12 20h9"/><path d="M16.5 3.5a2.1 2.1 0 013 3L7 19l-4 1 1-4z"/>',
    up: '<path d="M12 19V5"/><path d="M5 12l7-7 7 7"/>',
    prev: '<path d="M15 18l-6-6 6-6"/>',
    next: '<path d="M9 18l6-6-6-6"/>'
  };

  NX.icon = function (name, cls) {
    var span = document.createElement('span');
    span.innerHTML = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"' +
      (cls ? ' class="' + cls + '"' : '') + '>' + (ICONS[name] || ICONS.info) + '</svg>';
    return span.firstChild;
  };

  NX.pages = [];

  NX.page = function (def) {
    NX.pages.push(def);
  };
})();
