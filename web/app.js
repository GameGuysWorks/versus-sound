// 音の卓の画面。サーバ（app/server.py）と WebSocket でつなぎ、触った口をそのまま卓の便り（CC・ノート）として送る。
'use strict';
const $ = (id) => document.getElementById(id);
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; };
let ws, def = null, st = null;
const send = (o) => { if (ws && ws.readyState === 1) ws.send(JSON.stringify(o)); };
const desk = (k, n, v) => send({ t: 'desk', k, n, v });

// ---- 卓
const COLS = [
  { cc: [13, 29, 49], f: 77, b: [41, 73] }, { cc: [14, 30, 50], f: 78, b: [42, 74] }, { cc: [15, 31, 51], f: 79, b: [43, 75] },
  { cc: [16, 32, 52], f: 80, b: [44, 76] }, { cc: [17, 33, 53], f: 81, b: [57, 89] }, { cc: [18, 34, 54], f: 82, b: [58, 90] },
  { cc: [19, 35, 55], f: 83, b: [59, 91] }, { cc: [20, 36, 56], f: 84, b: [60, 92] }];
const KEYS = { KeyQ: 41, KeyW: 42, KeyE: 43, KeyR: 44, KeyT: 57, KeyY: 58, KeyU: 59, KeyI: 60, KeyA: 73, KeyS: 74, KeyD: 75, KeyF: 76, KeyG: 89, KeyH: 90,
  KeyJ: 91, KeyK: 92, Digit1: 105, Digit2: 106, Digit3: 107, Digit4: 108 };
const ARROWS = { ArrowUp: 104, ArrowDown: 105, ArrowLeft: 106, ArrowRight: 107 };
const keyName = {};
for (const [c, n] of Object.entries(KEYS)) keyName['note' + n] = c.replace(/Key|Digit/, '');
Object.assign(keyName, { cc104: '↑', cc105: '↓', cc106: '←', cc107: '→' });
const COLOR = { green: 'var(--green)', amber: 'var(--amber)', red: 'var(--red)', yellow: 'var(--yellow)' };
const ctl = {};                 // "cc13" → {set(v), light(色, 明るさ), text(文字)}
const held = new Map();         // 押したままの口 → 離す関数

function slider(root, n, name, tip, draw, travel) {
  // 縦に引いて回す。Shift で細かく、ホイール・矢印の鍵・2 度押しで 0
  let v = 0, from = null, busy = 0;
  root.tabIndex = 0; root.setAttribute('role', 'slider'); root.setAttribute('aria-label', name); root.title = tip;
  root.setAttribute('aria-valuemin', 0); root.setAttribute('aria-valuemax', 127);
  const put = (x) => { x = Math.max(0, Math.min(127, Math.round(x))); if (x !== v) { v = x; busy = performance.now(); draw(v); desk('cc', n, v); root.setAttribute('aria-valuenow', v); } };
  root.addEventListener('pointerdown', (e) => {
    if (document.body.classList.contains('learn')) return desk('cc', n, v);
    root.setPointerCapture(e.pointerId); from = { y: e.clientY, v }; root.focus({ preventScroll: true }); e.preventDefault();
  });
  root.addEventListener('pointermove', (e) => { if (from) { const k = e.shiftKey ? 5 : 1; put(from.v + (from.y - e.clientY) * 127 / (travel * k)); } });
  for (const x of ['pointerup', 'pointercancel']) root.addEventListener(x, () => { from = null; });
  root.addEventListener('dblclick', () => put(0));
  root.addEventListener('wheel', (e) => { e.preventDefault(); put(v - Math.sign(e.deltaY) * (e.shiftKey ? 1 : 4)); }, { passive: false });
  root.addEventListener('keydown', (e) => {
    const d = { ArrowUp: 2, ArrowRight: 2, ArrowDown: -2, ArrowLeft: -2, PageUp: 13, PageDown: -13, Home: -127, End: 127 }[e.key];
    if (d) { e.preventDefault(); e.stopPropagation(); put(v + d); }
  });
  draw(0);
  return (x) => { if (!from && x !== v && performance.now() - busy > 250) { v = x; draw(v); root.setAttribute('aria-valuenow', v); } };
}

function light(root) { return (c, lv) => { root.style.setProperty('--c', lv ? COLOR[c] : 'var(--off)'); root.style.setProperty('--o', [0.35, 0.55, 0.8, 1][lv]); }; }

