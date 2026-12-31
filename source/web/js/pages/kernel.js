(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  NX.page({
    id: 'kernel',
    title: 'Kernel',
    subtitle: 'Read and edit kernel memory',
    icon: 'shield',
    section: 'system',

    render: function (root) {
      var base = h('span.badge.accent', '--');
      var label = h('span.small.muted', 'Base');
      var body = h('div.fill');
      var ed = null;

      function dumpKernel() {
        return ui.confirm('Dump the kernel?', 'Writes the kernel image to /data/NexusFramework on the console.', 'Dump').then(function (ok) {
          if (!ok) return;
          return NX.api('dump_kernel', null, { timeout: 180000 }).then(function () {
            ui.toast('Kernel dumped', '/data/NexusFramework');
          });
        });
      }

      function go(address) {
        if (ed && address && address.indexOf('0x') === 0) return ed.go(address);
      }

      function start(address, ps5, open) {
        ed = NX.hexEditor({
          key: 'kernel',
          wide: true,
          address: address,
          read: function (address, length) {
            return NX.api('read_kern_memory', { address: address, length: length }, { raw: true });
          },
          write: function (address, hex) {
            return NX.api('write_kern_memory', { address: address, data: hex });
          },
          confirmWrite: function (count) {
            return ui.confirm('Write ' + count + ' byte' + (count === 1 ? '' : 's') + ' to kernel memory?',
              'A bad write panics the console straight away.', 'Write', 'danger');
          }
        });
        NX.clear(body).appendChild(h('div.stack.fill',
          ps5 && !open
            ? ui.notice('The kernel\'s code is execute-only on the PS5, so reads and writes there, or where no RAM is mapped, are refused. Kernel data, kernel heap and the direct map can be read and written.')
            : ui.notice('Reading an unmapped kernel address can panic the console. Stay near the kernel base or addresses you know are mapped.'),
          ed));
      }

      var actions = h('div.row', label, base,
        ui.button('Go', function () { return go(base.textContent); }, { size: 'sm', tone: 'ghost' }));

      var maps = h('div', h('div.muted', 'Every range the kernel has mapped, with the RAM behind it.'));

      function loadMaps() {
        NX.clear(maps).appendChild(h('div.muted', 'Walking the kernel\'s page tables...'));
        return NX.api('get_kern_maps', null, { timeout: 60000 }).then(function (r) {
          NX.clear(maps).appendChild(ui.table([
            { key: 'NAME', label: 'Name' },
            { key: 'START', label: 'Start', mono: true },
            { key: 'END', label: 'End', mono: true },
            { key: 'PHYSICAL', label: 'Physical', mono: true },
            {
              label: 'Access', mono: true, render: function (m) {
                return (m.PROT & 1 ? 'r' : '-') + (m.PROT & 2 ? 'w' : '-') + (m.PROT & 4 ? 'x' : '-');
              }
            },
            { label: '', render: function (m) { return ui.button('View', function () { return go(m.START); }, { size: 'sm', tone: 'ghost' }); } }
          ], r.LIST || [], { maxHeight: '45vh', emptyTitle: 'Nothing found' }));
          if (r.TRUNCATED) maps.appendChild(h('div.small.muted', 'The list was cut short.'));
        }, function (err) {
          NX.clear(maps).appendChild(ui.notice(ui.errorText(err), 'danger'));
        });
      }

      var msr = ui.input({ mono: true, value: '0xC0000082' });
      var msrValue = h('span.mono', 'Not read yet');

      function readMsr() {
        if (!msr.value.trim()) throw new NX.ApiError(-4, 'Give a register number');
        return NX.api('read_msr', { register: msr.value.trim() }).then(function (r) { msrValue.textContent = r.VALUE; });
      }
      msr.addEventListener('keydown', function (e) { if (e.keyCode === 13) readMsr().catch(function (err) { ui.toast('Not read', ui.errorText(err), 'danger'); }); });

      var pattern = ui.input({ mono: true, placeholder: '48 8B ?? 05' });
      var from = ui.input({ mono: true, placeholder: 'Kernel data' });
      var length = ui.input({ mono: true, placeholder: 'To its end' });
      var found = h('div');

      function search() {
        if (!pattern.value.trim()) throw new NX.ApiError(-4, 'Give a byte pattern');
        return NX.api('find_kern_memory', {
          pattern: pattern.value.trim(), address: from.value.trim(), length: length.value.trim()
        }, { timeout: 120000 }).then(function (r) {
          NX.clear(found).appendChild(ui.table([
            { key: 'address', label: r.COUNT + ' found in ' + NX.fmt.bytes(r.SCANNED) + (r.TRUNCATED ? ', there are more' : ''), mono: true },
            { label: '', render: function (m) { return h('div.row.file-actions', ui.button('View', function () { return go(m.address); }, { size: 'sm', tone: 'ghost' })); } }
          ], r.RESULTS.map(function (address) { return { address: address }; }), { maxHeight: '45vh', emptyTitle: 'No matches' }));
        });
      }

      root.appendChild(h('div.stack.fill',
        ui.card({ class: 'fill', title: 'Kernel memory', icon: 'shield', actions: actions }, body),
        ui.columns([
          ui.card({ title: 'Memory map', icon: 'layers', actions: ui.button('Load', loadMaps, { size: 'sm', icon: 'refresh' }) }, maps),
          ui.card({ title: 'Find bytes' }, h('div.stack',
            ui.line('2fr 1fr 1fr auto', ui.field('Pattern', pattern), ui.field('From', from), ui.field('Length', length),
              ui.button('Search', search, { tone: 'primary' })), found)),
          ui.card({ title: 'Processor register (MSR)' }, ui.line('1fr auto 1fr',
            ui.field('Register', msr), ui.button('Read', readMsr), ui.field('Value', h('div.readout', msrValue))))
        ], 30, 2)));

      NX.api('get_kern_layout').then(function (l) {
        var ps5 = !!l.DATA && !/^0x0*$/i.test(l.DATA);
        var at = ps5 ? l.DATA : l.TEXT;

        label.textContent = ps5 ? 'Data' : 'Base';
        base.textContent = at;

        if (!ps5 || l.CODE_OPEN) {
          actions.appendChild(ui.button('Download', function () { return ui.dumpKernel(); }, { size: 'sm', icon: 'disk', title: 'Save the kernel image to this device', errorTitle: 'Cannot dump' }));
          actions.appendChild(ui.button('Dump to drive', dumpKernel, { size: 'sm', tone: 'ghost', title: 'Write it to /data/NexusFramework on the console' }));
        }

        start(at, ps5, l.CODE_OPEN);
      }, function (err) {
        base.textContent = 'unknown';
        NX.clear(body).appendChild(ui.notice(ui.errorText(err), 'danger'));
      });

      return function () { if (ed) ed.cleanup(); };
    }
  });
})();
