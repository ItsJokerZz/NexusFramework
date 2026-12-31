(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  var INSTALL_POLL_MS = 2000;

  function sendCard(onSaved) {
    var picker = ui.filePicker({ accept: '.elf,.bin,.self', label: 'Choose payload', placeholder: 'An .elf, or a .bin for the PS4' });
    var keep = ui.check('Save it to send again later', true);
    var path = ui.input({ mono: true, placeholder: '/data/nexHEN/payloads/example.elf' });

    function save(name, data) {
      return NX.payloads.save(name, data).then(onSaved, function (err) { ui.toast('Not saved', ui.errorText(err), 'warn'); });
    }

    function sendPicked() {
      var file = picker.files && picker.files[0];
      if (!file) throw new Error('Choose a payload first');

      return NX.readFile(file).then(function (data) {
        var saved = keep.box.checked
          ? save(file.name, data)
          : Promise.resolve();

        return saved.then(function () { return NX.payloads.send(data, file.name); }).then(function (port) {
          picker.value = '';
          ui.toast('Payload sent', file.name + ' to port ' + port);
        });
      });
    }

    function sendPath() {
      var source = path.value.trim();
      if (!source) throw new Error('Give the payload\'s path on the console');

      return NX.sendPayloadFile(source).then(function (sent) {
        if (!sent || !keep.box.checked) return;
        return NX.api('download_file', { path: source }, { raw: true, timeout: 120000 }).then(function (data) {
          return save(source.split('/').pop(), data);
        });
      });
    }

    return ui.card({ title: 'Send a payload', icon: 'send', sub: 'Runs it through the console\'s payload loader' }, h('div.stack',
      ui.field('From this device', h('div.row', picker, ui.button('Send', sendPicked, { tone: 'primary', icon: 'send' }))),
      ui.field('From the console', h('div.row', path, ui.button('Send', sendPath, { icon: 'send' }))),
      keep));
  }

  function savedCard() {
    var body = h('div.fill', h('div.muted', 'Loading...'));
    var state = h('span.badge', '--');
    var listedOnline = null;

    function draw(items) {
      NX.clear(body);

      if (!items.length) {
        body.appendChild(ui.empty('disk', 'Nothing saved yet', 'Payloads you save stay here, ready to send again.'));
        return;
      }

      body.appendChild(ui.table([
        { key: 'name', label: 'Payload' },
        { key: 'size', label: 'Size', num: true, render: function (p) { return NX.fmt.bytes(p.size); } },
        { key: 'added', label: 'Saved', num: true, render: function (p) { return new Date(p.added).toLocaleDateString(); } },
        {
          label: '', render: function (p) {
            return h('div.row.file-actions',
              ui.button('Send', function () {
                return NX.payloads.read(p).then(function (data) {
                  return NX.payloads.send(data, p.name);
                }).then(function (port) {
                  ui.toast('Payload sent', p.name + ' to port ' + port);
                });
              }, { size: 'sm', tone: 'primary', icon: 'send' }),
              ui.button('', function () {
                return ui.confirm('Remove ' + p.name + '?', 'Deletes the saved copy.', 'Remove', 'danger').then(function (ok) {
                  if (ok) return NX.payloads.remove(p).then(card.reload);
                });
              }, { size: 'sm', tone: 'ghost', icon: 'trash', title: 'Remove' }));
          }
        }
      ], items, { sortKey: 'name' }));
    }

    function showState() {
      state.textContent = NX.state.online ? 'Via Nexus' : 'Direct to loader';
      state.className = 'badge ' + (NX.state.online ? 'ok' : 'warn');
    }

    var card = ui.card({
      class: 'fill', title: 'Saved payloads', icon: 'disk',
      sub: 'Kept on the console and in this browser, so they still send while NexusFramework is not running', actions: state
    }, body);

    card.reload = function () {
      listedOnline = NX.state.online;
      return NX.payloads.list().then(draw, function (err) {
        NX.clear(body).appendChild(ui.notice(ui.errorText(err)));
      });
    };
    card.showState = function () {
      showState();
      if (listedOnline !== NX.state.online) card.reload();
    };

    showState();
    card.reload();
    return card;
  }

  function packageCard() {
    var sources = h('textarea.textarea.mono', { rows: 4, spellcheck: false, placeholder: 'https://example.com/game.pkg\n/data/pkg/update.pkg' });
    var list = h('div');
    var overwrite = ui.check('Replace an installed copy (PS4)');

    function progress(item) {
      if (item.STATE === 'error' || item.STATE === 'unknown') return h('div.small', item.ERROR_TEXT || '');
      var pct = item.STATE === 'done' ? 100 : item.TOTAL ? item.DONE / item.TOTAL * 100 : 0;
      return h('div', h('div.small', item.TOTAL ? NX.fmt.bytes(item.DONE) + ' of ' + NX.fmt.bytes(item.TOTAL) : 'Starting'), ui.meter(pct));
    }

    var TONES = { done: 'ok', error: 'danger', unknown: 'warn', installing: 'accent', paused: 'warn', cancelled: 'warn' };

    function control(item, action) {
      return NX.api('install_control', { id: item.ID, action: action }, { timeout: 60000 }).then(refresh);
    }

    function actions(item) {
      if (item.STATE !== 'installing' && item.STATE !== 'paused') return null;
      var paused = item.STATE === 'paused';
      return h('div.row',
        ui.button(paused ? 'Resume' : 'Pause', function () { return control(item, paused ? 'resume' : 'pause'); }, { size: 'sm' }),
        ui.button('Cancel', function () { return control(item, 'cancel'); }, { size: 'sm', tone: 'ghost' }));
    }

    function refresh() {
      if (!NX.state.online) return Promise.resolve();
      return NX.api('install_status').then(function (r) {
        NX.clear(list);
        if (!r.COUNT) return;
        list.appendChild(ui.table([
          { key: 'NAME', label: 'Package' },
          { key: 'STATE', label: 'State', render: function (i) { return ui.badge(i.STATE, TONES[i.STATE]); } },
          { label: 'Progress', render: progress },
          { label: '', render: actions }
        ], r.LIST.slice().reverse()));
      });
    }

    function installAll() {
      var queue = sources.value.split('\n').map(function (s) { return s.trim(); }).filter(Boolean);
      if (!queue.length) throw new Error('Give at least one package');

      var failed = [];
      return queue.reduce(function (before, source) {
        return before.then(function () {
          return NX.installPackage(source, overwrite.box.checked).catch(function (err) {
            failed.push(source);
            ui.toast('Not installed', source.split('/').pop() + ': ' + ui.errorText(err), 'danger');
          });
        });
      }, Promise.resolve()).then(function () {
        sources.value = failed.join('\n');
        if (failed.length < queue.length) ui.toast('Installing', (queue.length - failed.length) + ' of ' + queue.length + ' started');
        return refresh();
      });
    }

    var card = ui.card({ title: 'Install packages', icon: 'download', sub: 'One link or console path per line' }, h('div.stack',
      sources, h('div.row', overwrite, h('div.spacer'), ui.button('Install', installAll, { tone: 'primary', icon: 'download' })), list));

    card.stop = ui.poll(refresh, INSTALL_POLL_MS);
    return card;
  }

  NX.page({
    id: 'payloads',
    title: 'Payloads',
    subtitle: 'Send payloads and install packages',
    icon: 'send',
    section: 'overview',

    render: function (root) {
      var saved = savedCard();
      var packages = packageCard();

      root.appendChild(h('div.stack.fill', ui.grid(2, [sendCard(saved.reload), packages]), saved));

      var offStatus = NX.on('status', saved.showState);
      return function () {
        offStatus();
        packages.stop();
      };
    }
  });
})();