const NS = 'http://www.w3.org/2000/svg', R = 19, ARC = 2 * Math.PI * R * 0.75;
function knob(n, [name, tip]) {
  const root = el('div', 'knob'), svg = document.createElementNS(NS, 'svg');
  svg.setAttribute('viewBox', '0 0 48 48');
  svg.innerHTML = `<circle class="tr" cx="24" cy="24" r="${R}" stroke-dasharray="${ARC} 999" transform="rotate(135 24 24)"/>
    <circle class="va" cx="24" cy="24" r="${R}" transform="rotate(135 24 24)"/><circle class="ca" cx="24" cy="24" r="13"/><line class="ne" x1="24" y1="21" x2="24" y2="12.5"/>`;
  const va = svg.querySelector('.va'), ne = svg.querySelector('.ne'), vl = el('span', 'vl');
  root.append(svg, el('span', 'nm', name), vl);
  const set = slider(root, n, name, tip, (v) => { va.setAttribute('stroke-dasharray', `${ARC * v / 127} 999`); ne.setAttribute('transform', `rotate(${-135 + 270 * v / 127} 24 24)`); }, 150);
  ctl['cc' + n] = { set, light: light(root), text: (s) => { if (vl.textContent !== s) vl.textContent = s; } };
  return root;
}

function fader(n, [name, tip]) {
  const root = el('div', 'fader'), rail = el('div', 'rail'), fill = el('div', 'fill'), cap = el('div', 'cap'), vl = el('span', 'vl');
  rail.append(fill, cap); root.append(rail, el('span', 'nm', name), vl);
  const set = slider(root, n, name, tip, (v) => { const p = v / 127 * 100 + '%'; fill.style.height = p; cap.style.bottom = p; }, 118);
  ctl['cc' + n] = { set, light: light(root), text: (s) => { if (vl.textContent !== s) vl.textContent = s; } };
  return root;
}

function hold(root, key, on, off) {
  // 押している間だけ入るボタン。指やマウスが外れても、窓を離れても、必ず離す
  const up = () => { if (held.delete(key)) { root.classList.remove('down'); off(); } };
  const down = () => { if (!held.has(key)) { held.set(key, up); root.classList.add('down'); on(); } };
  root.addEventListener('pointerdown', (e) => { if (e.button) return; root.setPointerCapture(e.pointerId); down(); });
  for (const x of ['pointerup', 'pointercancel', 'lostpointercapture']) root.addEventListener(x, up);
  root.addEventListener('keydown', (e) => { if ((e.key === ' ' || e.key === 'Enter') && !e.repeat) { e.preventDefault(); down(); } });
  root.addEventListener('keyup', (e) => { if (e.key === ' ' || e.key === 'Enter') up(); });
  root.addEventListener('contextmenu', (e) => e.preventDefault());
  return { down, up };
}

function pad(kind, n, [name, tip]) {
  const root = el('button', 'pad', name), id = kind + n;
  root.type = 'button'; root.title = tip;
  if (keyName[id]) root.append(el('kbd', '', keyName[id]));
  const h = hold(root, id, () => desk(kind, n, 127), () => desk(kind, n, 0));
  const li = light(root);
  ctl[id] = { ...h, set() {}, text() {}, light: (c, lv) => { li(c, lv); root.classList.toggle('l3', lv === 3); } };
  return root;
}

function buildDesk() {
  const d = $('desk'), nm = def.names;
  d.replaceChildren(); for (const k of Object.keys(ctl)) delete ctl[k];
  COLS.forEach((c, i) => {
    const col = el('div', 'col ' + nm.columns[i][1]);
    col.append(el('h2', '', nm.columns[i][0]), ...c.cc.map((n) => knob(n, nm.cc[n])), fader(c.f, nm.cc[c.f]), ...c.b.map((n) => pad('note', n, nm.note[n])));
    d.append(col);
  });
  const side = el('div', 'col side');
  side.append(el('h2', '', '崩す・直す'), ...[105, 106, 107, 108].map((n) => pad('note', n, nm.note[n])), ...[104, 105, 106, 107].map((n) => pad('cc', n, nm.cc[n])));
  d.append(side);
}

