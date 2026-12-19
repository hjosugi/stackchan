'use strict';
// 本体が唯一の時計。画面の秒表示だけ受信時刻から補い、満了・操作の可否は本体の返事で決める。
(() => {
  let current, receivedAt, pending = false, epoch = 0, error = '';
  const captions = {
    running: ['一時停止', '中止する', '計測中'],
    paused: ['再開する', '中止する', '一時停止中'],
    done: ['5分後にもう一度', '確認しました', '時間になりました。'],
  };
  function updateClock() {
    if (!current || current.state === 'idle') return;
    const elapsed = current.state === 'running' ? performance.now() - receivedAt : 0;
    const left = Math.max(0, current.remaining_ms - elapsed);
    const seconds = Math.ceil(left / 1000);
    const pad = n => String(n).padStart(2, '0');
    const hours = Math.floor(seconds / 3600);
    $('timer-clock').textContent = (hours ? hours + ':' : '') + pad(Math.floor(seconds / 60) % 60) + ':' + pad(seconds % 60);
    $('timer-progress').max = current.duration_ms;
    $('timer-progress').value = current.duration_ms - left;
  }
  function render() {
    $('desk-timer').hidden = !current && !error;
    $('timer-fields').disabled = !connected || switching || pending || !current;
    const active = current && current.state !== 'idle';
    $('timer-setup').hidden = !!active;
    $('timer-live').hidden = $('timer-clock').hidden = !active;
    if (active) {
      const [change, stop, state] = captions[current.state];
      $('timer-change').textContent = change;
      $('timer-stop').textContent = stop;
      $('timer-detail').textContent = current.label ? `${state}　${current.label}` : state;
      updateClock();
    }
    $('timer-status').classList.toggle('error', !!error);
    $('timer-status').textContent = error || (current?.state === 'done' ? '本体の通知を表示中は画面のタップでも確認できます。' : '');
    $('timer-help').textContent = (current?.lights ? '左右のランプで残り時間を示します。' : '') +
      'ブラウザーを閉じても動きます。本体を再起動すると消えます。';
  }
  async function sync(action, extra = {}) {
    if (pending || !connected || switching || (!current && action !== 'status')) return;
    const ticket = epoch;
    const edit = action !== 'status';
    pending = true;
    if (edit) render();
    try {
      const command = {op: 'timer', action, ...extra};
      if (edit) command.revision = current.revision;
      const result = await api('/api/command', command);
      if (epoch !== ticket) return;
      if (result.state !== 'idle' && !Object.hasOwn(captions, result.state)) throw new Error('タイマーの状態を確認できません。');
      current = result;
      receivedAt = performance.now();
      error = '';
    } catch (e) {
      if (epoch === ticket) error = e.message;
    } finally {
      if (epoch === ticket) { pending = false; render(); }
    }
  }
  function reset() { ++epoch; current = undefined; pending = false; error = ''; render(); }
  panels.offline.push(reset);
  panels.switching.push(reset);
  panels.status.push(status => {
    if (!Number.isInteger(status.timer_rev)) { if (current || pending || error) reset(); return; }
    if (current?.revision !== status.timer_rev ||
        (current.state === 'running' && performance.now() - receivedAt >= 15000)) sync('status');
  });
  $('timer-unit').addEventListener('change', () => {
    $('timer-amount').max = 86400 / Number($('timer-unit').value);
  });
  $('timer-form').addEventListener('submit', e => {
    e.preventDefault();
    if (current?.state !== 'idle') return;
    const seconds = Number($('timer-amount').value) * Number($('timer-unit').value);
    sync('start', {seconds, label: $('timer-label').value.trim()});
  });
  $('timer-change').addEventListener('click', () => {
    sync({running: 'pause', paused: 'resume', done: 'snooze'}[current.state]);
  });
  $('timer-stop').addEventListener('click', () => sync('cancel'));
  setInterval(() => { if (!document.hidden && current?.state === 'running') updateClock(); }, 250);
})();
