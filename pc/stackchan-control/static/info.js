'use strict';
// 情報タブ: 本体の情報 (ファームウェア・電池・SD) と、期間別の使用量。読むだけで本体を起こさない。
// 共通の状態 (connected・switching) は app.js。
(() => {
  const tokyoOffsetMs = 9 * 3600 * 1000;
  function setState(id, text, error) {
    $(id).textContent = text; $(id).classList.toggle('error', error);
  }
  function bytesLabel(value) {
    const gib = 1024 ** 3;
    return value >= gib ? `${(value / gib).toFixed(1)} GiB` : `${(value / 1024 ** 2).toFixed(1)} MiB`;
  }
  let infoPolling = false;
  async function refreshInfo() {
    if (!connected || switching || infoPolling) return;
    infoPolling = true;
    try {
      const data = await api('/api/hardware');
      $('device-version').textContent = `AKFW ${data.version}`;
      const charges = {charging: '充電中', discharging: '電池を使用中', idle: '充電・放電は少量', unknown: '確認できません'};
      $('device-battery').textContent = data.battery_percent >= 0 ? `約${data.battery_percent}%・${charges[data.charge_state] || '状態不明'}（${(data.battery_mv / 1000).toFixed(2)} V）` : '確認できません';
      $('device-storage').textContent = data.sd_mounted ? `空き ${bytesLabel(data.sd_free)} / 合計 ${bytesLabel(data.sd_total)}（使用 ${bytesLabel(data.sd_used)}）` : '未認識・カードを確認してください';
      setState('info-state', data.age_ms > 15000 ? '情報の更新が遅れています。' : '本体から取得しました。電池の%は目安です。', false);
    } catch (error) { setState('info-state', error.message, true); }
    finally { infoPolling = false; }
  }

  let usagePolling = false, usageSequence = 0;
  // 期間の初めと終わり (YYYY-MM-DD)。今日は日本時間で数える。
  function usageRange() {
    const today = new Date(Date.now() + tokyoOffsetMs), end = today.toISOString().slice(0, 10);
    today.setUTCHours(0, 0, 0, 0);
    switch ($('usage-period').value) {
      case 'today': break;
      case 'week': today.setUTCDate(today.getUTCDate() - 6); break;
      case '30days': today.setUTCDate(today.getUTCDate() - 29); break;
      case 'month': today.setUTCDate(1); break;
      case 'custom': return {from: $('usage-from').value, to: $('usage-to').value};
    }
    return {from: today.toISOString().slice(0, 10), to: end};
  }
  async function refreshUsage() {
    if (!connected || switching || usagePolling) return;
    const range = usageRange();
    if (!range.from || !range.to) { $('usage-state').textContent = '開始日と終了日を選んでください。'; return; }
    usagePolling = true; const sequence = usageSequence;
    try {
      const data = await api(`/api/usage?${new URLSearchParams(range)}`);
      // 読んでいる間に期間が変わり、変わり終わっていたら、古い期間の値は捨てる。
      if (sequence !== usageSequence) return;
      for (const [key, id] of [['input_tokens', 'usage-input'], ['cached_input_tokens', 'usage-cached'], ['output_tokens', 'usage-output'], ['calls', 'usage-calls']]) $(id).textContent = data.time_ready ? Number(data[key]).toLocaleString('ja-JP') : '—';
      $('usage-stt').textContent = data.time_ready ? `${(data.stt_ms / 1000).toFixed(1)} 秒` : '—';
      setState('usage-state', !data.time_ready ? '本体の時刻を同期しています。'
        : `${range.from} 〜 ${range.to}${data.partial ? '。指定期間の一部だけ記録されています。' : ''}${data.save_error ? ' 本体への記録に失敗しています。' : ''}`, !!data.save_error);
    } catch (error) { setState('usage-state', error.message, true); }
    finally { usagePolling = false; if (sequence !== usageSequence) refreshUsage(); }
  }
  $('usage-period').addEventListener('change', () => {
    usageSequence++; $('usage-dates').hidden = $('usage-period').value !== 'custom';
    if ($('usage-period').value === 'custom' && !$('usage-to').value) {
      const today = new Date(Date.now() + tokyoOffsetMs).toISOString().slice(0, 10);
      $('usage-from').value = today; $('usage-to').value = today;
    }
    refreshUsage();
  });
  $('usage-form').addEventListener('submit', event => { event.preventDefault(); usageSequence++; refreshUsage(); });

  panels.shown.info = () => { refreshInfo(); refreshUsage(); };
  setInterval(() => { if (!document.hidden && paneShown('info')) { refreshInfo(); refreshUsage(); } }, 5000);
})();