// ---- 台本を読んだとき
const GATE = { 0: 'ずっと', 24: '1 拍', 12: '8 分', 6: '16 分', 3: '32 分' };
function dialText(name) {
  const d = def.dials.find((x) => x.n === name), v = st && st.dials[name];
  if (!d || !v) return '';
  if (d.k === 1) return v[2] ? `${v[2]}/${d.z - 1}` : '切';
  if (d.k === 2 && d.z === 0 && name === 'linegate') return GATE[v[3]] || String(v[3]);
  return d.k === 0 && v[0] <= 0.01 ? '切' : Math.round(v[0] * 100) + '%';
}

const wireEl = {}, dialEl = {}, patEl = {};
function buildLists() {
  $('wires').replaceChildren(...def.wires.map((w) => {
    const b = el('button', 'chip', w.n + ' '); b.type = 'button'; b.title = w.c;
    b.append(el('small', '', { snd: '音', side: '音', pic: '画' }[w.to] || '席 ' + w.to));
    hold(b, 'wire' + w.n, () => send({ t: 'lane', n: w.n, on: true }), () => send({ t: 'lane', n: w.n, on: false }));
    wireEl[w.n] = b; return b;
  }));
  $('dials').replaceChildren(...[...def.dials].sort((a, b) => (a.to === 'pic') - (b.to === 'pic')).map((d) => {
    const r = el('div', 'row'), i = el('input'), o = el('span'), c = el('code', '', d.c);
    i.type = 'range'; i.min = 0; i.max = 1000; i.value = 0; i.setAttribute('aria-label', d.n); c.title = d.c;
    i.oninput = () => send({ t: 'dial', n: d.n, v: i.value / 1000 });
    const nm = el('span', '', d.n + ' '); nm.append(el('small', '', d.k === 2 ? '値' : d.to === 'pic' ? '画' : '音'));
    r.append(nm, i, o, c); dialEl[d.n] = { i, o }; return r;
  }));
  $('pats').replaceChildren(...def.pats.map((p) => {
    const r = el('div', 'row pat'), bs = [0, 1].map((s) => {
      const b = el('button', '', 'AB'[s]); b.onclick = () => send({ t: 'pat', seat: s, n: p.n }); return b;
    });
    r.append(el('span', '', p.n), ...bs, el('code', '', `${p.len} 拍で繰り返す`)); patEl[p.n] = bs; return r;
  }));
}

function buildChapters() {
  $('chapters').replaceChildren(...def.chapters.map((c) => {
    const b = el('button'); b.style.flex = `${Math.max(c.bars, 28)} 1 0`; b.dataset.n = c.n;
    b.append(c.title || c.n, el('small', '', `${c.n}  ${c.bars} 小節`), el('i'));
    b.title = '上演中：次の 8 小節の頭でこの章へ（Shift を押しながらで、すぐ）。止まっているとき：この章から始める';
    b.onclick = (e) => send({ t: e.shiftKey || !st || !st.chap ? 'jump' : 'next', c: c.n });
    return b;
  }));
}

// ---- 音色と試し弾き
const PARTS = [
  ['BASS', 0, ['SUB', 'SAW BASS', 'SQR BASS', 'SUB 808', 'ACID', 'FM BASS', 'REESE', 'FOLD BASS', 'PULSE SWP', 'GLYPH BAS', 'CODE BASS', 'FM PLUCK', 'IMAGE BAS']],
  ['LEAD', 1, ['SQUARE', 'SAW LEAD', 'SYNC LEAD', 'BELL', 'VOX', 'ARP PULSE', 'DUO SAW', 'HOLLOW', 'SYNC SWP', 'FOLD LEAD', 'GLYPH LD', 'CODE LEAD', 'FM BELLS', 'IMAGE LD']],
  ['PAD', 2, ['STRINGS', 'HOLLOW', 'VOX PAD', 'GLASS', 'WARM', 'GLYPH PAD', 'FOLD PAD', 'CHOIR', 'SWEEP', 'CODE PAD', 'PULSE PAD', 'IMAGE PAD']],
  ['TEX', 3, ['NOISE WSH', 'BOWL GRN', 'STONE GRN', 'FOLEY GRN', 'BREAK GRN', 'STUTTER', 'DATA SCAN', 'METAL DRN', 'GLYPH DRN', 'REC LOOP', 'FOLEY LP']],
  ['太鼓', 9, null]];
