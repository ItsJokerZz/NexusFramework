(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  var TWO32 = 4294967296;

  function hex2(b) {
    return (b < 16 ? '0' : '') + b.toString(16).toUpperCase();
  }

  function pad8(n) {
    return ('0000000' + n.toString(16).toUpperCase()).slice(-8);
  }

  var A = (NX.addr = {
    parse: function (text) {
      var s = String(text || '').trim().replace(/^0x/i, '');
      if (!/^[0-9a-f]{1,16}$/i.test(s)) return null;
      while (s.length < 16) s = '0' + s;
      return { hi: parseInt(s.slice(0, 8), 16), lo: parseInt(s.slice(8), 16) };
    },

    add: function (a, n) {
      var lo = a.lo + n;
      var carry = Math.floor(lo / TWO32);
      lo -= carry * TWO32;
      var hi = a.hi + carry;
      return hi < 0 || hi > 0xFFFFFFFF ? null : { hi: hi, lo: lo };
    },

    str: function (a) {
      return '0x' + (a.hi ? a.hi.toString(16).toUpperCase() + pad8(a.lo) : a.lo.toString(16).toUpperCase());
    },

    label: function (a, wide) {
      var s = pad8(a.hi) + pad8(a.lo);
      return wide ? s : s.slice(4);
    },

    fromBytes: function (b, i) {
      return {
        lo: (b[i] | (b[i + 1] << 8) | (b[i + 2] << 16)) + b[i + 3] * 16777216,
        hi: (b[i + 4] | (b[i + 5] << 8) | (b[i + 6] << 16)) + b[i + 7] * 16777216
      };
    }
  });

  var T = (NX.typed = {
    TYPES: [['u8', 'Byte'], ['i16', '2-byte int'], ['u16', '2-byte unsigned'], ['i32', '4-byte int'],
      ['u32', '4-byte unsigned'], ['i64', '8-byte int'], ['f32', 'Float'], ['f64', 'Double']],

    SIZE: { u8: 1, i16: 2, u16: 2, i32: 4, u32: 4, i64: 8, f32: 4, f64: 8 },

    decodeBytes: function (type, bytes) {
      var n = T.SIZE[type];
      if (!bytes || bytes.length < n) return '--';
      var buf = new ArrayBuffer(8);
      var u8 = new Uint8Array(buf);
      for (var i = 0; i < n; i++) u8[i] = bytes[i];
      var v = new DataView(buf);

      switch (type) {
        case 'u8': return String(v.getUint8(0));
        case 'i16': return String(v.getInt16(0, true));
        case 'u16': return String(v.getUint16(0, true));
        case 'i32': return String(v.getInt32(0, true));
        case 'u32': return String(v.getUint32(0, true));
        case 'f32': return String(Math.round(v.getFloat32(0, true) * 1e6) / 1e6);
        case 'f64': return String(v.getFloat64(0, true));
        case 'i64': {
          var lo = v.getUint32(0, true), hi = v.getInt32(4, true);
          var whole = hi * TWO32 + lo;
          return Math.abs(whole) <= 9007199254740991 ? String(whole) : '0x' + pad8(v.getUint32(4, true)) + pad8(lo);
        }
      }
      return '--';
    },

    decode: function (type, arrayBuffer) {
      return T.decodeBytes(type, new Uint8Array(arrayBuffer));
    },

    encode: function (type, text) {
      var s = String(text).trim();
      var n = Number(s);
      if (s === '' || isNaN(n)) return null;

      var buf = new ArrayBuffer(T.SIZE[type]);
      var v = new DataView(buf);

      switch (type) {
        case 'u8': v.setUint8(0, n); break;
        case 'i16': v.setInt16(0, n, true); break;
        case 'u16': v.setUint16(0, n, true); break;
        case 'i32': v.setInt32(0, n, true); break;
        case 'u32': v.setUint32(0, n, true); break;
        case 'f32': v.setFloat32(0, n, true); break;
        case 'f64': v.setFloat64(0, n, true); break;
        case 'i64':
          v.setUint32(0, n >>> 0, true);
          v.setInt32(4, Math.floor(n / TWO32), true);
          break;
      }

      return Array.prototype.slice.call(new Uint8Array(buf));
    },

    encodeHex: function (type, text) {
      var bytes = T.encode(type, text);
      return bytes ? bytes.map(hex2).join('') : null;
    }
  });

  NX.processBase = function (pid) {
    return NX.api('get_base_address', { pid: pid }).then(function (r) {
      return r && r.BASE ? { base: r.BASE, name: r.MODULE, end: r.END, size: r.SIZE } : null;
    }, function () { return null; });
  };

  NX.addressLabeler = function (pid, changed) {
    var regions = null;
    var regionsPid = null;
    var loading = false;

    function load(forPid) {
      loading = true;
      return Promise.all([
        NX.api('get_vm_maps', { pid: forPid, list: 1 }),
        NX.api('get_all_modules', { pid: forPid }).then(null, function () { return null; })
      ]).then(function (r) {
        var mods = (r[1] && r[1].LIST) || [];
        var main = mods.filter(function (m) { return m.HANDLE === 0; })[0];
        var starts = {};
        regions = ((r[0] && r[0].MAPS) || []).map(function (m) {
          var name = m.NAME === 'executable' && main ? main.NAME : m.NAME;
          var start = parseInt(m.START, 16);
          if (starts[name] === undefined || start < starts[name]) starts[name] = start;
          return { start: start, end: parseInt(m.END, 16), name: name };
        });
        regions.forEach(function (m) { m.base = starts[m.name]; });
        regionsPid = forPid;
      }, function () { regions = []; regionsPid = forPid; }).then(function () {
        loading = false;
        if (changed) changed();
      });
    }

    return {
      label: function (address) {
        var at = address;
        if (typeof at === 'string') at = parseInt(at, 16);
        else if (at && typeof at === 'object') {
          if (at.hi > 0x1FFFFF) return null;
          at = at.hi * 4294967296 + at.lo;
        }
        if (!at && at !== 0) return null;

        var current = pid();
        if (regionsPid !== current || !regions) {
          if (!loading) load(current);
          return null;
        }
        for (var i = 0; i < regions.length; i++) {
          var m = regions[i];
          if (at >= m.start && at < m.end) return (m.name || 'unnamed') + '+0x' + (at - m.base).toString(16).toUpperCase();
        }
        return 'not mapped';
      },
      reset: function () { regionsPid = null; }
    };
  };

  NX.processEditor = function (pid, opts) {
    opts = opts || {};

    var ed;
    var names = NX.addressLabeler(pid, function () { if (ed) ed.inspect(); });
    opts.label = names.label;

    opts.read = function (address, length) {
      return NX.api('read_memory', { pid: pid(), address: address, length: length, partial: 1 }, { raw: true });
    };
    opts.write = function (address, hex) {
      return NX.api('write_memory', null, { body: { pid: pid(), address: address, data: hex } });
    };
    ed = NX.hexEditor(opts);

    var go = ed.go;
    ed.go = function (address, keep) {
      names.reset();
      return go(address, keep);
    };

    return ed;
  };

  function parseBytes(text) {
    var t = String(text || '').trim();
    var quoted = /^"([\s\S]*)"$/.exec(t);
    if (quoted) {
      var out = [];
      for (var i = 0; i < quoted[1].length; i++) out.push(quoted[1].charCodeAt(i) & 0xFF);
      return out.length ? out : null;
    }
    var hx = ui.parseHex(t);
    if (!hx) return null;
    var bytes = [];
    for (var j = 0; j < hx.length; j += 2) bytes.push(parseInt(hx.substr(j, 2), 16));
    return bytes;
  }

  NX.hexEditor = function (opts) {
    var base = null;
    var length = 0;
    var data = null;
    var got = 0;
    var pending = {};
    var flash = {};
    var cursor = -1;
    var nibble = 0;
    var column = 'hex';
    var cols = 16;
    var history = [];
    var hexCells = [];
    var ascCells = [];
    var busy = false;
    var again = false;
    var stopLive = null;

    var saved = opts.key ? NX.settings.get('hex.' + opts.key) : null;

    var addr = ui.input({ mono: true, value: opts.address || saved || '', placeholder: '0x...' });
    var len = ui.select([[256, '256 B'], [512, '512 B'], [1024, '1 KB'], [4096, '4 KB']], 1024);
    var live = ui.check('Live', false);
    var grid = h('div.hexed', { tabindex: 0 }, h('span.muted', 'Enter an address and press Go.'));
    var status = h('span.small.muted');
    var pendingBadge = h('span');
    var inspect = h('div');
    var at = h('span.mono.small');
    var editBytes = ui.input({ mono: true, placeholder: '90 90  or  "text"' });
    var valType = ui.select(T.TYPES, 'i32');
    var valInput = ui.input({ mono: true, placeholder: 'Value' });

    function value(i) {
      if (pending[i] !== undefined) return pending[i];
      return data && i < got ? data[i] : -1;
    }

    function paint(i) {
      var hc = hexCells[i];
      var ac = ascCells[i];
      if (!hc) return;

      var v = value(i);
      var state = v < 0 ? ' miss' : pending[i] !== undefined ? ' pend' : flash[i] ? ' flash' : v === 0 ? ' zero' : '';
      var here = i === cursor;

      hc.className = 'hb' + state + (here ? (column === 'hex' ? ' cur' : ' cur2') : '');
      hc.textContent = v < 0 ? '??' : hex2(v);

      ac.className = 'ha' + state + (here ? (column === 'ascii' ? ' cur' : ' cur2') : '');
      ac.textContent = v < 0 ? ' ' : v >= 32 && v < 127 ? String.fromCharCode(v) : '.';
    }

    function fit() {
      var LETTER = 0.61;
      var LARGEST = 1.3;
      var SMALLEST = 0.82;
      var WIDTHS = { 8: opts.wide ? 53 : 49, 16: opts.wide ? 85 : 81, 32: opts.wide ? 149 : 145 };

      grid.style.fontSize = '';
      var style = window.getComputedStyle(grid);
      var size = parseFloat(style.fontSize) || 13;
      var room = grid.clientWidth - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight);
      if (!(room > 0)) return 16;

      var count = [32, 16, 8].filter(function (n) { return room >= WIDTHS[n] * size * LETTER * SMALLEST; })[0] || 8;
      grid.style.fontSize = Math.max(7, Math.min(size * LARGEST, room / (WIDTHS[count] * LETTER))) + 'px';
      return count;
    }

    function render() {
      cols = fit();
      var html = [];

      for (var row = 0; row < length; row += cols) {
        var a = A.add(base, row);
        var line = '<div class="hx-row"><span class="hx-addr">' + (a ? A.label(a, opts.wide) : '') + '</span><span class="hx-bytes">';
        for (var i = row; i < row + cols && i < length; i++) line += '<span class="hb" data-i="' + i + '"></span>';
        line += '</span><span class="hx-ascii">';
        for (i = row; i < row + cols && i < length; i++) line += '<span class="ha" data-i="' + i + '"></span>';
        html.push(line + '</span></div>');
      }

      grid.innerHTML = html.join('');
      hexCells = grid.querySelectorAll('.hb');
      ascCells = grid.querySelectorAll('.ha');
      for (var k = 0; k < length; k++) paint(k);
    }

    function updateStatus(extra) {
      var n = Object.keys(pending).length;
      NX.clear(pendingBadge);
      if (n) pendingBadge.appendChild(ui.badge(n + ' byte' + (n === 1 ? '' : 's') + ' staged', 'warn'));
      saveBtn.disabled = !n;
      discardBtn.disabled = !n;
      if (extra !== undefined) status.textContent = extra;
    }

    function load(quiet) {
      if (!base) return Promise.resolve();
      if (busy) {
        if (!quiet) again = true;
        return Promise.resolve();
      }
      busy = true;
      var want = Number(len.value);
      var asked = A.str(base);
      var stale = function () { return A.str(base) !== asked || Number(len.value) !== want; };

      return opts.read(asked, want).then(function (buf) {
        if (stale()) return;
        var bytes = new Uint8Array(buf);
        var relayout = want !== length || !hexCells.length;

        flash = {};
        if (quiet && data && !relayout)
          for (var i = 0; i < bytes.length && i < got; i++)
            if (data[i] !== bytes[i]) flash[i] = true;

        length = want;
        data = bytes;
        got = bytes.length;

        if (relayout) render();
        else for (var k = 0; k < length; k++) paint(k);

        updateStatus(got < length ? got + ' of ' + length + ' bytes readable' : length + ' bytes');
        if (cursor >= 0) showInspector();
      }, function (err) {
        if (stale()) return;
        if (quiet) {
          status.textContent = ui.errorText(err);
          return;
        }
        data = null;
        got = 0;
        length = 0;
        hexCells = [];
        ascCells = [];
        NX.clear(grid).appendChild(h('span', { style: { color: 'var(--danger-text)' } }, ui.errorText(err)));
        updateStatus('');
      }).then(function () {
        busy = false;
        if (again || stale()) {
          again = false;
          return load();
        }
      });
    }

    function discardFirst() {
      if (!Object.keys(pending).length) return Promise.resolve(true);
      return ui.confirm('Discard staged bytes?', 'They have not been written yet.', 'Discard', 'danger');
    }

    function go(text, keepHistory) {
      var a = typeof text === 'string' ? A.parse(text) : text;
      if (!a) return Promise.reject(new NX.ApiError(-4, 'Address must be hex'));

      return discardFirst().then(function (ok) {
        if (!ok) return;
        if (base && !keepHistory) history.push(base);
        base = a;
        addr.value = A.str(a);
        if (opts.key) NX.settings.set('hex.' + opts.key, addr.value);
        pending = {};
        cursor = -1;
        length = 0;
        hexCells = [];
        showInspector();
        return load();
      });
    }

    function step(dir) {
      if (!base) return go(addr.value);
      var next = A.add(base, dir * Number(len.value));
      if (!next) return Promise.reject(new NX.ApiError(-4, 'End of the address space'));
      return go(next);
    }

    function select(i, col) {
      var old = cursor;
      cursor = i;
      nibble = 0;
      if (col) column = col;
      if (old >= 0) paint(old);
      if (i >= 0) paint(i);
      showInspector();
    }

    function stage(i, v) {
      if (i < 0 || i >= length || value(i) < 0) return;
      if (data && i < got && data[i] === v) delete pending[i];
      else pending[i] = v;
      paint(i);
      updateStatus();
    }

    function stageBytes(bytes) {
      if (cursor < 0) throw new NX.ApiError(-4, 'Click a byte first');
      if (cursor + bytes.length > length)
        throw new NX.ApiError(-4, bytes.length + ' bytes do not fit before the end of the view; show more, or move back');
      for (var k = 0; k < bytes.length; k++)
        if (value(cursor + k) < 0) throw new NX.ApiError(-4, 'Part of that range could not be read, so it cannot be written');
      bytes.forEach(function (b, k) { stage(cursor + k, b); });
      select(Math.min(cursor + bytes.length, length - 1));
    }

    grid.addEventListener('click', function (e) {
      var i = e.target.getAttribute ? e.target.getAttribute('data-i') : null;
      if (i === null) return;
      select(Number(i), e.target.classList.contains('ha') ? 'ascii' : 'hex');
      try { grid.focus({ preventScroll: true }); } catch (err) { grid.focus(); }
    });

    var KEYS = { 37: -1, 39: 1, 38: -16, 40: 16 };

    grid.addEventListener('keydown', function (e) {
      if (cursor < 0) return;
      if (KEYS[e.keyCode] !== undefined) {
        var delta = Math.abs(KEYS[e.keyCode]) === 16 ? (KEYS[e.keyCode] > 0 ? cols : -cols) : KEYS[e.keyCode];
        var n = cursor + delta;
        if (n >= 0 && n < length) select(n);
        e.preventDefault();
        return;
      }
      if (e.keyCode === 27) { select(-1); return; }
      if (e.ctrlKey || e.metaKey || e.altKey) return;

      var key = e.key && e.key.length === 1 ? e.key : null;
      if (!key) return;

      if (column === 'hex' && /^[0-9a-f]$/i.test(key)) {
        var cur = value(cursor);
        if (cur < 0) return;
        var d = parseInt(key, 16);
        stage(cursor, nibble === 0 ? (d << 4) | (cur & 0x0F) : (cur & 0xF0) | d);
        if (nibble === 0) nibble = 1;
        else if (cursor + 1 < length) select(cursor + 1);
        else nibble = 0;
        showInspector();
        e.preventDefault();
      } else if (column === 'ascii' && key.charCodeAt(0) >= 32 && key.charCodeAt(0) < 127) {
        stage(cursor, key.charCodeAt(0));
        if (cursor + 1 < length) select(cursor + 1);
        e.preventDefault();
      }
    });

    function bytesAt(i, n) {
      var out = [];
      for (var k = 0; k < n; k++) {
        var v = value(i + k);
        if (v < 0 || i + k >= length) return null;
        out.push(v);
      }
      return out;
    }

    function showInspector() {
      NX.clear(inspect);

      if (cursor < 0 || !base) {
        at.textContent = '';
        inspect.appendChild(h('div.muted.small', 'Click a byte to inspect and edit it. With a keyboard, type hex over it (or text in the right column) and use the arrow keys.'));
        return;
      }

      at.textContent = A.str(A.add(base, cursor));

      var rows = T.TYPES.map(function (t) {
        return [t[1], T.decodeBytes(t[0], bytesAt(cursor, T.SIZE[t[0]]))];
      });

      var here = opts.label && opts.label(A.add(base, cursor));
      if (here) rows.unshift(['Location', h('span.mono', here)]);

      var ptr = bytesAt(cursor, 8);
      rows.push(['Pointer', ptr ? h('a.mono', {
        href: '#',
        onclick: function (e) { e.preventDefault(); go(A.fromBytes(ptr, 0)).catch(toastErr); }
      }, A.str(A.fromBytes(ptr, 0))) : '--']);

      inspect.appendChild(ui.kv(rows));
    }

    function toastErr(err) {
      ui.toast('Failed', ui.errorText(err), 'danger');
    }

    function runs() {
      var idx = Object.keys(pending).map(Number).sort(function (a, b) { return a - b; });
      var out = [];
      idx.forEach(function (i) {
        var last = out[out.length - 1];
        if (last && last.end === i) {
          last.hex += hex2(pending[i]);
          last.end = i + 1;
        } else out.push({ start: i, end: i + 1, hex: hex2(pending[i]) });
      });
      return out;
    }

    function save() {
      var list = runs();
      if (!list.length) return;
      var count = Object.keys(pending).length;

      var doIt = function () {
        return list.reduce(function (p, r) {
          return p.then(function () { return opts.write(A.str(A.add(base, r.start)), r.hex); });
        }, Promise.resolve()).then(function () {
          pending = {};
          ui.toast('Written', count + ' byte' + (count === 1 ? '' : 's') + ' at ' + A.str(A.add(base, list[0].start)));
          return load();
        });
      };

      if (!opts.confirmWrite) return doIt();
      return opts.confirmWrite(count).then(function (ok) { if (ok) return doIt(); });
    }

    function discard() {
      pending = {};
      for (var i = 0; i < length; i++) paint(i);
      updateStatus();
      showInspector();
    }

    var saveBtn = ui.button('Write', save, { tone: 'primary', icon: 'send', size: 'sm' });
    var discardBtn = ui.button('Discard', discard, { tone: 'ghost', size: 'sm' });

    live.box.addEventListener('change', function () {
      if (stopLive) { stopLive(); stopLive = null; }
      if (live.box.checked) stopLive = ui.poll(function () { return load(true); }, 1000);
    });

    addr.addEventListener('keydown', function (e) { if (e.keyCode === 13) go(addr.value).catch(toastErr); });
    len.addEventListener('change', function () { if (base) discardFirst().then(function (ok) { if (ok) { pending = {}; load(); } }); });
    editBytes.addEventListener('keydown', function (e) {
      if (e.keyCode === 13) try { stageFromBar(); } catch (err) { toastErr(err); }
    });

    function stageFromBar() {
      var bytes = parseBytes(editBytes.value);
      if (!bytes) throw new NX.ApiError(-4, 'Type hex bytes, or text in quotes');
      stageBytes(bytes);
      editBytes.value = '';
    }

    function stageValue() {
      var bytes = T.encode(valType.value, valInput.value);
      if (!bytes) throw new NX.ApiError(-4, 'Not a number: ' + valInput.value);
      stageBytes(bytes);
    }

    var el = h('div.stack.fill',
      ui.line('1fr 110px auto auto auto auto auto',
        ui.field('Address', addr),
        ui.field('Show', len),
        ui.button('Go', function () { return go(addr.value); }, { tone: 'primary', icon: 'search' }),
        ui.button('', function () { return step(-1); }, { icon: 'prev', title: 'Previous block' }),
        ui.button('', function () { return step(1); }, { icon: 'next', title: 'Next block' }),
        ui.button('Back', function () {
          var prev = history.pop();
          if (prev) return go(prev, true);
        }, { title: 'Back to where you were before following a pointer', tone: 'ghost' }),
        h('div', { style: { height: '2.7rem', display: 'flex', alignItems: 'center' } }, live)),
      h('div.hexed-wrap',
        h('div.stack.fill', grid,
          h('div.row', status, h('div.spacer'), pendingBadge, discardBtn, saveBtn)),
        h('div.hex-side',
          h('div.row', h('b', 'Inspector'), h('div.spacer'), at),
          inspect,
          h('div.field', h('label', 'Edit bytes from here'),
            h('div.row', editBytes, ui.button('Stage', stageFromBar, { size: 'sm' }))),
          h('div.field', h('label', 'Edit as a value'),
            valType, h('div.row', { style: { marginTop: '0.5rem' } }, valInput, ui.button('Stage', stageValue, { size: 'sm' }))))));


    el.go = go;
    el.address = function () {
      if (!base) return null;
      return A.str(cursor >= 0 ? A.add(base, cursor) || base : base);
    };
    ui.onResize(grid, function () { if (base && hexCells.length) render(); });

    el.reload = function () { return load(); };
    el.inspect = showInspector;
    el.cleanup = function () { if (stopLive) stopLive(); };

    updateStatus('');
    showInspector();

    if (addr.value) setTimeout(function () { go(addr.value, true).catch(function () { }); }, 0);

    return el;
  };
})();
