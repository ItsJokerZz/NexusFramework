(function () {
  'use strict';

  var NX = window.NX;
  var h = NX.h;
  var ui = NX.ui;

  var ASM_HINT = 'Intel syntax, one instruction per line';

  var MAX_EVENTS = 300;

  function stateBadge(state) {
    var tone = state === 'STOPPED' ? 'warn' : state === 'RUNNING' ? 'ok' : '';
    return ui.badge(state || 'DETACHED', tone);
  }

  function viewAt(pid, address) {
    NX.memoryTarget = { pid: pid, address: address };
    NX.navigate('memory');
  }

  var SIGNALS = { 4: 'SIGILL', 5: 'SIGTRAP', 6: 'SIGABRT', 8: 'SIGFPE', 10: 'SIGBUS', 11: 'SIGSEGV', 12: 'SIGSYS' };

  function signalName(n) {
    return 'signal ' + n + (SIGNALS[n] ? ' (' + SIGNALS[n] + ')' : '');
  }

  function describe(ev) {
    switch (ev.TYPE) {
      case 'EXCEPTION': return 'Exception: ' + signalName(ev.SIGNAL) + (ev.FAULT_ADDRESS ? ', fault address ' + ev.FAULT_ADDRESS : '') +
        (ev.DUMP ? ', dump saved as ' + ev.DUMP.split('/').pop() : ev.DUMP_ERROR ? ', no dump: ' + ev.DUMP_ERROR : '');
      case 'BREAKPOINT': return 'Breakpoint #' + ev.BREAKPOINT + ' at ' + ev.ADDRESS + ' (hit ' + ev.HITS + ', ' + String(ev.MODE || '').toLowerCase() + ')';
      case 'WATCHPOINT': return 'Watchpoint ' + ev.INDEX + ' (' + String(ev.ACCESS || '').toLowerCase() + ' ' + ev.LENGTH + ' bytes at ' + ev.ADDRESS + ')';
      case 'STEP': return ev.OUTCOME === 'STEPPED' ? 'Stepped ' + ev.STEPS + (ev.STEPS === 1 ? ' instruction' : ' instructions') : 'Step ' + String(ev.OUTCOME || '').toLowerCase();
      case 'SIGNAL': return 'Signal ' + ev.SIGNAL + (ev.FAULT_ADDRESS ? ' at ' + ev.FAULT_ADDRESS : '');
      case 'EXITED': return 'Process exited' + (ev.CODE !== undefined ? ' with code ' + ev.CODE : ev.SIGNAL !== undefined ? ' on signal ' + ev.SIGNAL : '');
      case 'ATTACHED': return 'Attached to PID ' + ev.PID;
      case 'DETACHED': return 'Detached';
      default: return ev.TYPE + (ev.REASON ? ': ' + ev.REASON : '');
    }
  }

  NX.page({
    id: 'debugger',
    title: 'Debugger',
    subtitle: 'Breakpoints, watchpoints, stepping and registers',
    icon: 'bug',
    section: 'process',

    render: function (root) {
      var closed = false;
      var status = { ATTACHED: false };
      var threadId = 0;
      var events = [];
      var cursor = 0;

      var proc = ui.processPicker({ pid: NX.debugTarget });
      NX.debugTarget = null;
      proc.style.width = '21.4rem';

      var stopOnAttach = ui.check('Stop on attach', false);
      var stepCount = ui.input({ mono: true, value: '1' });
      stepCount.style.width = '5.0rem';

      var sessionBody = h('div');
      var sessionActions = h('div');

      var bench = h('div.stack.fill');
      var session = ui.card({ title: 'Session', icon: 'bug', actions: sessionActions }, sessionBody);

      var manual = false;
      var tried = null;
      var attaching = false;

      function attach(auto) {
        var stop = auto ? false : stopOnAttach.box.checked;
        attaching = true;
        return NX.api('debug_attach', { pid: proc.pid(), stop: stop }, { timeout: 20000 }).then(function (s) {
          attaching = false;
          manual = false;
          var app = NX.state.app && Number(NX.state.app.PID) === Number(s.PID) ? NX.state.app.NAME : '';
          ui.toast('Attached' + (app ? ' to ' + app : ''), 'PID ' + s.PID);
          applyStatus(s);
        }, function (err) {
          attaching = false;
          if (!auto) throw err;
          if (err.code === NX.ERR.NO_OPEN_APP || err.code === NX.ERR.NOT_FOUND) return;
          ui.toast('Could not attach', ui.errorText(err), 'danger');
        });
      }

      function autoAttach() {
        if (closed || manual || attaching) return;
        var picked = Number(proc.pid() || 0);
        var key;

        if (status.ATTACHED) {
          if (!picked || picked === Number(status.PID)) return;
          key = 'pid ' + picked;
        } else {
          key = picked ? 'pid ' + picked : 'app ' + ((NX.state.app && Number(NX.state.app.PID)) || 0);
        }

        if (key === tried) return;
        tried = key;
        attach(true);
      }

      function detach() {
        return NX.api('debug_detach').then(function (s) {
          manual = true;
          ui.toast('Detached');
          applyStatus(s);
        });
      }

      function dumpDialog() {
        var full = ui.select([['', 'Small: registers, stacks and code'], ['1', 'Full: all of the process\'s memory']], '');
        var auto = ui.check('Save a small one whenever the game crashes', status.CRASH_DUMPS);

        auto.box.addEventListener('change', function () {
          NX.api('debug_crash_dumps', { on: auto.box.checked }).then(function (r) {
            status.CRASH_DUMPS = r.ON;
          }, function (err) {
            auto.box.checked = !auto.box.checked;
            ui.toast('Failed', ui.errorText(err), 'danger');
          });
        });

        ui.modal({
          title: 'Dump the process',
          text: 'A core file for gdb, IDA or LLDB. The process is paused while it is written; a full one is several gigabytes and takes minutes.',
          body: h('div.stack', ui.field('What to keep', full), auto),
          actions: [['Close', null, 'ghost']].concat(NX.canDownload() ? [['Download', function () {
            NX.download('debug_dump', { full: full.value || undefined, download: 1 });
            ui.toast('Download started');
          }]] : [], [['Save on console', function () {
            return NX.api('debug_dump', { full: full.value || undefined }, { timeout: 1800000 }).then(function (r) {
              ui.toast('Dump saved', r.PATH + ' (' + NX.fmt.bytes(r.SIZE) + ')');
            });
          }, 'primary']])
        });
      }

      function control(command, params) {
        return NX.api(command, params || {}, { timeout: 20000 }).then(function (r) {
          if (r && r.REGS) showRegs(r.REGS, r.THREAD);
          return refreshStatus();
        });
      }

      function drawSession() {
        NX.clear(sessionActions);
        NX.clear(sessionBody);
        bench.classList.toggle('hidden', !status.ATTACHED);
        session.classList.toggle('fill', !status.ATTACHED);

        if (!status.ATTACHED) {
          sessionActions.appendChild(h('div.row', proc, stopOnAttach,
            ui.button('Attach', function () { return attach(false); }, { tone: 'primary', icon: 'bug' })));
          sessionBody.className = 'fill';
          sessionBody.appendChild(ui.empty('bug', 'Not attached', manual
            ? 'Detached. Pick a process and attach. Without "Stop on attach" it keeps running until a breakpoint or watchpoint hits.'
            : 'Attaches to the running game on its own; nothing is running yet. To debug something else, pick it and attach.'));
          return;
        }

        sessionBody.className = '';
        var stopped = status.STATE === 'STOPPED';
        var crashed = stopped && Number(status.SIGNAL) > 0;

        sessionActions.appendChild(h('div.row.row-wrap',
          stopped
            ? ui.button('Continue', function () { return control('debug_resume'); }, {
              tone: 'primary', icon: 'play',
              title: crashed ? 'Hands ' + signalName(status.SIGNAL) + ' back to the game, which normally ends it' : ''
            })
            : ui.button('Stop', function () { return control('debug_stop'); }, { icon: 'pause' }),
          crashed ? ui.button('Continue without signal', function () { return control('debug_resume', { signal: 0 }); }, {
            title: 'Drops the signal: the thread runs the faulting instruction again (fix its registers or memory first)'
          }) : null,
          ui.button('Step', function () {
            return control('debug_step', { count: stepCount.value, thread: threadId || undefined });
          }, { icon: 'step', title: 'Single-step the shown thread' }),
          stepCount,
          stopped ? ui.button('Over', function () { return stepFar('over'); }, { title: 'Step over a call: run until the instruction after it' }) : null,
          stopped ? ui.button('Out', function () { return stepFar('out'); }, { title: 'Run until the current function returns to its caller' }) : null,
          ui.button('Run to', function () {
            var input = ui.input({ mono: true, placeholder: '0x...' });
            ui.modal({
              title: 'Run to an address',
              text: 'Continues until the thread reaches it (a one-shot breakpoint).',
              body: ui.field('Address', input),
              actions: [['Cancel', null, 'ghost'], ['Run', function () {
                if (!input.value.trim()) return false;
                return runTo(input.value.trim());
              }, 'primary']]
            });
            setTimeout(function () { input.focus(); }, 50);
          }, { title: 'Continue until an address' }),
          ui.button('Dump', dumpDialog, { icon: 'disk', title: 'Save the process\'s registers and memory as a core file' }),
          ui.button('Detach', detach, { tone: 'ghost', icon: 'x' })));

        sessionBody.appendChild(ui.grid(3, [
          ui.kv([['Process', 'PID ' + status.PID], ['State', stateBadge(status.STATE)]]),
          ui.kv([['Stopped thread', stopped ? String(status.THREAD) : '--'],
            ['PC', status.PC ? h('a.mono', { href: '#', onclick: function (e) { e.preventDefault(); viewAt(status.PID, status.PC); } }, status.PC) : '--']]),
          ui.kv([['Breakpoints', String(status.BREAKPOINTS || 0)], ['Watchpoints', (status.WATCHPOINTS || 0) + ' of 4']])
        ]));

        if (crashed)
          sessionBody.appendChild(ui.notice('Stopped on ' + signalName(status.SIGNAL) + ' in thread ' + status.THREAD +
            '. Continue hands it back to the game, which normally crashes it (the system then closes the game). ' +
            'Continue without signal runs the faulting instruction again.', 'danger'));
      }

      function applyStatus(s) {
        var was = status;
        status = s || { ATTACHED: false };
        drawSession();
        drawMem();

        if (!status.ATTACHED) {
          if (was.ATTACHED && !manual) {
            proc.value = '';
            tried = null;
          }
          showDetached();
          return;
        }

        var fresh = !was.ATTACHED || was.PID !== status.PID;
        var stopped = status.STATE === 'STOPPED';
        var changed = fresh || stopped !== (was.STATE === 'STOPPED') ||
          (stopped && (was.THREAD !== status.THREAD || was.PC !== status.PC));

        if (fresh) {
          threadId = 0;
          names.reset();
          loadBreakpoints();
          loadWatchpoints();
        }
        if (changed) {
          regs = null;
          if (fresh) drawGprs();
          loadRegs();
          loadWhere();
          loadThreads();
        }
      }

      function refreshStatus() {
        return NX.api('debug_status').then(applyStatus, function (err) {
          if (NX.isMissingCommand(err)) {
            NX.clear(sessionBody).appendChild(ui.notice(ui.errorText(err)));
            closed = true;
          }
        });
      }

      var regTabs;
      var regBody = h('div');
      var regTitle = h('span.small.muted');
      var regView = 'gpr';
      var regs = null;
      var inputs = {};

      function setRegTitle(thread) {
        if (thread) regTitle.textContent = 'Thread ' + thread + (status.STATE === 'RUNNING' ? '  ·  read while running' : '');
      }

      function showRegs(r, thread) {
        regs = r;
        setRegTitle(thread);
        if (regView === 'gpr') drawGprs();
      }

      function drawGprs() {
        NX.clear(regBody);
        inputs = {};

        if (!regs) {
          regBody.appendChild(h('div.muted', status.ATTACHED ? 'Reading registers...' : 'Not attached.'));
          return;
        }

        regBody.appendChild(registerCells(regs, ''));
        regBody.appendChild(h('div.row.row-wrap', { style: { marginTop: '12px' } },
          ui.button('Apply changes', applyRegs, { tone: 'primary', size: 'sm' }),
          ui.button('Reload', loadRegs, { size: 'sm', icon: 'refresh' }),
          regs.RIP ? ui.button('View RIP', function () { viewAt(status.PID, regs.RIP); }, { size: 'sm', tone: 'ghost' }) : null,
          regs.RSP ? ui.button('View RSP', function () { viewAt(status.PID, regs.RSP); }, { size: 'sm', tone: 'ghost' }) : null));
      }

      function registerCells(values, kind, fixed) {
        return h('div.regs' + kind, Object.keys(values).map(function (name) {
          var v = values[name];
          var editable = typeof v === 'string' && v.indexOf('0x') === 0 && name !== fixed;
          var control = editable ? ui.input({ mono: true, value: v }) : h('span.mono', String(v));
          if (editable) {
            control.original = v;
            inputs[name] = control;
          }
          return h('div.reg', h('label', name.replace('YMM_HIGH', 'YMM^')), control);
        }));
      }

      function changedRegs() {
        var p = { thread: threadId || undefined };
        var changed = 0;
        Object.keys(inputs).forEach(function (name) {
          var v = inputs[name].value.trim();
          if (v && v.toLowerCase() !== String(inputs[name].original).toLowerCase()) {
            p[name] = v;
            changed++;
          }
        });
        if (changed) return p;
        ui.toast('Nothing changed');
        return null;
      }

      function applyRegs() {
        var p = changedRegs();
        if (!p) return;
        return NX.api('debug_set_regs', p).then(function (r) {
          ui.toast('Registers written', r.CHANGED + ' changed');
          showRegs(r.REGS, r.THREAD);
        });
      }

      function showOther(thread, values, kind, command, fixed) {
        inputs = {};
        setRegTitle(thread);

        NX.clear(regBody).appendChild(h('div.reg-list', registerCells(values, kind, fixed)));
        regBody.appendChild(h('div.row', { style: { marginTop: '12px' } },
          ui.button('Apply changes', function () {
            var p = changedRegs();
            if (!p) return;
            return NX.api(command, p).then(function () {
              ui.toast('Registers written');
              if (command === 'debug_set_dbregs') loadWatchpoints();
              return loadRegs();
            });
          }, { tone: 'primary', size: 'sm' }),
          ui.button('Reload', loadRegs, { size: 'sm', icon: 'refresh' }),
          command === 'debug_set_dbregs' ? h('span.small.muted', 'Shared by every thread, and the same slots as the watchpoints.') : null));
      }

      function loadRegs() {
        if (!status.ATTACHED) return Promise.resolve();
        var thread = threadId || undefined;

        if (regView === 'fp') {
          return NX.api('debug_get_fpregs', { thread: thread }).then(function (r) {
            var values = { FCW: r.FCW, FSW: r.FSW, FTW: r.FTW, MXCSR: r.MXCSR };
            ['ST', 'XMM', 'YMM_HIGH'].forEach(function (set) {
              (r[set] || []).forEach(function (v, i) { values[set + i] = v; });
            });
            showOther(r.THREAD, values, '.wide', 'debug_set_fpregs');
          }, regError);
        }

        if (regView === 'dr') {
          return NX.api('debug_get_dbregs', { thread: thread }).then(function (r) {
            var values = {};
            ['DR0', 'DR1', 'DR2', 'DR3', 'DR6', 'DR7'].forEach(function (k) { values[k] = r[k]; });
            showOther(r.THREAD, values, '', 'debug_set_dbregs', 'DR6');
          }, regError);
        }

        return NX.api('debug_get_regs', { thread: thread }).then(function (r) {
          showRegs(r.REGS, r.THREAD);
        }, regError);
      }

      function regError(err) {
        NX.clear(regBody).appendChild(ui.notice(ui.errorText(err), err.code === NX.ERR.NOT_STOPPED ? '' : 'danger'));
      }

      regTabs = ui.tabs([['gpr', 'General'], ['fp', 'FPU / SSE'], ['dr', 'Debug']], 'gpr', function (id) {
        regView = id;
        if (id === 'gpr' && regs) drawGprs();
        else loadRegs();
      });

      var regCard = ui.card({ title: 'Registers', icon: 'chip', actions: regTitle }, h('div', regTabs, regBody));

      var memBody = h('div.muted', 'Not attached.');
      var memEd = null;
      var memPid = 0;

      function memGo(address) {
        if (!memEd || !address) return Promise.resolve();
        return memEd.go(address);
      }

      function drawMem() {
        if (!status.ATTACHED) {
          if (memEd) memEd.cleanup();
          memEd = null;
          memPid = 0;
          memBody.className = 'muted';
          NX.clear(memBody).appendChild(document.createTextNode('Not attached.'));
          return;
        }
        if (memEd && memPid === status.PID) return;

        if (memEd) memEd.cleanup();
        var pid = memPid = status.PID;

        memEd = NX.processEditor(function () { return pid; });

        memBody.className = '';
        NX.clear(memBody).appendChild(memEd);

        if (status.PC) memGo(status.PC).catch(function () { });
        else NX.processBase(pid).then(function (b) { if (b) memGo(b.base).catch(function () { }); });
      }

      var memCard = ui.card({
        title: 'Memory', icon: 'memory', sub: 'Breakpoint bytes show as the original code',
        actions: h('div.row',
          ui.button('PC', function () { return memGo((regs && regs.RIP) || status.PC); }, { size: 'sm', tone: 'ghost', title: 'Instruction pointer' }),
          ui.button('Stack', function () { return memGo(regs && regs.RSP); }, { size: 'sm', tone: 'ghost', title: 'Stack pointer' }),
          ui.button('Base', function () {
            return NX.processBase(memPid).then(function (b) { if (b) return memGo(b.base); });
          }, { size: 'sm', tone: 'ghost', title: 'The executable\'s first byte' }))
      }, memBody);

      function runTo(address) {
        var want = parseInt(String(address).replace(/^0x/i, ''), 16);
        if (isNaN(want)) return Promise.reject(new NX.ApiError(-4, 'Address must be hex'));
        return NX.api('debug_bp_list').then(function (r) {
          var there = (r.LIST || []).some(function (b) { return parseInt(b.ADDRESS, 16) === want && b.ENABLED; });
          return there ? null : NX.api('debug_bp_add', { address: '0x' + want.toString(16), mode: 'once' });
        }).then(function () {
          return control('debug_resume');
        }).then(loadBreakpoints);
      }

      function stepFar(mode) {
        return NX.api('debug_step', { mode: mode, thread: threadId || undefined }, { timeout: 20000 }).then(function (r) {
          if (r.OUTCOME === 'RUNNING') ui.toast('Still running', 'It stops at ' + r.TARGET + ' when the thread gets there.');
          if (r.REGS) showRegs(r.REGS, r.THREAD);
          return refreshStatus();
        });
      }

      var names = NX.addressLabeler(function () { return status.PID; }, function () { drawWhere(); });
      var stackBody = h('div');
      var codeBody = h('div');
      var frames = [];
      var code = [];
      var whereError = '';

      function named(address) {
        var label = names.label(address);
        return h('span', h('span.mono', address), label ? h('span.small.muted', '  ' + label) : null);
      }

      function drawWhere() {
        NX.clear(stackBody);
        NX.clear(codeBody);
        if (!status.ATTACHED) {
          stackBody.appendChild(h('div.muted', 'Not attached.'));
          return;
        }
        if (!frames.length) {
          stackBody.appendChild(whereError ? ui.notice(whereError, 'danger') : h('div.muted', 'Reading the call stack...'));
          return;
        }

        stackBody.appendChild(ui.table([
          { label: '#', num: true, render: function (f) { return f.i; } },
          { label: 'Return address', render: function (f) { return named(f.PC); } },
          {
            label: '', render: function (f) {
              return h('div.row',
                ui.button('Code', function () { return loadCode(f.PC); }, { size: 'sm', tone: 'ghost' }),
                f.i ? ui.button('Run to', function () { return runTo(f.PC); }, { size: 'sm', tone: 'ghost' }) : null);
            }
          }
        ], frames.map(function (f, i) { var r = Object.assign({}, f); r.i = i; return r; }), { dense: true, maxHeight: '24vh' }));

        codeBody.appendChild(ui.table([
          { label: 'Address', render: function (c) { return named(c.ADDRESS); } },
          {
            label: 'Instruction', render: function (c) {
              if (c.ERROR) return ui.badge('unknown', 'warn');
              var tone = c.KIND === 'call' ? 'accent' : c.KIND === 'ret' ? 'ok' : c.KIND === 'jump' ? 'warn' : '';
              var label = c.TARGET ? names.label(c.TARGET) : null;
              return h('span', c.KIND === 'op' || tone === '' ? h('span.mono', c.TEXT || c.KIND) : h('span.mono.insn-' + tone, c.TEXT || c.KIND),
                label ? h('span.small.muted', '  ' + label) : null);
            }
          },
          { label: 'Bytes', mono: true, render: function (c) { return c.ERROR ? '??' : c.BYTES; } },
          {
            label: '', render: function (c) {
              return c.ERROR ? null : h('div.row',
                ui.button('', function () { return runTo(c.ADDRESS); }, { size: 'sm', tone: 'ghost', icon: 'play', title: 'Run to here' }),
                ui.button('', function () {
                  return NX.api('debug_bp_add', { address: c.ADDRESS }).then(function () { loadBreakpoints(); refreshStatus(); });
                }, { size: 'sm', tone: 'ghost', icon: 'target', title: 'Break here' }),
                ui.button('', function () {
                  asmAddress.value = c.ADDRESS;
                  asmText.value = c.TEXT;
                  asmRoom = { address: c.ADDRESS, length: c.LENGTH };
                  asmResult.textContent = ASM_HINT;
                  asmText.focus();
                }, { size: 'sm', tone: 'ghost', icon: 'edit', title: 'Change this instruction' }));
            }
          }
        ], code, {
          dense: true, maxHeight: '52vh', emptyTitle: 'No code here',
          selected: function (c) { return frames[0] && c.ADDRESS === frames[0].PC; }
        }));
      }

      var asmAddress = ui.input({ mono: true, placeholder: '0x401000' });
      var asmText = h('textarea.textarea.mono', { rows: 3, spellcheck: false, placeholder: 'mov eax, 1\nret' });
      var asmResult = h('div.asm-result.small.muted', ASM_HINT);
      var asmRoom = null;

      function assemble(write) {
        var address = asmAddress.value.trim();
        var text = asmText.value.trim();
        var room = asmRoom && asmRoom.address === address ? asmRoom.length : 0;

        if (!text) return Promise.reject(new Error('Type at least one instruction'));

        return NX.api('assemble', { address: address, text: text }).then(function (r) {
          NX.clear(asmResult).appendChild(h('span.mono', r.BYTES.replace(/(..)(?=.)/g, '$1 ')));
          asmResult.appendChild(document.createTextNode('  =  ' + r.LENGTH + ' byte' + (r.LENGTH === 1 ? '' : 's') +
            (room > r.LENGTH ? ', the other ' + (room - r.LENGTH) + ' become nop' : '')));
          if (!write) return;

          for (var i = r.LENGTH; i < room; i++) text += '\nnop';

          var ask = room && r.LENGTH > room
            ? ui.confirm('Overwrite what follows?', 'This is ' + r.LENGTH + ' bytes and the instruction there has ' + room +
              ', so the code after it is replaced too.', 'Write', 'danger')
            : Promise.resolve(true);

          return ask.then(function (yes) {
            if (!yes) return;
            return NX.api('assemble', { pid: status.PID, address: address, text: text, write: 1 }).then(function () {
              asmRoom = null;
              ui.toast('Code written', address);
              return code.length ? loadCode(code[0].ADDRESS) : null;
            });
          });
        });
      }

      function loadCode(address) {
        return NX.api('decode_insn', { pid: status.PID, address: address, count: 24 }).then(function (r) {
          code = r.LIST || [];
          drawWhere();
        });
      }

      function loadWhere() {
        if (!status.ATTACHED) return Promise.resolve();
        return NX.api('debug_backtrace', { thread: threadId || undefined, max: 32 }).then(function (r) {
          whereError = '';
          frames = r.FRAMES || [];
          if (!frames.length) code = [];
          if (!frames.length) return drawWhere();
          return loadCode(frames[0].PC).then(null, function () { code = []; drawWhere(); });
        }, function (err) {
          whereError = ui.errorText(err);
          frames = [];
          code = [];
          drawWhere();
        });
      }

      var whereCard = ui.card({
        title: 'Where it is', icon: 'layers', sub: 'Call stack by frame pointers, and the code at a frame',
        actions: ui.button('', loadWhere, { icon: 'refresh', size: 'sm', title: 'Reload' })
      }, h('div.stack',
        h('div', h('div.stat-label', 'Call stack'), stackBody),
        h('div', h('div.stat-label', 'Code'), codeBody),
        h('div', h('div.stat-label', 'Change code'), h('div.asm',
          h('div.asm-bar',
            h('span.muted', 'At'), asmAddress, asmResult,
            ui.button('Check', function () { return assemble(false); }, { size: 'sm', errorTitle: 'Could not assemble' }),
            ui.button('Write', function () { return assemble(true); }, { size: 'sm', tone: 'primary', errorTitle: 'Could not write' })),
          asmText))));

      var eventList = h('div.events.grow');
      var eventState = h('span.badge', 'Idle');

      function drawEvents() {
        NX.clear(eventList);
        if (!events.length) {
          eventList.appendChild(ui.empty('clock', 'No events yet', 'Breakpoint and watchpoint hits, signals and steps show up here.'));
          return;
        }
        events.slice().reverse().forEach(function (ev) {
          var row = h('div.event',
            h('span.event-id', '#' + ev.ID),
            ui.badge(ev.TYPE, ev.TYPE === 'SIGNAL' || ev.TYPE === 'EXITED' ? 'danger' : ev.TYPE === 'BREAKPOINT' || ev.TYPE === 'WATCHPOINT' ? 'warn' : ''),
            h('span.event-text', describe(ev)),
            h('div.spacer'),
            ev.THREAD ? h('span.small.muted', 'thread ' + ev.THREAD + (ev.THREAD_NAME ? ' ' + ev.THREAD_NAME : '')) : null,
            ev.PC ? h('span.mono.small', ev.PC) : null);
          if (ev.REGS) {
            row.classList.add('clickable');
            row.title = 'Show the registers at this event';
            row.addEventListener('click', function () {
              regView = 'gpr';
              regTabs.firstChild.click();
              showRegs(ev.REGS, ev.THREAD);
            });
          }
          eventList.appendChild(row);
        });
      }

      function pump() {
        if (closed) return;
        NX.api('debug_events', { after: cursor, wait: 10000, max: 64 }, { timeout: 25000 }).then(function (r) {
          eventState.className = 'badge ' + (r.STATE === 'STOPPED' ? 'warn' : r.STATE === 'RUNNING' ? 'ok' : '');
          eventState.textContent = r.STATE === 'DETACHED' ? 'Idle' : 'Listening';

          var fresh = r.EVENTS || [];
          cursor = r.NEXT || cursor;

          if (fresh.length) {
            events = events.concat(fresh).slice(-MAX_EVENTS);
            drawEvents();

            var last = fresh[fresh.length - 1];
            if (last.REGS && regView === 'gpr') showRegs(last.REGS, last.THREAD);
            if (fresh.some(function (e) { return e.TYPE === 'BREAKPOINT'; })) loadBreakpoints();
            if (fresh.some(function (e) { return e.TYPE === 'WATCHPOINT'; })) loadWatchpoints();
          }

          if (fresh.length || (r.STATE !== status.STATE && !(r.STATE === 'DETACHED' && !status.ATTACHED)))
            refreshStatus();

          pump();
        }, function (err) {
          if (NX.isMissingCommand(err)) {
            eventState.textContent = 'Unavailable';
            return;
          }
          eventState.className = 'badge danger';
          eventState.textContent = 'Reconnecting';
          setTimeout(pump, 3000);
        });
      }

      var eventCard = ui.card({
        class: 'fill', title: 'Events', icon: 'clock',
        actions: h('div.row', eventState, ui.button('Clear', function () { events = []; drawEvents(); }, { size: 'sm', tone: 'ghost' }))
      }, eventList);

      var bpAddr = ui.input({ mono: true, placeholder: '0x...' });
      var bpMode = ui.select([['break', 'Stop'], ['trace', 'Log and continue'], ['once', 'Stop once']], 'break');
      var bpWhen = ui.input({ mono: true, placeholder: 'RDI == 5 && dword[RSI+8] > 100' });
      var bpThread = ui.input({ mono: true, placeholder: 'any' });
      var bpSkip = ui.input({ mono: true, placeholder: '0' });
      var bpBody = h('div');

      function loadBreakpoints() {
        return NX.api('debug_bp_list').then(function (r) {
          NX.clear(bpBody).appendChild(ui.table([
            { key: 'ID', label: '#', num: true },
            { key: 'ADDRESS', label: 'Address', mono: true },
            { key: 'MODE', label: 'Mode', render: function (b) { return String(b.MODE).toLowerCase(); } },
            {
              label: 'Only when', render: function (b) {
                var parts = [];
                if (b.THREAD) parts.push('thread ' + b.THREAD);
                if (b.SKIP) parts.push('after ' + b.SKIP + ' more');
                return h('span', b.CONDITION ? h('span.mono.small', b.CONDITION) : null,
                  parts.length ? h('span.small.muted', (b.CONDITION ? '  ' : '') + parts.join(', ')) : null);
              }
            },
            { key: 'HITS', label: 'Hits', num: true },
            {
              label: 'On', render: function (b) {
                var c = ui.check('', b.ENABLED);
                c.box.addEventListener('change', function () {
                  NX.api('debug_bp_enable', { id: b.ID, enable: c.box.checked }).then(loadBreakpoints, function (err) {
                    ui.toast('Failed', ui.errorText(err), 'danger');
                    loadBreakpoints();
                  });
                });
                return c;
              }
            },
            {
              label: '', render: function (b) {
                return ui.button('', function () {
                  return NX.api('debug_bp_remove', { id: b.ID }).then(function () { loadBreakpoints(); refreshStatus(); });
                }, { size: 'sm', tone: 'ghost', icon: 'x', title: 'Remove' });
              }
            }
          ], r.LIST || [], { emptyTitle: 'No breakpoints', maxHeight: '45vh' }));
        }, function () { });
      }

      function addBreakpoint() {
        if (!bpAddr.value.trim()) throw new NX.ApiError(-4, 'Give an address');
        return NX.api('debug_bp_add', {
          address: bpAddr.value.trim(),
          mode: bpMode.value,
          condition: bpWhen.value.trim() || undefined,
          thread: bpThread.value.trim() || undefined,
          skip: bpSkip.value.trim() || undefined
        }).then(function (b) {
          ui.toast('Breakpoint #' + b.ID, b.ADDRESS);
          bpAddr.value = bpWhen.value = bpThread.value = bpSkip.value = '';
          loadBreakpoints();
          refreshStatus();
        });
      }

      var bpCard = ui.card({
        title: 'Breakpoints', icon: 'target', sub: 'Software (int3), any number',
        actions: ui.button('Remove all', function () {
          return NX.api('debug_bp_remove', { all: 1 }).then(function () { loadBreakpoints(); refreshStatus(); });
        }, { size: 'sm', tone: 'ghost' })
      }, h('div.stack',
        ui.line('1fr 150px auto',
          ui.field('Address', bpAddr), ui.field('When hit', bpMode),
          ui.button('Add', addBreakpoint, { tone: 'primary', icon: 'plus' })),
        ui.line('1fr 100px 100px',
          ui.field('Only when (optional)', bpWhen), ui.field('Thread', bpThread), ui.field('Skip hits', bpSkip)),
        bpBody));

      var wpAddr = ui.input({ mono: true, placeholder: '0x...' });
      var wpType = ui.select([['write', 'Write'], ['rw', 'Read or write'], ['exec', 'Execute']], 'write');
      var wpLen = ui.input({ mono: true, value: '4' });
      var wpMethod = ui.select([['auto', 'Automatic'], ['hardware', 'Debug register'], ['page', 'Memory page']], 'auto');
      var wpMode = ui.select([['break', 'Stop'], ['trace', 'Log'], ['once', 'Once']], 'break');
      var wpBody = h('div');

      function loadWatchpoints() {
        return NX.api('debug_wp_list').then(function (r) {
          NX.clear(wpBody).appendChild(ui.table([
            { key: 'INDEX', label: '#', num: true },
            { label: 'Address', mono: true, render: function (w) { return w.USED ? w.ADDRESS : h('span.muted', 'free'); } },
            { label: 'On', render: function (w) { return w.USED ? String(w.ACCESS).toLowerCase() + ' ' + w.LENGTH : ''; } },
            { label: 'Mode', render: function (w) { return w.USED ? String(w.MODE).toLowerCase() : ''; } },
            { label: 'By', render: function (w) { return w.USED ? (w.METHOD === 'page' ? 'page' : 'register') : ''; } },
            { label: 'Hits', num: true, render: function (w) { return w.USED ? w.HITS : ''; } },
            {
              label: '', render: function (w) {
                return w.USED ? ui.button('', function () {
                  return NX.api('debug_wp_clear', { index: w.INDEX }).then(function () { loadWatchpoints(); refreshStatus(); });
                }, { size: 'sm', tone: 'ghost', icon: 'x', title: 'Clear' }) : null;
              }
            }
          ], r.LIST || []));
        }, function () { });
      }

      function setWatchpoint() {
        if (!wpAddr.value.trim()) throw new NX.ApiError(-4, 'Give an address');
        return NX.api('debug_wp_set', { address: wpAddr.value.trim(), type: wpType.value, length: wpLen.value.trim(), mode: wpMode.value, method: wpMethod.value }).then(function (w) {
          ui.toast('Watching ' + w.LENGTH + ' byte' + (w.LENGTH === 1 ? '' : 's'), w.ADDRESS);
          wpAddr.value = '';
          loadWatchpoints();
          refreshStatus();
        });
      }

      var wpCard = ui.card({
        title: 'Watchpoints', icon: 'eye', sub: 'Up to four, 1 to 65,536 bytes each',
        actions: ui.button('Clear all', function () {
          return NX.api('debug_wp_clear', { all: 1 }).then(function () { loadWatchpoints(); refreshStatus(); });
        }, { size: 'sm', tone: 'ghost' })
      }, h('div.stack',
        ui.line('1fr 130px 70px 100px 130px auto',
          ui.field('Address', wpAddr), ui.field('Trigger', wpType), ui.field('Bytes', wpLen), ui.field('When hit', wpMode), ui.field('Method', wpMethod),
          ui.button('Set', setWatchpoint, { tone: 'primary', icon: 'plus' })),
        wpBody));

      var thBody = h('div');

      function loadThreads() {
        if (!status.ATTACHED) {
          NX.clear(thBody).appendChild(h('div.muted', 'Not attached.'));
          return Promise.resolve();
        }
        return NX.api('debug_threads', null, { timeout: 20000 }).then(function (r) {
          NX.clear(thBody).appendChild(ui.table([
            { key: 'ID', label: 'TID', num: true },
            {
              key: 'NAME', label: 'Name', render: function (t) {
                var here = t.STOP_THREAD && status.STATE === 'STOPPED';
                return h('span', t.NAME || '', here ? ' ' : '', here ? ui.badge('stopped here', 'warn') : null);
              }
            },
            { key: 'PC', label: 'PC', mono: true },
            { key: 'SP', label: 'SP', mono: true },
            { key: 'PRIORITY', label: 'Prio', num: true },
            { key: 'WAIT', label: 'Waiting on' },
            { label: '', render: function (t) { return t.SUSPENDED ? ui.badge('suspended', 'warn') : ''; } },
            {
              label: '', render: function (t) {
                return h('div.row',
                  ui.button('Registers', function () {
                    threadId = t.ID;
                    regView = 'gpr';
                    regTabs.firstChild.click();
                    loadWhere();
                    return loadRegs();
                  }, { size: 'sm', tone: 'ghost' }),
                  ui.button(t.SUSPENDED ? 'Resume' : 'Suspend', function () {
                    return NX.api(t.SUSPENDED ? 'debug_resume_thread' : 'debug_suspend_thread', { thread: t.ID }).then(loadThreads);
                  }, { size: 'sm', tone: 'ghost' }));
              }
            }
          ], r.THREADS || [], { maxHeight: '45vh', sortKey: 'ID' }));
        }, function (err) {
          NX.clear(thBody).appendChild(ui.notice(ui.errorText(err), 'danger'));
        });
      }

      var thCard = ui.card({
        title: 'Threads', icon: 'thread', sub: 'Listing briefly stops a running process',
        actions: ui.button('', loadThreads, { icon: 'refresh', title: 'Reload', size: 'sm' })
      }, thBody);

      function showDetached() {
        frames = [];
        code = [];
        whereError = '';
        drawWhere();
        regs = null;
        threadId = 0;
        regTitle.textContent = '';
        drawGprs();
        NX.clear(thBody).appendChild(h('div.muted', 'Not attached.'));
        NX.clear(bpBody).appendChild(h('div.muted', 'Not attached.'));
        NX.clear(wpBody).appendChild(h('div.muted', 'Not attached.'));
      }

      [h('div.split.fill',
        h('div.split-main.stack', whereCard, regCard),
        h('div.split-side.stack', eventCard, bpCard, wpCard)),
      memCard, thCard].forEach(function (part) { bench.appendChild(part); });

      root.appendChild(h('div.stack.fill', session, bench));

      drawSession();
      drawGprs();
      drawEvents();

      showDetached();

      refreshStatus().then(function () {
        pump();
        autoAttach();
      });

      var offStatus = NX.on('status', autoAttach);

      return function () {
        closed = true;
        offStatus();
        if (memEd) memEd.cleanup();
      };
    }
  });
})();
