(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  var TYPES = NX.typed.TYPES;
  var SIZE = NX.typed.SIZE;

  function readValue(pid, address, type) {
    return NX.api('read_memory', { pid: pid, address: address, length: SIZE[type] }, { raw: true, timeout: 5000 })
      .then(function (buf) { return NX.typed.decode(type, buf); });
  }

  function writeValue(pid, address, type, text) {
    var data = NX.typed.encodeHex(type, text);
    if (!data) return Promise.reject(new NX.ApiError(-4, 'Not a number: ' + text));
    return NX.api('write_memory', null, { body: { pid: pid, address: address, data: data } });
  }

  function noResults() {
    return ui.empty('search', 'No results yet', 'Matches show up here.');
  }

  var watch = {
    list: function () { return NX.settings.get('watch') || []; },
    save: function (items) { NX.settings.set('watch', items); },
    add: function (item) {
      var items = watch.list();
      items.push(item);
      watch.save(items);
      ui.toast('Added to the watch list', item.address);
    }
  };

  NX.watch = watch;

  function editor(proc) {
    var preset = NX.memoryTarget || {};
    NX.memoryTarget = null;

    var ed = NX.processEditor(proc.pid);
    var modules = ui.select([['', 'Loading modules...']], '');
    modules.style.width = '22.9rem';

    function jump() {
      if (modules.value) return ed.go(modules.value);
    }

    function locate(open) {
      return NX.api('get_all_modules', { pid: proc.pid() }).then(function (r) {
        var list = ((r && r.LIST) || []).filter(function (m) { return m.BASE; });
        list.sort(function (a, b) {
          if (a.HANDLE === 0 || b.HANDLE === 0) return a.HANDLE === 0 ? -1 : 1;
          return a.NAME < b.NAME ? -1 : 1;
        });

        while (modules.options.length) modules.remove(0);
        if (!list.length) modules.appendChild(h('option', { value: '' }, 'No modules'));
        list.forEach(function (m) {
          modules.appendChild(h('option', { value: m.BASE }, m.NAME + '  ' + m.BASE));
        });

        if (open) return ed.go(list.length ? list[0].BASE : '0x400000');
      }, function () {
        while (modules.options.length) modules.remove(0);
        modules.appendChild(h('option', { value: '' }, 'Modules unavailable'));
        if (open) return ed.go('0x400000');
      }).catch(function () { });
    }

    modules.addEventListener('change', function () { jump(); });

    var onPick = function () { locate(true); };
    proc.addEventListener('change', onPick);

    if (preset.address) {
      ed.go(preset.address).catch(function () { });
      locate(false);
    } else locate(true);

    function findRefs() {
      var at = ed.address();
      if (!at) return;
      NX.xrefTarget = { address: at };
      NX.emit('memory-refs');
    }

    var el = h('div.stack.fill',
      h('div.row.row-wrap',
        h('span.small.muted', 'Module'), modules,
        ui.button('Go', jump, { size: 'sm', tone: 'ghost', title: 'Back to the start of the chosen module' }),
        h('div.spacer'),
        ui.button('Find references', findRefs, { size: 'sm', tone: 'ghost', icon: 'search', title: 'Code and pointers that refer to the selected byte' })),
      ed);

    el.cleanup = function () {
      proc.removeEventListener('change', onPick);
      ed.cleanup();
    };

    return el;
  }

  function protPicker(r, w, x) {
    var boxes = [ui.check('Read', r), ui.check('Write', w), ui.check('Execute', x)];
    var el = h('div.row', { style: { height: '2.7rem' } }, boxes);
    el.value = function () {
      return (boxes[0].box.checked ? 1 : 0) | (boxes[1].box.checked ? 2 : 0) | (boxes[2].box.checked ? 4 : 0);
    };
    return el;
  }

  function pickProcess(proc, pid) {
    var want = String(pid);
    if (proc.value === want) return;
    proc.value = want;
    if (proc.value !== want) {
      proc.appendChild(h('option', { value: want }, 'PID ' + want));
      proc.value = want;
    }
    var ev = document.createEvent('HTMLEvents');
    ev.initEvent('change', true, false);
    proc.dispatchEvent(ev);
  }

  function regions(proc) {
    var length = ui.input({ mono: true, value: '0x4000' });
    var prot = protPicker(true, true, false);
    var listBody = h('div.fill', h('div.muted', 'Loading...'));
    var count = h('span.badge', '0');
    var timer = null;
    var closed = false;

    var addr = ui.input({ mono: true, placeholder: '0x...' });
    var len = ui.input({ mono: true, value: '0x4000' });
    var aprot = protPicker(true, true, true);

    function pickedPid() {
      return Number(proc.pid() || (NX.state.app && NX.state.app.PID) || 0);
    }

    function view(pid, address) {
      pickProcess(proc, pid);
      NX.memoryTarget = { pid: pid, address: address };
      NX.emit('memory-view');
    }

    function owner(a) {
      return (a.NAME || 'PID ' + a.PID) + (a.TID ? ' (' + a.TID + ')' : '');
    }

    function load() {
      clearTimeout(timer);
      return NX.api('list_allocations').then(function (r) {
        if (closed) return;
        var rows = r.LIST || [];
        var here = pickedPid();
        count.textContent = String(rows.length);
        NX.clear(listBody).appendChild(ui.table([
          {
            key: 'PID', label: 'Process', render: function (a) {
              return h('span', owner(a), h('span.small.muted', '  PID ' + a.PID),
                Number(a.PID) === here ? h('span', ' ', ui.badge('picked', 'accent')) : null);
            }
          },
          {
            key: 'ADDRESS', label: 'Address', render: function (a) {
              return h('a.mono', { href: '#', onclick: function (e) { e.preventDefault(); view(a.PID, a.ADDRESS); } }, a.ADDRESS);
            }
          },
          { key: 'LENGTH', label: 'Size', num: true, render: function (a) { return h('span', NX.fmt.bytes(a.LENGTH), h('span.small.muted', '  ' + NX.fmt.hex(a.LENGTH))); } },
          { key: 'PROT', label: 'Access', render: function (a) { return h('span.mono', NX.fmt.prot(a.PROT)); } },
          { key: 'AGE', label: 'Allocated', num: true, render: function (a) { return NX.fmt.duration(a.AGE * 1e6) + ' ago'; } },
          {
            label: '', render: function (a) {
              return h('div.row',
                ui.button('View', function () { view(a.PID, a.ADDRESS); }, { size: 'sm', tone: 'ghost' }),
                ui.button('Access', function () { reprotect(a); }, { size: 'sm', tone: 'ghost', icon: 'lock', title: 'Change its read / write / execute access' }),
                ui.button('Free', function () { return release(a); }, { size: 'sm', tone: 'ghost', icon: 'trash' }));
            }
          }
        ], rows, {
          maxHeight: '45vh', sortKey: 'AGE', sortDir: 1,
          emptyTitle: 'Nothing allocated', emptyText: 'Memory allocated here stays listed until it is freed or its process closes.'
        }));
        if (rows.length) timer = setTimeout(load, 10000);
      }, function (err) {
        if (closed) return;
        NX.clear(listBody).appendChild(ui.notice(ui.errorText(err), NX.isMissingCommand(err) ? '' : 'danger'));
      });
    }

    function allocate() {
      if (!prot.value()) throw new NX.ApiError(-4, 'Pick at least one permission');
      return NX.api('allocate_memory', { pid: proc.pid(), length: length.value.trim(), prot: prot.value() }).then(function (address) {
        ui.toast('Allocated', address + '  ·  ' + NX.fmt.prot(prot.value()));
        return load();
      });
    }

    function reprotect(a) {
      var p = protPicker(!!(a.PROT & 1), !!(a.PROT & 2), !!(a.PROT & 4));
      ui.modal({
        title: 'Access to ' + a.ADDRESS,
        text: NX.fmt.bytes(a.LENGTH) + ' in ' + owner(a) + ', PID ' + a.PID + '.',
        body: ui.field('Allow', p),
        actions: [['Cancel', null, 'ghost'], ['Apply', function () {
          return NX.api('memory_protection', { pid: a.PID, address: a.ADDRESS, length: a.LENGTH, prot: p.value() }).then(function () {
            ui.toast('Access set', a.ADDRESS + '  ' + NX.fmt.prot(p.value()));
            load();
          }, function (err) {
            ui.toast('Could not set access', ui.errorText(err), 'danger');
            return false;
          });
        }, 'primary']]
      });
    }

    function release(a) {
      return ui.confirm('Free ' + a.ADDRESS + '?',
        NX.fmt.bytes(a.LENGTH) + ' in ' + owner(a) + ', PID ' + a.PID + '. Anything still using it crashes the process.',
        'Free', 'danger').then(function (ok) {
          if (!ok) return;
          return NX.api('free_memory', { pid: a.PID, address: a.ADDRESS, length: a.LENGTH }).then(function () {
            ui.toast('Freed', a.ADDRESS);
            return load();
          });
        });
    }

    function rangeArgs() {
      if (!addr.value.trim()) throw new NX.ApiError(-4, 'Give an address');
      return { pid: proc.pid(), address: addr.value.trim(), length: len.value.trim() };
    }

    function protectRange() {
      var p = rangeArgs();
      p.prot = aprot.value();
      return NX.api('memory_protection', p).then(function () {
        ui.toast('Access set', p.address + '  ' + NX.fmt.prot(p.prot));
        return load();
      });
    }

    function freeRange() {
      var p = rangeArgs();
      return ui.confirm('Free ' + p.address + '?', p.length + ' bytes. Anything still using them crashes the process.', 'Free', 'danger').then(function (ok) {
        if (!ok) return;
        return NX.api('free_memory', p).then(function () {
          ui.toast('Freed', p.address);
          return load();
        });
      });
    }

    function onPick() { load(); }
    proc.addEventListener('change', onPick);
    load();

    var el = h('div.stack.fill',
      ui.line('1fr 2fr auto',
        ui.field('Allocate bytes', length), ui.field('Access', prot),
        ui.button('Allocate', allocate, { tone: 'primary', icon: 'plus' })),
      h('div.fill',
        h('div.row', { style: { marginBottom: '8px' } },
          h('div.stat-label', 'Allocated here'), count, h('div.spacer'),
          ui.button('', load, { size: 'sm', tone: 'ghost', icon: 'refresh', title: 'Reload' })),
        listBody),
      h('div',
        h('div.stat-label', { style: { marginBottom: '8px' } }, 'Any other range in the picked process'),
        ui.line('1fr 1fr 2fr auto auto',
          ui.field('Address', addr), ui.field('Length', len), ui.field('Access', aprot),
          ui.button('Set access', protectRange, { icon: 'lock' }),
          ui.button('Free', freeRange, { tone: 'danger', icon: 'trash' }))));

    el.cleanup = function () {
      closed = true;
      clearTimeout(timer);
      proc.removeEventListener('change', onPick);
    };

    return el;
  }

  function watcher(proc) {
    var addr = ui.input({ mono: true, placeholder: '0x...' });
    var type = ui.select(TYPES, 'i32');
    var label = ui.input({ placeholder: 'Health, ammo...' });
    var body = h('div.fill');
    var values = {};

    function add() {
      if (!addr.value.trim()) throw new NX.ApiError(-4, 'Give an address');
      watch.add({ pid: proc.pid() || '', address: addr.value.trim(), type: type.value, label: label.value.trim(), freeze: false, value: '' });
      addr.value = label.value = '';
      draw();
    }

    function update(i, patch) {
      var items = watch.list();
      Object.keys(patch).forEach(function (k) { items[i][k] = patch[k]; });
      watch.save(items);
      draw();
    }

    function edit(i) {
      var item = watch.list()[i];
      var input = ui.input({ mono: true, value: values[i] === undefined ? '' : values[i] });
      ui.modal({
        title: 'Set ' + (item.label || item.address),
        body: ui.field('New value', input),
        actions: [['Cancel', null, 'ghost'], ['Write', function () {
          return writeValue(item.pid || undefined, item.address, item.type, input.value).then(function () {
            if (item.freeze) update(i, { value: input.value });
          });
        }, 'primary']]
      });
      setTimeout(function () { input.focus(); }, 50);
    }

    function draw() {
      var items = watch.list();
      NX.clear(body).appendChild(ui.table([
        { label: 'Label', render: function (r) { return r.label || '--'; } },
        { label: 'Address', mono: true, render: function (r) { return r.address; } },
        { label: 'Type', render: function (r) { return r.type; } },
        { label: 'Process', render: function (r) { return r.pid ? 'PID ' + r.pid : 'Running app'; } },
        {
          label: 'Value', render: function (r) {
            var v = h('span.mono', values[r.i] === undefined ? '...' : values[r.i]);
            v.id = 'watch-' + r.i;
            return v;
          }
        },
        {
          label: '', render: function (r) {
            var freeze = ui.check('Freeze', r.freeze);
            freeze.box.addEventListener('change', function () {
              update(r.i, { freeze: freeze.box.checked, value: freeze.box.checked ? (values[r.i] || '') : '' });
            });
            return h('div.row',
              freeze,
              ui.button('Set', function () { edit(r.i); }, { size: 'sm' }),
              ui.button('', function () {
                var all = watch.list();
                all.splice(r.i, 1);
                watch.save(all);
                values = {};
                draw();
              }, { size: 'sm', tone: 'ghost', icon: 'x', title: 'Remove' }));
          }
        }
      ], items.map(function (it, i) { var r = Object.assign({}, it); r.i = i; return r; }),
      { emptyTitle: 'Nothing watched', emptyText: 'Add an address, or use Watch on a value scan result.' }));
    }

    var stop = ui.poll(function () {
      var items = watch.list();
      return Promise.all(items.map(function (it, i) {
        var pid = it.pid || undefined;
        var job = it.freeze && it.value !== ''
          ? writeValue(pid, it.address, it.type, it.value).catch(function () { })
          : Promise.resolve();
        return job.then(function () { return readValue(pid, it.address, it.type); }).then(function (v) {
          values[i] = v;
        }, function (err) {
          values[i] = err.code === NX.ERR.NOT_FOUND ? 'unmapped' : 'error';
        }).then(function () {
          var cell = document.getElementById('watch-' + i);
          if (cell) cell.textContent = values[i];
        });
      }));
    }, 1000);

    draw();

    var el = h('div.stack.fill',
      ui.line('1fr 170px 1fr auto',
        ui.field('Address', addr), ui.field('Type', type), ui.field('Label', label),
        ui.button('Watch', add, { tone: 'primary', icon: 'eye' })),
      h('div.small.muted', 'Values refresh every second for the process picked above when added. Frozen values are written back each time.'),
      body);

    el.cleanup = stop;
    return el;
  }

  function aob(proc) {
    var pattern = ui.input({ mono: true, placeholder: '48 8B 05 ?? ?? ?? ?? 48 85 C0' });
    var module = ui.input({ placeholder: 'eboot.bin (optional)' });
    var max = ui.select([[1, 'First match'], [20, '20'], [100, '100'], [1000, '1000']], 100);
    var results = h('div.fill', noResults());

    function scan() {
      if (!pattern.value.trim()) return;
      NX.clear(results).appendChild(h('div.muted', 'Scanning on the console...'));

      return NX.api('aob_scan', { pid: proc.pid(), pattern: pattern.value.trim(), module: module.value.trim(), max: max.value }, { timeout: 300000 })
        .then(function (r) {
          NX.clear(results).appendChild(h('div.stack.fill',
            h('div.row',
              ui.badge(r.COUNT + ' match' + (r.COUNT === 1 ? '' : 'es'), r.COUNT ? 'ok' : ''),
              h('span.small.muted', NX.fmt.bytes(r.SCANNED) + ' in ' + r.REGIONS + ' regions, ' + r.TIME_MS + ' ms')),
            ui.table([
              { key: 'a', label: 'Address', mono: true },
              {
                label: '', render: function (row) {
                  return ui.button('View', function () {
                    NX.memoryTarget = { pid: proc.pid(), address: row.a };
                    NX.emit('memory-view');
                  }, { size: 'sm', tone: 'ghost' });
                }
              }
            ], (r.RESULTS || []).map(function (a) { return { a: a }; }), { maxHeight: '45vh', emptyTitle: 'No matches' })));
        }, function (err) {
          NX.clear(results).appendChild(ui.notice(ui.errorText(err), 'danger'));
        });
    }

    return h('div.stack.fill',
      ui.line('2fr 1fr 140px auto',
        ui.field('Pattern', pattern, '?? or ? for any byte, 4? for a nibble.'),
        ui.field('Module', module),
        ui.field('Results', max),
        ui.button('Scan', scan, { tone: 'primary', icon: 'search' })),
      results);
  }

  var WATCHABLE = { i32: 'i32', u32: 'u32', f32: 'f32', i64: 'i64', f64: 'f64', i16: 'i16', u8: 'u8' };

  function values(proc) {
    var type = ui.select([['i32', '4-byte int'], ['u32', '4-byte unsigned'], ['f32', 'Float'], ['i64', '8-byte int'],
      ['f64', 'Double'], ['i16', '2-byte int'], ['u8', 'Byte'], ['string', 'Text'], ['bytes', 'Byte pattern']], 'i32');
    var compare = ui.select([['exact', 'Exact value'], ['unknown', 'Unknown initial value'], ['not', 'Not equal'], ['bigger', 'Bigger than'],
      ['smaller', 'Smaller than'], ['between', 'Between'], ['increased', 'Increased'], ['decreased', 'Decreased'], ['changed', 'Changed'],
      ['unchanged', 'Unchanged'], ['increased_by', 'Increased by'], ['decreased_by', 'Decreased by']], 'exact');
    var value = ui.input({ mono: true, placeholder: '100' });
    var value2 = ui.input({ mono: true, placeholder: 'and...' });
    var epsilon = ui.input({ mono: true, placeholder: '0.001' });
    var simple = ui.check('Plain numbers only', false);
    simple.title = 'Leaves out floats that are not a number, or too large or small to be a game value';
    var region = ui.select([['', 'Whole process']], '');

    proc.addEventListener('change', fillRegions);
    function fillRegions() {
      NX.api('get_all_modules', { pid: proc.pid() }).then(function (r) {
        var keep = region.value;
        while (region.options.length > 1) region.remove(1);
        ((r && r.LIST) || []).forEach(function (m) {
          region.appendChild(h('option', { value: m.NAME }, m.NAME));
        });
        region.value = keep;
      }, function () { });
    }
    fillRegions();
    var status = h('div.row');
    var list = h('div.fill', noResults());
    var scanPid;

    function showStatus(s) {
      NX.clear(status).appendChild(h('div.row',
        ui.badge(NX.fmt.num(s.COUNT) + (s.UNKNOWN ? ' candidates' : ' results') + (s.TRUNCATED ? ' (capped)' : '') + (s.CANCELLED ? ' (cancelled)' : ''), s.COUNT ? 'accent' : ''),
        h('span.small.muted', 'pass ' + (s.PASSES || 1) + (s.TIME_MS !== undefined ? ', ' + s.TIME_MS + ' ms' : ''))));
      if (s.UNKNOWN) {
        NX.clear(list).appendChild(ui.notice('Values copied. Change them in the game, then Next scan with Increased, Decreased, Changed or Unchanged.'));
        return Promise.resolve();
      }
      return NX.api('scan_results', { count: 200, live: 1 }).then(function (r) {
        NX.clear(list).appendChild(ui.table([
          { key: 'ADDRESS', label: 'Address', mono: true },
          { key: 'VALUE', label: 'Value', mono: true },
          { key: 'PREVIOUS', label: 'Before', mono: true },
          {
            label: '', render: function (row) {
              return h('div.row',
                WATCHABLE[type.value] ? ui.button('Watch', function () {
                  watch.add({ pid: scanPid || '', address: row.ADDRESS, type: WATCHABLE[type.value], label: '', freeze: false, value: '' });
                }, { size: 'sm', tone: 'ghost', icon: 'eye' }) : null,
                ui.button('View', function () {
                  NX.memoryTarget = { pid: scanPid, address: row.ADDRESS };
                  NX.emit('memory-view');
                }, { size: 'sm', tone: 'ghost' }));
            }
          }
        ], r.RESULTS || [], { maxHeight: '45vh', emptyTitle: 'No results' }));
      });
    }

    function params() {
      return { compare: compare.value, value: value.value.trim(), value2: value2.value.trim(), epsilon: epsilon.value.trim(), simple: simple.box.checked ? 1 : undefined };
    }

    function first() {
      var p = params();
      p.pid = scanPid = proc.pid();
      p.type = type.value;
      p.module = region.value;
      NX.clear(list).appendChild(h('div.muted', 'Scanning ' + (region.value || 'the whole process') + ' on the console...'));
      return running(NX.api('scan_start', p, { timeout: 600000 }));
    }

    function next() {
      return running(NX.api('scan_next', params(), { timeout: 600000 }));
    }

    function running(scan) {
      cancel.style.display = '';
      return scan.then(function (s) {
        cancel.style.display = 'none';
        return showStatus(s);
      }, function (err) {
        cancel.style.display = 'none';
        throw err;
      });
    }

    var cancel = ui.button('Cancel', function () { return NX.api('scan_cancel'); }, { icon: 'power' });
    cancel.style.display = 'none';

    function reset() {
      return NX.api('scan_clear').then(function () { NX.clear(status); NX.clear(list).appendChild(noResults()); });
    }

    NX.api('scan_status').then(function (s) {
      if (s && s.ACTIVE && !s.BUSY && s.COUNT !== undefined) {
        scanPid = s.PID || undefined;
        if (s.TYPE) type.value = s.TYPE;
        showStatus(s);
      }
    }, function () { });

    var el = h('div.stack.fill',
      ui.line('150px 190px 1fr 1fr',
        ui.field('Type', type), ui.field('Compare', compare), ui.field('Value', value), ui.field('Second value', value2)),
      ui.line('1fr 160px',
        ui.field('Search in', region, 'First scans only. An unknown-value scan copies the memory it searches, so a module is much faster than the whole process.'),
        ui.field('Float tolerance', epsilon)),
      h('div.row', simple),
      h('div.row',
        ui.button('First scan', first, { tone: 'primary', icon: 'search' }),
        ui.button('Next scan', next, {}),
        cancel,
        ui.button('Reset', reset, { tone: 'ghost' }),
        h('div.spacer'), status),
      list);

    el.cleanup = function () { proc.removeEventListener('change', fillRegions); };
    return el;
  }

  var XREF_KINDS = {
    call: ['Call', 'accent'], jump: ['Jump', 'accent'], lea: ['Address of', 'ok'],
    data: ['Read/write', 'ok'], imm: ['Immediate', ''], pointer: ['Pointer', 'warn']
  };

  function refs(proc) {
    var preset = NX.xrefTarget || {};
    NX.xrefTarget = null;

    var address = ui.input({ mono: true, placeholder: '0x8BBE90 or eboot.bin+0x1F00', value: preset.address || '', onEnter: function () { search(); } });
    var size = ui.input({ mono: true, placeholder: '1' });
    var scope = ui.select([['main', 'Executable'], ['all', 'All code (no data)']], 'main');
    var data = ui.check('Pointers in data', true);
    data.style.whiteSpace = 'nowrap';
    data.style.flex = 'none';
    var max = ui.select([[100, '100'], [500, '500'], [2000, '2000'], [10000, '10000']], 500);
    var results = h('div.fill', noResults());
    var modules = [];
    var last = null;
    var lastPid;

    var names = NX.addressLabeler(function () { return lastPid; }, function () { if (last) show(last); });

    proc.addEventListener('change', fillScopes);
    function fillScopes() {
      return NX.api('get_all_modules', { pid: proc.pid() }).then(function (r) {
        modules = (r && r.LIST) || [];
        var keep = scope.value;
        while (scope.options.length > 2) scope.remove(2);
        modules.filter(function (m) { return m.HANDLE !== 0; }).forEach(function (m) {
          scope.appendChild(h('option', { value: m.NAME }, m.NAME));
        });
        scope.value = keep;
        if (scope.selectedIndex < 0) scope.value = 'main';
      }, function () { modules = []; });
    }
    var ready = fillScopes();

    function resolve(text) {
      var hex = /^(0x)?[0-9a-f]+$/i;
      text = String(text || '').trim();
      var plus = text.lastIndexOf('+');
      if (plus <= 0) return hex.test(text) ? '0x' + text.replace(/^0x/i, '').toUpperCase() : null;

      var name = text.slice(0, plus).trim().toLowerCase();
      var off = text.slice(plus + 1).trim();
      if (!hex.test(off)) return null;
      var m = modules.filter(function (x) { return String(x.NAME).toLowerCase() === name; })[0];
      if (!m || !m.BASE) return null;
      return '0x' + (parseInt(m.BASE, 16) + parseInt(off, 16)).toString(16).toUpperCase();
    }

    function search() {
      return (address.value.indexOf('+') > 0 ? ready : Promise.resolve()).then(function () {
        var at = resolve(address.value);
        if (!at) {
          NX.clear(results).appendChild(ui.notice('Give the address in hex, or as a loaded module plus an offset (eboot.bin+0x1F00).', 'danger'));
          return;
        }

        lastPid = proc.pid();
        names.reset();
        var p = { pid: lastPid, address: at, module: scope.value, data: data.box.checked ? 1 : 0, max: max.value };
        if (size.value.trim()) p.size = size.value.trim();

        NX.clear(results).appendChild(h('div.muted', 'Searching ' + (scope.value === 'all' ? 'all code' : scope.value === 'main' ? 'the executable' : scope.value) + ' for ' + at + '...'));
        return NX.api('find_xrefs', p, { timeout: 300000 }).then(function (r) {
          last = r;
          show(r);
        }, function (err) {
          last = null;
          NX.clear(results).appendChild(ui.notice(ui.errorText(err), 'danger'));
        });
      });
    }

    function show(r) {
      var scanned = NX.fmt.bytes(r.CODE_SCANNED) + ' of code' +
        (r.DATA_SEARCHED ? ' and ' + NX.fmt.bytes(r.DATA_SCANNED) + ' of data' : '') +
        ' in ' + r.TIME_MS + ' ms' + (r.UNREADABLE ? ', ' + NX.fmt.bytes(r.UNREADABLE) + ' unreadable' : '');

      NX.clear(results).appendChild(h('div.stack.fill',
        h('div.row',
          ui.badge(NX.fmt.num(r.COUNT) + ' reference' + (r.COUNT === 1 ? '' : 's') + (r.TRUNCATED ? ' (capped)' : ''), r.COUNT ? 'ok' : ''),
          h('span.small.muted', scanned)),
        ui.table([
          {
            label: 'Address', render: function (row) {
              var where = names.label(row.ADDRESS);
              return h('div', h('span.mono', row.ADDRESS), where ? h('div.small.muted.mono', where) : null);
            }
          },
          {
            label: 'Kind', render: function (row) {
              var k = XREF_KINDS[row.KIND] || [row.KIND, ''];
              return ui.badge(k[0], k[1]);
            }
          },
          { key: 'BYTES', label: 'Bytes', mono: true },
          {
            label: '', render: function (row) {
              return ui.button('View', function () {
                NX.memoryTarget = { pid: lastPid, address: row.ADDRESS };
                NX.emit('memory-view');
              }, { size: 'sm', tone: 'ghost' });
            }
          }
        ], r.RESULTS || [], { maxHeight: '45vh', emptyTitle: 'No references' })));
    }

    var el = h('div.stack.fill',
      ui.line('2fr 110px 1fr 110px auto',
        ui.field('Address', address),
        ui.field('Size', size),
        ui.field('Search in', scope),
        ui.field('Results', max),
        ui.button('Find', search, { tone: 'primary', icon: 'search' })),
      h('div.row', data,
        h('span.small.muted', 'Address in hex or module+offset. Size widens it to a range (a struct or array). ' +
          'Pointers in data are searched in one module, not in All code.')),
      results);

    if (preset.address) search();

    el.cleanup = function () { proc.removeEventListener('change', fillScopes); };
    return el;
  }

  var TOOLS = [['viewer', 'Editor', editor], ['regions', 'Allocate', regions],
    ['watch', 'Watch list', watcher], ['aob', 'AOB scan', aob], ['values', 'Value scan', values],
    ['refs', 'References', refs]];

  NX.page({
    id: 'memory',
    title: 'Memory',
    subtitle: 'Edit, watch and scan process memory',
    icon: 'memory',
    section: 'process',

    render: function (root) {
      var proc = ui.processPicker({ pid: NX.memoryTarget && NX.memoryTarget.pid });
      var body = h('div.fill');
      var current = null;
      var tabs;

      function show(id) {
        if (current && current.cleanup) current.cleanup();
        var tool = TOOLS.filter(function (t) { return t[0] === id; })[0];
        current = tool[2](proc);
        NX.clear(body).appendChild(current);
      }

      var start = NX.memoryTool || 'viewer';
      NX.memoryTool = null;

      tabs = ui.tabs(TOOLS.map(function (t) { return [t[0], t[1]]; }), start, show);
      proc.style.width = '22.9rem';

      var download = ui.button('Download executable', function () {
        return ui.dumpModule(proc.pid());
      }, { icon: 'disk', size: 'sm', title: 'Save the executable from memory to this device', errorTitle: 'Cannot dump' });

      root.appendChild(ui.card({
        class: 'fill', title: 'Process memory', icon: 'memory',
        actions: h('div.row', download, proc)
      }, h('div.fill', tabs, body)));
      show(start);

      var off = NX.on('memory-view', function () {
        tabs.firstChild.click();
      });

      var offRefs = NX.on('memory-refs', function () {
        tabs.children[TOOLS.map(function (t) { return t[0]; }).indexOf('refs')].click();
      });

      return function () {
        off();
        offRefs();
        if (current && current.cleanup) current.cleanup();
      };
    }
  });
})();
