(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  function network(body) {
    return NX.api('get_net_info').then(function (n) {
      var rows = [
        ['Connection', n.CONNECTED === false ? ui.badge('Disconnected', 'danger') : ui.badge((n.DEVICE === 'wireless' ? 'Wi-Fi' : 'Wired'), 'ok')],
        ['IP address', n.IP ? h('span.mono', n.IP) : '--'],
        ['Subnet mask', n.NETMASK ? h('span.mono', n.NETMASK) : '--'],
        ['Gateway', n.GATEWAY ? h('span.mono', n.GATEWAY) : '--'],
        ['DNS', h('span.mono', [n.DNS1, n.DNS2].filter(Boolean).join('  ·  ') || '--')],
        ['MAC address', n.MAC ? h('span.mono', NX.secret(n.MAC)) : '--'],
        ['Addressing', n.IP_CONFIG ? n.IP_CONFIG.toUpperCase() : '--'],
        ['MTU', n.MTU || '--'],
        ['Host name', n.HOSTNAME || '--']
      ];
      if (n.DEVICE === 'wireless')
        rows.push(['Network', NX.secret(n.SSID) || '--'], ['Signal', n.SIGNAL !== undefined ? n.SIGNAL + '%' + (n.RSSI_DBM !== undefined ? '  (' + n.RSSI_DBM + ' dBm)' : '') : '--'],
          ['Channel', n.CHANNEL || '--'], ['Access point', n.BSSID ? h('span.mono', NX.secret(n.BSSID)) : '--']);
      NX.clear(body).appendChild(h('div.facts', rows.map(function (row) {
        return h('div', h('div.stat-label', row[0]), h('div.value', row[1]));
      })));
    });
  }

  function storage(body) {
    return NX.api('get_storage').then(function (r) {
      var list = (r.LIST || []).filter(function (m) { return m.TOTAL > 0; })
        .sort(function (a, b) { return b.TOTAL - a.TOTAL; });
      NX.clear(body).appendChild(ui.table([
        { key: 'MOUNT', label: 'Mounted at', mono: true },
        { key: 'TYPE', label: 'Type' },
        {
          key: 'TOTAL', label: 'Used', render: function (m) {
            var used = m.TOTAL - m.FREE;
            var pct = m.TOTAL ? used / m.TOTAL * 100 : 0;
            var meter = ui.meter(pct);
            meter.style.minWidth = '120px';
            return h('div', h('div.small', NX.fmt.bytes(used) + ' of ' + NX.fmt.bytes(m.TOTAL)), meter);
          }
        },
        { key: 'FREE', label: 'Free', num: true, render: function (m) { return NX.fmt.bytes(m.FREE); } },
        { label: '', render: function (m) { return m.READ_ONLY ? ui.badge('read-only') : ''; } },
        {
          label: '', render: function (m) {
            return ui.button('Browse', function () {
              NX.settings.set('files.path', m.MOUNT);
              NX.navigate('files');
            }, { size: 'sm', tone: 'ghost', icon: 'folder' });
          }
        }
      ], list, { maxHeight: '45vh', emptyTitle: 'Nothing mounted' }));
    });
  }

  function users(body) {
    return NX.api('get_users').then(function (r) {
      NX.clear(body).appendChild(ui.table([
        { key: 'NAME', label: 'User', render: function (u) { return h('span', u.NAME || '--', u.FOREGROUND ? ' ' : '', u.FOREGROUND ? ui.badge('using the console', 'ok') : null); } },
        { key: 'ID_HEX', label: 'User ID', mono: true }
      ], r.LIST || [], { emptyTitle: 'Nobody is signed in' }));
    });
  }

  function registryCard() {
    var key = ui.input({ mono: true, placeholder: '0x02000000' });
    var type = ui.select([['int', 'Number'], ['string', 'Text']], 'int');
    var value = ui.input({ mono: true });

    function send(change) {
      if (!key.value.trim()) throw new NX.ApiError(-4, 'Give a registry key');
      return NX.api('registry', { key: key.value.trim(), type: type.value, value: change ? value.value : undefined }).then(function (r) {
        value.value = r.VALUE;
        if (change) ui.toast('Registry changed', r.KEY);
      });
    }

    function write() {
      return ui.confirm('Change ' + key.value.trim() + '?', 'A wrong system setting can stop the console from starting properly.', 'Change', 'danger')
        .then(function (ok) { if (ok) return send(true); });
    }

    return ui.card({ title: 'Registry', sub: 'The console\'s own settings' }, h('div.stack',
      ui.line('1fr 120px auto', ui.field('Key', key), ui.field('Type', type), ui.button('Read', function () { return send(false); })),
      ui.line('1fr auto', ui.field('Value', value), ui.button('Write', write, { tone: 'danger' }))));
  }

  NX.page({
    id: 'system',
    title: 'System',
    subtitle: 'Network, storage and users',
    icon: 'chip',
    section: 'overview',

    render: function (root) {
      var cards = [
        ['Network', 'wifi', network],
        ['Storage', 'disk', storage],
        ['Users', 'user', users]
      ].map(function (c) {
        var body = h('div' + (c[0] === 'Storage' ? '.fill' : ''), h('div.muted', 'Loading...'));
        var load = function () {
          return c[2](body).then(null, function (err) {
            NX.clear(body).appendChild(ui.notice(ui.errorText(err), NX.isMissingCommand(err) ? '' : 'danger'));
          });
        };
        load();
        return ui.card({ class: c[0] === 'Storage' ? 'fill' : '', title: c[0], icon: c[1], actions: ui.button('', load, { icon: 'refresh', size: 'sm', title: 'Reload' }) }, body);
      });

      root.appendChild(h('div.stack.fill', cards[0], ui.grid(2, [cards[2], registryCard()]), cards[1]));
    }
  });
})();
