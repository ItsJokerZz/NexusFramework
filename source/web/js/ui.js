(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;

  var ui = (NX.ui = {});

  ui.card = function (opts, body) {
    opts = opts || {};
    var head = null;

    if (opts.title || opts.actions) {
      head = h('div.card-head',
        opts.icon ? h('div.card-icon', NX.icon(opts.icon)) : null,
        h('div', { style: { minWidth: '0' } },
          h('div.card-title', opts.title || ''),
          opts.sub ? h('div.card-sub', opts.sub) : null),
        h('div.spacer'),
        opts.actions || null);
    }

    return h('section.card' + (opts.flush ? '.card-flush' : ''),
      { class: opts.class || '' }, head, body);
  };

  ui.grid = function (cols, children, cls) {
    return h('div.grid.grid-' + cols, { class: cls || '' }, children);
  };

  function lineBasis(track) {
    var fr = /^([\d.]+)fr$/.exec(track);
    if (fr) return fr[1] + ' 1 ' + (Number(fr[1]) * 9.5) + 'rem';
    var px = /^(\d+)px$/.exec(track);
    if (px) return '1 1 ' + (px[1] / 14) + 'rem';
    return '0 0 auto';
  }

  ui.line = function (tracks) {
    var sizes = tracks.replace(/repeat\((\d+), ([^)]+)\)/g, function (all, n, track) {
      return new Array(Number(n) + 1).join(track + ' ').trim();
    }).split(' ');
    var parts = [].concat.apply([], [].slice.call(arguments, 1)).filter(Boolean);

    parts.forEach(function (part, i) {
      part.style.flex = lineBasis(sizes[Math.min(i, sizes.length - 1)]);
    });

    return h('div.line', parts);
  };

  ui.fill = function (el) {
    el.classList.add('fill');
    return el;
  };

  ui.onResize = function (el, fn) {
    function run() {
      if (document.body.contains(el)) fn();
      else window.removeEventListener('resize', run);
    }
    window.addEventListener('resize', run);
    [0, 400, 1500].forEach(function (ms) { setTimeout(function () { if (document.body.contains(el)) fn(); }, ms); });
  };

  ui.rem = function () {
    return parseFloat(window.getComputedStyle(document.documentElement).fontSize) || 14;
  };

  ui.columns = function (cards, width, most) {
    var wrap = h('div.columns');
    var placed = '';

    cards = cards.filter(Boolean);

    function show(columns) {
      NX.clear(wrap);
      columns.forEach(function (column) {
        wrap.appendChild(h('div.column', column.map(function (i) { return cards[i]; })));
      });
    }

    function place() {
      if (placed && wrap.contains(document.activeElement)) return;

      var count = Math.max(1, Math.min(most || cards.length, cards.length, Math.floor(wrap.clientWidth / (width * ui.rem()))));
      wrap.classList.add('measuring');
      var heights = cards.map(function (card) { return card.offsetHeight; });
      wrap.classList.remove('measuring');

      var columns = [], totals = [];
      for (var i = 0; i < count; i++) { columns.push([]); totals.push(0); }
      heights.map(function (height, i) { return i; }).sort(function (a, b) { return heights[b] - heights[a] || a - b; }).forEach(function (i) {
        var to = totals.indexOf(Math.min.apply(null, totals));
        columns[to].push(i);
        totals[to] += heights[i];
      });
      columns.forEach(function (column) { column.sort(function (a, b) { return a - b; }); });
      columns.sort(function (a, b) { return a[0] - b[0]; });

      var next = JSON.stringify(columns);
      if (next === placed) return;
      placed = next;
      show(columns);
    }

    show([cards.map(function (card, i) { return i; })]);
    ui.onResize(wrap, place);
    return wrap;
  };

  ui.meterClass = function (pct) {
    return pct >= 90 ? 'danger' : pct >= 75 ? 'warn' : '';
  };

  ui.meter = function (pct) {
    var fill = h('div.meter-fill');
    var el = h('div.meter', fill);
    el.set = function (p) {
      p = Math.max(0, Math.min(100, Number(p) || 0));
      fill.style.width = p + '%';
      fill.className = 'meter-fill ' + ui.meterClass(p);
    };
    el.set(pct || 0);
    return el;
  };

  ui.stat = function (opts) {
    var value = h('div.stat-value', h('span.skeleton'));
    var sub = h('div.stat-sub', opts.sub || '');
    var meter = opts.meter ? ui.meter(0) : null;

    var card = h('div.vital', h('div.stat-label', opts.label), value, sub, meter);

    card.set = function (main, unit, subText, pct) {
      NX.clear(value).appendChild(document.createTextNode(main));
      if (unit) value.appendChild(h('small', unit));
      if (subText !== undefined) sub.textContent = subText;
      if (meter && pct !== undefined) meter.set(pct);
    };

    return card;
  };

  ui.kv = function (pairs) {
    var dl = h('dl.kv');
    pairs.forEach(function (p) {
      dl.appendChild(h('dt', p[0]));
      dl.appendChild(h('dd', { title: typeof p[1] === 'string' ? p[1] : '' }, p[1] === undefined || p[1] === '' ? '--' : p[1]));
    });
    return dl;
  };

  ui.badge = function (text, tone) {
    return h('span.badge' + (tone ? '.' + tone : ''), text);
  };

  ui.platformMark = function (platform, cls) {
    if (platform !== 'PS4' && platform !== 'PS5') return null;
    return h('img.platform-mark', {
      src: 'assets/' + platform.toLowerCase() + '.png',
      alt: platform,
      class: cls || ''
    });
  };

  ui.empty = function (icon, title, text, action) {
    return h('div.empty', NX.icon(icon), h('b', title), h('div', text || ''),
      action ? h('div', { style: { marginTop: '14px' } }, action) : null);
  };

  ui.notice = function (text, tone) {
    return h('div.notice' + (tone ? '.' + tone : ''), NX.icon(tone === 'danger' ? 'alert' : 'info'), h('div', typeof text === 'string' ? NX.conceal(text) : text));
  };

  ui.errorText = function (err) {
    if (!err) return 'Unknown error';
    if (NX.isMissingCommand(err))
      return 'This payload build does not have "' + err.command + '" yet. Build and send the latest NexusFramework.';
    return err.message + (err.detail ? ' (' + err.detail + ')' : '');
  };

  ui.button = function (label, onClick, opts) {
    opts = opts || {};
    var cls = 'btn' + (opts.tone ? ' btn-' + opts.tone : '') + (opts.size ? ' btn-' + opts.size : '') +
      (!label ? ' btn-icon' : '');

    var btn = h('button', { class: cls, type: 'button', title: opts.title || '' },
      opts.icon ? NX.icon(opts.icon) : null, label || null);

    if (onClick) {
      btn.addEventListener('click', function (e) {
        var result;
        try {
          result = onClick(e);
        } catch (err) {
          ui.toast(opts.errorTitle || 'Cannot do that', ui.errorText(err), 'danger');
          return;
        }
        if (result && typeof result.then === 'function') {
          btn.classList.add('loading');
          result.then(function () { btn.classList.remove('loading'); },
            function (err) {
              btn.classList.remove('loading');
              ui.toast(opts.errorTitle || 'Failed', ui.errorText(err), 'danger');
            });
        }
      });
    }

    return btn;
  };

  ui.field = function (label, control, hint) {
    return h('div.field', label ? h('label', label) : null, control, hint ? h('div.hint', hint) : null);
  };

  ui.input = function (opts) {
    opts = opts || {};
    return h('input.input' + (opts.mono ? '.mono' : ''), {
      type: opts.type || 'text',
      placeholder: opts.placeholder || '',
      value: opts.value === undefined ? '' : opts.value,
      spellcheck: false,
      onkeydown: opts.onEnter ? function (e) { if (e.keyCode === 13) opts.onEnter(e); } : null
    });
  };

  ui.filePicker = function (opts) {
    opts = opts || {};
    var input = h('input', { type: 'file', accept: opts.accept || null, multiple: !!opts.multiple, style: { display: 'none' } });
    var name = h('span.file-pick-name');
    var clear = h('button.file-pick-clear', { type: 'button', title: 'Clear' }, NX.icon('x'));
    var choose = h('button.btn.btn-sm', { type: 'button' }, NX.icon('upload'), opts.label || 'Choose file');
    var el = h('div.file-pick', input, choose, name, clear);

    function show() {
      var files = input.files;
      var picked = files && files.length;
      el.classList.toggle('has-file', !!picked);
      name.textContent = !picked ? (opts.placeholder || 'No file chosen')
        : files.length > 1 ? files.length + ' files'
        : files[0].name + '  ·  ' + NX.fmt.bytes(files[0].size);
      name.title = picked ? name.textContent : '';
      if (opts.onChange) opts.onChange(files);
    }

    choose.addEventListener('click', function () { input.click(); });
    name.addEventListener('click', function () { input.click(); });
    input.addEventListener('change', show);
    clear.addEventListener('click', function () { input.value = ''; show(); });

    el.addEventListener('dragover', function (e) { e.preventDefault(); el.classList.add('drop'); });
    el.addEventListener('dragleave', function () { el.classList.remove('drop'); });
    el.addEventListener('drop', function (e) {
      e.preventDefault();
      el.classList.remove('drop');
      try {
        input.files = e.dataTransfer.files;
        show();
      } catch (err) { }
    });

    Object.defineProperty(el, 'files', { get: function () { return input.files; } });
    Object.defineProperty(el, 'value', {
      get: function () { return input.value; },
      set: function (v) { input.value = v; show(); }
    });
    el.input = input;

    show();
    return el;
  };

  ui.select = function (options, value) {
    var sel = h('select.select');
    options.forEach(function (o) {
      var opt = h('option', { value: o[0] }, o[1]);
      if (String(o[0]) === String(value)) opt.selected = true;
      sel.appendChild(opt);
    });
    return sel;
  };

  ui.segmented = function (options, value, onChange) {
    var wrap = h('div.segmented');
    options.forEach(function (o) {
      var b = h('button', { type: 'button', class: o[0] === value ? 'active' : '' }, o[1]);
      b.addEventListener('click', function () {
        Array.prototype.forEach.call(wrap.children, function (c) { c.classList.remove('active'); });
        b.classList.add('active');
        onChange(o[0]);
      });
      wrap.appendChild(b);
    });
    return wrap;
  };

  ui.tabs = function (tabs, active, onChange) {
    var wrap = h('div.tabs');
    tabs.forEach(function (t) {
      var el = h('div.tab', { class: t[0] === active ? 'active' : '' }, t[1]);
      el.addEventListener('click', function () {
        Array.prototype.forEach.call(wrap.children, function (c) { c.classList.remove('active'); });
        el.classList.add('active');
        onChange(t[0]);
      });
      wrap.appendChild(el);
    });
    return wrap;
  };

  var LEAD = /^(NAME|name|EXEC|PATH|MOUNT|ADDRESS|address|a)$/;

  ui.table = function (columns, rows, opts) {
    opts = opts || {};
    var lead = columns.filter(function (c) { return LEAD.test(c.key || ''); })[0] || columns[0];
    var sortKey = opts.sortKey || null;
    var sortDir = opts.sortDir || 1;
    var wrap = h('div.table-wrap' + (opts.dense ? '.dense' : ''), { style: opts.maxHeight ? { maxHeight: opts.maxHeight } : null });

    function render() {
      var sorted = rows.slice();

      if (sortKey) {
        var col = columns.filter(function (c) { return c.key === sortKey; })[0];
        var val = col && col.sort ? col.sort : function (r) { return r[sortKey]; };
        sorted.sort(function (a, b) {
          var x = val(a), y = val(b);
          if (typeof x === 'string' || typeof y === 'string')
            return String(x).localeCompare(String(y)) * sortDir;
          return ((x || 0) - (y || 0)) * sortDir;
        });
      }

      var thead = h('thead', h('tr', columns.map(function (c) {
        var th = h('th', { class: (c.num ? 'num ' : '') + (c.wide ? 'wide-only ' : '') + (c.key ? 'sortable' : '') },
          c.label + (c.key === sortKey ? (sortDir > 0 ? ' ↑' : ' ↓') : ''));
        if (c.key) th.addEventListener('click', function () {
          sortDir = sortKey === c.key ? -sortDir : 1;
          sortKey = c.key;
          render();
        });
        return th;
      })));

      var tbody = h('tbody');

      sorted.forEach(function (r) {
        var tr = h('tr', { class: (opts.onRow ? 'clickable ' : '') + (opts.selected && opts.selected(r) ? 'selected' : '') },
          columns.map(function (c) {
            var v = c.render ? c.render(r) : r[c.key];
            return h('td', {
              class: (c.num ? 'num' : (c.mono ? 'mono' : '')) + (c.wide ? ' wide-only' : '') + (c === lead ? ' lead' : c.label ? '' : ' acts'),
              'data-label': c !== lead && c.label ? c.label : null
            }, v === undefined || v === null ? '' : v);
          }));
        if (opts.onRow) tr.addEventListener('click', function () { opts.onRow(r, tr); });
        tbody.appendChild(tr);
      });

      NX.clear(wrap);

      if (!sorted.length) {
        wrap.appendChild(ui.empty('search', opts.emptyTitle || 'Nothing here', opts.emptyText || ''));
        return;
      }

      wrap.appendChild(h('table.table', thead, tbody));
    }

    wrap.update = function (newRows) {
      rows = newRows;
      render();
    };

    render();
    return wrap;
  };

  ui.toast = function (title, text, tone) {
    var root = NX.$('#toasts');
    var t = h('div.toast', h('span.dot.' + (tone || 'ok')), h('div', h('b', NX.conceal(title)), text ? h('span', NX.conceal(text)) : null));
    root.appendChild(t);

    setTimeout(function () {
      t.classList.add('leaving');
      setTimeout(function () { if (t.parentNode) t.parentNode.removeChild(t); }, 250);
    }, tone === 'danger' ? 6500 : 3500);
  };

  ui.modal = function (opts) {
    var root = NX.$('#modal-root');
    var backdrop;

    function close() {
      if (backdrop && backdrop.parentNode) backdrop.parentNode.removeChild(backdrop);
      document.removeEventListener('keydown', onKey);
    }

    function onKey(e) {
      if (e.keyCode === 27) close();
    }

    var actions = h('div.modal-actions');
    (opts.actions || [['Close', null, 'ghost']]).forEach(function (a) {
      actions.appendChild(ui.button(a[0], function () {
        var r = a[1] ? a[1]() : null;
        if (r && typeof r.then === 'function') return r.then(function (keep) { if (keep !== false) close(); });
        if (r !== false) close();
      }, { tone: a[2] }));
    });

    backdrop = h('div.modal-backdrop',
      h('div.modal' + (opts.wide ? '.modal-wide' : ''),
        h('h3', opts.title || ''),
        opts.text ? h('p.muted', { style: { marginTop: '2px' } }, opts.text) : null,
        opts.body || null,
        actions));

    backdrop.addEventListener('click', function (e) { if (e.target === backdrop) close(); });
    document.addEventListener('keydown', onKey);
    root.appendChild(backdrop);
    return close;
  };

  ui.confirm = function (title, text, label, tone) {
    return new Promise(function (resolve) {
      ui.modal({
        title: title,
        text: text,
        actions: [['Cancel', function () { resolve(false); }, 'ghost'],
        [label || 'Confirm', function () { resolve(true); }, tone || 'primary']]
      });
    });
  };

  ui.check = function (label, checked) {
    var box = h('input', { type: 'checkbox' });
    box.checked = !!checked;
    var el = h('label.check', box, label);
    el.box = box;
    return el;
  };

  ui.parseHex = function (text) {
    var clean = String(text || '').replace(/0x/gi, '').replace(/[^0-9a-f]/gi, '');
    return clean && clean.length % 2 === 0 ? clean.toUpperCase() : null;
  };

  ui.processPicker = function (opts) {
    opts = opts || {};
    var sel = ui.select([['', 'Running app']], '');

    sel.reload = function () {
      return NX.api('get_proc_list').then(function (r) {
        var keep = sel.value;
        while (sel.options.length > 1) sel.remove(1);
        (r.LIST || []).slice().sort(function (a, b) { return b.PID - a.PID; }).forEach(function (p) {
          sel.appendChild(h('option', { value: p.PID }, p.PID + '  ' + p.EXEC + (p.TID ? '  (' + p.TID + ')' : '')));
        });
        var want = String(opts.pid || keep || '');
        sel.value = want;
        if (want && sel.value !== want) {
          sel.appendChild(h('option', { value: want }, 'PID ' + want + ' (exited)'));
          sel.value = want;
        }
        opts.pid = null;
        if (opts.onReady) opts.onReady(sel);
      }, function () { });
    };

    if (opts.pid) {
      sel.appendChild(h('option', { value: opts.pid }, 'PID ' + opts.pid));
      sel.value = String(opts.pid);
    }

    sel.pid = function () { return sel.value || undefined; };
    sel.reload();
    return sel;
  };

  var NO_DOWNLOADS = 'The console\'s own browser cannot save files. Open webMAN on a computer or phone to download dumps.';

  ui.dumpModule = function (pid, module) {
    if (!NX.canDownload()) return Promise.reject(new NX.ApiError(-4, NO_DOWNLOADS));

    var params = { pid: pid, module: module, info: 1 };
    return NX.api('dump_module', params, { timeout: 30000 }).then(function (r) {
      var segs = r.SEGMENTS || [];
      return ui.confirm('Download ' + r.FILE + '?',
        NX.fmt.bytes(r.SIZE) + ' - ' + r.MODULE + ' at ' + r.BASE + ', ' + segs.length + ' segment' + (segs.length === 1 ? '' : 's') +
        ', as an ELF with every segment at its real address. Your browser saves it as it arrives - at Wi-Fi speeds a big game takes a few minutes.', 'Download')
        .then(function (ok) {
          if (!ok) return;
          params.info = undefined;
          NX.download('dump_module', params);
          ui.toast('Dump started', r.FILE + ' - watch your browser\'s downloads');
        });
    });
  };

  ui.dumpKernel = function () {
    if (!NX.canDownload()) return Promise.reject(new NX.ApiError(-4, NO_DOWNLOADS));
    return ui.confirm('Download the kernel?', 'The whole kernel image as it sits in memory, saved by your browser.', 'Download')
      .then(function (ok) {
        if (!ok) return;
        NX.download('dump_kernel', { download: 1 });
        ui.toast('Dump started', 'Watch your browser\'s downloads');
      });
  };

  ui.poll = function (fn, ms) {
    var stopped = false;
    var timer = null;

    function tick() {
      if (stopped) return;
      Promise.resolve().then(fn).catch(function () { }).then(function () {
        if (!stopped) timer = setTimeout(tick, ms);
      });
    }

    tick();

    return function () {
      stopped = true;
      clearTimeout(timer);
    };
  };
})();
