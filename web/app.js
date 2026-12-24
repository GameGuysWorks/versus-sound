// 音の卓の画面。サーバ（app/server.py）と WebSocket でつなぎ、触った口（配置の何番目か）と値を送る。口に置いた役は、サーバの配置（show/layouts/）が決める。
'use strict';
const $ = (id) => document.getElementById(id);
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; };
let ws, def = null, st = null, lay = null;
const send = (o) => { if (ws && ws.readyState === 1) ws.send(JSON.stringify(o)); };
const desk = (k, n, v) => send({ t: 'desk', k, n, v });

// ---- 卓
// キーボードの鍵は、口でなく役に付く（配置を替えても同じ役）
const KEYS = { KeyQ: 41, KeyW: 42, KeyE: 43, KeyR: 44, KeyT: 57, KeyY: 58, KeyU: 59, KeyI: 60, KeyA: 73, KeyS: 74, KeyD: 75, KeyF: 76, KeyG: 89, KeyH: 90,
  KeyJ: 91, KeyK: 92, Digit1: 105, Digit2: 106, Digit3: 107, Digit4: 108 };
const ARROWS = { ArrowUp: 104, ArrowDown: 105, ArrowLeft: 106, ArrowRight: 107 };
const keyName = {};
for (const [c, n] of Object.entries(KEYS)) keyName['note ' + n] = c.replace(/Key|Digit/, '');
Object.assign(keyName, { 'cc 104': '↑', 'cc 105': '↓', 'cc 106': '←', 'cc 107': '→' });
const COLOR = { green: 'var(--green)', amber: 'var(--amber)', red: 'var(--red)', yellow: 'var(--yellow)' };
let ctls = [];                  // 配置の順に、口 → {set(役の値), light(色, 明るさ), text(文字)}
let byFn = {};                  // 役 → その役を置いた口
let roles = {};                 // 役 → {name, tip, group, cls, btn}
const held = new Map();         // 押したままの口 → 離す関数

