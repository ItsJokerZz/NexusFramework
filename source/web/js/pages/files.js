(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  var PLACES = [['/data', 'Data'], ['/data/NexusFramework', 'NexusFramework'], ['/mnt/usb0', 'USB 1'],
    ['/mnt/usb1', 'USB 2'], ['/user/app', 'Installed apps'], ['/system', 'System'], ['/', 'Root']];

  var IMAGE = /\.(png|jpe?g|gif|webp|bmp|svg)$/i;
  var PAYLOAD = /\.(elf|bin|self)$/i;
  var PACKAGE = /\.f?pkg$/i;
  var MODULE = /\.s?prx$/i;
  var EDIT_LIMIT = 2 * 1024 * 1024;
  var VIEW_LIMIT = 256 * 1024;
  var LIVE_MS = 2000;
  var COPY_MS = 1000;
  var WALK_TIMEOUT = 30000;

  function join(dir, name) {
    return (dir === '/' ? '' : dir) + '/' + name;
  }

  function parent(path) {
    var at = path.lastIndexOf('/');
    return at <= 0 ? '/' : path.slice(0, at);
  }

  function modeText(e) {
    var m = Number(e.MODE) || 0;
    var s = e.TYPE === 'dir' ? 'd' : e.LINK ? 'l' : '-';
    for (var shift = 6; shift >= 0; shift -= 3) {
      var b = (m >> shift) & 7;
      s += (b & 4 ? 'r' : '-') + (b & 2 ? 'w' : '-') + (b & 1 ? 'x' : '-');
    }
    return s;
  }

  function looksText(bytes) {
    for (var i = 0; i < bytes.length && i < 8192; i++)
      if (bytes[i] === 0) return false;
    return true;
  }

  function utf8(text) {
    if (window.TextEncoder) return new TextEncoder().encode(text);
    var out = unescape(encodeURIComponent(text));
    var bytes = new Uint8Array(out.length);
    for (var i = 0; i < out.length; i++) bytes[i] = out.charCodeAt(i);
    return bytes;
  }

  var ARCHIVE = /\.zip$/i;
  var JOBS = {
    copy: ['Copying', 'Copied', 'Copy failed', 'Copy cancelled'],
    checksum: ['Checking', 'Checked', 'Check failed', 'Check cancelled'],
    extract: ['Extracting', 'Extracted', 'Extract failed', 'Extract cancelled'],
    download: ['Downloading', 'Downloaded', 'Download failed', 'Download cancelled']
  };

  NX.page({
    id: 'files',
    title: 'Files',
    subtitle: 'Browse, view, edit and download the console\'s files',
    icon: 'folder',
    section: 'system',

    render: function (root) {
      var path = NX.settings.get('files.path') || '/data';
      var entries = [];
      var listed = '';
      var stopLive = null;
      var closeViewer = null;
      var stopViewer = null;
      var stopCopies = null;
      var copies = h('div.stack');
      var seen = {};

      var where = ui.input({ mono: true, value: path });
      var crumbs = h('div.crumbs');
      var count = h('span.badge', '--');
      var filter = ui.input({ placeholder: 'Filter' });
      var live = ui.check('Live', false);
      var picker = h('input', { type: 'file', multiple: true, style: { display: 'none' } });
      var places = ui.select([['', 'Go to...']].concat(PLACES.map(function (p) { return [p[0], p[1] + '  ' + p[0]]; })), '');
      var body = h('div.fill');
      filter.style.width = '11.4rem';
      places.style.width = '15.0rem';

      function download(full) {
        if (!NX.canDownload())
          return Promise.reject(new NX.ApiError(-4, 'The console\'s own browser cannot save files. Open webMAN on a computer or phone.'));
        NX.download('download_file', { path: full });
        ui.toast('Download started', full.split('/').pop());
      }

      function install(full, name) {
        return ui.confirm('Install ' + name + '?', 'The console installs it in the background. Progress is on the Payloads page.', 'Install').then(function (ok) {
          if (ok) return NX.installPackage(full).then(function () { ui.toast('Installing', name); });
        });
      }

      var table = ui.table([
        {
          key: 'NAME', label: 'Name', render: function (e) {
            var exec = e.TYPE === 'file' && (Number(e.MODE) & 73);
            return h('span.file-name' + (exec ? '.exec' : ''), NX.icon(e.TYPE === 'dir' ? 'folder' : IMAGE.test(e.NAME) ? 'eye' : 'file'), e.NAME,
              e.LINK ? h('span.small.muted', ' link') : null);
          }, sort: function (e) { return (e.TYPE === 'dir' ? '0' : '1') + e.NAME.toLowerCase(); }
        },
        { key: 'SIZE', label: 'Size', num: true, render: function (e) { return e.TYPE === 'dir' ? '' : NX.fmt.bytes(e.SIZE); } },
        { key: 'MTIME', label: 'Modified', num: true, wide: true, render: function (e) { return e.MTIME ? new Date(e.MTIME * 1000).toLocaleString() : ''; } },
        { key: 'MODE', label: 'Attributes', wide: true, render: function (e) { return h('span.mono.small', modeText(e)); } },
        {
          label: '', render: function (e) {
            var full = join(path, e.NAME);
            return h('div.row.file-actions',
              e.TYPE === 'file' && MODULE.test(e.NAME) ? ui.button('', function (ev) { ev.stopPropagation(); NX.loadModuleFile(full); }, { size: 'sm', tone: 'ghost', icon: 'chip', title: 'Load into a process' }) : null,
              e.TYPE === 'file' && PAYLOAD.test(e.NAME) ? ui.button('', function (ev) { ev.stopPropagation(); return NX.sendPayloadFile(full); }, { size: 'sm', tone: 'ghost', icon: 'send', title: 'Run through the payload loader' }) : null,
              e.TYPE === 'file' && PACKAGE.test(e.NAME) ? ui.button('', function (ev) { ev.stopPropagation(); return install(full, e.NAME); }, { size: 'sm', tone: 'ghost', icon: 'layers', title: 'Install' }) : null,
              e.TYPE === 'file' && ARCHIVE.test(e.NAME) ? ui.button('', function (ev) { ev.stopPropagation(); extract(full, e.NAME); }, { size: 'sm', tone: 'ghost', icon: 'folder', title: 'Extract' }) : null,
              e.TYPE !== 'dir' ? ui.button('', function (ev) { ev.stopPropagation(); return download(full); }, { size: 'sm', tone: 'ghost', icon: 'download', title: 'Download to this device' }) : null,
              ui.button('', function (ev) { ev.stopPropagation(); details(full, e); }, { size: 'sm', tone: 'ghost', icon: 'info', title: 'Size and permissions' }),
              ui.button('', function (ev) { ev.stopPropagation(); copy(full, e.NAME); }, { size: 'sm', tone: 'ghost', icon: 'copy', title: 'Copy' }),
              ui.button('', function (ev) { ev.stopPropagation(); return rename(full, e.NAME); }, { size: 'sm', tone: 'ghost', icon: 'edit', title: 'Rename' }),
              ui.button('', function (ev) { ev.stopPropagation(); return remove(full, e); }, { size: 'sm', tone: 'ghost', icon: 'trash', title: 'Delete' }));
          }
        }
      ], [], {
        emptyTitle: 'Empty folder',
        onRow: function (e) {
          if (e.TYPE === 'dir') go(join(path, e.NAME));
          else open(join(path, e.NAME), e);
        }
      });

      function drawCrumbs(at) {
        NX.clear(crumbs);
        var parts = at.split('/').filter(Boolean);
        var acc = '';
        crumbs.appendChild(h('a', { href: '#', onclick: function (ev) { ev.preventDefault(); go('/'); } }, '/'));
        parts.forEach(function (p, i) {
          acc += '/' + p;
          var target = acc;
          if (i) crumbs.appendChild(h('span.muted', ' / '));
          crumbs.appendChild(i === parts.length - 1 && !closeViewer
            ? h('b', (p))
            : h('a', { href: '#', onclick: function (ev) { ev.preventDefault(); go(target); } }, (p)));
        });
      }

      function draw() {
        var q = filter.value.trim().toLowerCase();
        var shown = entries.filter(function (e) { return !q || e.NAME.toLowerCase().indexOf(q) !== -1; });
        count.textContent = shown.length + ' item' + (shown.length === 1 ? '' : 's');
        table.update(shown);
      }

      function showList() {
        if (body.firstChild !== table) NX.clear(body).appendChild(table);
      }

      function list(target, quiet) {
        var from = path;
        return NX.api('list_dir', { path: target }).then(function (r) {
          if (quiet && (path !== from || closeViewer)) return true;
          var text = JSON.stringify(r.ENTRIES || []);
          if (quiet && text === listed && r.PATH === path) return true;
          listed = text;
          if (!quiet) filter.value = '';
          path = r.PATH;
          entries = r.ENTRIES || [];
          where.value = path;
              NX.settings.set('files.path', path);
          drawCrumbs(path);
          draw();
          return true;
        }, function (err) {
          if (!quiet) ui.toast('Cannot open ' + target, ui.errorText(err), 'danger');
          return false;
        });
      }

      function go(target) {
        return leaveViewer().then(function (ok) {
          if (!ok) return false;
          showList();
          return list(target);
        });
      }

      function reload() { return list(path); }

      live.box.addEventListener('change', function () {
        if (stopLive) { stopLive(); stopLive = null; }
        if (live.box.checked) stopLive = ui.poll(function () { if (!closeViewer) return list(path, true); }, LIVE_MS);
      });

      function leaveViewer() {
        if (!closeViewer) return Promise.resolve(true);
        return closeViewer().then(function (ok) {
          if (ok) {
            if (stopViewer) stopViewer();
            closeViewer = stopViewer = null;
          }
          return ok;
        });
      }

      function open(full, e) {
        var name = full.split('/').pop();
        var back = ui.button('Back', function () {
          return leaveViewer().then(function (ok) {
            if (ok) { showList(); drawCrumbs(path); }
          });
        }, { icon: 'prev' });
        var head = h('div.row.file-head', back, h('b.file-title', name), h('span.small.muted', NX.fmt.bytes(e.SIZE)), h('div.spacer'));
        var view = h('div.stack', head);
        var stopFollow = null;

        closeViewer = function () { return Promise.resolve(true); };
        stopViewer = function () { if (stopFollow) stopFollow(); stopFollow = null; };
        NX.clear(body).appendChild(view);
        drawCrumbs(path);
        crumbs.appendChild(h('span.muted', ' / '));
        crumbs.appendChild(h('b', name));

        if (MODULE.test(name))
          head.appendChild(ui.button('Load into a process', function () { NX.loadModuleFile(full); }, { size: 'sm', icon: 'chip', tone: 'primary' }));
        head.appendChild(ui.button('Download', function () { return download(full); }, { size: 'sm', icon: 'download' }));

        if (IMAGE.test(name)) {
          view.appendChild(h('div.file-image', h('img', { src: NX.apiUrl('download_file', { path: full }), alt: name })));
          return;
        }

        var note = h('div');
        view.appendChild(note);

        NX.api('download_file', { path: full, length: EDIT_LIMIT + 1 }, { raw: true }).then(function (buf) {
          var bytes = new Uint8Array(buf);
          if (!looksText(bytes)) {
            note.appendChild(ui.notice('A binary file. Download it, or open it as text anyway.'));
            head.appendChild(ui.button('Open as text', function () { NX.clear(note); showText(bytes, true); }, { size: 'sm', tone: 'ghost' }));
            return;
          }
          showText(bytes, false);
        }, function (err) {
          note.appendChild(ui.notice(ui.errorText(err), 'danger'));
        });

        function showText(bytes, forced) {
          var tooBig = e.SIZE > EDIT_LIMIT;
          var text = NX.text(tooBig ? bytes.subarray(0, VIEW_LIMIT) : bytes);
          var crlf = text.indexOf('\r\n') !== -1;
          var area = h('textarea.textarea.mono.file-editor', { spellcheck: false });
          var state = h('span.small.muted');
          var original = text.replace(/\r\n/g, '\n');
          area.value = original;

          var dirty = function () { return area.value !== original; };
          var mark = function () {
            state.textContent = tooBig ? 'Read-only: first ' + NX.fmt.bytes(VIEW_LIMIT) + ' of ' + NX.fmt.bytes(e.SIZE)
              : dirty() ? 'Unsaved changes' : (crlf ? 'CRLF' : 'LF') + ' line endings';
            save.disabled = tooBig || !dirty();
            revert.disabled = !dirty();
          };

          if (tooBig) area.readOnly = true;

          var save = ui.button('Save', function () {
            var out = crlf ? area.value.replace(/\n/g, '\r\n') : area.value;
            var blob = new Blob([utf8(out)]);
            blob.name = name;
            return NX.upload(blob, full).then(function (r) {
              original = area.value;
              e.SIZE = r.SIZE;
              mark();
              ui.toast('Saved', full);
            });
          }, { size: 'sm', icon: 'disk', tone: 'primary' });

          var revert = ui.button('Revert', function () { area.value = original; mark(); }, { size: 'sm', tone: 'ghost' });

          var follow = ui.check('Live', false);
          follow.box.addEventListener('change', function () {
            if (stopFollow) { stopFollow(); stopFollow = null; }
            if (!follow.box.checked) return;
            stopFollow = ui.poll(function () {
              if (dirty()) return;
              var params = tooBig ? { path: full, tail: VIEW_LIMIT } : { path: full, length: EDIT_LIMIT + 1 };
              return NX.api('download_file', params, { raw: true }).then(function (buf) {
                var fresh = NX.text(new Uint8Array(buf)).replace(/\r\n/g, '\n');
                if (fresh === original || dirty()) return;
                var atEnd = area.scrollTop + area.clientHeight >= area.scrollHeight - 20;
                original = area.value = fresh;
                if (atEnd) area.scrollTop = area.scrollHeight;
                mark();
              });
            }, LIVE_MS);
          });

          area.addEventListener('input', mark);
          area.addEventListener('keydown', function (ev) {
            if ((ev.ctrlKey || ev.metaKey) && ev.keyCode === 83) {
              ev.preventDefault();
              if (!save.disabled) save.click();
            }
          });

          head.appendChild(follow);
          head.appendChild(revert);
          head.appendChild(save);
          view.appendChild(area);
          view.appendChild(h('div.row', state, forced ? h('span.small.muted', ' - opened as text') : null));
          mark();

          closeViewer = function () {
            if (!dirty()) return Promise.resolve(true);
            return ui.confirm('Discard your changes to ' + name + '?', 'They have not been saved to the console.', 'Discard', 'danger');
          };
        }
      }

      function rename(full, name) {
        var input = ui.input({ value: name });
        ui.modal({
          title: 'Rename ' + name,
          body: ui.field('New name', input),
          actions: [['Cancel', null, 'ghost'], ['Rename', function () {
            var next = input.value.trim();
            if (!next || next === name) return;
            if (next.indexOf('/') !== -1) { ui.toast('A name cannot contain /', '', 'danger'); return false; }
            return NX.api('rename_path', { from: full, to: join(path, next) }).then(function () {
              ui.toast('Renamed', name + ' to ' + next);
              return reload();
            });
          }, 'primary']]
        });
        setTimeout(function () { input.focus(); input.select(); }, 50);
      }

      function remove(full, e) {
        return ui.confirm('Delete ' + e.NAME + '?',
          (e.TYPE === 'dir' ? 'The folder and everything in it are' : 'It is') + ' deleted from the console for good.', 'Delete', 'danger')
          .then(function (ok) {
            if (!ok) return;
            return NX.api('delete_path', { path: full }, { timeout: 120000 }).then(function (r) {
              ui.toast('Deleted', e.NAME + (e.TYPE === 'dir' ? ' (' + r.FILES + ' files)' : ''));
              return reload();
            });
          });
      }

      function askName(title, hint, make) {
        var input = ui.input({ placeholder: hint });
        ui.modal({
          title: title + ' in ' + path,
          body: ui.field('Name', input),
          actions: [['Cancel', null, 'ghost'], ['Create', function () {
            var name = input.value.trim();
            if (!name) return false;
            if (name.indexOf('/') !== -1) { ui.toast('A name cannot contain /', '', 'danger'); return false; }
            return make(name);
          }, 'primary']]
        });
        setTimeout(function () { input.focus(); }, 50);
      }

      function newFolder() {
        askName('New folder', 'New folder', function (name) {
          return NX.api('make_dir', { path: join(path, name) }).then(reload);
        });
      }

      function newFile() {
        askName('New file', 'notes.txt', function (name) {
          if (entries.some(function (e) { return e.NAME === name; })) {
            ui.toast(name + ' already exists', '', 'danger');
            return false;
          }
          var blob = new Blob([]);
          blob.name = name;
          return NX.upload(blob, join(path, name)).then(reload).then(function () {
            open(join(path, name), { NAME: name, TYPE: 'file', SIZE: 0 });
          });
        });
      }

      function measure(full) {
        return NX.api('path_size', { path: full }, { timeout: WALK_TIMEOUT }).then(function (r) {
          return (r.COMPLETE ? '' : 'Over ') + NX.fmt.bytes(r.SIZE) + ' in ' + r.FILES + ' file' + (r.FILES === 1 ? '' : 's') +
            (r.FOLDERS ? ' and ' + r.FOLDERS + ' folder' + (r.FOLDERS === 1 ? '' : 's') : '');
        }, function (err) { return ui.errorText(err); });
      }

      function details(full, e) {
        var dir = e.TYPE === 'dir';
        var size = h('span', dir ? 'Measuring...' : NX.fmt.bytes(e.SIZE));
        var mode = ui.input({ mono: true, value: ('000' + (Number(e.MODE) || 0).toString(8)).slice(-4) });
        var inside = ui.check('Everything inside too', false);
        mode.style.width = '7.9rem';

        if (dir) measure(full).then(function (text) { size.textContent = text; });

        ui.modal({
          title: e.NAME,
          body: h('div.stack',
            ui.kv([
              ['Path', h('span.mono', full)],
              ['Size', size],
              ['Modified', e.MTIME ? new Date(e.MTIME * 1000).toLocaleString() : '--'],
              ['Attributes', h('span.mono', modeText(e))]
            ]),
            e.LINK ? null : ui.field('Permissions', h('div.row', mode, dir ? inside : null), 'Octal: 0777 lets everything read, write and run it.')),
          actions: [['Close', null, 'ghost']].concat(e.TYPE === 'file' ? [['Checksums', function () {
            return NX.api('hash_file', { path: full }).then(followCopies);
          }]] : [], e.LINK ? [] : [['Set permissions', function () {
            return NX.api('set_mode', { path: full, mode: mode.value.trim(), recursive: dir && inside.box.checked }, { timeout: 120000 }).then(function (r) {
              ui.toast('Permissions set', r.CHANGED + ' changed');
              return reload();
            });
          }, 'primary']])
        });
      }

      function copyName(name) {
        var taken = {};
        entries.forEach(function (e) { taken[e.NAME] = true; });
        var dot = name.lastIndexOf('.');
        var stem = dot > 0 ? name.slice(0, dot) : name;
        var tail = dot > 0 ? name.slice(dot) : '';
        var next = stem + ' copy' + tail;
        for (var i = 2; taken[next]; i++) next = stem + ' copy ' + i + tail;
        return next;
      }

      function copy(full, name) {
        var input = ui.input({ mono: true, value: join(path, copyName(name)) });
        ui.modal({
          title: h('span', 'Copy ', (name)),
          body: ui.field('Copy to', input, 'The full path of the copy, name included.'),
          actions: [['Cancel', null, 'ghost'], ['Copy', function () {
            var to = input.value.trim();
            if (!to) return false;
            return NX.api('copy_path', { from: full, to: to }).then(followCopies);
          }, 'primary']]
        });
        setTimeout(function () { input.focus(); input.select(); }, 50);
      }

      function extract(full, name) {
        var into = ui.input({ mono: true, value: join(path, name.replace(/\.[^.]+$/, '')) });
        var overwrite = ui.check('Replace files that are already there', false);
        ui.modal({
          title: 'Extract ' + name,
          body: h('div.stack.modal-body', ui.field('To folder', into), overwrite),
          actions: [['Cancel', null, 'ghost'], ['Extract', function () {
            if (!into.value.trim()) return false;
            return NX.api('extract_zip', { from: full, to: into.value.trim(), overwrite: overwrite.box.checked }).then(followCopies);
          }, 'primary']]
        });
      }

      function fetchUrl() {
        var url = ui.input({ mono: true, placeholder: 'https://example.com/file.zip' });
        var to = ui.input({ mono: true, value: join(path, '') });
        var overwrite = ui.check('Replace the file if it is already there', false);
        var named = false;

        to.addEventListener('input', function () { named = true; });
        url.addEventListener('input', function () {
          if (!named) to.value = join(path, decodeURIComponent(url.value.split(/[?#]/)[0].split('/').slice(3).pop() || ''));
        });

        ui.modal({
          title: 'Download to the console',
          body: h('div.stack.modal-body', ui.field('Web address', url), ui.field('Save as', to), overwrite),
          actions: [['Cancel', null, 'ghost'], ['Download', function () {
            if (!url.value.trim() || !to.value.trim() || /\/$/.test(to.value)) return false;
            return NX.api('fetch_url', { url: url.value.trim(), to: to.value.trim(), overwrite: overwrite.box.checked }).then(followCopies);
          }, 'primary']]
        });
        setTimeout(function () { url.focus(); }, 50);
      }

      function jobName(job) {
        return (job.KIND === 'download' ? job.TO : job.FROM).split('/').pop();
      }

      function showEnded(job) {
        var words = JOBS[job.KIND] || JOBS.copy;
        if (job.STATE === 'error') return ui.toast(words[2], job.ERROR_TEXT, 'danger');
        if (job.STATE !== 'done') return ui.toast(words[3], jobName(job));
        if (job.KIND !== 'checksum') return ui.toast(words[1], (job.TO || '').split('/').pop());

        ui.modal({
          title: jobName(job), wide: true,
          body: h('div.modal-body', ui.kv([['CRC32', h('span.mono', job.CRC32)], ['MD5', h('span.mono', job.MD5)], ['SHA256', h('span.mono', job.SHA256)]]))
        });
      }

      function isRunning(job) {
        return job.STATE === 'copying' || job.STATE === 'running';
      }

      function followCopies(job) {
        if (stopCopies) stopCopies();
        if (job) seen[job.ID] = true;

        stopCopies = ui.poll(function () {
          return NX.api('copy_status').then(function (r) {
            var running = r.LIST.filter(function (c) { return isRunning(c); });
            var ended = r.LIST.filter(function (c) { return seen[c.ID] && !isRunning(c); });
            running.forEach(function (c) { seen[c.ID] = true; });

            ended.forEach(function (c) {
              delete seen[c.ID];
              showEnded(c);
            });

            NX.clear(copies);
            running.forEach(function (c) {
              copies.appendChild(h('div.file-copy',
                h('div.row', h('span.file-title', (JOBS[c.KIND] || JOBS.copy)[0] + ' ' + jobName(c)),
                  h('span.small.muted', NX.fmt.bytes(c.DONE) + (c.TOTAL ? ' of ' + NX.fmt.bytes(c.TOTAL) : '')),
                  h('div.spacer'),
                  ui.button('Cancel', function () { return NX.api('copy_cancel', { id: c.ID }); }, { size: 'sm', tone: 'ghost', icon: 'x' })),
                ui.meter(c.TOTAL ? c.DONE * 100 / c.TOTAL : 0)));
            });

            if (!running.length) {
              stopCopies();
              stopCopies = null;
            }
            if (ended.length && !closeViewer) return list(path, true);
          });
        }, COPY_MS);
      }

      function search() {
        var input = ui.input({ value: filter.value.trim(), placeholder: 'eboot or *.pkg' });
        ui.modal({
          title: 'Search ' + path,
          body: ui.field('Name', input, 'Looks through every folder below this one. * and ? match anything.'),
          actions: [['Cancel', null, 'ghost'], ['Search', function () {
            var name = input.value.trim();
            if (!name) return false;
            var from = path;
            return NX.api('find_files', { path: from, name: name }, { timeout: WALK_TIMEOUT }).then(function (r) {
              return leaveViewer().then(function (ok) { if (ok) showResults(name, from, r); });
            });
          }, 'primary']]
        });
        setTimeout(function () { input.focus(); input.select(); }, 50);
      }

      function showResults(name, from, r) {
        var found = r.LIST || [];
        closeViewer = function () { return Promise.resolve(true); };

        NX.clear(body).appendChild(h('div.stack',
          h('div.row.file-head',
            ui.button('Back', function () {
              return leaveViewer().then(function (ok) { if (ok) { showList(); drawCrumbs(path); } });
            }, { icon: 'prev' }),
            h('b.file-title', '"' + name + '" in ' + from),
            h('span.small.muted', found.length + ' found' + (r.COMPLETE ? '' : ', there may be more: search a smaller folder'))),
          ui.table([
            {
              key: 'PATH', label: 'Path', render: function (e) {
                return h('span.file-name', NX.icon(e.TYPE === 'dir' ? 'folder' : 'file'),
                  h('span.mono', e.PATH));
              }
            },
            { key: 'SIZE', label: 'Size', num: true, render: function (e) { return e.TYPE === 'dir' ? '' : NX.fmt.bytes(e.SIZE); } },
            { key: 'MTIME', label: 'Modified', num: true, render: function (e) { return new Date(e.MTIME * 1000).toLocaleString(); } }
          ], found, {
            emptyTitle: 'Nothing found',
            onRow: function (e) { go(e.TYPE === 'dir' ? e.PATH : parent(e.PATH)); }
          })));
      }

      picker.addEventListener('change', function () {
        var files = Array.prototype.slice.call(picker.files || []);
        picker.value = '';
        files.reduce(function (p, f) {
          return p.then(function () {
            ui.toast('Uploading', f.name + ' (' + NX.fmt.bytes(f.size) + ')');
            return NX.upload(f, join(path, f.name)).then(null, function (err) {
              ui.toast('Upload failed', f.name + ': ' + ui.errorText(err), 'danger');
            });
          });
        }, Promise.resolve()).then(function () {
          if (files.length) ui.toast('Uploaded', files.length + ' file' + (files.length === 1 ? '' : 's') + ' to ' + path);
          return reload();
        });
      });

      where.addEventListener('keydown', function (ev) { if (ev.keyCode === 13) go(where.value.trim() || '/'); });
      filter.addEventListener('input', draw);
      places.addEventListener('change', function () { if (places.value) go(places.value); places.value = ''; });

      root.appendChild(ui.card({
        class: 'fill', title: 'Files', icon: 'folder',
        actions: h('div.row', count, filter, places, live)
      }, h('div.stack.fill',
        ui.line('1fr auto auto auto auto auto auto auto',
          ui.field('Path', where),
          ui.button('', function () { return go(parent(path)); }, { icon: 'up', title: 'Up a folder' }),
          ui.button('', function () { return go(path); }, { icon: 'refresh', title: 'Reload' }),
          ui.button('', search, { icon: 'search', title: 'Search this folder and below' }),
          ui.button('', newFolder, { icon: 'folder', title: 'New folder' }),
          ui.button('', newFile, { icon: 'plus', title: 'New file' }),
          ui.button('', fetchUrl, { icon: 'link', title: 'Download a web address to this folder' }),
          ui.button('Upload', function () { picker.click(); }, { icon: 'upload', tone: 'primary' })),
        crumbs,
        copies,
        body,
        picker)));

      showList();
      followCopies();

      list(path).then(function (ok) {
        if (!ok && path !== '/data') return list('/data');
      });

      return function () {
        if (stopLive) stopLive();
        if (stopViewer) stopViewer();
        if (stopCopies) stopCopies();
      };
    }
  });
})();
