// Веб-страницы (дашборд + калибровка) как PROGMEM raw-строки.
// Вынесено в отдельный заголовок: препроцессор Arduino некорректно обрабатывает
// апострофы/кавычки JS внутри raw-строк в .ino, а содержимое .h попадает прямо
// в g++, который понимает C++11 raw string literals правильно.
#pragma once
#include <Arduino.h>

const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="ru">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<title>Влажность почвы</title>
<script src="https://cdn.tailwindcss.com"></script>
<script src="https://cdn.jsdelivr.net/npm/chart.js@4"></script>
<style>
  :root { -webkit-font-smoothing: antialiased; }
  body {
    font-family: -apple-system, BlinkMacSystemFont, "SF Pro Text", "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
    background: #f5f5f7;
  }
  .card {
    background: rgba(255,255,255,0.8);
    backdrop-filter: saturate(180%) blur(20px);
    -webkit-backdrop-filter: saturate(180%) blur(20px);
    border: 0.5px solid rgba(0,0,0,0.06);
    box-shadow: 0 1px 3px rgba(0,0,0,0.04), 0 8px 30px rgba(0,0,0,0.04);
  }
  .gauge { transform: rotate(-90deg); }
  .gauge__bg { stroke: #e9e9ec; }
  .num { font-feature-settings: "tnum"; letter-spacing: -0.02em; }
</style>
</head>
<body class="min-h-screen text-neutral-900">
  <div class="max-w-5xl mx-auto px-4 sm:px-6 py-10">

    <header class="mb-8 flex items-end justify-between">
      <div>
        <h1 class="text-3xl sm:text-4xl font-semibold tracking-tight">🌱 Влажность почвы</h1>
        <p class="text-neutral-500 mt-1 text-sm">Мониторинг полива ваших растений</p>
      </div>
      <div class="text-right">
        <div id="status" class="text-xs text-neutral-400">подключение…</div>
        <div id="updated" class="text-xs text-neutral-400 mt-0.5"></div>
        <a href="/calibrate" class="inline-block mt-1 text-xs text-blue-500 hover:text-blue-600">⚙︎ Калибровка</a>
      </div>
    </header>

    <div id="warn" class="hidden mb-6 text-sm rounded-2xl px-4 py-3 bg-amber-50 text-amber-800 border border-amber-200"></div>

    <!-- Карточки датчиков -->
    <section id="cards" class="grid grid-cols-1 sm:grid-cols-2 lg:grid-cols-4 gap-4 mb-8"></section>

    <!-- График истории -->
    <section class="card rounded-3xl p-5 sm:p-6">
      <div class="flex items-center justify-between mb-4">
        <h2 class="text-lg font-semibold tracking-tight">История за 7 дней</h2>
        <span class="text-xs text-neutral-400">среднее за каждые 6 часов</span>
      </div>
      <div class="h-72 sm:h-80">
        <canvas id="chart"></canvas>
      </div>
    </section>

    <footer class="text-center text-xs text-neutral-400 mt-8">ESP32 · обновление каждые 5 c</footer>
  </div>

<script>
const COLORS = ['#0a84ff', '#34c759', '#ff9f0a', '#ff375f'];

function levelColor(p) {
  if (p < 30) return '#ff453a';   // сухо
  if (p > 75) return '#0a84ff';   // мокро
  return '#34c759';               // норма
}
function levelText(p) {
  if (p < 30) return 'Сухо';
  if (p > 75) return 'Влажно';
  return 'Норма';
}

let chart;
let cardsBuilt = false;

function buildCards(sensors) {
  const wrap = document.getElementById('cards');
  wrap.innerHTML = '';
  sensors.forEach((s, i) => {
    const el = document.createElement('div');
    el.className = 'card rounded-3xl p-5 flex flex-col items-center';
    el.innerHTML = `
      <div class="w-full flex items-center justify-between mb-3 gap-2">
        <span id="nameWrap${i}" class="flex items-center gap-1 min-w-0 flex-1">
          <span id="name${i}" class="text-sm font-medium text-neutral-700 truncate">${esc(s.name)}</span>
          <button onclick="editName(${i})" title="Переименовать" class="shrink-0 text-neutral-300 hover:text-blue-500 transition leading-none">✎</button>
        </span>
        <span class="text-[10px] text-neutral-400 shrink-0">GPIO ${s.pin}</span>
      </div>
      <div class="relative w-28 h-28">
        <svg class="gauge w-28 h-28" viewBox="0 0 120 120">
          <circle class="gauge__bg" cx="60" cy="60" r="52" fill="none" stroke-width="10"/>
          <circle id="arc${i}" cx="60" cy="60" r="52" fill="none" stroke-width="10"
                  stroke-linecap="round" stroke-dasharray="326.7" stroke-dashoffset="326.7"/>
        </svg>
        <div class="absolute inset-0 flex flex-col items-center justify-center">
          <span id="pct${i}" class="num text-2xl font-semibold">--</span>
          <span class="text-[11px] text-neutral-400">%</span>
        </div>
      </div>
      <div id="lvl${i}" class="mt-3 text-xs font-medium px-2.5 py-1 rounded-full bg-neutral-100 text-neutral-500">—</div>
      <div id="raw${i}" class="mt-2 text-[11px] text-neutral-400">raw —</div>
    `;
    wrap.appendChild(el);
  });
  cardsBuilt = true;
}

function esc(s) {
  return String(s).replace(/[&<>"]/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
}

const editing = new Set();
const origName = {};

function restoreLabel(i, text) {
  const wrap = document.getElementById('nameWrap'+i);
  if (!wrap) return;
  wrap.innerHTML = `
    <span id="name${i}" class="text-sm font-medium text-neutral-700 truncate">${esc(text)}</span>
    <button onclick="editName(${i})" title="Переименовать" class="shrink-0 text-neutral-300 hover:text-blue-500 transition leading-none">✎</button>`;
  editing.delete(i);
}

function editName(i) {
  if (editing.has(i)) return;
  editing.add(i);
  const cur = document.getElementById('name'+i).textContent;
  origName[i] = cur;
  const wrap = document.getElementById('nameWrap'+i);
  wrap.innerHTML = `
    <input id="nameInput${i}" maxlength="40"
           class="text-sm font-medium text-neutral-800 bg-neutral-100 rounded-lg px-2 py-1 w-full min-w-0 focus:outline-none focus:ring-2 focus:ring-blue-300">
    <button onclick="saveName(${i})" title="Сохранить" class="shrink-0 text-green-500 hover:text-green-600 leading-none">✓</button>
    <button onclick="restoreLabel(${i}, origName[${i}])" title="Отмена" class="shrink-0 text-neutral-400 hover:text-red-500 leading-none">✕</button>`;
  const inp = document.getElementById('nameInput'+i);
  inp.value = cur;
  inp.focus();
  inp.select();
  inp.addEventListener('keydown', e => {
    if (e.key === 'Enter') { e.preventDefault(); saveName(i); }
    else if (e.key === 'Escape') { e.preventDefault(); restoreLabel(i, origName[i]); }
  });
}

async function saveName(i) {
  const inp = document.getElementById('nameInput'+i);
  if (!inp) return;
  const v = inp.value.trim();
  if (!v) { restoreLabel(i, origName[i]); return; }
  const params = new URLSearchParams();
  params.append('name'+i, v);
  try {
    const r = await fetch('/api/names', {
      method: 'POST',
      headers: {'Content-Type':'application/x-www-form-urlencoded'},
      body: params.toString()
    });
    const data = await r.json();
    const name = (data.names && data.names[i]) ? data.names[i] : v;
    restoreLabel(i, name);
    if (chart && chart.data.datasets[i]) { chart.data.datasets[i].label = name; chart.update('none'); }
  } catch (e) {
    restoreLabel(i, origName[i]);
  }
}

function updateCards(sensors) {
  sensors.forEach((s, i) => {
    const ne = document.getElementById('name'+i);
    if (ne && !editing.has(i)) ne.textContent = s.name;
    const p = Math.round(s.pct);
    const arc = document.getElementById('arc'+i);
    const C = 2 * Math.PI * 52; // 326.7
    arc.style.strokeDashoffset = (C * (1 - s.pct/100)).toFixed(1);
    arc.style.stroke = levelColor(s.pct);
    arc.style.transition = 'stroke-dashoffset .6s ease, stroke .6s ease';
    document.getElementById('pct'+i).textContent = p;
    const lvl = document.getElementById('lvl'+i);
    lvl.textContent = levelText(s.pct);
    lvl.style.color = levelColor(s.pct);
    document.getElementById('raw'+i).textContent = 'raw ' + s.raw;
  });
}

function fmt(tsSec) {
  const d = new Date(tsSec * 1000);
  return d.toLocaleString([], {weekday:'short', hour:'2-digit', minute:'2-digit'});
}

function updateChart(data) {
  const labels = data.history.map(h => fmt(h.t));
  const datasets = data.sensors.map((s, i) => ({
    label: s.name,
    data: data.history.map(h => h.v[i]),
    borderColor: COLORS[i],
    backgroundColor: COLORS[i] + '22',
    borderWidth: 2,
    tension: 0.35,
    pointRadius: 0,
    pointHoverRadius: 4,
    fill: false,
    spanGaps: true,
  }));

  if (!chart) {
    const ctx = document.getElementById('chart');
    chart = new Chart(ctx, {
      type: 'line',
      data: { labels, datasets },
      options: {
        responsive: true,
        maintainAspectRatio: false,
        interaction: { mode: 'index', intersect: false },
        scales: {
          y: { min: 0, max: 100,
               grid: { color: 'rgba(0,0,0,0.05)' },
               ticks: { callback: v => v + '%', color: '#8e8e93' } },
          x: { grid: { display: false }, ticks: { color: '#8e8e93', maxRotation: 0, autoSkip: true, maxTicksLimit: 8 } }
        },
        plugins: {
          legend: { position: 'bottom', labels: { usePointStyle: true, boxWidth: 8, color: '#3a3a3c', font: { size: 12 } } },
          tooltip: { callbacks: { label: c => c.dataset.label + ': ' + Math.round(c.parsed.y) + '%' } }
        }
      }
    });
  } else {
    chart.data.labels = labels;
    chart.data.datasets.forEach((ds, i) => {
      ds.data = data.history.map(h => h.v[i]);
      if (data.sensors[i] && !editing.has(i)) ds.label = data.sensors[i].name;
    });
    chart.update('none');
  }
}

async function tick() {
  try {
    const r = await fetch('/api/data', { cache: 'no-store' });
    const data = await r.json();

    if (!cardsBuilt) buildCards(data.sensors);
    updateCards(data.sensors);
    updateChart(data);

    document.getElementById('status').textContent = '● онлайн';
    document.getElementById('status').className = 'text-xs text-green-500';
    if (data.synced) {
      document.getElementById('updated').textContent = 'обновлено ' + new Date().toLocaleTimeString();
    } else {
      document.getElementById('updated').textContent = 'ожидание синхронизации времени…';
    }

    const warn = document.getElementById('warn');
    if (!data.synced) {
      warn.classList.remove('hidden');
      warn.textContent = '⏳ Время ещё не синхронизировано по NTP — история начнёт записываться после синхронизации.';
    } else {
      warn.classList.add('hidden');
    }
  } catch (e) {
    document.getElementById('status').textContent = '● оффлайн';
    document.getElementById('status').className = 'text-xs text-red-400';
  }
}

tick();
setInterval(tick, 5000);
</script>
</body>
</html>
)rawliteral";

const char CALIB_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="ru">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<title>Калибровка датчиков</title>
<script src="https://cdn.tailwindcss.com"></script>
<style>
  body { font-family: -apple-system, BlinkMacSystemFont, "SF Pro Text", "Segoe UI", Roboto, Helvetica, Arial, sans-serif; background: #f5f5f7; -webkit-font-smoothing: antialiased; }
  .card { background: rgba(255,255,255,0.8); backdrop-filter: saturate(180%) blur(20px); -webkit-backdrop-filter: saturate(180%) blur(20px); border: 0.5px solid rgba(0,0,0,0.06); box-shadow: 0 1px 3px rgba(0,0,0,0.04), 0 8px 30px rgba(0,0,0,0.04); }
  .num { font-feature-settings: "tnum"; letter-spacing: -0.02em; }
  input[type=number] { -moz-appearance: textfield; }
  input[type=number]::-webkit-outer-spin-button, input[type=number]::-webkit-inner-spin-button { -webkit-appearance: none; margin: 0; }
</style>
</head>
<body class="min-h-screen text-neutral-900">
  <div class="max-w-3xl mx-auto px-4 sm:px-6 py-10">

    <header class="mb-6 flex items-center justify-between">
      <div>
        <h1 class="text-3xl font-semibold tracking-tight">Калибровка</h1>
        <p class="text-neutral-500 mt-1 text-sm">Задайте «сухо» и «мокро» для каждого датчика</p>
      </div>
      <a href="/" class="text-sm text-blue-500 hover:text-blue-600">‹ К дашборду</a>
    </header>

    <div class="card rounded-2xl p-4 mb-6 text-sm text-neutral-600 leading-relaxed">
      <p class="mb-1"><b>Как калибровать:</b></p>
      <p>1. Выньте датчик и протрите насухо → нажмите <b>«Снять сухое»</b>.</p>
      <p>2. Опустите датчик в стакан с водой (до линии, как в почве) → нажмите <b>«Снять мокрое»</b>.</p>
      <p>3. Нажмите <b>«Сохранить»</b>. Значения запишутся в память ESP32.</p>
    </div>

    <section id="list" class="space-y-4"></section>

    <div class="mt-6 flex items-center gap-3">
      <button id="save" class="px-5 py-2.5 rounded-full bg-blue-500 text-white text-sm font-medium hover:bg-blue-600 active:scale-95 transition">Сохранить</button>
      <span id="msg" class="text-sm text-neutral-400"></span>
    </div>
  </div>

<script>
let sensors = [];

function row(s, i) {
  return `
  <div class="card rounded-2xl p-5" data-i="${i}">
    <div class="flex items-center justify-between mb-4">
      <div>
        <div class="font-medium">${s.name}</div>
        <div class="text-[11px] text-neutral-400">GPIO ${s.pin}</div>
      </div>
      <div class="text-right">
        <div class="text-[11px] text-neutral-400">текущее raw</div>
        <div id="raw${i}" class="num text-2xl font-semibold">--</div>
        <div id="pct${i}" class="text-xs text-neutral-400">-- %</div>
      </div>
    </div>
    <div class="grid grid-cols-2 gap-4">
      <div>
        <label class="text-xs text-neutral-500">Сухо (0 %)</label>
        <div class="flex gap-2 mt-1">
          <input id="air${i}" type="number" value="${s.air}" class="w-24 px-3 py-2 rounded-xl bg-neutral-100 text-sm num focus:outline-none focus:ring-2 focus:ring-blue-300">
          <button onclick="snap(${i},'air')" class="text-xs px-3 py-2 rounded-xl bg-neutral-200 hover:bg-neutral-300 active:scale-95 transition whitespace-nowrap">Снять сухое</button>
        </div>
      </div>
      <div>
        <label class="text-xs text-neutral-500">Мокро (100 %)</label>
        <div class="flex gap-2 mt-1">
          <input id="water${i}" type="number" value="${s.water}" class="w-24 px-3 py-2 rounded-xl bg-neutral-100 text-sm num focus:outline-none focus:ring-2 focus:ring-blue-300">
          <button onclick="snap(${i},'water')" class="text-xs px-3 py-2 rounded-xl bg-neutral-200 hover:bg-neutral-300 active:scale-95 transition whitespace-nowrap">Снять мокрое</button>
        </div>
      </div>
    </div>
  </div>`;
}

let lastRaw = [];
function snap(i, kind) {
  if (lastRaw[i] === undefined) return;
  document.getElementById(kind + i).value = lastRaw[i];
}

async function load() {
  const r = await fetch('/api/calib', { cache: 'no-store' });
  const data = await r.json();
  sensors = data.sensors;
  document.getElementById('list').innerHTML = sensors.map(row).join('');
  refresh(data);
}

function refresh(data) {
  data.sensors.forEach((s, i) => {
    lastRaw[i] = s.raw;
    const re = document.getElementById('raw'+i);
    const pe = document.getElementById('pct'+i);
    if (re) re.textContent = s.raw;
    if (pe) pe.textContent = Math.round(s.pct) + ' %';
  });
}

async function poll() {
  try {
    const r = await fetch('/api/calib', { cache: 'no-store' });
    refresh(await r.json());
  } catch (e) {}
}

document.getElementById('save').onclick = async () => {
  const msg = document.getElementById('msg');
  const params = new URLSearchParams();
  sensors.forEach((s, i) => {
    params.append('air' + i, document.getElementById('air'+i).value);
    params.append('water' + i, document.getElementById('water'+i).value);
  });
  msg.textContent = 'сохранение…';
  try {
    const r = await fetch('/api/calib', { method: 'POST', headers: {'Content-Type':'application/x-www-form-urlencoded'}, body: params.toString() });
    msg.textContent = r.ok ? '✓ сохранено' : 'ошибка';
    msg.className = r.ok ? 'text-sm text-green-500' : 'text-sm text-red-400';
  } catch (e) {
    msg.textContent = 'ошибка сети';
    msg.className = 'text-sm text-red-400';
  }
  setTimeout(() => { document.getElementById('msg').textContent = ''; }, 3000);
};

load();
setInterval(poll, 2000);
</script>
</body>
</html>
)rawliteral";