const CCS = [[7, '音量'], [74, 'モーフ'], [71, '波形の包絡'], [73, '立上り'], [75, '減衰'], [72, '離し'], [80, '標本を粗く', 1], [81, 'bit を落とす', 1], [77, 'ビブラート'], [21, 'デチューン'], [10, '定位']];
const DRUM_CC = [[7, '音量'], [20, 'キック音程'], [25, 'キック減衰'], [30, 'キック音量'], [21, 'スネア音程'], [31, 'スネア音量'], [23, 'ハット音程'], [33, 'ハット音量'], [37, '808 の歪み']];
const DRUMS = [[36, 'キック'], [35, '808'], [38, 'スネア'], [39, 'クラップ'], [37, 'リム'], [42, 'ハット'], [46, '開ハット'], [49, 'クラッシュ'], [51, 'ライド'], [56, 'カウベル'], [45, 'タム'], [69, 'シェイカー'], [60, '切れ端 1'], [62, '切れ端 3'], [68, 'ブレイク']];
const part = (...b) => send({ t: 'part', b });
let playCh = 1;
function buildParts() {
  $('parts').replaceChildren(...PARTS.map(([name, ch, progs]) => {
    const d = el('div', 'part'); d.append(el('h3', '', name));
    if (progs) {
      const s = el('select'); s.setAttribute('aria-label', name + ' の音色'); s.append(new Option('音色を選ぶ（今のまま）', ''));
      progs.forEach((p, i) => s.append(new Option(`${i}  ${p}`, i)));
      s.onchange = () => { if (s.value !== '') { part(0xC0 | ch, +s.value); playCh = ch; mark(); } };
      d.append(s);
    }
    for (const [cc, label, inv] of progs ? CCS : DRUM_CC) {
      const l = el('label', '', label), i = el('input'), o = el('output', '', '–');
      i.type = 'range'; i.max = 127; i.value = inv ? 0 : cc === 7 ? 100 : 64;
      i.oninput = () => { const v = inv ? 127 - i.value : +i.value; o.textContent = v; part(0xB0 | ch, cc, v); };
      l.append(i, o); d.append(l);
    }
    if (progs) { const b = el('button', 'sel', '鍵盤でこの部を弾く'); b.dataset.ch = ch; b.onclick = () => { playCh = ch; mark(); }; d.append(b); }
    return d;
  }));
  const mark = () => document.querySelectorAll('.sel').forEach((b) => b.setAttribute('aria-pressed', +b.dataset.ch === playCh));
  mark();
  $('piano').replaceChildren(...Array.from({ length: 25 }, (_, i) => {
    const b = el('button', [1, 3, 6, 8, 10].includes(i % 12) ? 'b' : 'w'), n = 48 + i; let ch = 1;
    b.type = 'button'; b.setAttribute('aria-label', '音 ' + n);
    hold(b, 'key' + n, () => { ch = playCh; b.classList.add('on'); part(0x90 | ch, n - (ch ? 0 : 12), 110); }, () => { b.classList.remove('on'); part(0x80 | ch, n - (ch ? 0 : 12), 0); });
    return b;
  }));
  $('drums').replaceChildren(...DRUMS.map(([n, name]) => { const b = el('button', '', name); b.type = 'button'; hold(b, 'drum' + n, () => part(0x99, n, 110), () => part(0x89, n, 0)); return b; }));
}