function slider(root, i, c, name, tip, draw, travel) {
  // 縦に引いて回す。Shift で細かく、ホイール・矢印の鍵・2 度押しで 0
  const [lo, hi] = c.range || [0, 127];
  let v = 0, from = null, busy = 0;
  root.tabIndex = 0; root.setAttribute('role', 'slider'); root.setAttribute('aria-label', name); root.title = tip;
  root.setAttribute('aria-valuemin', 0); root.setAttribute('aria-valuemax', 127);
  const put = (x) => { x = Math.max(0, Math.min(127, Math.round(x))); if (x !== v) { v = x; busy = performance.now(); draw(v); send({ t: 'in', i, v }); root.setAttribute('aria-valuenow', v); } };
  root.addEventListener('pointerdown', (e) => {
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
  return (y) => { const x = Math.max(0, Math.min(127, Math.round((y - lo) / (hi - lo) * 127))); if (!from && x !== v && performance.now() - busy > 250) { v = x; draw(v); root.setAttribute('aria-valuenow', v); } };
}

function light(root) { return (c, lv) => { root.style.setProperty('--c', lv ? COLOR[c] : 'var(--off)'); root.style.setProperty('--o', [0.35, 0.55, 0.8, 1][lv]); }; }

const NS = 'http://www.w3.org/2000/svg', R = 19, ARC = 2 * Math.PI * R * 0.75;
function knob(i, c, name, tip) {
  const root = el('div', 'knob'), svg = document.createElementNS(NS, 'svg');
  svg.setAttribute('viewBox', '0 0 48 48');
  svg.innerHTML = `<circle class="tr" cx="24" cy="24" r="${R}" stroke-dasharray="${ARC} 999" transform="rotate(135 24 24)"/>
    <circle class="va" cx="24" cy="24" r="${R}" transform="rotate(135 24 24)"/><circle class="ca" cx="24" cy="24" r="13"/><line class="ne" x1="24" y1="21" x2="24" y2="12.5"/>`;
  const va = svg.querySelector('.va'), ne = svg.querySelector('.ne'), vl = el('span', 'vl');
  root.append(svg, el('span', 'nm', name), vl);
  const set = slider(root, i, c, name, tip, (v) => { va.setAttribute('stroke-dasharray', `${ARC * v / 127} 999`); ne.setAttribute('transform', `rotate(${-135 + 270 * v / 127} 24 24)`); }, 150);
  ctls[i] = { set, light: light(root), text: (s) => { if (vl.textContent !== s) vl.textContent = s; } };
  return root;
}

function fader(i, c, name, tip) {
  const root = el('div', 'fader'), rail = el('div', 'rail'), fill = el('div', 'fill'), cap = el('div', 'cap'), vl = el('span', 'vl');
  rail.append(fill, cap); root.append(rail, el('span', 'nm', name), vl);
  const set = slider(root, i, c, name, tip, (v) => { const p = v / 127 * 100 + '%'; fill.style.height = p; cap.style.bottom = p; }, 118);
  ctls[i] = { set, light: light(root), text: (s) => { if (vl.textContent !== s) vl.textContent = s; } };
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

function pad(i, c, name, tip) {
  const root = el('button', 'pad', name);
  root.type = 'button'; root.title = tip;
  if (keyName[c.do] && byFn[c.do][0] === i) root.append(el('kbd', '', keyName[c.do]));
  const h = hold(root, 'pad' + i, () => send({ t: 'in', i, v: 127 }), () => send({ t: 'in', i, v: 0 }));
  const li = light(root);
  ctls[i] = { ...h, set() {}, text() {}, light: (col, lv) => { li(col, lv); root.classList.toggle('l3', lv === 3); } };
  return root;
}

const nameOf = (c) => c.name || (roles[c.do] && roles[c.do].name) || c.do || '—';
function buildDesk() {
  releaseAll();
  const d = $('desk'), cs = lay.d.controls, cols = new Map();
  ctls = []; byFn = {};
  cs.forEach((c, i) => {
    if (c.do) (byFn[c.do] = byFn[c.do] || []).push(i);
    if (!cols.has(c.at[0])) cols.set(c.at[0], []);
    cols.get(c.at[0]).push(i);
  });
  const nums = [...cols.keys()].sort((a, b) => a - b), pads = (k) => cols.get(k).every((i) => cs[i].kind === 'pad'), mixed = nums.some((k) => !pads(k));
  d.style.setProperty('--cols', nums.map((k) => mixed && pads(k) ? '92px' : 'minmax(0, 1fr)').join(' ') || '1fr');
  d.replaceChildren(...nums.map((k) => {
    const list = cols.get(k).sort((a, b) => cs[a].at[1] - cs[b].at[1]), cls = list.map((i) => roles[cs[i].do] && roles[cs[i].do].cls).filter(Boolean);
    const top = [...new Set(cls)].sort((a, b) => cls.filter((x) => x === b).length - cls.filter((x) => x === a).length)[0] || '';
    const col = el('div', `col ${top}${mixed && pads(k) ? ' side' : ''}`), h = el('h2', '', (lay.d.columns || [])[k - 1] || '');
    h.dataset.col = k; col.append(h);
    for (const i of list) {
      const c = cs[i], r = roles[c.do], e = { knob, fader, pad }[c.kind](i, c, nameOf(c), r ? r.tip : c.do ? '' : '役が置いてない');
      e.dataset.i = i; e.classList.toggle('none', !c.do);
      if (r && r.cls && r.cls !== top) e.classList.add('r-' + r.cls);
      col.append(e);
    }
    return col;
  }));
  if (!cs.length) d.append(el('p', 'hint', 'まだ口がない。本物のつまみやボタンを、並べたい順に 1 つずつ動かす。'));
}

// ---- 配置を変える
const op = (o, m) => send({ t: 'lay', op: o, ...m });
let editing = false, sel = -1, drag = null;
function layout(m) {
  const other = !lay || lay.name !== m.name;
  lay = m;
  if (other || sel >= m.d.controls.length) sel = -1;
  if (m.adding && m.d.controls.length) sel = m.d.controls.length - 1;
  buildDesk();
  const q = $('layout');
  q.replaceChildren(...m.files.map(([n, t]) => new Option(t, n)));
  if (!m.name) q.append(new Option(m.d.title + '（まだ残していない）', ''));
  q.value = m.name;
  $('dirty').textContent = m.dirty ? '直しかけ（まだ残していない）' : '';
  editor();
}

function editor() {
  document.body.classList.toggle('edit', editing);
  $('editor').hidden = !editing; $('editBtn').setAttribute('aria-pressed', editing);
  if (!editing || !lay) return;
  const cs = lay.d.controls, c = cs[sel];
  $('desk').querySelectorAll('[data-i]').forEach((e) => e.classList.toggle('sel', +e.dataset.i === sel));
  if (document.activeElement !== $('layTitle')) $('layTitle').value = lay.d.title || '';
  $('save').textContent = lay.d.fixed ? '新しい案として残す' : '残す'; $('saveAs').hidden = !!lay.d.fixed || !lay.name; $('save').disabled = !lay.dirty && !lay.d.fixed;
  $('add').setAttribute('aria-pressed', lay.adding); $('revert').disabled = !lay.dirty;
  $('layWarn').textContent = lay.warn.join('　');
  const p = $('one'); p.hidden = !c;
  $('pickHint').textContent = lay.adding ? '本物のつまみやボタンを 1 つずつ動かすと、その順に並ぶ。終わったら「触って足す」をもう一度押す。'
    : c ? '' : '口を押して選ぶ。別の口まで引っ張ると、2 つの役が入れ替わる。';
  if (c) {
    $('oneName').textContent = `${c.at[0]} 列目の ${c.at[1]} 段目（${c.in || '口がない'}）`;
    const groups = new Map([['', [new Option('（なし）', '')]]]);
    for (const [fn, r] of Object.entries(roles)) { if (!groups.has(r.group)) groups.set(r.group, []); groups.get(r.group).push(new Option(r.name + (byFn[fn] ? '' : '　＊'), fn)); }
    $('role').replaceChildren(...[...groups].map(([g, os]) => { if (!g) return os[0]; const o = el('optgroup'); o.label = g; o.append(...os); return o; }));
    $('role').value = c.do || ''; $('roleTip').textContent = roles[c.do] ? roles[c.do].tip : '';
    $('kind').value = c.kind; $('atC').value = c.at[0]; $('atR').value = c.at[1];
    const button = c.kind === 'pad' || (c.do || '').startsWith('note');
    $('rangeBox').hidden = button; $('relBox').hidden = button; $('togBox').hidden = !button;
    $('lo').value = (c.range || [0, 127])[0]; $('hi').value = (c.range || [0, 127])[1]; $('toggle').checked = !!c.toggle; $('rel').value = c.rel || ''; $('speed').value = c.speed || 2;
    $('speed').disabled = !c.rel;
    $('learnIn').setAttribute('aria-pressed', lay.learn === sel); $('learnIn').textContent = lay.learn === sel ? '本物の口を動かす…' : '本物の口を覚えさせる';
  }
  const free = Object.entries(roles).filter(([fn, r]) => !byFn[fn] && r.group !== 'ほか');
  $('free').replaceChildren(...free.map(([fn, r]) => { const b = el('button', 'chip', r.name + ' '); b.append(el('small', '', r.group)); b.title = r.tip; b.onclick = () => { if (sel >= 0) op('set', { i: sel, v: { do: fn } }); }; return b; }));
  $('freeBox').hidden = !free.length;
}
const setOne = (v) => op('set', { i: sel, v });
$('editBtn').onclick = () => { editing = !editing; if (!editing && lay.adding) op('add', { on: false }); editor(); };
$('layout').onchange = (e) => { if (lay.dirty && !confirmLeave()) { e.target.value = lay.name; return; } op('use', { name: e.target.value }); e.target.blur(); };
let leaveAt = 0;                // 直しかけのまま別の配置へ：1 度目は知らせるだけ、5 秒の間にもう 1 度選べば移る
function confirmLeave() {
  const ok = performance.now() - leaveAt < 5000; leaveAt = performance.now();
  if (!ok) $('dirty').textContent = '直しかけ。残さずに移るなら、もう一度選ぶ';
  return ok;
}
$('layTitle').onchange = (e) => op('title', { text: e.target.value });
$('save').onclick = () => op('save'); $('saveAs').onclick = () => op('save', { copy: true }); $('revert').onclick = () => op('revert');
$('add').onclick = () => op('add', { on: !lay.adding });
$('newLay').onclick = () => { if (!lay.dirty || confirmLeave()) op('new', { device: (st && st.midi && st.midi.name) || '' }); };
$('role').onchange = (e) => setOne({ do: e.target.value }); $('kind').onchange = (e) => setOne({ kind: e.target.value });
for (const k of ['atC', 'atR']) $(k).onchange = () => setOne({ at: [+$('atC').value, +$('atR').value] });
for (const k of ['lo', 'hi']) $(k).onchange = () => { const r = [+$('lo').value, +$('hi').value]; setOne({ range: r[0] === 0 && r[1] === 127 ? null : r }); };
$('toggle').onchange = (e) => setOne({ toggle: e.target.checked }); $('rel').onchange = (e) => setOne({ rel: e.target.value, speed: e.target.value ? +$('speed').value : null });
$('speed').onchange = (e) => setOne({ speed: +e.target.value });
$('learnIn').onclick = () => op('learn', { i: sel, on: lay.learn !== sel }); $('del').onclick = () => { op('del', { i: sel }); sel = -1; };
// 直す間は、卓の口は鳴らさずに、選ぶ・入れ替える
const cellAt = (e) => { const x = document.elementFromPoint(e.clientX, e.clientY), y = x && x.closest('#desk [data-i]'); return y ? +y.dataset.i : -1; };
const mark = (i) => $('desk').querySelectorAll('[data-i]').forEach((x) => x.classList.toggle('over', +x.dataset.i === i));
$('desk').addEventListener('pointerdown', (e) => {
  if (!editing) return;
  const h = e.target.closest('h2');
  if (h) { e.stopPropagation(); return heading(h); }
  e.preventDefault(); e.stopPropagation(); drag = cellAt(e);
  if (drag >= 0) { $('desk').setPointerCapture(e.pointerId); sel = drag; editor(); }
}, true);
$('desk').addEventListener('pointermove', (e) => { if (editing && drag >= 0 && drag !== null) { const k = cellAt(e); mark(k !== drag ? k : -1); } }, true);
$('desk').addEventListener('pointerup', (e) => {
  if (!editing || drag === null) return;
  const k = cellAt(e), a = drag; drag = null; mark(-1);
  if (a >= 0 && k >= 0 && k !== a) { sel = k; op('swap', { a, b: k }); }
}, true);
$('desk').addEventListener('pointercancel', () => { drag = null; mark(-1); }, true);
$('desk').addEventListener('keydown', (e) => {
  if (!editing || e.target.matches('input')) return;
  const c = e.target.closest('[data-i]'); if (c && (e.key === 'Enter' || e.key === ' ')) { sel = +c.dataset.i; editor(); $('role').focus(); }
  if (c && e.key !== 'Tab') { e.preventDefault(); e.stopPropagation(); }
}, true);
for (const x of ['wheel', 'dblclick']) $('desk').addEventListener(x, (e) => { if (editing) e.stopPropagation(); }, true);
function heading(h) {           // 列の見出しを直す
  if (h.querySelector('input')) return;
  const i = el('input'); i.value = h.textContent; i.setAttribute('aria-label', '列の見出し'); h.replaceChildren(i); setTimeout(() => i.focus(), 0);
  let done = false;
  const end = () => { if (!done) { done = true; op('head', { col: +h.dataset.col, text: i.value }); } };
  i.onblur = end; i.onkeydown = (e) => { if (e.key === 'Enter') end(); };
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
  for (const [fn, is] of Object.entries(byFn)) for (const i of is) {
    const x = ctls[i], led = s.led[fn], act = def.ctl[fn];
    if (led) x.light(led[0], led[1]);
    if (s.desk[fn] != null) x.set(s.desk[fn]);
    if (act && act.startsWith('dial ')) x.text(dialText(act.slice(5).trim()));
    else if (fn.startsWith('cc ') && s.text[fn.slice(3)] != null) x.text(s.text[fn.slice(3)]);
  }
  for (const i of byFn['cc 105'] || []) set($('desk').querySelector(`[data-i="${i}"]`), 'title', '曲げる相手：' + s.target);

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
  set($('midiSt'), 'textContent', m.error ? 'この MIDI コンを開けない（ほかのアプリが使っているかもしれない）' : '');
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
    if (m.t === 'def') { const first = !def; def = m; roles = Object.fromEntries(m.roles.map((r) => [r.fn, r])); if (first) buildParts(); buildLists(); buildChapters(); $('source').value = m.source; if (lay) layout(lay); } else if (m.t === 'lay') layout(m); else if (m.t === 's') { if (def && lay) state(m); } else if (m.t === 'log') log(m.l);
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
$('reset').onclick = () => send({ t: 'reset' });
$('cmd').onsubmit = (e) => { e.preventDefault(); const v = $('line').value.trim(); if (v) { send({ t: 'do', s: v }); const o = el('option'); o.value = v; $('hist').prepend(o); $('line').value = ''; } };
document.querySelectorAll('[role=tab]').forEach((b) => { b.onclick = () => {
  document.querySelectorAll('[role=tab]').forEach((x) => { const on = x === b; x.setAttribute('aria-selected', on); $('tab-' + x.dataset.tab).hidden = !on; });
}; });

const typing = (t) => t.matches && t.matches('input, textarea, select');
const keyFn = (e) => (KEYS[e.code] ? 'note ' + KEYS[e.code] : ARROWS[e.key] ? 'cc ' + ARROWS[e.key] : null);
const keyHeld = {};             // 鍵 → 離す関数
document.addEventListener('keydown', (e) => {
  if (e.repeat || e.ctrlKey || e.metaKey || e.altKey || editing || typing(e.target)) return;
  const fn = keyFn(e); if (!fn || !lay || held.has('key ' + fn)) return;
  e.preventDefault();
  const i = (byFn[fn] || []).find((x) => ctls[x].down), [k, n] = fn.split(' ');      // 役の口が画面にあれば、その口を押す
  if (i != null) { ctls[i].down(); keyHeld[e.code] = ctls[i].up; return; }
  const up = () => { if (held.delete('key ' + fn)) desk(k, +n, 0); };
  held.set('key ' + fn, up); desk(k, +n, 127); keyHeld[e.code] = up;
});
document.addEventListener('keyup', (e) => { const up = keyHeld[e.code]; if (up) { delete keyHeld[e.code]; up(); } });
function releaseAll() { for (const up of [...held.values()]) up(); }
window.addEventListener('blur', releaseAll);
document.addEventListener('visibilitychange', () => { if (document.hidden) releaseAll(); });
connect();
