(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  function accentPicker() {
    var row = h('div.swatches');
    var picker = ui.colorPicker(NX.settings.get('accent'), function (color) { choose(color); });
    var open = false;

    function isPreset(color) {
      return NX.ACCENTS.some(function (a) { return a[0] === color; });
    }

    function swatch(name, title, onClick) {
      var el = h('button.swatch', { type: 'button', title: title, 'data-name': name, 'aria-label': title, onclick: onClick }, NX.icon('check'));
      row.appendChild(el);
      return el;
    }

    function choose(color) {
      if (NX.settings.get('rainbow')) NX.settings.set('rainbow', false);
      NX.settings.set('accent', color);
      mark();
    }

    function mark() {
      var accent = NX.settings.get('accent');
      var active = NX.settings.get('rainbow') ? 'rainbow' : isPreset(accent) ? accent : 'custom';

      Array.prototype.forEach.call(row.children, function (el) {
        var on = el.getAttribute('data-name') === active;
        el.classList.toggle('active', on);
        el.setAttribute('aria-pressed', String(on));
      });
      custom.classList.toggle('open', open);
      picker.classList.toggle('hidden', !open);
    }

    NX.ACCENTS.forEach(function (a) {
      swatch(a[0], a[1], function () {
        open = false;
        picker.set(a[0]);
        choose(a[0]);
      }).style.background = a[0];
    });

    swatch('rainbow', 'Rainbow', function () {
      open = false;
      NX.settings.set('rainbow', !NX.settings.get('rainbow'));
      mark();
    }).classList.add('swatch-rainbow');

    var custom = swatch('custom', 'Pick any colour', function () {
      open = !open;
      mark();
    });
    custom.classList.add('swatch-custom');
    custom.insertBefore(NX.icon('edit', 'swatch-edit'), custom.firstChild);

    mark();
    return h('div', row, picker);
  }

  function accessCard() {
    var list = h('textarea.textarea.mono', { rows: 3, spellcheck: false, placeholder: 'Everyone on the network' });
    var note = h('div.hint', 'One address per line. This device is always kept.');

    function show(r) {
      list.value = r.ADDRESSES.join('\n');
      note.textContent = 'One address per line. This device (' + r.YOU + ') is always kept.';
    }

    function save(addresses) {
      return NX.api('access_list', null, { body: { addresses: addresses } }).then(function (r) {
        show(r);
        ui.toast(r.RESTRICTED ? 'Only those devices can connect' : 'Everyone can connect');
      });
    }

    NX.api('access_list').then(show, function (err) { note.textContent = ui.errorText(err); });

    return ui.card({ title: 'Allowed devices', sub: 'Who can use Nexus on this console' }, h('div.stack',
      h('div.field', list, note),
      h('div.row.row-wrap',
        ui.button('Save', function () { return save(list.value.split(/[\s,]+/).filter(Boolean)); }, { tone: 'primary' }),
        ui.button('Allow everyone', function () { return save([]); }, { tone: 'ghost' }))));
  }

  function startupCard() {
    var body = h('div', h('div.muted', 'Loading...'));
    var commands = [];

    function when(item) {
      return (!item.title ? 'Nexus starts' : item.title === '*' ? 'any game starts' : item.title + ' starts') +
        (item.wait ? ', after ' + item.wait + ' s' : '');
    }

    function draw(r) {
      commands = r.COMMANDS || [];
      NX.clear(body);
      if (!commands.length) {
        body.appendChild(h('div.muted', 'Nothing runs on its own yet. Add a command to set the fan, load a module or change memory each time.'));
        return;
      }
      commands.forEach(function (item, i) {
        var params = Object.keys(item.params || {}).map(function (k) { return k + '=' + item.params[k]; }).join('  ');
        body.appendChild(h('div.event',
          h('div.event-text', h('b', item.path.replace(/^\//, '')), h('div.small.muted', 'When ' + when(item) + (params ? ' · ' + params : ''))),
          ui.button('', function () { edit(i); }, { size: 'sm', tone: 'ghost', icon: 'edit', title: 'Change' }),
          ui.button('', function () {
            return save(commands.filter(function (other) { return other !== item; }));
          }, { size: 'sm', tone: 'ghost', icon: 'trash', title: 'Remove' })));
      });
    }

    function save(next) {
      return NX.api('startup_commands', null, { body: { commands: next } }).then(draw);
    }

    function edit(i) {
      var item = commands[i] || { params: {} };
      var path = ui.input({ mono: true, value: (item.path || '').replace(/^\//, ''), placeholder: 'fan_threshold' });
      var params = h('textarea.textarea.mono', { rows: 3, spellcheck: false, placeholder: 'limit=70' });
      params.value = Object.keys(item.params || {}).map(function (k) { return k + '=' + item.params[k]; }).join('\n');
      var trigger = ui.select([['', 'Nexus starts'], ['*', 'Any game starts'], ['title', 'One game starts']],
        !item.title ? '' : item.title === '*' ? '*' : 'title');
      var title = ui.input({ mono: true, value: item.title && item.title !== '*' ? item.title : (NX.state.app && NX.state.app.TID) || '', placeholder: 'CUSA00001' });
      var titleField = ui.field('Title ID', title);
      var wait = ui.input({ type: 'number', value: item.wait || 0 });

      function toggle() { titleField.classList.toggle('hidden', trigger.value !== 'title'); }
      trigger.addEventListener('change', toggle);
      toggle();

      ui.modal({
        title: commands[i] ? 'Change command' : 'Add a command',
        text: 'Any command of the Nexus API, by its name.',
        body: h('div.stack.modal-body',
          ui.field('Command', path),
          ui.field('Parameters', params, 'One name=value per line. The game\'s process is filled in for you.'),
          ui.line('2fr 1fr', ui.field('Run when', trigger), ui.field('Wait (seconds)', wait)),
          titleField),
        actions: [['Cancel', null, 'ghost'], ['Save', function () {
          var next = { path: '/' + path.value.trim().replace(/^\//, ''), params: {} };
          params.value.split('\n').forEach(function (line) {
            var at = line.indexOf('=');
            if (at > 0) next.params[line.slice(0, at).trim()] = line.slice(at + 1).trim();
          });
          if (Number(wait.value) > 0) next.wait = Math.floor(Number(wait.value));
          if (trigger.value) next.title = trigger.value === '*' ? '*' : title.value.trim().toUpperCase();
          if (trigger.value === 'title' && !next.title) throw new NX.ApiError(-4, 'Give the game\'s title ID');

          var all = commands.slice();
          if (commands[i]) all[i] = next; else all.push(next);
          return save(all);
        }, 'primary']]
      });
    }

    NX.api('startup_commands').then(draw, function (err) { NX.clear(body).appendChild(ui.notice(ui.errorText(err))); });

    return ui.card({
      title: 'Startup commands', sub: 'Run on their own',
      actions: ui.button('Add', function () { edit(-1); }, { size: 'sm' })
    }, body);
  }

  NX.page({
    id: 'settings',
    title: 'Settings',
    subtitle: 'Preferences and versions',
    icon: 'settings',
    section: 'system',

    render: function (root) {
      var privateSwitch = ui.segmented([[false, 'Shown'], [true, 'Hidden']], NX.isPrivate(),
        function (v) { if (v !== NX.isPrivate()) NX.settings.set('private', v); });

      var prefs = ui.card({ title: 'Display', icon: 'dashboard' }, h('div.stack',
        ui.field('Temperature', ui.segmented([['C', 'Celsius'], ['F', 'Fahrenheit']], NX.settings.get('tempUnit'),
          function (v) { NX.settings.set('tempUnit', v); })),
        ui.field('Status refresh', ui.segmented([[1500, 'Fast'], [3000, 'Normal'], [8000, 'Slow']], NX.settings.get('pollMs'),
          function (v) { NX.settings.set('pollMs', v); ui.toast('Applies after a reload'); })),
        ui.field('Theme', ui.segmented([['dark', 'Dark'], ['light', 'Light']], NX.settings.get('theme'),
          function (v) { NX.settings.set('theme', v); })),
        ui.field('Accent', accentPicker()),
        ui.field('Private details', privateSwitch, 'Covers the PSID, IDPS, MAC addresses, Wi-Fi name, public addresses and emails, for screenshots and streams. Same as the eye button at the top.')
      ));

      var about = h('div');
      var aboutCard = ui.card({ title: 'About', icon: 'info' }, about);

      function showAbout() {
        NX.clear(about);
        var v = NX.state.version;
        var i = NX.state.info;
        about.appendChild(ui.kv([
          ['Payload', v ? 'NexusFramework ' + v.VERSION + ' (build ' + v.NUMBER + ', ' + v.DATE + ')' : '--'],
          ['Console', i ? i.NAME + ' · ' + i.MODEL : '--'],
          ['Firmware', i ? i.FW + ' ' + i.TYPE : '--'],
          ['PSID', i ? h('span.mono', NX.secret(i.PSID)) : '--'],
          ['IDPS', i ? h('span.mono', NX.secret(i.IDPS)) : '--']
        ]));
      }

      var offPrivacy = NX.on('settings', function (change) {
        if (change.key !== 'private') return;
        privateSwitch.children[0].classList.toggle('active', !change.value);
        privateSwitch.children[1].classList.toggle('active', change.value);
      });

      showAbout();
      var offInfo = NX.on('info', showAbout);

      var offline = NX.offline;
      var offlineBody = h('div');

      var refresh = offline.method !== 'none'
        ? ui.button('Refresh', function () {
          return offline.update().then(function () { ui.toast('Checking for a newer copy'); });
        }, { size: 'sm', icon: 'refresh' })
        : null;

      var clear = ui.button('Clear', function () {
        var info = NX.state.info;
        var ps5 = NX.platformOf(info && info.MODEL) === 'PS5';
        return ui.confirm('Clear offline copies?',
          (ps5
            ? 'Deletes all of the browser\'s saved website data - every offline copy, cookies and site settings, not only webMAN\'s. '
            : 'Deletes every page the browser keeps for offline use, not only webMAN. ') +
          'webMAN saves itself again the next time it opens.', 'Clear', 'danger')
          .then(function (yes) {
            if (!yes) return;
            return offline.clear().then(function (count) {
              if (count)
                ui.toast('Offline copies cleared', count + ' file' + (count === 1 ? '' : 's') +
                  ' removed. Close the browser to finish.');
              else
                ui.toast('Nothing to clear', 'The browser had no offline copies stored.');
            });
          });
      }, { size: 'sm', icon: 'trash', errorTitle: 'Could not clear' });

      var offlineCard = ui.card({
        title: 'Offline copy', icon: 'disk',
        sub: 'Works while Nexus is off',
        actions: h('div.row', refresh, clear)
      }, offlineBody);

      function showOffline() {
        var status = offline.status();
        NX.clear(offlineBody).appendChild(ui.kv([
          ['Method', offline.method === 'appcache' ? 'Application Cache' : 'None'],
          ['State', ui.badge(status[0], status[1])],
          ['Page version', offline.version ? h('span.mono', offline.version) : '--']
        ]));

        if (offline.note)
          offlineBody.appendChild(h('div', { style: { marginTop: '12px' } }, ui.notice(offline.note)));
      }

      showOffline();
      var offOffline = NX.on('offline', showOffline);

      var metricsBody = h('div', h('div.muted', 'Loading...'));
      var payloadCard = ui.card({
        title: 'Payload', icon: 'chip', sub: 'API on port ' + NX.API_PORT,
        actions: h('div.row', ui.button('Restart', function () {
          return ui.confirm('Restart NexusFramework?',
            'Unloads it and starts it again through the ELF loader on port 9021. Detaches any debug session first.',
            'Restart').then(function (ok) {
              if (ok) return NX.nexus.restart().then(function () { ui.toast('NexusFramework restarted'); });
            });
        }, { size: 'sm', icon: 'refresh', errorTitle: 'Could not restart' }), ui.button('Unload', function () {
          return ui.confirm('Unload NexusFramework?',
            'The API, this page\'s server and the klog stream all stop. Detaches any debug session first. ' +
            'Start Nexus at the top of the page brings it back.',
            'Unload', 'danger').then(function (ok) {
              if (ok) return NX.api('unload').then(function () { ui.toast('Payload unloaded', 'Press Start Nexus to bring it back.'); });
            });
        }, { size: 'sm', tone: 'danger', icon: 'power' }))
      }, metricsBody);

      var toolsBody = h('div', h('div.muted', 'Loading...'));
      var toolsSwitch = ui.button('Turn off', function () { return setTools(!toolsOn); }, { size: 'sm', icon: 'power' });
      var toolsOn = true;

      function showTools(s) {
        toolsOn = s.ENABLED;
        toolsSwitch.lastChild.textContent = toolsOn ? 'Turn off' : 'Turn on';

        var state = function (listening, port) {
          return listening ? ui.badge('Port ' + port, 'ok') : ui.badge(toolsOn ? 'Port ' + port + ' is taken' : 'Off', toolsOn ? 'warn' : '');
        };
        NX.clear(toolsBody).appendChild(ui.kv([
          ['ps4debug and ps5debug', state(s.LISTENING, s.PORT)],
          ['Frame4', state(s.FRAME4_LISTENING, s.FRAME4_PORT)],
          ['Connected', NX.fmt.num(s.CLIENTS)]
        ]));
        if (toolsOn && !(s.LISTENING && s.FRAME4_LISTENING))
          toolsBody.appendChild(h('div', { style: { marginTop: '12px' } },
            ui.notice('Another debugger payload holds the port. Restart the console without it to use this one.')));
      }

      function loadTools() {
        return NX.api('ps4debug_server').then(showTools, function (err) {
          NX.clear(toolsBody).appendChild(ui.notice(ui.errorText(err)));
        });
      }

      function setTools(on) {
        return NX.api('ps4debug_server', { enabled: on ? 1 : 0 }).then(function (s) {
          showTools(s);
          ui.toast(on ? 'Tool server on' : 'Tool server off', 'Kept after a restart.');
        });
      }

      var toolsCard = ui.card({
        title: 'ps4debug tools', icon: 'link', sub: 'For PS4 Cheater, Reaper Studio and the like', actions: toolsSwitch
      }, toolsBody);
      loadTools();

      var stopMetrics = ui.poll(function () {
        return NX.api('metrics').then(function (m) {
          NX.clear(metricsBody).appendChild(ui.kv([
            ['Requests', NX.fmt.num(m.REQUESTS)],
            ['Per second', (Number(m.RPS) || 0).toFixed(2)],
            ['Average latency', (Number(m.LATENCY) / 1000 || 0).toFixed(2) + ' ms'],
            ['Up for', NX.fmt.duration((Number(m.UPTIME) || 0) * 1e6)],
            ['Library connected', m.CONNECTED ? ui.badge('Yes', 'ok') : 'No']
          ]));
        }, function (err) {
          NX.clear(metricsBody).appendChild(ui.notice(ui.errorText(err)));
        });
      }, 5000);

      root.appendChild(ui.columns([prefs, aboutCard, offlineCard, payloadCard, toolsCard, accessCard(), startupCard()], 31));

      return function () {
        offInfo();
        offPrivacy();
        offOffline();
        stopMetrics();
      };
    }
  });
})();
