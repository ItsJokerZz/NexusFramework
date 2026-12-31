(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;

  var FILTER_FROM = 12;
  var TYPING_MS = 800;
  var MARGIN = 8;
  var KEY = { TAB: 9, ENTER: 13, ESC: 27, SPACE: 32, PAGE_UP: 33, PAGE_DOWN: 34, END: 35, HOME: 36, UP: 38, DOWN: 40, F4: 115 };

  var open = null;
  var touched = 0;

  function fire(el, type) {
    var event = document.createEvent('HTMLEvents');
    event.initEvent(type, true, false);
    el.dispatchEvent(event);
  }

  function close(focus) {
    if (!open) return;
    var was = open;
    open = null;
    if (was.menu.parentNode) was.menu.parentNode.removeChild(was.menu);
    was.select.classList.remove('open');
    was.select.setAttribute('aria-expanded', 'false');
    if (focus) was.select.focus();
  }

  function shown() {
    return open.items.filter(function (item) { return !item.el.classList.contains('hidden'); });
  }

  function mark(item) {
    if (open.active) open.active.el.classList.remove('active');
    open.active = item || null;
    if (!item) return;

    item.el.classList.add('active');
    var list = open.list;
    var top = item.el.offsetTop - list.offsetTop;
    if (top < list.scrollTop) list.scrollTop = top;
    else if (top + item.el.offsetHeight > list.scrollTop + list.clientHeight)
      list.scrollTop = top + item.el.offsetHeight - list.clientHeight;
  }

  function move(by) {
    var items = shown();
    if (!items.length) return;
    var at = items.indexOf(open.active);
    mark(items[Math.max(0, Math.min(items.length - 1, at < 0 ? 0 : at + by))]);
  }

  function pick(item) {
    if (!item || item.option.disabled) return;
    var select = open.select;
    var changed = select.value !== item.option.value || !item.option.selected;
    close(true);
    if (!changed) return;

    if (item.option.parentNode === select) item.option.selected = true;
    else select.value = item.option.value;
    fire(select, 'input');
    fire(select, 'change');
  }

  function place() {
    var box = open.select.getBoundingClientRect();
    var below = window.innerHeight - box.bottom - MARGIN * 2;
    var above = box.top - MARGIN * 2;
    var menu = open.menu;

    menu.style.maxHeight = '';
    menu.style.minWidth = box.width + 'px';
    menu.style.maxWidth = window.innerWidth - MARGIN * 2 + 'px';

    var up = menu.offsetHeight > below && above > below;
    menu.style.maxHeight = Math.min(menu.offsetHeight, up ? above : below) + 'px';
    menu.style.left = Math.max(MARGIN, Math.min(box.left, window.innerWidth - menu.offsetWidth - MARGIN)) + 'px';
    menu.style.top = (up ? box.top - menu.offsetHeight - 4 : box.bottom + 4) + 'px';
  }

  function show(select) {
    close();

    var list = h('div.menu-list', { role: 'listbox' });
    var search = select.options.length >= FILTER_FROM ? h('input.input', { type: 'text', placeholder: 'Find', spellcheck: false }) : null;
    var menu = h('div.menu', search, list);

    open = { select: select, menu: menu, list: list, items: [], active: null, typed: '', at: 0 };
    open.items = Array.prototype.map.call(select.options, function (option) {
      var item = { option: option, text: option.textContent };
      item.el = h('div.menu-item' + (option.selected ? '.selected' : '') + (option.disabled ? '.disabled' : ''),
        { role: 'option' }, h('span', item.text), NX.icon('check'));
      item.el.addEventListener('mousemove', function () { if (open && open.active !== item) mark(item); });
      item.el.addEventListener('click', function () { pick(item); });
      list.appendChild(item.el);
      return item;
    });

    select.classList.add('open');
    select.setAttribute('aria-expanded', 'true');
    document.body.appendChild(menu);
    place();
    mark(open.items[select.selectedIndex]);

    if (search) {
      search.addEventListener('input', function () {
        var wanted = search.value.trim().toLowerCase();
        open.items.forEach(function (item) {
          item.el.classList.toggle('hidden', !!wanted && item.text.toLowerCase().indexOf(wanted) < 0);
        });
        mark(shown()[0]);
      });
      search.focus();
    }
  }

  function type(letter) {
    var now = Date.now();
    open.typed = now - open.at > TYPING_MS ? letter : open.typed + letter;
    open.at = now;
    var found = open.items.filter(function (item) { return item.text.toLowerCase().indexOf(open.typed) === 0; })[0];
    if (found) mark(found);
  }

  function stop(event) {
    event.preventDefault();
    event.stopPropagation();
  }

  function usable(el) {
    return el && el.nodeName === 'SELECT' && !el.multiple && !el.disabled;
  }

  document.addEventListener('touchstart', function () { touched = Date.now(); }, true);

  document.addEventListener('mousedown', function (event) {
    if (open && open.menu.contains(event.target)) {
      if (event.target.nodeName !== 'INPUT') event.preventDefault();
      return;
    }

    var was = open && open.select;
    close();
    if (event.button || !usable(event.target) || Date.now() - touched < 1000) return;

    event.preventDefault();
    event.target.focus();
    if (was !== event.target) show(event.target);
  }, true);

  document.addEventListener('keydown', function (event) {
    var key = event.keyCode;

    if (!open) {
      if (!usable(event.target) || event.ctrlKey || event.metaKey) return;
      if ([KEY.SPACE, KEY.ENTER, KEY.UP, KEY.DOWN, KEY.F4].indexOf(key) < 0) return;
      stop(event);
      show(event.target);
      return;
    }

    var searching = event.target.nodeName === 'INPUT';
    if (key === KEY.ESC) { stop(event); close(true); }
    else if (key === KEY.TAB) { stop(event); close(true); }
    else if (key === KEY.ENTER || (key === KEY.SPACE && !searching)) { stop(event); pick(open.active); }
    else if (key === KEY.UP) { stop(event); move(-1); }
    else if (key === KEY.DOWN) { stop(event); move(1); }
    else if (key === KEY.PAGE_UP) { stop(event); move(-10); }
    else if (key === KEY.PAGE_DOWN) { stop(event); move(10); }
    else if (key === KEY.HOME && !searching) { stop(event); move(-open.items.length); }
    else if (key === KEY.END && !searching) { stop(event); move(open.items.length); }
    else if (!searching && event.key && event.key.length === 1 && !event.ctrlKey && !event.metaKey) { stop(event); type(event.key.toLowerCase()); }
  }, true);

  document.addEventListener('scroll', function (event) {
    if (open && !open.menu.contains(event.target)) close();
  }, true);
  window.addEventListener('resize', function () { close(); });
  window.addEventListener('hashchange', function () { close(); });
})();
