(function () {
  'use strict';

  var NX = window.NX;

  var servedByConsole = location.port === '' || location.port === '80';

  var appCache = window.applicationCache;

  var pageVersion = document.documentElement.getAttribute('data-version');

  var queued = false;

  var off = (NX.offline = {
    method: 'none',
    note: '',
    version: '',
    progress: null,
    failed: false
  });

  if (!servedByConsole) {
    off.note = 'Only the page served by the console keeps an offline copy.';
  } else if (appCache && document.documentElement.hasAttribute('manifest')) {
    off.method = 'appcache';

    appCache.addEventListener('updateready', function () {
      try { appCache.swapCache(); } catch (e) { }
      readServedVersion(function () {
        if (off.version && off.version !== pageVersion) location.reload();
      });
      runQueued();
    });

    appCache.addEventListener('progress', function (e) {
      off.progress = e.lengthComputable ? Math.round((e.loaded / e.total) * 100) : null;
      NX.emit('offline');
    });

    ['checking', 'downloading', 'cached', 'noupdate', 'obsolete', 'error'].forEach(function (name) {
      appCache.addEventListener(name, function () {
        off.progress = null;
        off.failed = name === 'error' && !!NX.state && NX.state.online;
        NX.emit('offline');
        if (name !== 'checking' && name !== 'downloading') runQueued();
      });
    });
  } else {
    off.note = 'This browser cannot keep an offline copy.';
  }

  function readServedVersion(done) {
    var r = new XMLHttpRequest();
    r.open('GET', 'cache.manifest?' + Date.now());
    r.onload = function () {
      var m = r.status === 200 && /# webMAN (\w+)/.exec(r.responseText);
      off.version = m ? m[1] : '';
      NX.emit('offline');
      if (done) done();
    };
    r.send();
  }

  if (servedByConsole) readServedVersion();

  function runQueued() {
    if (!queued) return;
    queued = false;
    setTimeout(function () { off.update().catch(function () { }); }, 0);
  }

  off.status = function () {
    if (off.method !== 'appcache') return ['Unavailable', ''];

    if (off.failed) return ['The last update failed', 'warn'];

    switch (appCache.status) {
      case 1: return ['Saved for offline use', 'ok'];
      case 2: return ['Checking for a newer copy', 'accent'];
      case 3: return [off.progress != null ? 'Downloading ' + off.progress + '%' : 'Downloading', 'accent'];
      case 4: return ['Update ready', 'accent'];
      case 5: return ['Removed', 'warn'];
      default: return ['Not saved yet', 'warn'];
    }
  };

  off.update = function () {
    if (off.method !== 'appcache') return Promise.resolve();
    if (appCache.status === appCache.CHECKING || appCache.status === appCache.DOWNLOADING) {
      queued = true;
      return Promise.resolve();
    }
    try { appCache.update(); } catch (e) { return Promise.reject(e); }
    return Promise.resolve();
  };

  off.clear = function () {
    return NX.api('clear_web_cache').then(function (res) {
      return res && res.COUNT ? res.COUNT : 0;
    });
  };
})();
