(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  function stateBadge(state) {
    var tone = state === 'RUN' ? 'ok' : state === 'STOP' ? 'warn' : state === 'ZOMBIE' ? 'danger' : '';
    return ui.badge(state || '--', tone);
  }

  function overview(pid, el) {
    return NX.api('get_proc_details', { pid: pid }).then(function (d) {
      NX.clear(el).appendChild(ui.grid(2, [
        ui.kv([
          ['Name', d.NAME],
          ['PID / parent', d.PID + ' / ' + d.PPID],
          ['Title ID', d.TID ? h('span.mono', d.TID) : '--'],
          ['Content ID', d.CONTENT_ID ? h('span.mono.small', d.CONTENT_ID) : '--'],
          ['App ID', d.AID],
          ['State', stateBadge(d.STATE)],
          ['Threads', d.THREADS],
          ['Debugged', d.DEBUGGED ? ui.badge('Attached', 'accent') : 'No']
        ]),
        ui.kv([
          ['Virtual size', NX.fmt.bytes(d.VSIZE)],
          ['Resident', NX.fmt.num(d.RSS_PAGES) + ' pages'],
          ['Mapped', d.MAPPED !== undefined ? NX.fmt.bytes(d.MAPPED) + ' in ' + d.MAPS + ' maps' : '--'],
          ['Modules', d.MODULES],
          ['Base', d.BASE ? h('span.mono', { title: d.EXECUTABLE || '' }, d.BASE) : '--'],
          ['CPU time', NX.fmt.duration(d.RUNTIME_US)],
          ['Started', d.START ? new Date(d.START * 1000).toLocaleString() : '--'],
          ['Auth ID', d.AUTHID ? h('span.mono', d.AUTHID) : '--'],
          ['Executable', d.PATH ? h('span.mono.small', { title: d.PATH }, d.PATH) : '--']
        ])
      ]));
    });
  }

  function threads(pid, el) {
    return NX.api('get_proc_threads', { pid: pid }).then(function (r) {
      var cols = [
        { key: 'ID', label: 'TID', num: true },
        { key: 'NAME', label: 'Name' },
        { key: 'RUNTIME_US', label: 'CPU time', num: true, render: function (t) { return NX.fmt.duration(t.RUNTIME_US); } },
        { key: 'USER_US', label: 'User', num: true, render: function (t) { return NX.fmt.duration(t.USER_US); } },
        { key: 'SYSTEM_US', label: 'System', num: true, render: function (t) { return NX.fmt.duration(t.SYSTEM_US); } }
      ];

      if (r.DETAILED)
        cols.push({ key: 'STATE', label: 'State', render: function (t) { return stateBadge(t.STATE); } },
          { key: 'PRIORITY', label: 'Prio', num: true }, { key: 'WAIT', label: 'Waiting on' });

      NX.clear(el).appendChild(ui.table(cols, r.THREADS || [], { sortKey: 'RUNTIME_US', sortDir: -1, maxHeight: '45vh' }));
    });
  }

  function maps(pid, el) {
    return NX.api('get_vm_maps', { pid: pid, list: 1 }).then(function (r) {
      NX.clear(el).appendChild(ui.table([
        { key: 'START', label: 'Start', mono: true, sort: function (m) { return parseInt(m.START, 16); } },
        { key: 'END', label: 'End', mono: true },
        { key: 'SIZE', label: 'Size', num: true, sort: function (m) { return parseInt(m.SIZE, 16); }, render: function (m) { return NX.fmt.bytes(parseInt(m.SIZE, 16)); } },
        { key: 'PROT', label: 'Prot', render: function (m) { return h('span.mono', NX.fmt.prot(m.PROT)); } },
        { key: 'NAME', label: 'Name' },
        {
          label: '', render: function (m) {
            return ui.button('View', function () {
              NX.memoryTarget = { pid: pid, address: m.START };
              NX.navigate('memory');
            }, { size: 'sm', tone: 'ghost' });
          }
        }
      ], r.MAPS || [], { maxHeight: '45vh' }));
    });
  }

  function moduleArgs(entry) {
    var value = ui.input({ mono: true, placeholder: 'Optional - passed to ' + entry });
    var kind = ui.select([['text', 'Text'], ['hex', 'Hex bytes']], 'text');
    var el = ui.line('1fr 130px',
      ui.field('Arguments', value, entry + '(size, args) gets these bytes; up to 4 KB.'),
      ui.field('As', kind));

    el.params = function (into) {
      if (!value.value.trim()) return into;
      if (kind.value === 'hex') {
        var hex = ui.parseHex(value.value);
        if (!hex) throw new NX.ApiError(-4, 'The arguments are not whole hex bytes');
        into.args_hex = hex;
      } else into.args = value.value;
      return into;
    };
    return el;
  }

  function entryResult(n) {
    return n < 0 ? '0x' + (n >>> 0).toString(16).toUpperCase() : String(n);
  }

  function loadSprx(pid, label, done, known) {
    var file = ui.filePicker({ accept: '.sprx,.prx' });
    var path = ui.input({ mono: true, placeholder: '/data/plugins/plugin.prx', value: known || '' });
    var args = moduleArgs('module_start');
    var status = h('div.small.muted');
    var picker = pid ? null : ui.processPicker();
    if (picker) picker.style.width = '100%';

    function load() {
      var picked = file.files && file.files[0];
      var target = path.value.trim();
      if (!picked && !target) {
        ui.toast('Nothing to load', 'Pick a file, or give its path on the console', 'danger');
        return false;
      }

      var app = NX.state.app && Number(NX.state.app.PID) ? NX.state.app : null;
      var into = pid || (picker && picker.pid()) || (app && Number(app.PID));
      if (!into) {
        ui.toast('Pick a process', 'No game is running: choose the process to load the module into', 'danger');
        return false;
      }
      if (picker) label = picker.pid() ? picker.options[picker.selectedIndex].textContent.replace(/\s+/g, ' ').trim()
        : (app.NAME || 'the running app') + ' (PID ' + app.PID + ')';

      var request;
      try { request = args.params({ pid: into }); } catch (e) {
        ui.toast('Cannot load', e.message, 'danger');
        return false;
      }

      var located;
      if (picked) {
        status.textContent = 'Uploading ' + picked.name + ' (' + NX.fmt.bytes(picked.size) + ')...';
        located = NX.upload(picked, NX.uploadPath('plugins', picked.name)).then(function (r) { return r.PATH; });
      } else located = Promise.resolve(target);

      return located.then(function (p) {
        status.textContent = 'Loading ' + p + ' into ' + label + '...';
        request.path = p;
        return NX.api('load_module', request, { timeout: 60000 });
      }).then(function (r) {
        var name = r.NAME || String(r.MODULE).split('/').pop();
        if (r.ALREADY_LOADED && !r.LOADED_BY_NEXUS)
          ui.toast('Already loaded', name + ' (handle ' + r.HANDLE + ') was there before, loaded by the game or another tool, so Nexus will not unload it');
        else
          ui.toast(r.ALREADY_LOADED ? 'Already loaded' : 'Loaded', name + ' (handle ' + r.HANDLE + ')' +
            (r.START_RESULT !== undefined ? ', module_start returned ' + entryResult(r.START_RESULT) +
              ' with ' + r.ARGS_SIZE + ' byte' + (r.ARGS_SIZE === 1 ? '' : 's') : ''));
        if (done) done(r);
      }, function (err) {
        status.textContent = '';
        ui.toast('Could not load', ui.errorText(err), 'danger');
        return false;
      });
    }

    ui.modal({
      title: pid ? 'Load SPRX into ' + label : 'Load ' + (known ? known.split('/').pop() : 'SPRX') + ' into a process',
      body: h('div.stack',
        picker ? ui.field('Process', picker, 'The game, or any other process. The module stays until unloaded or the process exits.') : null,
        known ? null : ui.field('From this device', file),
        ui.field(known ? 'Path on the console' : 'Or a path on the console', path),
        args,
        h('div.small.muted', (known ? '' : 'Uploads go to /data/NexusFramework/plugins. ') +
          'Use the signed .sprx/.prx a plugin ships as; a plain ELF is refused. Arguments only reach a module that is not loaded yet.'),
        status),
      actions: [['Cancel', null, 'ghost'], ['Load', load, 'primary']]
    });
  }

  function modules(pid, el) {
    var symName = ui.input({ mono: true, placeholder: 'sceKernelLoadStartModule or a NID' });
    var symHandle = ui.input({ mono: true, placeholder: 'libkernel / libc when empty' });
    var symOut = h('span.mono');
    var ours = h('div');
    var list = h('div');

    function reload() {
      return NX.api('get_all_modules', { pid: pid }).then(function (r) {
        var all = r.LIST || [];
        var mine = all.filter(function (m) { return m.LOADED_BY_NEXUS; });

        var actions = function (m) {
          return h('div.row',
            ui.button('Dump', function () { return ui.dumpModule(pid, m.NAME); }, { size: 'sm', tone: 'ghost', errorTitle: 'Cannot dump' }),
            ui.button('Symbols', function () { symHandle.value = m.HANDLE; symName.focus(); }, { size: 'sm', tone: 'ghost' }),
            m.LOADED_BY_NEXUS ? ui.button('Unload', function () { unload(m); }, { size: 'sm', tone: 'ghost' }) : null);
        };

        NX.clear(ours).appendChild(ui.field('Loaded by Nexus', mine.length
          ? ui.table([
            { key: 'HANDLE', label: 'Handle', num: true },
            { key: 'NAME', label: 'Module' },
            { key: 'PATH', label: 'From', render: function (m) { return h('span.mono.small', m.PATH || '--'); } },
            { key: 'BASE', label: 'Base', mono: true },
            { label: '', render: actions }
          ], mine)
          : h('div.muted', 'Nothing yet. Load SPRX on this card, or a .sprx from Files, puts one here; only those can be unloaded.')));

        NX.clear(list).appendChild(ui.field('All modules (' + all.length + ')', ui.table([
          { key: 'HANDLE', label: 'Handle', num: true },
          { key: 'NAME', label: 'Module', render: function (m) { return h('span', m.NAME, m.LOADED_BY_NEXUS ? ' ' : '', m.LOADED_BY_NEXUS ? ui.badge('Nexus', 'ok') : null); } },
          { key: 'BASE', label: 'Base', mono: true },
          { key: 'ENTRY', label: 'Entry', mono: true },
          { label: '', render: actions }
        ], all, { maxHeight: '45vh' })));
      });
    }

    function unload(m) {
      var args = moduleArgs('module_stop');
      ui.modal({
        title: 'Unload ' + m.NAME + '?',
        text: 'The process may crash if it still uses it, or a thread of the module is still running.',
        body: args,
        actions: [['Cancel', null, 'ghost'], ['Unload', function () {
          var request;
          try { request = args.params({ pid: pid, handle: m.HANDLE }); } catch (e) {
            ui.toast('Cannot unload', e.message, 'danger');
            return false;
          }
          return NX.api('unload_module', request, { timeout: 60000 }).then(function (r) {
            ui.toast('Unloaded', m.NAME + (r && r.STOP_RESULT !== undefined ? ', module_stop returned ' + entryResult(r.STOP_RESULT) : ''));
            return reload();
          }, function (err) {
            ui.toast('Could not unload', ui.errorText(err), 'danger');
            reload();
          });
        }, 'danger']]
      });
    }

    function resolve() {
      if (!symName.value.trim()) throw new NX.ApiError(-4, 'Give a symbol name or NID');
      symOut.textContent = '';
      return NX.api('resolve_symbol', { pid: pid, name: symName.value.trim(), handle: symHandle.value.trim() }).then(function (addr) {
        symOut.textContent = addr;
      });
    }

    NX.clear(el).appendChild(h('div.stack',
      ui.line('2fr 1fr auto',
        ui.field('Resolve symbol', symName), ui.field('Module handle', symHandle),
        ui.button('Resolve', resolve, { icon: 'search' })),
      symOut,
      ours,
      list));

    return reload();
  }

  function inject(pid, el) {
    var elfPath = ui.input({ mono: true, placeholder: '/data/payload.elf' });
    var loaded = h('div');
    var images = [];

    var fn = ui.input({ mono: true, placeholder: '0x... function address' });
    var args = [1, 2, 3, 4, 5, 6].map(function (i) { return ui.input({ mono: true, placeholder: 'arg' + i }); });
    var rpcOut = h('span.mono');

    function showImages() {
      NX.clear(loaded);
      if (!images.length) return;
      loaded.appendChild(ui.table([
        { key: 'path', label: 'ELF' },
        { key: 'BASE', label: 'Base', mono: true },
        { key: 'ENTRY', label: 'Entry', mono: true },
        { key: 'SIZE', label: 'Size', num: true, render: function (i) { return NX.fmt.bytes(i.SIZE); } },
        {
          label: '', render: function (img) {
            return ui.button('Unload', function () {
              return NX.api('unload_elf', { pid: pid, base: img.BASE, size: img.SIZE }).then(function () {
                images.splice(images.indexOf(img), 1);
                showImages();
                ui.toast('Unloaded', img.path);
              });
            }, { size: 'sm', tone: 'ghost' });
          }
        }
      ], images));
    }

    var elfFile = ui.filePicker({ accept: '.elf,.bin' });

    function loadElf() {
      var picked = elfFile.files && elfFile.files[0];
      if (!picked && !elfPath.value.trim()) throw new NX.ApiError(-4, 'Pick an ELF, or give its path on the console');

      var located = picked
        ? NX.upload(picked, NX.uploadPath('payloads', picked.name)).then(function (r) { return r.PATH; })
        : Promise.resolve(elfPath.value.trim());

      return located.then(function (p) {
        return NX.api('load_elf', { pid: pid, path: p }, { timeout: 60000 }).then(function (r) {
          r.path = p;
          images.push(r);
          showImages();
          elfFile.value = '';
          ui.toast('ELF loaded', p.split('/').pop() + ' at ' + r.BASE);
        });
      });
    }

    function argParams() {
      var p = {};
      args.forEach(function (a, i) {
        var v = a.value.trim();
        if (!v) return;
        if (/^-?(0x[0-9a-f]+|\d+)$/i.test(v)) p['arg' + (i + 1)] = v;
        else if (/^".*"$/.test(v)) {
          var s = v.slice(1, -1), hex = '';
          for (var k = 0; k < s.length; k++) hex += ('0' + (s.charCodeAt(k) & 0xFF).toString(16)).slice(-2);
          p['buf' + (i + 1)] = hex + '00';
        } else p['buf' + (i + 1)] = ui.parseHex(v) || '';
      });
      return p;
    }

    function call() {
      if (!fn.value.trim()) throw new NX.ApiError(-4, 'Give a function address');
      var p = argParams();
      p.pid = pid;
      p.address = fn.value.trim();
      return NX.api('rpc_call', p, { timeout: 60000 }).then(function (ret) { rpcOut.textContent = 'Returned ' + ret; });
    }

    NX.clear(el).appendChild(h('div.stack',
      ui.notice('These run code inside PID ' + pid + '. A wrong address crashes the process.'),
      ui.line('1fr 1fr auto',
        ui.field('Load an ELF from this device', elfFile),
        ui.field('or its path on the console', elfPath),
        ui.button('Load ELF', loadElf, { tone: 'primary', icon: 'upload' })),
      loaded,
      ui.field('Call a function', h('div.stack',
        fn,
        ui.line('repeat(6, 1fr)', args),
        h('div.small.muted', 'Numbers go as they are. "text" or hex bytes are copied into the process and passed as a pointer.'))),
      h('div.row', ui.button('Call', call, { icon: 'play' }), rpcOut)));

    return Promise.resolve();
  }

  NX.loadModuleFile = function (path, done) {
    loadSprx(null, '', done, path);
  };

  var TABS = [['overview', 'Overview', overview], ['threads', 'Threads', threads],
    ['maps', 'Memory maps', maps], ['modules', 'Modules', modules], ['cheats', 'Cheats', NX.cheats.tab],
    ['inject', 'Inject', inject]];

  NX.page({
    id: 'processes',
    title: 'Processes',
    subtitle: 'Everything running on the console',
    icon: 'process',
    section: 'process',

    render: function (root) {
      var selected = null;
      var rows = [];
      var filter = ui.input({ placeholder: 'Filter by name, title ID or PID' });
      var count = h('span.badge', '--');
      var detail = h('div.split-main.hidden');

      var table = ui.table([
        { key: 'PID', label: 'PID', num: true },
        { key: 'EXEC', label: 'Name' },
        { key: 'TID', label: 'Title ID', mono: true },
        { key: 'THREADS', label: 'Threads', num: true },
        { key: 'STATE', label: 'State', render: function (p) { return stateBadge(p.STATE); } },
        { key: 'RSS_PAGES', label: 'Resident', num: true, render: function (p) { return p.RSS_PAGES !== undefined ? NX.fmt.bytes(p.RSS_PAGES * 16384) : ''; } }
      ], [], {
        sortKey: 'PID', sortDir: -1,
        onRow: function (p) { select(p); },
        selected: function (p) { return selected && p.PID === selected.PID; }
      });

      function draw() {
        var q = filter.value.trim().toLowerCase();
        var shown = rows.filter(function (p) {
          return !q || String(p.PID) === q || (p.EXEC || '').toLowerCase().indexOf(q) !== -1 || (p.TID || '').toLowerCase().indexOf(q) !== -1;
        });
        count.textContent = shown.length + ' processes';
        table.update(shown);
      }

      function load() {
        return NX.api('get_proc_list').then(function (r) {
          rows = r.LIST || [];
          draw();
        }, function (err) {
          ui.toast('Could not list processes', ui.errorText(err), 'danger');
        });
      }

      function act(command, label, danger) {
        var p = selected;
        var go = function () {
          return NX.api(command, { pid: p.PID }).then(function () { ui.toast(label, p.EXEC + ' (' + p.PID + ')'); load(); });
        };
        if (!danger) return go();
        return ui.confirm(label + ' ' + p.EXEC + '?', 'PID ' + p.PID + '. This cannot be undone.', label, 'danger')
          .then(function (ok) { if (ok) return go(); });
      }

      function select(p) {
        selected = p;
        draw();

        var tabBody = h('div', ui.empty('process', 'Loading...', ''));
        var show = function (id) {
          var tab = TABS.filter(function (t) { return t[0] === id; })[0];
          NX.clear(tabBody).appendChild(h('div.muted', 'Loading...'));
          tab[2](p.PID, tabBody, p).catch(function (err) {
            NX.clear(tabBody).appendChild(ui.notice(ui.errorText(err), NX.isMissingCommand(err) ? '' : 'danger'));
          });
        };

        var tabs = ui.tabs(TABS.map(function (t) { return [t[0], t[1]]; }), 'overview', show);

        var toModules = function () {
          var tab = Array.prototype.filter.call(tabs.children, function (t) { return t.textContent === 'Modules'; })[0];
          if (tab) tab.click();
        };

        detail.classList.remove('hidden');
        NX.clear(detail).appendChild(ui.card({
          class: 'fill',
          title: p.EXEC + '  ·  PID ' + p.PID,
          sub: p.TID ? 'Title ' + p.TID : '',
          icon: 'chip',
          actions: h('div.row',
            ui.button('Load SPRX', function () { loadSprx(p.PID, p.EXEC + ' (PID ' + p.PID + ')', toModules); }, { size: 'sm', icon: 'upload', tone: 'primary' }),
            ui.button('Debug', function () { NX.debugTarget = p.PID; NX.navigate('debugger'); }, { size: 'sm', icon: 'bug' }),
            ui.button('Memory', function () { NX.memoryTarget = { pid: p.PID }; NX.navigate('memory'); }, { size: 'sm', icon: 'memory' }),
            ui.button('Suspend', function () { return act('suspend_process', 'Suspended'); }, { size: 'sm', icon: 'pause' }),
            ui.button('Resume', function () { return act('resume_process', 'Resumed'); }, { size: 'sm', icon: 'play' }),
            ui.button('Kill', function () { return act('kill_process', 'Kill', true); }, { size: 'sm', icon: 'x', tone: 'danger' }))
        }, h('div', tabs, tabBody)));

        show('overview');
      }

      filter.addEventListener('input', draw);
      filter.style.width = '18.6rem';

      root.appendChild(h('div.split.fill',
        ui.card({ class: 'fill split-side', title: 'Processes', icon: 'process', actions: h('div.row', count, filter, ui.button('', load, { icon: 'refresh', title: 'Reload' })) }, table),
        detail));

      load().then(function () {
        var appPid = NX.state.app && Number(NX.state.app.PID);
        var app = rows.filter(function (p) { return p.PID === appPid; })[0];
        if (app) select(app);
      });
    }
  });
})();