// ---- 送られてくるもの
const set = (e, k, v) => { if (e[k] !== v) e[k] = v; };
function state(s) {
  st = s;
  for (const [k, n, c, lv] of s.led) { const x = ctl[k + n]; if (x) x.light(c, lv); }
  for (const [k, n, v] of s.desk) if (k === 'cc' && ctl['cc' + n]) ctl['cc' + n].set(v);
  for (const [k, act] of Object.entries(def.ctl)) if (ctl[k] && act.startsWith('dial ')) ctl[k].text(dialText(act.slice(5).trim()));
  for (const [n, t] of Object.entries(s.text)) if (ctl['cc' + n]) ctl['cc' + n].text(t);
  if (ctl.cc105) set($('desk').querySelector('.side').children[6], 'title', '曲げる相手：' + s.target);

  const run = s.bpm > 0, beat = Math.floor(Math.max(s.tick, 0) / 24);
  const bar = s.bar != null ? Math.floor(Math.max(s.bar, 0)) + 1 : Math.floor(beat / 4) + 1;
  set($('pos'), 'textContent', run ? `${String(bar).padStart(3, ' ')}.${beat % 4 + 1}` : '--.-');
  if (document.activeElement !== $('bpm')) set($('bpm'), 'value', run ? String(Math.round(s.bpm)) : '');
  const wait = s.show === 'standby';
  set($('goText'), 'textContent', wait ? '始める' : s.show === 'over' ? '待つ所へ' : s.show === 'open' ? '起動している…' : s.chap ? (s.arm && !s.auto ? `${s.arm} へ移る` : '次の章へ') : '1 章から');
  $('go').classList.toggle('wait', !wait && !!s.chap);
  document.querySelectorAll('#chapters button').forEach((b) => {
    const now = b.dataset.n === s.chap, c = def.chapters.find((x) => x.n === b.dataset.n);
    b.classList.toggle('now', now); b.classList.toggle('arm', b.dataset.n === s.arm);
    b.classList.toggle('over', now && s.bar > c.bars);
    b.querySelector('i').style.width = now ? Math.min(100, s.bar / c.bars * 100) + '%' : '0';
  });

  s.seats.forEach((m, i) => {
    $('m' + i).style.width = Math.max(0, 100 + 20 * Math.log10(Math.max(m[0], 1e-5)) * 100 / 48) + '%';
    const t = !s.power[i] ? '電源 切' : [s.depth[i] ? `崩れ ${s.depth[i]}` : '', s.pats[i] ? `型 ${s.pats[i]}` : '', m[2] < 0.95 ? '抑えている' : ''].filter(Boolean).join('  ');
    set($('st' + i), 'textContent', t);
  });
  const bs = $('bands').children; s.bands.forEach((v, i) => { if (bs[i]) bs[i].style.height = Math.max(3, v * 100) + '%'; });

  for (const [n, m] of Object.entries(s.wires)) if (wireEl[n]) wireEl[n].classList.toggle('on', m > 0);
  for (const [n, v] of Object.entries(s.dials)) { const x = dialEl[n]; if (x) { if (document.activeElement !== x.i || !x.i.matches(':active')) set(x.i, 'value', String(Math.round(v[0] * 1000))); set(x.o, 'textContent', dialText(n)); } }
  for (const [n, b] of Object.entries(patEl)) b.forEach((x, i) => x.setAttribute('aria-pressed', s.pats[i] === n));
  $('mute').setAttribute('aria-pressed', s.mute);
  if (!$('vol').matches(':active')) set($('vol'), 'value', String(Math.round(s.vol * 100)));
  $('rec').setAttribute('aria-pressed', s.rec != null); set($('rec'), 'textContent', s.rec != null ? `■ 録っている ${Math.floor(s.rec / 60)}:${String(Math.floor(s.rec % 60)).padStart(2, '0')}` : '● 録る');
  set($('partlog'), 'value', s.parts.join('\n'));
  if (s.midi) midi(s.midi);
  if (s.stats) stats(s);
}

function midi(m) {
  const q = $('midi'), key = m.list.join('|');
  if (q.dataset.key !== key) { q.dataset.key = key; q.replaceChildren(new Option('使わない', ''), ...m.list.map((n) => new Option(n, n))); }
  if (document.activeElement !== q) q.value = m.name;
  const on = m.learn != null;
  $('learn').setAttribute('aria-pressed', on); document.body.classList.toggle('learn', on);
  set($('learnSt'), 'textContent', m.error ? 'この装置を開けない（ほかのアプリが使っているかもしれない）' : !on ? '' : m.learn.length ? '本物のつまみかボタンを動かす' : '画面の口を押す');
}

function stats(s) {
  const x = s.stats, rows = [['曲', def.source === 'snn' ? 'SNN（snn/）' : '曲の表（runtime/mix.seq）'], ['ROM', def.rom],
    ['音の遅れ', `${x.latency_ms} ms`], ['音の途切れ', `${x.underruns} 回（${(x.under_pairs / 48).toFixed(1)} ms）`], ['B の遅れ', `${(x.seat_late / 48).toFixed(1)} ms`],
    ['足した余裕', `${x.extra_ms} ms（最大 ${x.extra_peak_ms}）`], ['遅れた音符', String(x.midi_late)], ['計算の重さ', s.seats.map((m, i) => `${'AB'[i]} ${Math.round(m[3] * 100)} %`).join('、')],
    ['直した・外した', s.fix.join(' ・ ')], ['曲げる相手', s.target]];
  $('stats').replaceChildren(...rows.flatMap(([a, b]) => [el('dt', '', a), el('dd', '', b)]));
}

