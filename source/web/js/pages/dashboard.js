(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  function nowPanel() {
    var back = h('div.now-back');
    var art = h('div.now-art');
    var kind = h('div.now-kind', 'Connecting');
    var name = h('div.now-name', h('span.skeleton', { style: { width: '14rem' } }));
    var facts = h('div.now-facts');
    var actions = h('div.now-actions');
    var console = h('div.now-console');
    var shown = null;

    var el = h('section.now', back, h('div.now-shade'), art, h('div.now-text', kind, name, facts, actions), console);

    function fill(target, parts) {
      NX.clear(target);
      parts.forEach(function (part) { if (part) target.appendChild(h('span', part)); });
    }

    function showArt(tid) {
      NX.clear(art);
      back.classList.remove('on');
      if (!tid) {
        var mark = ui.platformMark(NX.platform());
        if (mark) art.appendChild(mark);
        return;
      }
      NX.appIcon(tid).then(function (url) {
        if (shown !== tid) return;
        NX.clear(art).appendChild(h('img', { src: url, alt: '' }));
        back.style.backgroundImage = 'url(' + url + ')';
        back.classList.add('on');
      }, function () { });
    }

    function open(page, pid) {
      return function () {
        if (page === 'memory') NX.memoryTarget = { pid: pid };
        NX.navigate(page);
      };
    }

    el.showConsole = function (info) {
      if (!info) return;
      NX.clear(console);
      var mark = ui.platformMark(NX.platformOf(info.MODEL));
      if (mark) console.appendChild(mark);
      console.appendChild(h('b', info.NAME || 'PlayStation'));
      [info.USER, info.IP, [info.MODEL, info.FW, info.TYPE].filter(Boolean).join(' · '), info.UPTIME ? 'Up ' + info.UPTIME : ''].forEach(function (line) {
        if (line) console.appendChild(h('div.now-facts', line));
      });
      if (!shown) showArt('');
    };

    el.showApp = function (app) {
      var game = !!(app && app.TID) && app.type !== 'DAEMON';
      var tid = game ? app.TID : '';
      var key = tid + (app ? app.PID : '');
      if (el.key === key) return;
      el.key = key;
      shown = tid;
      showArt(tid);

      kind.textContent = game ? 'Now running' : 'Nothing is running';
      name.textContent = game ? app.NAME || app.TID : 'Home screen';
      fill(facts, game ? [app.TID, app.VER ? 'Version ' + app.VER : '', app.REGION, 'PID ' + app.PID] : []);
      NX.clear(actions);

      if (!game) {
        actions.appendChild(ui.button('Open an application', open('apps'), { tone: 'primary' }));
        return;
      }
      actions.appendChild(ui.button('Memory', open('memory', app.PID), { tone: 'primary' }));
      actions.appendChild(ui.button('Debugger', open('debugger')));
      actions.appendChild(ui.button('Close game', function () {
        return ui.confirm('Close ' + (app.NAME || app.TID) + '?', 'Anything not saved is lost.', 'Close game', 'danger').then(function (ok) {
          if (ok) return NX.api('exit_app').then(function () { ui.toast('Game closed'); if (NX.refreshStatus) setTimeout(NX.refreshStatus, 1500); });
        });
      }));
    };

    return el;
  }

  function coresCard() {
    var bars = h('div.cores');
    var fills = [];

    for (var i = 0; i < 8; i++) {
      var fill = h('div.core-fill');
      fills.push(fill);
      bars.appendChild(h('div.core', fill, h('div.core-label', String(i))));
    }

    var avg = h('span.muted', '--');
    var card = ui.card({ class: 'fill', title: 'CPU cores', actions: avg }, bars);

    card.update = function (cores, average) {
      (cores || []).forEach(function (v, i) {
        if (fills[i]) fills[i].style.height = Math.max(3, Math.min(100, v)) + '%';
      });
      avg.textContent = (Number(average) || 0).toFixed(1) + '% average';
    };

    return card;
  }

  function graph(title, unit, names) {
    var KEEP = 120;
    var SVG = 'http://www.w3.org/2000/svg';
    var history = [[], []];
    var svg = document.createElementNS(SVG, 'svg');
    svg.setAttribute('viewBox', '0 0 100 100');
    svg.setAttribute('preserveAspectRatio', 'none');

    [25, 50, 75].forEach(function (y) {
      var line = document.createElementNS(SVG, 'line');
      line.setAttribute('x1', 0);
      line.setAttribute('x2', 100);
      line.setAttribute('y1', y);
      line.setAttribute('y2', y);
      svg.appendChild(line);
    });
    var paths = ['first', 'second'].map(function (name) {
      var path = document.createElementNS(SVG, 'path');
      path.setAttribute('class', name);
      svg.appendChild(path);
      return path;
    });
    var legends = names.map(function (name, i) { return h('span.legend' + (i ? '.second' : ''), name); });

    var card = ui.card({ class: 'fill', title: title, actions: h('div.row', legends) }, h('div.graph', svg));
    card.add = function (values) {
      values.forEach(function (value, i) {
        value = Number(value);
        if (isNaN(value)) return;
        history[i].push(Math.max(0, Math.min(100, value)));
        if (history[i].length > KEEP) history[i].shift();
        legends[i].textContent = names[i] + ' ' + (unit === 'C' ? NX.fmt.temp(value) : Math.round(value) + '%');
        paths[i].setAttribute('d', history[i].map(function (v, n) {
          var x = 100 - (history[i].length - 1 - n) * 100 / (KEEP - 1);
          return (n ? 'L' : 'M') + x.toFixed(2) + ' ' + (100 - v).toFixed(2);
        }).join(''));
      });
    };
    return card;
  }

  function temperature(label) {
    var stat = ui.stat({ label: label, meter: true });
    stat.update = function (value) {
      if (value === undefined) return;
      stat.set(NX.fmt.temp(value), '', value >= 80 ? 'Hot' : value >= 70 ? 'Warm' : 'Normal', value);
    };
    return stat;
  }

  var NOTIFY_ICONS = [
    ['', 'NexusFramework logo'], ['notification', 'Notification'], ['information', 'Information'], ['system', 'System'],
    ['messages', 'Message'], ['friend', 'Friend'], ['person', 'Avatar'], ['party', 'Party'], ['people', 'Community'],
    ['trophies', 'Trophy'], ['trophy_grade1_platinum', 'Platinum trophy'], ['trophy_grade2_gold', 'Gold trophy'],
    ['trophy_grade3_silver', 'Silver trophy'], ['trophy_grade4_bronze', 'Bronze trophy'], ['tournament', 'Tournament'],
    ['date', 'Event'], ['game', 'Game'], ['download', 'Download'], ['upload', 'Upload'], ['network', 'Network'],
    ['capture_still', 'Screenshot'], ['video', 'Recording'], ['broadcast', 'Broadcast'], ['share_play', 'Share Play'],
    ['ps_plus', 'PS Plus'], ['mic', 'Microphone'], ['keyboard', 'Keyboard'], ['ps5_wireless_controller', 'Controller'],
    ['battery_low', 'Low battery'], ['battery_full', 'Full battery'], ['no_operation_allowed', 'Not allowed']
  ];

  function notifyCard() {
    var msg = ui.input({ placeholder: 'Message to show on the console' });
    var sub = ui.input({ placeholder: 'Second line (optional)' });
    var icon = ui.select(NOTIFY_ICONS, '');
    icon.title = 'Icon';
    var label = ui.input({ placeholder: 'Button text' });
    var uri = ui.input({ mono: true, placeholder: 'pssettings:play?...' });
    var extra = h('div', ui.line('1fr 1fr 1.4fr', sub, label, uri));

    function send() {
      if (!msg.value.trim()) return;
      var ps5 = NX.state.platform === 'PS5';
      var p = { msg: msg.value, icon: icon.value };
      if (ps5) {
        p.sub = sub.value.trim();
        if (label.value.trim() || uri.value.trim()) {
          p.action = label.value.trim();
          p.uri = uri.value.trim();
        }
      }
      return NX.api('send_notify', p).then(function () {
        ui.toast('Notification sent', msg.value);
        [msg, sub, label, uri].forEach(function (field) { field.value = ''; });
      });
    }

    msg.addEventListener('keydown', function (e) { if (e.keyCode === 13) send(); });

    function platform() {
      extra.style.display = NX.state.platform === 'PS5' ? '' : 'none';
    }
    platform();
    var off = NX.on('info', function () {
      if (!document.body.contains(extra)) return off();
      platform();
    });

    return ui.card({ title: 'Send a notification' }, h('div.stack',
      ui.line('1fr 1fr auto', msg, icon, ui.button('Send', send, { tone: 'primary' })), extra));
  }

  function actionsCard() {
    var uri = ui.input({ placeholder: 'pssettings:play?mode=settings', mono: true });
    var ps5 = NX.state.platform === 'PS5';
    var fanInfo = { CURRENT: ps5 ? 91 : 79, DEFAULT: ps5 ? 91 : 79, MIN: ps5 ? 50 : 40, MAX: ps5 ? 95 : 79 };
    var fan = h('select.select');
    var light = ui.select([['on', 'On'], ['standby', 'Rest mode'], ['standby_boot', 'Waking up'],
      ['standby_shutdown', 'Going to rest'], ['shutdown', 'Turning off']], 'on');

    function fanOptions(info) {
      var temps = [];
      for (var t = info.MIN; t <= info.MAX; t += 5) temps.push(t);
      [info.DEFAULT, info.CURRENT, info.MAX].forEach(function (t) { if (temps.indexOf(t) < 0) temps.push(t); });
      temps.sort(function (a, b) { return a - b; });
      NX.clear(fan);
      temps.forEach(function (t) {
        var opt = h('option', { value: t }, t + '°C' + (t === info.DEFAULT ? ' (default)' : ''));
        if (t === info.CURRENT) opt.selected = true;
        fan.appendChild(opt);
      });
    }
    fanOptions(fanInfo);
    NX.api('fan_threshold').then(function (info) {
      if (info && info.CURRENT) fanOptions(info);
    }).catch(function () { });

    function power(action, label) {
      return ui.confirm(label + '?', 'The console will ' + label.toLowerCase() + ' right away.', label, 'danger')
        .then(function (ok) {
          if (ok) return NX.api('system_state', { action: action }).then(function () { ui.toast(label, 'Sent to the console'); });
        });
    }

    function restartHome() {
      return ui.confirm('Restart the home screen?', 'The console closes its home screen and starts it again. The running game may close too.', 'Restart', 'danger')
        .then(function (ok) {
          if (!ok) return;
          return NX.api('get_proc_list').then(function (r) {
            var home = (r.LIST || []).filter(function (p) { return p.EXEC === 'SceShellUI'; })[0];
            if (!home) throw new Error('The home screen is not running');
            return NX.api('kill_process', { pid: home.PID });
          }).then(function () { ui.toast('Home screen restarting'); });
        });
    }

    function eject() {
      return NX.api('system_state', { action: 'eject' }).then(function () { ui.toast('Disc ejected'); });
    }

    return ui.card({ title: 'Console controls' }, h('div.stack',
      h('div.row.row-wrap',
        ui.button('Rest mode', function () { return power('standby', 'Enter rest mode'); }),
        ui.button('Restart', function () { return power('reboot', 'Restart'); }),
        ui.button('Turn off', function () { return power('turnoff', 'Turn off'); }, { tone: 'danger' }),
        ui.button('Restart home screen', restartHome),
        ui.button('Eject disc', eject)),

      ui.line('1fr 1fr',
        ui.field('Fan threshold', h('div.row', fan, ui.button('Apply', function () {
          return NX.api('fan_threshold', { limit: fan.value }).then(function (info) {
            if (info && info.CURRENT) fanOptions(info);
            ui.toast('Fan threshold set', fan.value + '°C');
          });
        }))),
        ui.field('Front light', h('div.row', light, ui.button('Apply', function () {
          return NX.api('set_led', { state: light.value }).then(function () { ui.toast('Front light set'); });
        })))),

      ui.field('Buzzer', h('div.row.row-wrap',
        ui.button('Beep', function () { return NX.api('ring_buzzer', { type: 1 }); }),
        ui.button('Double', function () { return NX.api('ring_buzzer', { type: 2 }); }),
        ui.button('Triple', function () { return NX.api('ring_buzzer', { type: 3 }); }),
        ui.button('Stop', function () { return NX.api('ring_buzzer', { type: 0 }); }, { tone: 'ghost' }))),

      ui.field('Open a system link', h('div.row', uri, ui.button('Open', function () {
        if (!uri.value.trim()) return;
        return NX.api('launch_uri', { uri: uri.value.trim() }).then(function () { ui.toast('Opened', uri.value.trim()); });
      })))
    ));
  }

  NX.page({
    id: 'dashboard',
    title: 'Dashboard',
    subtitle: 'Console status and quick controls',
    icon: 'dashboard',
    section: 'overview',

    render: function (root) {
      var top = nowPanel();
      var cpu = ui.stat({ label: 'CPU load', meter: true });
      var ram = ui.stat({ label: 'System memory', meter: true });
      var vram = ui.stat({ label: 'Video memory', meter: true });
      var disk = ui.stat({ label: 'Storage', meter: true });
      var cores = coresCard();
      var cpuTemp = temperature('CPU');
      var socTemp = temperature('SoC');
      var heatGraph = graph('Temperature', 'C', ['CPU', 'SoC']);
      var loadGraph = graph('Load', '%', ['CPU', 'Memory']);
      top.classList.add('with-graphs');
      var statsNotice = h('div');

      root.appendChild(h('div.stack.fill',
        top,
        statsNotice,
        h('div.vitals', cpuTemp, socTemp, cpu, ram, vram, disk),
        h('div.graphs', loadGraph, heatGraph),
        ui.grid(2, [actionsCard(), h('div.stack.fill', cores, notifyCard())])
      ));

      function showInfo(info) {
        top.showConsole(info);
        if (info && info.DISK) {
          var pct = Number(info.DISK['%']) || 0;
          disk.set(pct, '%', (info.DISK.FREE ? info.DISK.FREE + ' free of ' : '') + (info.DISK.TOTAL || ''), pct);
        }
      }

      function showTemps(t) {
        if (!t) return;
        cpuTemp.update(t.CPU);
        socTemp.update(t.SOC);
      }

      if (NX.state.info) showInfo(NX.state.info);
      var offInfo = NX.on('info', showInfo);
      var offStatus = NX.on('status', function (s) {
        if (!s) return;
        showTemps(s.temps);
        top.showApp(s.app);
      });

      if (NX.state.app) top.showApp(NX.state.app);

      var stop = ui.poll(function () {
        return NX.api('get_sys_stats', null, { timeout: 6000 }).then(function (s) {
          NX.clear(statsNotice);

          var avg = Number(s.CPU && s.CPU.AVERAGE) || 0;
          cpu.set(avg.toFixed(1), '%', (s.THREADS || 0) + ' threads', avg);
          cores.update(s.CPU && s.CPU.CORES, avg);

          var ramPct = s.RAM && s.RAM.TOTAL ? s.RAM.USED / s.RAM.TOTAL * 100 : 0;
          if (s.RAM) ram.set(NX.fmt.num(s.RAM.USED), 'MB', 'of ' + NX.fmt.num(s.RAM.TOTAL) + ' MB', ramPct);

          var vramPct = s.VRAM && s.VRAM.TOTAL ? s.VRAM.USED / s.VRAM.TOTAL * 100 : 0;
          if (s.VRAM) vram.set(NX.fmt.num(s.VRAM.USED), 'MB', 'of ' + NX.fmt.num(s.VRAM.TOTAL) + ' MB', vramPct);

          showTemps(s.TEMPS);
          loadGraph.add([avg, ramPct]);
          if (s.TEMPS) heatGraph.add([s.TEMPS.CPU, s.TEMPS.SOC]);
        }, function (err) {
          if (!statsNotice.firstChild) statsNotice.appendChild(ui.notice(ui.errorText(err)));
        });
      }, 3000);

      if (!NX.state.info) NX.loadInfo().catch(function () { });

      return function () {
        stop();
        offInfo();
        offStatus();
      };
    }
  });
})();
