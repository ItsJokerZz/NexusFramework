(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  var SECTIONS = [
    ['overview', 'Overview'],
    ['process', 'Process'],
    ['system', 'System']
  ];

  var TABS = [['dashboard', 'Home'], ['apps', 'Apps'], ['files', 'Files'], ['memory', 'Memory']];

  NX.state = { info: null, version: null, online: false };

  NX.platform = function () {
    return NX.state.platform || NX.settings.get('platform') || '';
  };

  NX.loadInfo = function () {
    return Promise.all([
      NX.api('get_sys_info'),
      NX.api('version').catch(function () { return null; })
    ]).then(function (r) {
      NX.state.info = r[0];
      NX.state.version = r[1];
      NX.state.platform = NX.platformOf(r[0] && r[0].MODEL);
      if (NX.state.platform && NX.settings.get('platform') !== NX.state.platform)
        NX.settings.set('platform', NX.state.platform);
      if (r[0]) NX.learnSecrets([r[0].PSID, r[0].IDPS]);
      renderNav();
      if (current && !offered(current)) location.hash = '#/dashboard';
      else markActive();
      renderFoot();
      NX.emit('info', NX.state.info);
      return NX.state.info;
    });
  };

  function offered(p) {
    return !p.platforms || !NX.state.platform || p.platforms.indexOf(NX.state.platform) >= 0;
  }

  function markActive() {
    Array.prototype.forEach.call(document.querySelectorAll('.nav-item'), function (a) {
      a.classList.toggle('active', !!current && a.getAttribute('data-page') === current.id);
    });
    var tabbed = TABS.some(function (tab) { return current && tab[0] === current.id; });
    Array.prototype.forEach.call(document.querySelectorAll('.tab-item'), function (a) {
      var page = a.getAttribute('data-page');
      a.classList.toggle('active', !!current && (tabbed ? page === current.id : !page));
    });
  }

  function renderNav() {
    var nav = NX.clear(NX.$('#nav'));

    SECTIONS.forEach(function (s) {
      var pages = NX.pages.filter(function (p) { return p.section === s[0] && offered(p); });
      if (!pages.length) return;

      nav.appendChild(h('div.nav-section', s[1]));
      pages.forEach(function (p) {
        nav.appendChild(h('a.nav-item', { href: '#/' + p.id, 'data-page': p.id, title: p.title }, NX.icon(p.icon), h('span', p.title)));
      });
    });
  }

  function renderTabs() {
    var bar = NX.clear(NX.$('#tabbar'));
    TABS.forEach(function (tab) {
      var page = NX.pages.filter(function (p) { return p.id === tab[0]; })[0];
      bar.appendChild(h('a.tab-item', { href: '#/' + page.id, 'data-page': page.id }, NX.icon(page.icon), tab[1]));
    });
    bar.appendChild(h('button.tab-item', {
      type: 'button', 'data-page': '',
      onclick: function () { setMenu(!document.body.classList.contains('nav-open')); }
    }, NX.icon('menu'), 'More'));
  }

  function renderFoot() {
    var foot = NX.clear(NX.$('#sidebar-foot'));
    var info = NX.state.info;
    var ver = NX.state.version;

    if (!info) {
      foot.appendChild(h('div', 'Not connected'));
      return;
    }

    foot.appendChild(ui.platformMark(NX.state.platform));
    foot.appendChild(h('div', info.NAME || 'Console', ' · ' + (info.FW || '')));
    if (ver)
      foot.appendChild(h('div', 'NexusFramework ' + ver.VERSION + ' (build ' + ver.NUMBER + ')'));
  }

  var current = null;
  var cleanup = null;

  function setMenu(open) {
    document.body.classList.toggle('nav-open', open);
  }

  function wireMenu() {
    NX.$('#menu-btn').addEventListener('click', function () {
      setMenu(!document.body.classList.contains('nav-open'));
    });
    NX.$('#nav-backdrop').addEventListener('click', function () { setMenu(false); });
    document.addEventListener('keydown', function (e) { if (e.keyCode === 27) setMenu(false); });
  }

  function route() {
    setMenu(false);
    var id = (location.hash || '').replace(/^#\/?/, '').split('?')[0] || 'dashboard';
    var page = NX.pages.filter(function (p) { return p.id === id && offered(p); })[0] || NX.pages[0];

    if (cleanup) {
      try { cleanup(); } catch (e) { console.error(e); }
      cleanup = null;
    }

    current = page;
    markActive();

    NX.$('#page-title').textContent = page.title;
    NX.$('#page-subtitle').textContent = page.subtitle || '';

    var view = NX.clear(NX.$('#view'));
    var inner = h('div.view-inner.page-enter');
    view.appendChild(inner);
    view.scrollTop = 0;

    try {
      cleanup = page.render(inner) || null;
    } catch (e) {
      console.error(e);
      inner.appendChild(ui.notice('This page failed to load: ' + e.message, 'danger'));
    }
  }

  NX.navigate = function (id) {
    location.hash = '#/' + id;
  };

  var pills = {};

  function pill(key, icon) {
    var text = h('span.ellipsis');
    var el = h('div.pill.pill-' + key, icon ? NX.icon(icon) : h('span.dot'), text);
    el.text = text;
    pills[key] = el;
    return el;
  }

  function privacyButton() {
    var button = ui.button('', function () { NX.settings.set('private', !NX.isPrivate()); }, { size: 'sm', tone: 'ghost', icon: 'eye' });
    button.classList.add('privacy-btn');

    function show() {
      var on = NX.isPrivate();
      NX.clear(button).appendChild(NX.icon(on ? 'hidden' : 'eye'));
      button.title = on ? 'Show private details' : 'Hide private details';
      button.setAttribute('aria-label', button.title);
      button.setAttribute('aria-pressed', String(on));
    }

    NX.on('settings', function (change) { if (change.key === 'private') show(); });
    show();
    return button;
  }

  function startButton() {
    var button = ui.button('Start Nexus', function () {
      return NX.nexus.start().then(function () { ui.toast('NexusFramework is running', 'Started from the saved copy'); });
    }, { size: 'sm', tone: 'primary', icon: 'power', errorTitle: 'Could not start NexusFramework' });
    button.classList.add('start-btn');
    button.hidden = true;
    NX.on('status', function (status) { button.hidden = !!status; });
    return button;
  }

  function renderStatus() {
    var bar = NX.clear(NX.$('#status'));
    bar.appendChild(pill('app', 'gamepad'));
    bar.appendChild(pill('temp', 'temp'));
    bar.appendChild(pill('link'));
    bar.appendChild(startButton());
    bar.appendChild(privacyButton());
  }

  function setLink(state, text) {
    var p = pills.link;
    p.firstChild.className = 'dot ' + state + (state === 'ok' ? '' : ' pulse');
    NX.clear(p.text).appendChild(text instanceof Node ? text : document.createTextNode(text));
  }

  function setOffline(offline) {
    pills.app.hidden = pills.temp.hidden = offline;
  }

  function pollStatus() {
    return Promise.all([NX.api('get_temperature', null, { timeout: 5000 }), NX.api('get_proc_info', null, { timeout: 5000 })])
      .then(function (r) {
        var wasOffline = !NX.state.online;
        NX.state.online = true;
        NX.state.app = r[1];
        setOffline(false);

        setLink('ok', NX.host());
        pills.temp.text.textContent = 'CPU ' + NX.fmt.temp(r[0].CPU) + '  ·  SoC ' + NX.fmt.temp(r[0].SOC);
        pills.app.text.textContent = r[1] && r[1].NAME ? r[1].NAME : 'Home screen';
        pills.app.title = r[1] ? (r[1].TID + ' · PID ' + r[1].PID) : '';

        NX.emit('status', { temps: r[0], app: r[1] });

        if (wasOffline || !NX.state.info) return NX.loadInfo().catch(function () { });
      })
      .catch(function (err) {
        NX.state.online = false;
        setOffline(true);
        setLink('danger', 'Payload not answering');
        NX.emit('status', null);
      });
  }

  function boot() {
    renderNav();
    renderTabs();
    renderStatus();
    renderFoot();
    wireMenu();

    window.addEventListener('hashchange', route);
    route();

    ui.poll(pollStatus, NX.settings.get('pollMs'));

    NX.refreshStatus = pollStatus;
  }

  if (document.readyState === 'loading')
    document.addEventListener('DOMContentLoaded', boot);
  else
    boot();
})();