function log(l) {
  const o = $('log'), end = o.scrollHeight - o.scrollTop - o.clientHeight < 30;
  for (const [, t, m] of l) { const li = el('li'); li.append(el('time', '', `${Math.floor(t / 60)}:${String(Math.floor(t % 60)).padStart(2, '0')}`), m); o.append(li); }
  while (o.children.length > 200) o.firstChild.remove();
  if (end) o.scrollTop = o.scrollHeight;
}

const cx = [0, 1].map((i) => $('scr' + i).getContext('2d')), im = cx.map((c) => c.createImageData(320, 240));
im.forEach((i) => i.data.fill(255));
function screen(b) {
  const s = b[0], d = im[s].data;
  for (let i = 1, j = 0; i < b.length; i += 3, j += 4) { d[j] = b[i]; d[j + 1] = b[i + 1]; d[j + 2] = b[i + 2]; }
  cx[s].putImageData(im[s], 0, 0);
}

function connect() {
  ws = new WebSocket(`ws://${location.host}/ws`); ws.binaryType = 'arraybuffer';
  ws.onopen = () => { $('conn').textContent = ''; $('log').replaceChildren(); };
  ws.onmessage = (e) => {
    if (typeof e.data !== 'string') return screen(new Uint8Array(e.data));
    const m = JSON.parse(e.data);
    if (m.t === 'def') { const first = !def; def = m; if (first) { buildDesk(); buildParts(); } buildLists(); buildChapters(); $('source').value = m.source; } else if (m.t === 's') { if (def) state(m); } else if (m.t === 'log') log(m.l);
  };
  ws.onclose = () => { $('conn').textContent = '音のプログラムとつながっていない。start.bat の窓を確かめる（つながり次第、元に戻る）'; releaseAll(); setTimeout(connect, 1000); };
}

// ---- 上の段と鍵
$('bands').append(...Array.from({ length: 16 }, () => el('i')));
$('go').onclick = () => send(st && !st.chap && st.show === 'free' ? { t: 'jump', c: def.chapters[0].n } : { t: 'do', s: 'go' });
$('standby').onclick = () => send({ t: 'do', s: 'scene standby' });
$('sandbox').onclick = () => send({ t: 'sandbox' });
$('bpm').onchange = (e) => { if (e.target.value) send({ t: 'bpm', v: +e.target.value }); e.target.blur(); };
$('source').onchange = (e) => send({ t: 'src', v: e.target.value });
$('mute').onclick = () => send({ t: 'mute', on: !(st && st.mute) });
$('vol').oninput = (e) => send({ t: 'vol', v: e.target.value / 100 });
$('rec').onclick = () => send({ t: 'rec', on: !(st && st.rec != null) });
$('midi').onchange = (e) => { send({ t: 'midi', name: e.target.value }); e.target.blur(); };
$('learn').onclick = () => send({ t: 'learn', on: !(st && st.midi && st.midi.learn) });
$('reset').onclick = () => send({ t: 'reset' });
$('cmd').onsubmit = (e) => { e.preventDefault(); const v = $('line').value.trim(); if (v) { send({ t: 'do', s: v }); const o = el('option'); o.value = v; $('hist').prepend(o); $('line').value = ''; } };
document.querySelectorAll('[role=tab]').forEach((b) => { b.onclick = () => {
  document.querySelectorAll('[role=tab]').forEach((x) => { const on = x === b; x.setAttribute('aria-selected', on); $('tab-' + x.dataset.tab).hidden = !on; });
}; });

const typing = (t) => t.matches && t.matches('input, textarea, select');
const keyCtl = (e) => (KEYS[e.code] ? 'note' + KEYS[e.code] : ARROWS[e.key] ? 'cc' + ARROWS[e.key] : null);
document.addEventListener('keydown', (e) => {
  if (e.repeat || e.ctrlKey || e.metaKey || e.altKey || typing(e.target)) return;
  const k = keyCtl(e); if (k && ctl[k]) { e.preventDefault(); ctl[k].down(); }
});
document.addEventListener('keyup', (e) => { const k = keyCtl(e); if (k && ctl[k] && ctl[k].up) ctl[k].up(); });
function releaseAll() { for (const up of [...held.values()]) up(); }
window.addEventListener('blur', releaseAll);
document.addEventListener('visibilitychange', () => { if (document.hidden) releaseAll(); });
connect();
