(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  var MAX_LINES = 3000;

  NX.page({
    id: 'logs',
    title: 'Console log',
    subtitle: 'The kernel log live, and the payload\'s own log',
    icon: 'log',
    section: 'system',

    render: function (root) {
      var out = h('div.log');
      var filter = ui.input({ placeholder: 'Filter lines' });
      var state = h('span.badge', 'Connecting');
      var follow = true;
      var paused = false;
      var lines = [];
      var xhr = null;
      var seen = 0;
      var retry = null;
      var closed = false;

      function classify(line) {
        return /error|fail|panic|fatal/i.test(line) ? 'err' : /warn/i.test(line) ? 'warn' : '';
      }

      function render() {
        var q = filter.value.trim().toLowerCase();
        var html = [];
        lines.forEach(function (l) {
          l = NX.redact(l);
          if (q && l.toLowerCase().indexOf(q) === -1) return;
          var safe = l.replace(/[&<>]/g, function (c) { return c === '&' ? '&amp;' : c === '<' ? '&lt;' : '&gt;'; });
          var cls = classify(l);
          html.push(cls ? '<span class="' + cls + '">' + safe + '</span>' : safe);
        });
        out.innerHTML = html.join('\n');
        if (follow) out.scrollTop = out.scrollHeight;
      }

      function push(text) {
        if (paused) return;
        text.split(/\r?\n/).forEach(function (l) { if (l.length) lines.push(l); });
        if (lines.length > MAX_LINES) lines = lines.slice(lines.length - MAX_LINES);
        render();
      }

      function connect() {
        if (closed) return;
        var host = NX.host();
        seen = 0;

        xhr = new XMLHttpRequest();
        xhr.open('GET', 'http://' + host + ':' + NX.KLOG_PORT + '/', true);

        xhr.onprogress = function () {
          state.className = 'badge ok';
          state.textContent = 'Live';
          var text = xhr.responseText;
          push(text.slice(seen));
          seen = text.length;

          if (seen > 4 * 1024 * 1024) { xhr.abort(); connect(); }
        };

        xhr.onerror = xhr.onload = function () {
          if (closed) return;
          state.className = 'badge warn';
          state.textContent = 'Reconnecting';
          retry = setTimeout(connect, 2000);
        };

        xhr.send();
      }

      out.addEventListener('scroll', function () {
        follow = out.scrollTop + out.clientHeight >= out.scrollHeight - 20;
      });

      filter.addEventListener('input', render);
      filter.style.width = '17.1rem';

      var pause = ui.button('Pause', function () {
        paused = !paused;
        pause.lastChild.textContent = paused ? 'Resume' : 'Pause';
      }, { size: 'sm', icon: 'pause' });

      var note = ui.input({ placeholder: 'Write a line to the console log' });
      function writeLine() {
        if (!note.value.trim()) return;
        return NX.api('log_message', { msg: note.value }).then(function () { note.value = ''; });
      }
      note.addEventListener('keydown', function (e) { if (e.keyCode === 13) writeLine(); });

      function canSave() {
        if (!NX.canDownload())
          throw new NX.ApiError(-4, 'The console\'s own browser cannot save files. Open webMAN on a computer or phone.');
      }

      var page = h('div.stack.fill');
      root.appendChild(page);

      page.appendChild(ui.card({
        class: 'fill', title: 'Kernel log', icon: 'log',
        actions: h('div.row', state, filter, pause,
          ui.button('Save', function () {
            canSave();
            NX.saveText('klog-' + new Date().toISOString().replace(/[:.]/g, '-') + '.txt', NX.redact(lines.join('\n')) + '\n');
          }, { size: 'sm', icon: 'download', title: 'Save these lines to this device' }),
          ui.button('Clear', function () { lines = []; render(); }, { size: 'sm', tone: 'ghost' }))
      }, h('div.stack.fill', out,
        h('div.row', note, ui.button('Write', writeLine, { icon: 'send' })))));

      var TAIL = 128 * 1024;
      var plog = h('div.log.log-short');
      var plogSize = h('span.small.muted');
      var plogFollow = true;
      var plogText = '';

      function drawPlog() {
        var text = NX.redact(plogText);
        if (plog.textContent === text) return;
        plog.textContent = text;
        if (plogFollow) plog.scrollTop = plog.scrollHeight;
      }

      plog.addEventListener('scroll', function () {
        plogFollow = plog.scrollTop + plog.clientHeight >= plog.scrollHeight - 20;
      });

      var stopPlog = ui.poll(function () {
        return NX.api('download_file', { path: NX.PAYLOAD_LOG, tail: TAIL }, { raw: true, timeout: 8000 }).then(function (buf) {
          plogText = NX.text(buf);
          drawPlog();
          plogSize.textContent = buf.byteLength >= TAIL ? 'last ' + NX.fmt.bytes(TAIL) : NX.fmt.bytes(buf.byteLength);
        }, function (err) {
          plogText = ui.errorText(err);
          drawPlog();
        });
      }, 4000);

      page.appendChild(ui.card({
        title: 'Payload log', icon: 'chip', sub: NX.PAYLOAD_LOG,
        actions: h('div.row', plogSize,
          ui.button('Download', function () {
            canSave();
            if (!NX.isPrivate()) return NX.download('download_file', { path: NX.PAYLOAD_LOG });
            return NX.api('download_file', { path: NX.PAYLOAD_LOG }, { raw: true, timeout: 60000 }).then(function (buf) {
              NX.saveText('log.txt', NX.redact(NX.text(buf)));
            });
          }, { size: 'sm', icon: 'download' }))
      }, plog));

      connect();

      var offPrivacy = NX.on('settings', function (change) {
        if (change.key !== 'private') return;
        render();
        drawPlog();
      });

      return function () {
        closed = true;
        offPrivacy();
        clearTimeout(retry);
        if (xhr) xhr.abort();
        stopPlog();
      };
    }
  });
})();
