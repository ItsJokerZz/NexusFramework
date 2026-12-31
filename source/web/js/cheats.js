(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  var REPO = 'https://raw.githubusercontent.com/GoldHEN/GoldHEN_Cheat_Repository/main/';
  var LOCAL = '/data/GoldHEN/cheats/';
  var index = null;

  function hex(text) {
    return ui.parseHex(String(text || '')) || '';
  }

  function offsetOf(text) {
    return parseInt(String(text || '0').trim().replace(/^0x/i, ''), 16) || 0;
  }

  function parseJson(text) {
    var d = JSON.parse(text);
    return {
      name: d.name || '', id: d.id || '', version: d.version || '', process: d.process || '',
      credits: [].concat(d.credits || []),
      mods: (d.mods || []).map(function (m) {
        return {
          name: m.name || '?', type: m.type === 'button' ? 'button' : 'checkbox',
          lines: (m.memory || []).map(function (l) {
            return { offset: offsetOf(l.offset), section: null, on: hex(l.on), off: hex(l.off) };
          })
        };
      })
    };
  }

  function parseShn(text) {
    var end = text.lastIndexOf('</Trainer>');
    if (end >= 0) text = text.slice(0, end + 10);
    text = text.replace(/[\x00-\x08\x0B\x0C\x0E-\x1F]/g, '');

    var doc = new DOMParser().parseFromString(text, 'application/xml');
    var t = doc.getElementsByTagName('Trainer')[0];
    if (!t || doc.getElementsByTagName('parsererror').length) throw new Error('Not a readable .shn trainer');

    var tag = function (el, name) {
      var n = el.getElementsByTagName(name)[0];
      return n ? n.textContent : '';
    };

    return {
      name: t.getAttribute('Game') || '', id: t.getAttribute('Cusa') || '',
      version: t.getAttribute('Version') || '', process: t.getAttribute('Process') || '',
      credits: [t.getAttribute('Moder')].filter(Boolean),
      mods: Array.prototype.map.call(t.getElementsByTagName('Cheat'), function (c) {
        return {
          name: c.getAttribute('Text') || '?', type: 'checkbox',
          lines: Array.prototype.map.call(c.getElementsByTagName('Cheatline'), function (l) {
            return { offset: offsetOf(tag(l, 'Offset')), section: parseInt(tag(l, 'Section'), 10) || 0, on: hex(tag(l, 'ValueOn')), off: hex(tag(l, 'ValueOff')) };
          })
        };
      })
    };
  }

  function parse(file, text) {
    if (/\.mc4$/i.test(file)) throw new Error('.mc4 cheats are encrypted; use the .json or .shn version');
    return /\.shn$/i.test(file) ? parseShn(text) : parseJson(text);
  }

  function layout(pid) {
    return Promise.all([
      NX.api('get_all_modules', { pid: pid }),
      NX.api('get_vm_maps', { pid: pid, list: 1 })
    ]).then(function (r) {
      var mods = (r[0] && r[0].LIST) || [];
      var main = mods.filter(function (m) { return m.HANDLE === 0; })[0] || mods[0];
      if (!main || !main.BASE) throw new Error('The process has no main executable to patch');

      var base = parseInt(main.BASE, 16);
      var maps = ((r[1] && r[1].MAPS) || []).map(function (m) {
        return { start: parseInt(m.START, 16), end: parseInt(m.END, 16), name: m.NAME, prot: m.PROT };
      }).sort(function (a, b) { return a.start - b.start; });

      var home = maps.filter(function (m) { return base >= m.start && base < m.end; })[0];
      var sections = home ? maps.filter(function (m) { return m.name === home.name && m.prot && m.start >= base; })
        .map(function (m) { return m.start; }) : [base];

      return { base: base, sections: sections, module: main.NAME };
    });
  }

  function addressOf(line, lay) {
    var from = line.section === null ? lay.base : (lay.sections[line.section] !== undefined ? lay.sections[line.section] : lay.base);
    return '0x' + (from + line.offset).toString(16).toUpperCase();
  }

  function toHex(buf) {
    var out = '';
    new Uint8Array(buf).forEach(function (b) { out += (b < 16 ? '0' : '') + b.toString(16).toUpperCase(); });
    return out;
  }

  function stateOf(pid, lay, mod) {
    return Promise.all(mod.lines.map(function (l) {
      var line = { address: addressOf(l, lay), on: l.on, off: l.off, now: null, match: 'other' };
      var len = Math.max(l.on.length, l.off.length) / 2;
      if (!len) {
        line.match = 'on';
        return Promise.resolve(line);
      }
      return NX.api('read_memory', { pid: pid, address: line.address, length: len }, { raw: true }).then(function (buf) {
        line.now = toHex(buf);
        if (l.on && line.now.indexOf(l.on) === 0) line.match = 'on';
        else if (l.off && line.now.indexOf(l.off) === 0) line.match = 'off';
        return line;
      }, function (err) {
        line.error = ui.errorText(err);
        return line;
      });
    })).then(function (lines) {
      var all = function (s) { return lines.every(function (x) { return x.match === s; }); };
      var state = all('on') ? 'on' : all('off') ? 'off'
        : lines.some(function (x) { return x.match === 'other'; }) ? 'other' : 'mixed';
      return { state: state, lines: lines };
    });
  }

  function bytesEl(text, against) {
    if (!text) return h('span.muted', '--');
    var out = h('span.mono');
    for (var i = 0; i < text.length; i += 2) {
      var b = text.substr(i, 2);
      var differs = typeof against === 'string' && against.substr(i, 2) !== b;
      out.appendChild(h('span', { style: differs ? { color: 'var(--warn)', fontWeight: '600' } : null }, b));
      if (i + 2 < text.length) out.appendChild(document.createTextNode(' '));
    }
    return out;
  }

  function lineBadge(x) {
    return x.match === 'on' ? ui.badge('On', 'ok') : x.match === 'off' ? ui.badge('Off') : ui.badge('Neither', 'warn');
  }

  function compareTable(pid, result) {
    return ui.table([
      {
        label: 'Address', render: function (x) {
          return h('a.mono', {
            href: '#', title: 'Open in Memory',
            onclick: function (e) {
              e.preventDefault();
              NX.memoryTarget = { pid: pid, address: x.address };
              NX.navigate('memory');
            }
          }, x.address);
        }
      },
      { label: 'At the address now', render: function (x) { return x.error ? h('span.muted', x.error) : bytesEl(x.now); } },
      { label: 'Off (original)', render: function (x) { return bytesEl(x.off, x.now); } },
      { label: 'On (patch)', render: function (x) { return bytesEl(x.on, x.now); } },
      { label: '', render: lineBadge }
    ], result.lines, { maxHeight: '45vh' });
  }

  function compareText(result) {
    var bad = result.lines.filter(function (x) { return x.match === 'other'; }).length;
    return bad
      ? bad + ' of ' + result.lines.length + (result.lines.length === 1 ? ' line matches' : ' lines match') +
        ' neither the original nor the patched bytes. Marked bytes differ from what is at the address now.'
      : 'Every line holds either its original or its patched bytes.';
  }

  function showCompare(pid, mod, result, actions) {
    ui.modal({ title: mod.name, text: compareText(result), body: compareTable(pid, result), wide: true, actions: actions });
  }

  function apply(pid, lay, mod, enable) {
    return mod.lines.reduce(function (p, l) {
      var data = enable ? l.on : l.off;
      if (!data) return p;
      return p.then(function () {
        return NX.api('write_memory', null, { body: { pid: pid, address: addressOf(l, lay), data: data } });
      });
    }, Promise.resolve());
  }

  function repoIndex() {
    if (index) return Promise.resolve(index);
    var list = function (kind) {
      return fetch(REPO + kind + '.txt', { cache: 'no-store' }).then(function (r) {
        if (!r.ok) throw new Error('GoldHEN repository answered ' + r.status);
        return r.text();
      }).then(function (text) {
        return text.split(/\r?\n/).filter(Boolean).map(function (line) {
          var at = line.indexOf('=');
          return { file: at < 0 ? line : line.slice(0, at), title: at < 0 ? '' : line.slice(at + 1), kind: kind };
        });
      });
    };
    return Promise.all([list('json'), list('shn')]).then(function (r) {
      index = r[0].concat(r[1]);
      return index;
    });
  }

  function localFiles(tid) {
    return Promise.all(['json', 'shn'].map(function (kind) {
      return NX.api('list_dir', { path: LOCAL + kind }).then(function (r) {
        return (r.ENTRIES || []).filter(function (e) { return e.TYPE === 'file' && e.NAME.toUpperCase().indexOf(tid + '_') === 0; })
          .map(function (e) { return { file: e.NAME, kind: kind, source: 'console', path: LOCAL + kind + '/' + e.NAME }; });
      }, function () { return []; });
    })).then(function (r) { return r[0].concat(r[1]); });
  }

  function score(file, version, exec) {
    var s = 0;
    if (version && file.indexOf('_' + version) !== -1) s += 4;
    var rest = file.replace(/\.(json|shn)$/i, '').split('_').slice(2).join('_');
    if (exec && rest && rest.indexOf(exec) === 0) s += 2;
    else if (!rest || /^\d+$/.test(rest)) s += 1;
    return s;
  }

  function tab(pid, el, p) {
    var tid = String((p && p.TID) || '').toUpperCase();
    var exec = (p && p.EXEC) || '';
    var running = NX.state.app && Number(NX.state.app.PID) === Number(pid) ? NX.state.app : null;
    var version = running ? running.VER : '';

    if (!/^[A-Z]{4}\d{5}$/.test(tid)) {
      NX.clear(el).appendChild(ui.empty('gamepad', 'Not a game', 'Cheats are for game processes, which have a title ID.'));
      return Promise.resolve();
    }

    var choices = [];
    var current = null;
    var lay = null;

    var source = ui.select([['', 'Looking for cheats...']], '');
    var picker = h('input', { type: 'file', accept: '.json,.shn', style: { display: 'none' } });
    var info = h('div');
    var list = h('div');
    var saveBtn = ui.button('Save to console', saveToConsole, { size: 'sm', icon: 'disk', title: 'Copy it into GoldHEN\'s cheats folder' });
    saveBtn.style.display = 'none';
    source.style.flex = '1';

    function fillChoices() {
      while (source.options.length) source.remove(0);
      if (!choices.length) source.appendChild(h('option', { value: '' }, 'No cheats found for ' + tid));
      choices.forEach(function (c, i) {
        var where = c.source === 'console' ? 'on the console' : c.source === 'device' ? 'from this device' : 'GoldHEN repository';
        source.appendChild(h('option', { value: i }, c.file + '  -  ' + where));
      });
    }

    function find() {
      return Promise.all([
        localFiles(tid),
        repoIndex().then(function (all) {
          return all.filter(function (e) { return e.file.toUpperCase().indexOf(tid + '_') === 0; })
            .map(function (e) { return { file: e.file, kind: e.kind, source: 'repo', title: e.title }; });
        }, function (err) {
          info.appendChild(ui.notice('The GoldHEN repository is out of reach (' + err.message + '); showing the console\'s cheats only.'));
          return [];
        })
      ]).then(function (r) {
        var local = r[0];
        var online = r[1].filter(function (o) { return !local.some(function (l) { return l.file === o.file; }); });
        choices = local.concat(online).sort(function (a, b) {
          return score(b.file, version, exec) - score(a.file, version, exec) || (a.source === 'console' ? -1 : 1);
        });
        fillChoices();
        if (choices.length) return load(choices[0]);
        NX.clear(list).appendChild(ui.empty('search', 'No cheats for ' + tid, 'Upload a .json or .shn trainer from this device.'));
      });
    }

    function fetchText(c) {
      if (c.text) return Promise.resolve(c.text);
      if (c.source === 'console')
        return NX.api('download_file', { path: c.path }, { raw: true }).then(function (buf) { return NX.text(buf); });
      return fetch(REPO + c.kind + '/' + encodeURIComponent(c.file), { cache: 'no-store' }).then(function (r) {
        if (!r.ok) throw new Error('GoldHEN repository answered ' + r.status);
        return r.text();
      });
    }

    function load(c) {
      NX.clear(list).appendChild(h('div.muted', 'Loading ' + c.file + '...'));
      return Promise.all([fetchText(c), lay ? Promise.resolve(lay) : layout(pid)]).then(function (r) {
        lay = r[1];
        current = { file: c.file, text: r[0], source: c.source, kind: c.kind, cheat: parse(c.file, r[0]) };
        saveBtn.style.display = current.source === 'console' ? 'none' : '';
        drawInfo();
        return drawMods();
      }, function (err) {
        NX.clear(list).appendChild(ui.notice((err && err.message) || ui.errorText(err), 'danger'));
      });
    }

    function drawInfo() {
      var c = current.cheat;
      NX.clear(info);
      var mismatch = version && c.version && c.version !== version;
      info.appendChild(ui.kv([
        ['Game', (c.name || '--') + (c.id ? '  (' + c.id + ')' : '')],
        ['Made for', h('span', 'version ' + (c.version || '?'), mismatch ? ' ' : '', mismatch ? ui.badge('running ' + version, 'warn') : null)],
        ['Executable', (c.process || '--') + '  ·  patched at ' + lay.module + ' ' + NX.fmt.hex(lay.base)],
        ['Credits', c.credits.join(', ') || '--']
      ]));
      if (mismatch)
        info.appendChild(h('div', { style: { marginTop: '10px' } },
          ui.notice('This file is for version ' + c.version + ' and the game runs ' + version + '. Cheats that show "Does not match" find other bytes at their address and would patch the wrong code: click the badge to compare, and writing one asks first.')));
    }

    function drawMods() {
      var mods = current.cheat.mods;
      var rows = mods.map(function (m, i) { return { i: i, mod: m, state: '...', result: null }; });

      var table = ui.table([
        { key: 'name', label: 'Cheat', render: function (r) { return r.mod.name; } },
        {
          label: 'State', render: function (r) {
            if (!r.result) return h('span.muted', '...');
            var bad = r.result.lines.filter(function (x) { return x.match === 'other'; }).length;
            var badge = r.state === 'on' ? ui.badge('On', 'ok') : r.state === 'off' ? ui.badge('Off')
              : r.state === 'mixed' ? ui.badge('Partly on', 'warn')
                : ui.badge('Does not match' + (r.result.lines.length > 1 ? ' (' + bad + ' of ' + r.result.lines.length + ')' : ''), 'warn');
            return h('a', {
              href: '#', title: 'Compare the bytes at each address with the cheat\'s',
              onclick: function (e) { e.preventDefault(); showCompare(pid, r.mod, r.result); }
            }, badge);
          }
        },
        {
          label: '', render: function (r) {
            var write = function (enable) {
              return apply(pid, lay, r.mod, enable).then(function () {
                ui.toast(r.mod.name, enable ? (r.mod.type === 'button' ? 'Applied' : 'On') : 'Off');
                return refresh(r);
              });
            };
            var set = function (enable) {
              return refresh(r).then(function () {
                if (r.state !== 'other') return write(enable);
                showCompare(pid, r.mod, r.result, [
                  ['Cancel', null, 'ghost'],
                  [enable ? 'Write the patch anyway' : 'Write the original anyway', function () { return write(enable); }, 'danger']
                ]);
              });
            };
            if (r.mod.type === 'button')
              return ui.button('Apply', function () { return set(true); }, { size: 'sm', tone: 'primary' });
            return h('div.row',
              ui.button('On', function () { return set(true); }, { size: 'sm', tone: r.state === 'on' ? 'primary' : undefined }),
              ui.button('Off', function () { return set(false); }, { size: 'sm', tone: 'ghost' }));
          }
        }
      ], rows, { maxHeight: '45vh', emptyTitle: 'No cheats in this file' });

      function refresh(row) {
        return stateOf(pid, lay, row.mod).then(function (s) {
          row.state = s.state;
          row.result = s;
          table.update(rows);
        });
      }

      NX.clear(list).appendChild(h('div.stack',
        table,
        h('div.row',
          ui.button('Refresh states', function () { return Promise.all(rows.map(refresh)); }, { size: 'sm', icon: 'refresh' }),
          ui.button('Turn all off', function () {
            return rows.reduce(function (p, r) {
              return p.then(function () { return r.mod.type === 'button' || r.state !== 'on' ? null : apply(pid, lay, r.mod, false); });
            }, Promise.resolve()).then(function () { return Promise.all(rows.map(refresh)); });
          }, { size: 'sm', tone: 'ghost' }))));

      return Promise.all(rows.map(refresh));
    }

    function saveToConsole() {
      if (!current) return;
      var blob = new Blob([current.text]);
      blob.name = current.file;
      var path = LOCAL + (current.kind || (/\.shn$/i.test(current.file) ? 'shn' : 'json')) + '/' + current.file;
      return NX.upload(blob, path).then(function () {
        ui.toast('Saved to the console', path + ' - GoldHEN\'s own menu can use it too');
        current.source = 'console';
        saveBtn.style.display = 'none';
      });
    }

    source.addEventListener('change', function () {
      var c = choices[Number(source.value)];
      if (c) load(c);
    });

    picker.addEventListener('change', function () {
      var f = picker.files && picker.files[0];
      picker.value = '';
      if (!f) return;
      var reader = new FileReader();
      reader.onload = function () {
        var c = { file: f.name, kind: /\.shn$/i.test(f.name) ? 'shn' : 'json', source: 'device', text: String(reader.result) };
        choices.unshift(c);
        fillChoices();
        source.value = '0';
        load(c);
      };
      reader.readAsText(f);
    });

    NX.clear(el).appendChild(h('div.stack',
      h('div.row',
        source,
        ui.button('Upload', function () { picker.click(); }, { size: 'sm', icon: 'upload', title: 'A .json or .shn trainer from this device' }),
        saveBtn),
      info,
      list,
      picker));

    return find();
  }

  NX.cheats = { parse: parse, tab: tab };
})();
