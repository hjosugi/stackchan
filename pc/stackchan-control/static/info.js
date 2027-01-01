'use strict';
// 情報タブ: 本体の情報 (ファームウェア・電池・SD) と、期間別の使用量。読むだけで本体を起こさない。
// 共通の状態 (connected・switching) は app.js。
(() => {
  const tokyoOffsetMs = 9 * 3600 * 1000;
  function setState(id, text, error) {
    if ($(id).textContent !== text) $(id).textContent = text;
    $(id).classList.toggle('error', error);
  }
  function bytesLabel(value) {
    const gib = 1024 ** 3;
    return value >= gib ? `${(value / gib).toFixed(1)} GiB` : `${(value / 1024 ** 2).toFixed(1)} MiB`;
  }
  let infoPolling = false;
  async function refreshInfo() {
    if (!connected || switching || infoPolling) return;
    infoPolling = true; const version = generation;
    try {
      const data = await api('/api/hardware');
      if (version !== generation) return;
      $('device-version').textContent = `AKFW ${data.version}`;
      const charges = {charging: '充電中', discharging: '電池を使用中', idle: '充電・放電は少量', unknown: '確認できません'};
      $('device-battery').textContent = data.battery_percent >= 0 ? `約${data.battery_percent}%・${charges[data.charge_state] || '状態不明'}（${(data.battery_mv / 1000).toFixed(2)} V）` : '確認できません';
      let storage = '未認識・カードを確認してください';
      if (data.sd_mounted) {
        storage = `空き ${bytesLabel(data.sd_free)} / 合計 ${bytesLabel(data.sd_total)}（使用 ${bytesLabel(data.sd_used)}）`;
      } else if (data.sd_present === false) {
        storage = 'カードなし';
      } else if (data.sd_present === true) {
        storage = 'カードを読み込めません。差し込みと形式（FAT32）を確認してください。';
      }
      $('device-storage').textContent = storage;
      if (data.sd_io_error) setState('info-state', 'SDカードの読み書きを停止しました。カードを確認してください。', true);
      else if (data.sd_present === true && !data.sd_mounted) setState('info-state', 'SDカードへの保存を停止しています。', true);
      else setState('info-state', data.age_ms > 15000 ? '情報の更新が遅れています。' : '本体から取得しました。電池の%は目安です。', false);
    } catch (error) { if (version === generation) setState('info-state', error.message, true); }
    finally { infoPolling = false; }
  }

  let usagePolling = false, usageSequence = 0, customPending = false;
  // Budget is live device state. A failed history query must not clear or freeze it.
  let budgetSupported = false, budgetPolling = false, firstStatus = true, wasWorking = false;
  const needsVoiceBudget = () => paneShown('conversation') || paneShown('settings-panel');
  const credits = hundredths => hundredths === 0 ? '0' : (hundredths / 100).toLocaleString('ja-JP', {maximumFractionDigits: 2});
  function budgetUnavailable(message, state = 'unavailable') {
    $('budget-counts').hidden = true;
    $('budget-note').textContent = '';
    $('chat-budget').hidden = !budgetSupported;
    updateVoiceBudget(state);
    setState('budget-state', message, true);
    setState('chat-budget', message, true);
  }
  function creditBalance(data, key) {
    // Match the firmware's hundredths. Never round available credit up at a stop.
    if (![data[key + '_limit'], data[key + '_used']].every(Number.isFinite)) throw new Error('利用枠の値を確認できません。');
    const total = Math.floor(data[key + '_limit'] * 100 + 1e-8);
    const used = Math.ceil(data[key + '_used'] * 100 - 1e-8);
    if (![used, total].every(Number.isSafeInteger) || used < 0 || total <= 0) throw new Error('利用枠の値を確認できません。');
    const left = Math.max(0, total - used);
    const held = data.week_held > 0 ? '、仮確保を含む' : '';
    $('budget-' + key).textContent = `残り ${credits(left)} クレジット（使用 ${credits(used)} / 上限 ${credits(total)}${held}）`;
    return left;
  }
  function showBudget(data) {
    if (!data || ![data.monthly_usd, data.limit_usd].every(n => Number.isFinite(n) && n >= 0)) throw new Error('利用枠を確認できません。');
    const dollars = data.monthly_usd > 0 && data.monthly_usd < 0.0001 ? '< $0.0001' : `$${data.monthly_usd.toFixed(4)}`;
    $('budget-usd').textContent = `${dollars} / $${data.limit_usd.toFixed(2)}`;
    const abacus = data.week_limit !== undefined;
    for (const key of ['week','month','reset']) $('budget-' + key).parentElement.hidden = !abacus;
    for (const key of ['chat','stt']) {
      const el = $('budget-' + key);
      el.textContent = data[key + '_model'] || '';
      el.parentElement.hidden = !el.textContent;
    }
    let reason = data.reason || '';
    let summary = '';
    $('budget-note').textContent = '';
    if (abacus) {
      if (!data.week || !data.next_reset) {
        budgetUnavailable(reason ? '本体からの送信を停止中。' + reason : '本体の時刻を確認できません。', reason ? 'blocked' : 'unavailable');
        return;
      }
      if (!Number.isInteger(data.week) || data.week < 1 || data.week > 4 ||
          !Number.isSafeInteger(data.next_reset) || data.next_reset < 1 || data.next_reset > 0xffffffff ||
          !Number.isFinite(data.reserve) || data.reserve <= 0)
        throw new Error('本体の利用枠の値を確認できません。');
      $('budget-week-label').textContent = `Abacus 第${data.week}週`;
      const week = creditBalance(data, 'week'), month = creditBalance(data, 'month');
      const reset = new Date(data.next_reset * 1000).toLocaleString('ja-JP',
        {timeZone:'Asia/Tokyo', month:'long', day:'numeric', hour:'2-digit', minute:'2-digit'});
      $('budget-reset').textContent = reset;
      const remaining = Math.min(week, month);
      const tighter = month < week ? '今回の請求期間' : `第${data.week}週（${reset}まで・日本時間）`;
      if (!reason && remaining < data.reserve * 100) reason = '送信前に必要なクレジットが足りません。';
      summary = `Abacus（本体）　${tighter}の残り ${credits(remaining)} クレジット`;
      if (remaining <= data.reserve * 200) summary += `（${data.reserve}未満で停止）`;
      $('budget-note').textContent = `この本体のAPI利用分です。週または請求期間の残りが${data.reserve}クレジット未満になると送信を止めます。ほかの端末やWebの使用分は含みません。概算利用額は請求額ではありません。` +
        (data.week_held ? `今週の仮確保分 ${credits(Math.ceil(data.week_held * 100 - 1e-8))} クレジットは残りから差し引いてあります。消費量が不明な分は戻しません。` : '');
    }
    const state = reason ? '本体からのクラウド送信を停止中。' + reason : '本体の予算内です。';
    updateVoiceBudget(reason ? 'blocked' : 'ready');
    $('budget-counts').hidden = false;
    setState('budget-state', state, !!reason);
    $('chat-budget').hidden = !abacus && !reason;
    setState('chat-budget', (summary ? summary + '。' : '') +
      (reason ? state + ' 本体だけで答えられる「電池残量」などは文字で質問できます。' : ''), !!reason);
  }
  async function refreshBudget() {
    if (!budgetSupported || !connected || switching || budgetPolling) return;
    const version = generation;
    budgetPolling = true;
    $('budget-panel').hidden = false;
    try {
      const data = await api('/api/budget');
      if (version === generation) showBudget(data);
    } catch (error) {
      if (version === generation) budgetUnavailable('現在の利用枠を取得できません。' + error.message);
    } finally {
      budgetPolling = false;
      if (version !== generation) refreshBudget();
    }
  }
  const outcomes = ['noise', 'short', 'empty', 'stt_error', 'no_name', 'replied', 'reply_error'];
  function listeningState(message, error = false) {
    $('listening-counts').hidden = true;
    setState('listening-state', message, error);
  }
  async function refreshListening(range, sequence) {
    try {
      const stats = await api(`/api/listening-stats?${new URLSearchParams(range)}`);
      if (sequence !== usageSequence) return;
      if (!stats.time_ready) return listeningState('本体の時刻を同期しています。');
      if (!stats.recorded_days) return listeningState('この期間に判定の記録はありません。');
      for (const key of outcomes) {
        $(`listening-${key}`).textContent = `${stats[key].toLocaleString('ja-JP')} 回`;
      }
      $('listening-counts').hidden = false;
      const period = range.from === range.to ? range.from : `${range.from} 〜 ${range.to}`;
      const coverage = stats.partial ? `。記録がある${stats.recorded_days}日分のみ集計` : '';
      const warning = stats.save_error ? '。本体への保存に失敗しています。' : '';
      setState('listening-state', period + coverage + warning, !!stats.save_error);
    } catch (error) {
      if (sequence === usageSequence) listeningState(error.message, true);
    }
  }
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
    if (customPending) {
      clearUsage('日付を選んだら「この期間で表示する」を押してください。');
      return;
    }
    const range = usageRange();
    if (!range.from || !range.to || range.from > range.to) {
      clearUsage('開始日と終了日を日付の順に指定してください。', true);
      return;
    }
    usagePolling = true; const sequence = usageSequence;
    try {
      const data = await api(`/api/usage?${new URLSearchParams(range)}`);
      if (sequence !== usageSequence) return;
      for (const [key, id] of [['input_tokens', 'usage-input'], ['cached_input_tokens', 'usage-cached'], ['output_tokens', 'usage-output'], ['calls', 'usage-calls']]) $(id).textContent = data.time_ready ? Number(data[key]).toLocaleString('ja-JP') : '—';
      const tenths = Math.round(data.stt_ms / 100);
      const duration = (tenths >= 600 ? Math.floor(tenths / 600) + '分' : '') + ((tenths % 600) / 10).toFixed(1) + '秒';
      $('usage-stt').textContent = data.time_ready ? duration : '—';
      $('usage-counts').hidden = !data.time_ready;
      setState('usage-state', !data.time_ready ? '本体の時刻を同期しています。'
        : `${range.from} 〜 ${range.to}${data.partial ? '。指定期間の一部だけ記録されています。' : ''}${data.save_error ? ' 本体への記録に失敗しています。' : ''}`, !!data.save_error);
      if (data.budget_supported && !budgetSupported) {
        budgetSupported = true;
        await refreshBudget();
      }
      if (sequence !== usageSequence) return;
      if (!data.listening_supported) listeningState('判定の記録には AKFW 0.7.15 以降が必要です。');
      else if (!data.time_ready) listeningState('本体の時刻を同期しています。');
      else await refreshListening(range, sequence);
    } catch (error) {
      if (sequence === usageSequence) clearUsage(error.message, true);
    }
    finally { usagePolling = false; if (sequence !== usageSequence) refreshUsage(); }
  }
  function clearUsage(message, error = false) {
    $('usage-counts').hidden = true;
    setState('usage-state', message, error);
    listeningState(error ? '期間の集計を確認できません。' : message, error);
  }
  function changePeriod() {
    usageSequence++;
    customPending = false;
    clearUsage('集計中…');
    refreshBudget();
    refreshUsage();
  }
  $('usage-period').addEventListener('change', () => {
    $('usage-dates').hidden = $('usage-period').value !== 'custom';
    if ($('usage-period').value === 'custom' && !$('usage-to').value) {
      const today = new Date(Date.now() + tokyoOffsetMs).toISOString().slice(0, 10);
      $('usage-from').value = today; $('usage-to').value = today;
    }
    changePeriod();
  });
  $('usage-form').addEventListener('input', () => {
    usageSequence++;
    customPending = true;
    clearUsage('日付を選んだら「この期間で表示する」を押してください。');
  });
  $('usage-form').addEventListener('submit', event => { event.preventDefault(); changePeriod(); });

  function clearInfo() {
    firstStatus = true;
    wasWorking = false;
    usageSequence++;
    for (const id of ['device-version','device-battery','device-storage']) $(id).textContent = '—';
    setState('info-state', '本体の接続待ちです。');
    clearUsage('本体の接続待ちです。');
    budgetUnavailable('本体に接続して、現在の利用枠を確認してください。', 'ready');
  }
  panels.offline.push(clearInfo);
  panels.switching.push(() => {
    clearInfo();
    budgetSupported = false;
    $('budget-panel').hidden = $('chat-budget').hidden = true;
  });
  panels.shown.info = () => { refreshInfo(); refreshBudget(); refreshUsage(); };
  panels.shown.conversation = () => { if (paneShown('conversation')) refreshBudget(); };
  panels.status.push(status => {
    const working = ['chat', 'reply', 'transcribe', 'record', 'recording', 'working', 'agent', 'mic_transcribe'].includes(status.loop_stage);
    if (firstStatus) {
      firstStatus = false;
      // AKFW 0.7.18 introduced budget. Older devices must not receive this command.
      const match = /^(\d+)\.(\d+)\.(\d+)/.exec(status.version || '');
      if (match) budgetSupported = +match[1] > 0 || +match[2] > 7 || (+match[2] === 7 && +match[3] >= 18);
      $('budget-panel').hidden = $('chat-budget').hidden = !budgetSupported;
      updateVoiceBudget(budgetSupported ? 'checking' : 'ready');
      if (budgetSupported) {
        setState('budget-state', '本体の利用枠を確認中です。', false);
        setState('chat-budget', '本体の利用枠を確認中です。', false);
      }
      if (paneShown('info')) panels.shown.info();
      else refreshBudget();
    } else if (wasWorking && !working && needsVoiceBudget()) refreshBudget();
    wasWorking = working;
  });
  setInterval(() => { if (!document.hidden && paneShown('info')) panels.shown.info(); }, 5000);
  setInterval(() => { if (!document.hidden && needsVoiceBudget()) refreshBudget(); }, 30000);
})();
