(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  var iconCache = {};

  function loadIcon(tid) {
    if (iconCache[tid]) return iconCache[tid];

    iconCache[tid] = NX.store.get('icons', tid).catch(function () { }).then(function (stored) {
      return stored || NX.api('get_app_icon', { tid: tid }, { raw: true }).then(function (buf) {
        NX.store.set('icons', tid, buf).catch(function () { });
        return buf;
      });
    }).then(function (buf) {
      return URL.createObjectURL(new Blob([buf], { type: 'image/png' }));
    });

    iconCache[tid].catch(function () { delete iconCache[tid]; });
    return iconCache[tid];
  }

  NX.appIcon = loadIcon;

  function runningTid() {
    return NX.state.app && NX.state.app.TID ? String(NX.state.app.TID).toUpperCase() : '';
  }

  var removed = null;

  function followStatus() {
    if (!NX.refreshStatus) return;
    [600, 2000, 5000].forEach(function (ms) { setTimeout(NX.refreshStatus, ms); });
  }

  function tile(app) {
    var art = h('div.app-art', h('div.app-fallback', app.TID.slice(0, 4)));

    if (app.ICON !== false) {
      loadIcon(app.TID).then(function (url) {
        var img = h('img', { src: url, alt: '' });
        art.appendChild(img);
      }, function () { });
    }

    var badge = h('div.app-running', ui.badge('Running', 'ok'));
    var el = h('div.app-tile',
      art,
      badge,
      h('div.app-info',
        h('div.app-name', { title: app.NAME || app.TID }, app.NAME || app.TID),
        h('div.app-tid', app.TID + (app.VERSION ? '  ·  v' + app.VERSION : ''))));

    el.setRunning = function (on) {
      badge.style.display = on ? '' : 'none';
      el.classList.toggle('running', on);
    };

    el.addEventListener('click', function () { details(app); });
    return el;
  }

  function uninstall(app) {
    var name = app.NAME || app.TID;
    ui.confirm('Uninstall ' + name + '?', 'The title and its update are deleted from the console. Saved data stays.', 'Uninstall', 'danger').then(function (ok) {
      if (!ok) return;
      ui.toast('Uninstalling', name);
      NX.api('uninstall_app', { tid: app.TID }, { timeout: 120000 }).then(function () {
        ui.toast('Uninstalled', name);
        if (removed) removed();
      }, function (err) {
        ui.toast('Not uninstalled', ui.errorText(err), 'danger');
      });
    });
  }

  function details(app) {
    var running = runningTid() === app.TID.toUpperCase();
    var art = h('div.app-details-art');

    loadIcon(app.TID).then(function (url) {
      art.appendChild(h('img', { src: url, alt: '' }));
    }, function () { });

    ui.modal({
      title: app.NAME || app.TID,
      body: h('div.app-details', art,
        ui.kv([
          ['Title ID', h('span.mono', app.TID)],
          ['Version', app.VERSION],
          ['Status', running ? ui.badge('Running', 'ok') : ui.badge('Not running')]
        ])),
      actions: [
        ['Close', null, 'ghost'],
        ['Uninstall', function () { uninstall(app); }, 'danger'],
        running
          ? ['Close app', function () {
            return NX.api('exit_app').then(function () {
              ui.toast('App closed', app.NAME || app.TID);
              followStatus();
            });
          }, 'danger']
          : ['Launch', function () {
            return NX.api('launch_app', { tid: app.TID }).then(function () {
              ui.toast('Launching', app.NAME || app.TID);
              followStatus();
            });
          }, 'primary']
      ]
    });
  }

  NX.page({
    id: 'apps',
    title: 'Applications',
    subtitle: 'Installed titles',
    icon: 'apps',
    section: 'overview',

    render: function (root) {
      var search = ui.input({ placeholder: 'Search by name or title ID' });
      var count = h('span.badge', '--');
      var grid = h('div.app-grid');
      var body = h('div.fill', ui.empty('apps', 'Loading titles...', ''));
      var apps = [];
      var tiles = {};

      function markRunning() {
        var tid = runningTid();
        Object.keys(tiles).forEach(function (t) { tiles[t].setRunning(t === tid); });
      }

      function draw() {
        var q = search.value.trim().toLowerCase();
        var shown = apps.filter(function (a) {
          return !q || a.TID.toLowerCase().indexOf(q) !== -1 || (a.NAME || '').toLowerCase().indexOf(q) !== -1;
        });

        count.textContent = shown.length + (shown.length === apps.length ? '' : ' of ' + apps.length) + ' titles';
        NX.clear(grid);
        tiles = {};
        shown.forEach(function (a) {
          var t = tile(a);
          tiles[a.TID.toUpperCase()] = t;
          grid.appendChild(t);
        });
        markRunning();

        NX.clear(body).appendChild(shown.length ? grid : ui.empty('search', 'No titles match', ''));
        size();
      }

      function size() {
        var LARGEST = 26, SMALLEST = 10, GAP = 1.15, CAPTION = 5.4;
        var rem = ui.rem();
        var room = grid.clientWidth / rem;
        var count = grid.children.length;
        grid.style.gridTemplateColumns = '';
        if (!count || !(room > 0)) return;

        var view = NX.$('#view');
        var tall = (view.clientHeight - (grid.getBoundingClientRect().top - view.getBoundingClientRect().top + view.scrollTop)) / rem - 4;
        var best = 0, left = Infinity;
        for (var columns = 1; columns <= count; columns++) {
          var width = (room - GAP * (columns - 1)) / columns;
          if (width < SMALLEST) break;
          var spare = tall - Math.ceil(count / columns) * (width + CAPTION);
          if (width > LARGEST || spare < 0 || spare >= left) continue;
          best = columns;
          left = spare;
        }
        if (best) grid.style.gridTemplateColumns = 'repeat(' + best + ', minmax(0, 1fr))';
      }

      function reload() {
        return NX.store.clear('icons').catch(function () { }).then(function () {
          iconCache = {};
          return load();
        });
      }

      function load() {
        return NX.api('get_app_list', null, { timeout: 20000 }).then(function (r) {
          apps = (r.LIST || []).slice().sort(function (a, b) {
            return (a.NAME || a.TID).localeCompare(b.NAME || b.TID);
          });
          draw();
        }, function (err) {
          NX.clear(body).appendChild(ui.notice(ui.errorText(err), NX.isMissingCommand(err) ? '' : 'danger'));
          count.textContent = '--';
        });
      }

      search.addEventListener('input', draw);

      root.appendChild(ui.card({
        class: 'fill', title: 'Library', icon: 'apps',
        actions: h('div.row', count, search, ui.button('', reload, { icon: 'refresh', title: 'Reload titles and icons' }))
      }, body));

      search.style.width = '18.6rem';
      ui.onResize(body, size);
      load();
      removed = load;

      var offStatus = NX.on('status', markRunning);
      return function () {
        offStatus();
        removed = null;
      };
    }
  });
})();
