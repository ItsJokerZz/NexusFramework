(function () {
  'use strict';

  var NX = window.NX;

  var ELF_PORT = 9021;
  var BIN_PORT = 9090;
  var LOADER_TIMEOUT_MS = 20000;
  var PROBE_TIMEOUT_MS = 5000;
  var START_TIMEOUT_MS = 30000;
  var STOP_TIMEOUT_MS = 10000;

  var ELF_MAGIC = [0x7F, 0x45, 0x4C, 0x46];
  var SELF_MAGICS = [[0x4F, 0x15, 0x3D, 0x1D], [0x54, 0x14, 0xF5, 0xEE]];

  function loaderUrl(port, path) {
    return 'http://' + NX.host() + ':' + port + '/' + path;
  }

  function withTimeout(promise, ms) {
    return Promise.race([promise, new Promise(function (resolve, reject) {
      setTimeout(function () { reject(new NX.ApiError(-1, 'The loader did not answer in time')); }, ms || LOADER_TIMEOUT_MS);
    })]);
  }

  function startsWith(data, magic) {
    var b = new Uint8Array(data, 0, Math.min(magic.length, data.byteLength));
    return b.length === magic.length && magic.every(function (v, i) { return b[i] === v; });
  }

  function isElf(data) {
    return startsWith(data, ELF_MAGIC) || SELF_MAGICS.some(function (magic) { return startsWith(data, magic); });
  }

  function post(port, path, data) {
    return withTimeout(fetch(loaderUrl(port, path), { method: 'POST', body: data })).catch(function (err) {
      if (err instanceof NX.ApiError) throw err;
      throw new NX.ApiError(-3, (port === ELF_PORT ? 'No ELF loader' : 'No BIN loader') + ' answered on port ' + port);
    }).then(function (res) {
      if (!res.ok) throw new NX.ApiError(-2, 'The loader on port ' + port + ' refused it', 'HTTP ' + res.status);
      return port;
    });
  }

  function sendDirect(data, name) {
    if (isElf(data)) return post(ELF_PORT, encodeURIComponent(name) + '?pipe=0', data);

    if (NX.platform() === 'PS5')
      return Promise.reject(new NX.ApiError(-2, 'BIN payloads only run on the PS4', 'The PS5 takes ELF files'));

    return post(BIN_PORT, '', data);
  }

  function readServed(path) {
    return new Promise(function (resolve, reject) {
      function fail() { reject(new NX.ApiError(-3, 'There is no offline copy of ' + decodeURIComponent(path.split('/').pop().split('?')[0]))); }

      var request = new XMLHttpRequest();
      request.open('GET', path);
      request.responseType = 'arraybuffer';
      request.onload = function () {
        if (request.status === 200 && request.response) resolve(request.response);
        else fail();
      };
      request.onerror = fail;
      request.send();
    });
  }

  function served(path) {
    return readServed(NX.state.online ? path + '?' + Date.now() : path);
  }

  function waitUntil(check, ms, message) {
    var end = Date.now() + ms;

    return new Promise(function (resolve, reject) {
      (function next() {
        check().then(function (done) {
          if (done) resolve();
          else if (Date.now() > end) reject(new NX.ApiError(-1, message));
          else setTimeout(next, 500);
        });
      })();
    });
  }

  function answering() {
    return NX.api('version', null, { timeout: 3000 }).then(function () { return true; }, function () { return false; });
  }

  NX.readFile = function (file) {
    return new Promise(function (resolve, reject) {
      var reader = new FileReader();
      reader.onload = function () { resolve(reader.result); };
      reader.onerror = function () { reject(new NX.ApiError(-4, 'Could not read ' + file.name)); };
      reader.readAsArrayBuffer(file);
    });
  };

  function onConsole() {
    return served('payloads.json').then(function (data) {
      return JSON.parse(NX.text(data)).LIST.map(function (p) {
        return { name: p.NAME, size: p.SIZE, added: p.TIME * 1000, console: true };
      });
    });
  }

  function inBrowser() {
    if (!NX.store.available) return Promise.resolve([]);
    return NX.store.all('payloads').catch(function () { return []; });
  }

  NX.payloads = {
    list: function () {
      return Promise.all([onConsole().catch(function () { return []; }), inBrowser()]).then(function (r) {
        var names = {};
        r[0].forEach(function (p) { names[p.name] = true; });
        return r[0].concat(r[1].filter(function (p) { return !names[p.name]; }))
          .sort(function (a, b) { return a.name.localeCompare(b.name); });
      });
    },

    read: function (item) {
      if (item.data) return Promise.resolve(item.data);
      return served('payloads/' + encodeURIComponent(item.name)).catch(function (err) {
        if (!NX.store.available) throw err;
        return NX.store.get('payloads', item.name).then(function (kept) {
          if (!kept) throw err;
          return kept.data;
        });
      });
    },

    save: function (name, data) {
      var path = NX.uploadPath('payloads', name);
      name = path.split('/').pop();

      var kept = NX.store.available
        ? NX.store.set('payloads', name, { name: name, size: data.byteLength, added: Date.now(), data: data })
          .then(function () { return true; }, function () { return false; })
        : Promise.resolve(false);

      if (!NX.state.online)
        return kept.then(function (ok) {
          if (!ok) throw new NX.ApiError(-5, 'NexusFramework has to be running to save a payload');
        });

      return Promise.all([kept, NX.upload(new Blob([data]), path)]).then(function () {
        NX.offline.update().catch(function () { });
      });
    },

    remove: function (item) {
      var gone = NX.store.available
        ? NX.store.remove('payloads', item.name).catch(function () { })
        : Promise.resolve();

      if (!item.console) return gone;
      if (!NX.state.online)
        return Promise.reject(new NX.ApiError(-3, 'NexusFramework has to be running to remove it'));

      return Promise.all([gone, NX.api('delete_path', { path: NX.payloads.folder + item.name })]).then(function () {
        NX.offline.update().catch(function () { });
      });
    },

    folder: '/data/NexusFramework/payloads/',

    send: function (data, name) {
      if (!NX.state.online) return sendDirect(data, name);

      return NX.api('send_payload', null, { file: new Blob([data]), timeout: 60000 })
        .then(function (r) { return r.PORT; });
    }
  };

  var ownCopy = null;

  function checkedCopy(data) {
    if (!isElf(data)) throw new NX.ApiError(-4, 'The saved copy of NexusFramework is damaged');
    return data;
  }

  function readOwnCopy() {
    return served('nexus.elf').then(checkedCopy).catch(function (err) {
      if (ownCopy) return ownCopy;
      if (!NX.store.available) throw err;
      return NX.store.get('nexus', 'copy').then(function (kept) {
        if (!kept) throw err;
        return checkedCopy(kept.data);
      });
    });
  }

  function keepOwnCopy() {
    var version = NX.state.version;
    if (!version || NX.offline.method !== 'none') return;

    var build = version.NUMBER + ' ' + version.DATE;
    var kept = NX.store.available
      ? NX.store.get('nexus', 'copy').catch(function () { })
      : Promise.resolve();

    kept.then(function (copy) {
      if (copy && copy.build === build) {
        ownCopy = copy.data;
        return;
      }
      return served('nexus.elf').then(checkedCopy).then(function (data) {
        ownCopy = data;
        if (NX.store.available) return NX.store.set('nexus', 'copy', { build: build, data: data });
      });
    }).catch(function () { });
  }

  NX.on('info', keepOwnCopy);

  function launch(data) {
    return post(ELF_PORT, 'nexus.elf?pipe=0', data).then(function () {
      return waitUntil(answering, START_TIMEOUT_MS, 'NexusFramework was sent, but has not answered yet');
    }).then(function () { return NX.refreshStatus(); });
  }

  NX.nexus = {
    start: function () {
      return readOwnCopy().then(launch);
    },

    restart: function () {
      return readOwnCopy().then(function (data) {
        return withTimeout(fetch(loaderUrl(ELF_PORT, '')), PROBE_TIMEOUT_MS).catch(function () {
          throw new NX.ApiError(-3, 'No ELF loader answered on port ' + ELF_PORT, 'NexusFramework was left running');
        }).then(function () {
          return NX.api('unload');
        }).then(function () {
          return waitUntil(function () {
            return answering().then(function (up) { return !up; });
          }, STOP_TIMEOUT_MS, 'NexusFramework did not stop');
        }).then(function () {
          return launch(data);
        });
      });
    }
  };

  NX.sendPayloadFile = function (path) {
    var name = path.split('/').pop();
    return NX.ui.confirm('Send ' + name + '?', 'The console\'s payload loader runs it right away.', 'Send').then(function (ok) {
      if (!ok) return false;
      return NX.api('send_payload', { path: path }, { timeout: 60000 }).then(function (r) {
        NX.ui.toast('Payload sent', name + ' to port ' + r.PORT);
        return true;
      });
    });
  };

  NX.installPackage = function (source, overwrite) {
    var params = /^https?:/i.test(source) ? { url: source } : { path: source };
    if (overwrite) params.overwrite = 1;
    return NX.api('install_pkg', params, { timeout: 60000 });
  };
})();
