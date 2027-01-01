'use strict';
// 設定タブの本体の設定: マイク、表示、会話と自律動作、センサーの動作、記憶。
// 共通の状態 (connected・switching・generation など) は app.js。各設定は、読めたか (loaded)、
// 未保存の変更があるか (editing)、保存中か (saving) で表す。通信が切れても未保存の変更は残す。
(() => {
  // 状態の案内。error のときは赤くする。
  function setState(id, text, error = false) {
    $(id).textContent = text; $(id).classList.toggle('error', error);
  }
  // 本体の save_state (saved・pending・error) を、各設定の案内にする。
  function saveStateText(state, texts) { return texts[state] || texts.saved; }

  // ---- マイク -----------------------------------------------------------------------
  let micLoaded = false, micEditing = false, micSaving = false, micPolling = false, micSequence = 0;
  let micReloadPending = false;  // 読み込み中に「読み直す」を押された
  let trial, trialSending = false, trialError = '', trialRevision, trialId;
  // 直前の感度はこのページだけで持つ。別の本体や本体側の変更には適用しない。
  let savedSensitivity, previousSensitivity;
  const trialActive = () => ['queued', 'preparing', 'recording', 'recognizing', 'stopping'].includes(trial?.state);
  const sensitivityLabel = value => $('mic-sensitivity').querySelector(`option[value="${value}"]`)?.textContent;
  const callResults = {
    short: '音が短いか、音と音の間が空いたため、送信しませんでした。',
    noise: '一定の音が続いたため送信せず、周囲の音量に合わせて検出の目安を更新しました。',
    empty: '音は拾いましたが、言葉を聞き取れませんでした。指定文で感度を試してください。',
    error: '音声認識に失敗しました。接続と音声認識先を確認してください。',
    no_name: '言葉は聞き取れましたが、呼び名が一致しませんでした。呼び名から続けて話してください。',
    called: '呼び名を聞き取りました。',
    follow: '続きの言葉を聞き取りました。',
  };
  function showListening(info) {
    const level = $('mic-live-level'), last = $('mic-last-call');
    level.hidden = !Number.isFinite(info?.peak) || !Number.isFinite(info?.threshold);
    level.textContent = level.hidden ? '' : `直近の最大音量（RMS） ${info.peak} ／ 検出の目安 ${info.threshold}`;
    last.hidden = !Number.isFinite(info?.age_s) || !Object.hasOwn(callResults, info.result);
    if (last.hidden) { last.textContent = ''; return; }
    const detail = info.result === 'short' ? `検出した音の合計 ${info.voiced_ms}ミリ秒`
      : `音声認識 ${(info.stt_ms / 1000).toFixed(1)}秒`;
    const timing = info.result === 'noise' ? '' : `（${detail}）`;
    last.textContent = `${info.age_s}秒前${timing} ${callResults[info.result]}`;
  }
  const trialMessages = {
    queued: '本体が空くのを待っています。', preparing: '周囲の音を測っています。少し静かにしてください。',
    recording: '今、話してください。録音は5秒間です。', recognizing: '声を検出しました。指定文と照合しています…',
    stopping: '中止しています…', cancelled: '中止しました。テスト音声は送信していません。',
    measured: '計測が終わりました。音量と検出できた感度を確認してください。',
    quiet: '続けて聞こえる声がありませんでした。少し近づいて試してください。',
    noisy: '周囲の音が大きく、声を区別できません。静かな場所で試してください。',
    clipped: '音が割れています。録音音量を下げて保存し、もう一度試してください。',
    mismatch: '指定文と一致しませんでした。呼び名から続けて話してください。',
    empty: '音は拾いましたが、言葉を聞き取れませんでした。もう一度試してください。',
    stt_error: '音声認識に失敗しました。接続と音声認識先を確認してください。',
    mic_error: '内蔵マイクを使えませんでした。少し待って試してください。',
    unavailable: '録音を開始できませんでした。本体の会話や設定が終わってから試してください。',
  };
  function updateTrial() {
    $('mic-trial').hidden = !micLoaded || !trial || !connected || !hasPlugin(plugin.microphone);
    if ($('mic-trial').hidden) return;
    const active = trialActive();
    const blocked = deviceMenuOpen ? '本体の設定メニューを閉じてください。'
      : !behaviorLoaded ? '音声入力の設定を確認中です。'
      : !behaviorValue.voice_mode ? '音声入力をオンにして動作設定を保存してください。'
      : micEditing ? '未保存のマイク設定を保存するか、本体から読み直してください。' : '';
    $('trial-phrase').textContent = `「${trial.name}、おはよう」`;
    for (const id of ['trial-start', 'trial-level']) {
      $(id).disabled = !!blocked || switching || micSaving || trialSending || active;
      $(id).hidden = active;
    }
    $('trial-cancel').hidden = !['queued', 'preparing', 'recording'].includes(trial.state);
    $('trial-cancel').disabled = trialSending || switching;
    const own = trialId === trial.id;
    const label = own && trial.state === 'matched' && sensitivityLabel(trial.suggested);
    const same = Number($('mic-sensitivity').value) === trial.suggested;
    const match = label && `指定文を聞き取れました。推奨感度は「${label}」です。${same ? '現在の感度で使えます。' : ''}`;
    const status = trialError || (!active && blocked) || match || ((own || active) && trialMessages[trial.state]) || '';
    if ($('trial-status').textContent !== status) setState('trial-status', status, !!trialError);
    $('trial-apply').hidden = !label || same || !!blocked || micSaving || trialSending || switching;
    $('trial-apply').textContent = label ? `「${label}」を選ぶ（未保存）` : '推奨値を選ぶ';
    const readings = [];
    if ((own || active) && !['queued', 'preparing', 'cancelled', 'stopping', 'unavailable', 'mic_error'].includes(trial.state)) {
      const ratio = trial.room ? `（周囲の約${(trial.peak / trial.room).toFixed(1)}倍）` : '';
      readings.push(`音量の目安（RMS） 周囲 ${trial.room} ／ 録音中の最大 ${trial.peak}${ratio}`);
      const detected = [1,2,3,4,5].filter(n => trial.levels & (1 << (n - 1))).map(sensitivityLabel);
      if (detected.length) readings.push(`声を検出した感度　${detected.join('・')}`);
      if (trial.stt_ms) readings.push(`音声認識にかかった時間　${(trial.stt_ms / 1000).toFixed(1)}秒`);
    }
    $('trial-readings').hidden = !readings.length;
    $('trial-readings').textContent = readings.join('。');
  }
  async function sendTrial(command) {
    const version = generation;
    trialSending = true; trialError = ''; micSequence++; updateMicControls();
    try {
      const result = await api('/api/command', command);
      if (version !== generation || switching) return;
      trial = result.calibration;
      if (trialActive()) showListening();
      trialId = trial.id; trialRevision = result.revision;
    } catch (error) { if (version === generation) trialError = error.message; }
    finally { trialSending = false; updateMicControls(); }
  }
  $('trial-start').addEventListener('click', () => sendTrial({op: 'mic_calibrate', level_only: false}));
  $('trial-level').addEventListener('click', () => sendTrial({op: 'mic_calibrate', level_only: true}));
  $('trial-cancel').addEventListener('click', () => sendTrial({op: 'mic_cancel', trial_id: trial.id}));
  $('trial-apply').addEventListener('click', () => {
    $('mic-sensitivity').value = trial.suggested;
    $('mic-sensitivity').dispatchEvent(new Event('input'));
    $('mic-sensitivity').focus();
    setState('mic-state', '推奨感度を選びました。「マイク設定を保存する」で反映します。');
  });
  function updateMicControls() {
    updateTrial();
    $('mic-undo').hidden = !previousSensitivity || Number($('mic-sensitivity').value) === previousSensitivity;
    if (previousSensitivity) $('mic-undo').textContent = `変更前の感度「${sensitivityLabel(previousSensitivity)}」を選ぶ`;
    $('mic-reload').disabled = !hasPlugin(plugin.microphone) || !connected || switching || micSaving || trialSending || trialActive();
    $('microphone-fields').disabled = $('mic-reload').disabled || !micLoaded;
    if (connected && !hasPlugin(plugin.microphone)) setState('mic-state', '本体の音声入力は未導入です。ランチャーから追加できます。');
  }
  function micValues() {
    const source = $('mic-source-row').hidden ? {} : {source: $('mic-source').value};
    return {...source, gain: Number($('mic-gain').value), sensitivity: Number($('mic-sensitivity').value), silence_ms: Number($('mic-silence').value),
      wait_start_ms: Number($('mic-wait').value), max_record_ms: Number($('mic-maximum').value)};
  }
  function showMic(values) {
    $('mic-source-row').hidden = !['internal', 'pdm_b'].includes(values.source);
    if (!$('mic-source-row').hidden) $('mic-source').value = values.source;
    $('mic-gain').value = values.gain; $('mic-gain-value').textContent = `${values.gain}%`;
    $('mic-sensitivity').value = values.sensitivity; $('mic-silence').value = values.silence_ms;
    $('mic-wait').value = values.wait_start_ms ?? 4000; $('mic-maximum').value = values.max_record_ms ?? 8000;
  }
  function showMicSaveState(result) {
    setState('mic-state', saveStateText(result.save_state, {
      error: '本体への保存に失敗しました。もう一度保存してください。',
      pending: '保存待ち。録音・会話の終了後に保存します。',
      saved: '本体に保存済み。次の録音から反映します。',
    }), result.save_state === 'error');
  }
  async function refreshMic(force = false) {
    if (micPolling && force) { micReloadPending = true; return; }
    if (!hasPlugin(plugin.microphone) || !connected || switching || micSaving || micPolling || trialSending) return;
    micPolling = true;
    const version = generation, sequence = micSequence;
    try {
      const result = await api('/api/microphone');
      if (version !== generation || sequence !== micSequence || switching || micSaving) return;
      if (![result.gain, result.sensitivity, result.silence_ms].every(Number.isFinite))
        throw new Error('本体のマイク設定に対応したファームへ更新してください。');
      micLoaded = true;
      if (savedSensitivity !== result.sensitivity) previousSensitivity = undefined;
      savedSensitivity = result.sensitivity;
      if (trial?.name !== result.calibration?.name) trialId = undefined;
      trial = result.calibration;
      showListening(result.listening);
      if (trialRevision !== result.revision || trialId !== trial?.id) trialId = undefined;
      if (force || !micEditing) { showMic(result); micEditing = false; showMicSaveState(result); }
    } catch (error) { showListening(); setState('mic-state', error.message, true); }
    finally {
      micPolling = false; updateMicControls();
      if (micReloadPending) { micReloadPending = false; refreshMic(true); }
    }
  }
  for (const [id, minimum, maximum, step, initial] of [['mic-silence', 500, 5000, 250, 1000], ['mic-wait', 1000, 10000, 1000, 4000], ['mic-maximum', 4000, 20000, 1000, 8000]]) {
    for (let value = minimum; value <= maximum; value += step) $(id).add(new Option(`${value / 1000}秒${value === initial ? '（標準）' : ''}`, value));
    $(id).value = initial;
  }
  for (const id of ['mic-source', 'mic-gain', 'mic-sensitivity', 'mic-silence', 'mic-wait', 'mic-maximum']) $(id).addEventListener('input', () => {
    micEditing = true; $('mic-gain-value').textContent = `${$('mic-gain').value}%`;
    setState('mic-state', '変更は未保存です。'); updateMicControls();
  });
  $('mic-defaults').addEventListener('click', () => {
    showMic({...micValues(), gain: 100, sensitivity: 3, silence_ms: 1000, wait_start_ms: 4000, max_record_ms: 8000}); micEditing = true;
    updateMicControls();
    setState('mic-state', '標準値を選びました。「マイク設定を保存する」で反映します。');
  });
  $('mic-undo').addEventListener('click', () => {
    $('mic-sensitivity').value = previousSensitivity;
    $('mic-sensitivity').dispatchEvent(new Event('input'));
    $('mic-sensitivity').focus();
    setState('mic-state', '変更前の感度を選びました。「マイク設定を保存する」で反映します。');
  });
  $('mic-reload').addEventListener('click', () => refreshMic(true));
  $('microphone-form').addEventListener('submit', async event => {
    event.preventDefault();
    if ($('microphone-fields').disabled) return;
    micSaving = true; micSequence++; updateChatControls();
    try {
      const values = micValues();
      const result = await api('/api/microphone', values);
      if (values.source && result.source !== values.source) throw new Error('マイクの切り替えに対応した AKFW 0.7.16 以降が必要です。');
      if (savedSensitivity !== result.sensitivity) previousSensitivity = savedSensitivity;
      savedSensitivity = result.sensitivity;
      showMic(result); micEditing = false; trialId = undefined; trialError = ''; showMicSaveState(result);
    } catch (error) { setState('mic-state', error.message, true); }
    finally { micSaving = false; updateChatControls(); }
  });

  // ---- 表示 -------------------------------------------------------------------------
  let screenLoaded = false, screenEditing = false, screenSaving = false, screenPolling = false, screenSequence = 0;
  const screenFields = {font_size: 'display-font', bubble_width: 'display-width', scroll_speed: 'display-speed'};
  function updateScreenControls() { $('display-fields').disabled = !connected || switching || screenSaving || !screenLoaded; }
  function showScreen(result) {
    for (const [key, id] of Object.entries(screenFields)) $(id).value = result[key];
    setState('display-state', saveStateText(result.save_state, {
      pending: '本体への保存待ちです。', error: '保存に失敗しました。もう一度保存してください。', saved: '本体に保存済み。',
    }), result.save_state === 'error');
  }
  async function refreshScreen() {
    if (!connected || switching || screenSaving || screenPolling) return;
    screenPolling = true; const version = generation, sequence = screenSequence;
    try {
      const result = await api('/api/display');
      if (version !== generation || sequence !== screenSequence || switching || screenSaving) return;
      if (!Object.keys(screenFields).every(key => Number.isFinite(result[key]))) throw new Error('表示設定に対応したファームへ更新してください。');
      screenLoaded = true;
      if (!screenEditing) showScreen(result);
    } catch (error) { setState('display-state', error.message, true); }
    finally { screenPolling = false; updateScreenControls(); }
  }
  for (const id of Object.values(screenFields)) $(id).addEventListener('input', () => { screenEditing = true; setState('display-state', '変更は未保存です。'); });
  $('display-defaults').addEventListener('click', () => {
    showScreen({font_size: 12, bubble_width: 160, scroll_speed: 38}); screenEditing = true;
    setState('display-state', '標準値を選びました。「表示設定を保存する」で反映します。');
  });
  $('display-form').addEventListener('submit', async event => {
    event.preventDefault(); if (!connected || switching || screenSaving || !screenLoaded) return;
    screenSaving = true; screenSequence++; updateChatControls();
    try {
      const values = Object.fromEntries(Object.entries(screenFields).map(([key, id]) => [key, Number($(id).value)]));
      showScreen(await api('/api/display', values)); screenEditing = false;
    } catch (error) { setState('display-state', error.message, true); }
    finally { screenSaving = false; updateChatControls(); }
  });

  // ---- 会話と自律動作、センサーの動作 ------------------------------------------------
  // どちらも本体の「動作の設定」(behavior) で、同じ保存形式に保存する。
  const behaviorFields = {sleep_after_s: 'sleep-after', dim_percent: 'sleep-dim', history_mode: 'history-mode', voice_mode: 'voice-mode', follow_mode: 'follow-mode', follow_minutes: 'follow-minutes', autonomy_mode: 'autonomy-mode', autonomy_interval_s: 'autonomy-interval'};
  const followHint = $('follow-hint').textContent;
  const voiceOptions = {wake_only: 'wake-only', voice_lights: 'voice-lights'};
  const editedVoiceOptions = new Set();
  let behaviorLoaded = false, behaviorEditing = false, behaviorSaving = false, behaviorPolling = false, behaviorValue = null;
  // イベントと動作の順序は AKFW の sense.rs と同じ。
  const sensorEvents = [
    ['head_tap', '頭をタッチ'], ['head_stroke', '頭をなでる'], ['head_hold', '頭を長くさわる（1.5秒）'], ['shake', '本体をゆらす'],
    ['hand_over', '顔の前に手をかざす'], ['room_dark', '部屋が暗くなる（10秒）'], ['room_bright', '部屋が明るくなる（3秒）'],
  ];
  const sensorActionLabels = ['なにもしない', '起きて聞く', '起きる', 'よろこぶ', 'おどろく', '眠る', 'ことばで返す'];
  const sensorAction = {none: 0, listen: 1, wake: 2, happy: 3, surprise: 4, sleep: 5, speak: 6};
  let sensorEditing = false, sensorTesting = false, sensorPolling = false;
  let sensorReadings;
  const sensorReady = index => sensorReadings?.[index < 3 ? 'head_ready' : index === 3 ? 'imu_ready' : 'light_ready'] === true;
  const sensorSupported = () => Array.isArray(behaviorValue?.sensor_actions);
  function buildSensorRows() {
    for (const [index, [key, label]] of sensorEvents.entries()) {
      const row = document.createElement('div'), name = document.createElement('label'), select = document.createElement('select'), test = document.createElement('button');
      name.htmlFor = select.id = `sensor-action-${index}`; name.textContent = label;
      for (const [value, text] of sensorActionLabels.entries()) select.add(new Option(text, value));
      test.type = 'button'; test.className = 'secondary'; test.textContent = '試す'; test.dataset.sensorTest = key;
      test.setAttribute('aria-label', `${label}を試す`);
      row.append(name, select, test); $('sensor-list').append(row);
    }
  }
  function updateSensorControls() {
    $('sensor-trigger-hint').hidden = !behaviorLoaded || !behaviorValue?.wake_only;
    $('sensor-fields').disabled = !connected || switching || behaviorSaving || !behaviorLoaded || !sensorSupported();
    // 起きて聞くは音声、ことばで返すはAI会話を導入した本体だけ。
    for (const [index] of sensorEvents.entries()) for (const option of $(`sensor-action-${index}`).options)
      option.disabled = (Number(option.value) === sensorAction.listen && !hasPlugin(plugin.microphone)) ||
        (Number(option.value) === sensorAction.speak && !hasPlugin(plugin.chat));
    for (const [index, button] of document.querySelectorAll('[data-sensor-test]').entries()) {
      button.disabled = !sensorReady(index) || sensorTesting || sensorEditing || deviceMenuOpen;
    }
  }
  function updateBehaviorControls() {
    updateTrial();
    updateSensorControls();
    $('behavior-fields').disabled = !connected || switching || behaviorSaving || !behaviorLoaded;
    for (const option of $('voice-mode').options)
      option.disabled = Number(option.value) > 0 && (!hasPlugin(plugin.microphone) || (Number(option.value) >= 2 && !hasPlugin(plugin.liveVoice)));
    for (const option of $('history-mode').options)
      option.disabled = (option.value === '1' && !hasPlugin(plugin.history)) || (option.value === '2' && !hasPlugin(plugin.memory));
    for (const option of $('autonomy-mode').options)
      option.disabled = Number(option.value) > 0 && (!hasPlugin(plugin.autonomy) || (option.value === '2' && !hasPlugin(plugin.motion)));
    // 0.7.4 までの本体は「呼ばれた後の会話」を持たない。呼びかけで聞くときだけ選べる。
    const followSupported = behaviorValue?.follow_mode !== undefined;
    const voice = Number($('voice-mode').value);
    const calls = hasPlugin(plugin.liveVoice) && voice >= 2;
    const supported = behaviorValue?.wake_only !== undefined;
    const strict = supported && $('wake-only').checked;
    $('wake-only-row').hidden = !supported || !hasPlugin(plugin.microphone);
    $('wake-only').disabled = !voice;
    $('voice-lights-row').hidden = behaviorValue?.voice_lights === undefined ||
      !hasPlugin(plugin.motion) || !hasPlugin(plugin.microphone);
    $('voice-lights').disabled = !voice;
    $('wake-hint').textContent = !voice ? '本体の音声入力はオフです。'
      : !calls ? '画面をタップし、「どうぞ…」が出てから話します。頭のタッチは「センサーの動作」で設定できます。'
      : strict ? '「ハイ、スタックチャン」と呼び、「どうぞ…」が出てから1回話します。待機中の音は本体で合図を探すために使い、音声認識には送りません。'
      : '「スタックちゃん、おはよう」のように続けて話せます。呼び名を探すため、聞こえた話し声を毎回音声認識へ送ります。';
    const following = followSupported && calls && !strict;
    $('follow-mode').disabled = !following;
    $('follow-minutes').disabled = !following || $('follow-mode').value !== '1';
    $('follow-hint').textContent = strict ? '毎回、合図か録音を始めるタッチが必要です。名前なしでの応答は休止します。'
      : followSupported ? followHint : '本体のファームウェアを0.7.5以降に更新すると選べます。';
    for (const id of ['sleep-now', 'wake-now']) $(id).disabled = !connected || switching || behaviorSaving || !behaviorLoaded || deviceMenuOpen;
    for (const id of ['autonomy-resume', 'autonomy-pause']) $(id).disabled = !connected || switching || !hasPlugin(plugin.autonomy) || !behaviorValue?.autonomy_mode || behaviorSaving;
  }
  // 0.7.5 までの本体はセンサーの動作を返さない。更新を促し、選べない。
  function showSensorActions(value) {
    if (!sensorSupported()) {
      setState('sensor-state', '本体のファームウェアを0.7.6以降に更新すると選べます。'); updateSensorControls(); return;
    }
    if (!sensorEditing) {
      value.sensor_actions.forEach((action, index) => { $(`sensor-action-${index}`).value = action; });
      setState('sensor-state', saveStateText(value.save_state, {
        error: '本体への保存に失敗しました。もう一度保存してください。', saved: '本体に保存済み。',
      }), value.save_state === 'error');
    }
    updateSensorControls();
  }
  function showBehavior(value) {
    behaviorValue = value; behaviorLoaded = true;
    for (const [key, id] of Object.entries(voiceOptions)) {
      if (!editedVoiceOptions.has(id)) $(id).checked = value[key] === 1;
    }
    showSensorActions(value);
    if (!behaviorEditing) {
      for (const [key, id] of Object.entries(behaviorFields)) if (value[key] !== undefined) $(id).value = value[key];
      $('sleep-enabled').checked = value.sleep_enabled;
      const autonomy = value.autonomy_mode ? (value.autonomy_paused ? ' 自律動作は一時停止中。' : ' 自律動作中。') : '';
      setState('behavior-state', saveStateText(value.save_state, {
        error: '本体への保存に失敗しました。もう一度保存してください。', pending: '本体に保存しています…', saved: `本体に保存済み。${autonomy}`,
      }), value.save_state === 'error');
    }
    updateBehaviorControls();
  }
  async function refreshBehavior() {
    if (!connected || switching || behaviorSaving || behaviorPolling) return;
    behaviorPolling = true; const version = generation;
    try { const value = await api('/api/behavior'); if (version === generation && !behaviorSaving) showBehavior(value); }
    catch (error) { setState('behavior-state', error.message, true); }
    finally { behaviorPolling = false; }
  }
  $('behavior-form').addEventListener('input', event => {
    if (Object.values(voiceOptions).includes(event.target.id)) editedVoiceOptions.add(event.target.id);
    behaviorEditing = true;
    setState('behavior-state', '変更は未保存です。');
    updateBehaviorControls();
  });
  $('behavior-form').addEventListener('submit', async event => {
    event.preventDefault(); if (!connected || behaviorSaving || !behaviorLoaded) return;
    const values = {sleep_enabled: $('sleep-enabled').checked};
    for (const [key, id] of Object.entries(behaviorFields)) values[key] = Number($(id).value);
    // 他の端末で変えた送信範囲を、眠り方などの保存で元に戻さない。
    for (const [key, id] of Object.entries(voiceOptions)) {
      if (behaviorValue[key] !== undefined && editedVoiceOptions.has(id)) values[key] = Number($(id).checked);
    }
    behaviorSaving = true; updateChatControls();
    try {
      const result = await api('/api/behavior', values);
      if (Object.keys(voiceOptions).some(key => key in values && result[key] !== values[key]))
        throw new Error('本体が音声設定を反映できませんでした。ファームウェアと管理アプリの版を確認してください。');
      editedVoiceOptions.clear();
      behaviorEditing = false;
      showBehavior(result);
    }
    catch (error) { setState('behavior-state', error.message, true); }
    finally { behaviorSaving = false; updateChatControls(); }
  });
  for (const [id, op] of [['sleep-now', 'sleep'], ['wake-now', 'wake'], ['autonomy-resume', 'autonomy_resume'], ['autonomy-pause', 'autonomy_pause']]) $(id).addEventListener('click', async () => {
    if (!connected || behaviorSaving) return;
    if (moving || holding) { stop(); await chain; }
    behaviorSaving = true; updateChatControls();
    try { showBehavior(await api('/api/command', {op})); setTimeout(refreshBehavior, 500); }
    catch (error) { setState('behavior-state', error.message, true); }
    finally { behaviorSaving = false; updateChatControls(); }
  });

  // センサーの値と、最後に反応したこと。
  function sensorAge(ms) { return ms < 60000 ? `${Math.round(ms / 1000)}秒前` : `${Math.round(ms / 60000)}分前`; }
  function showSensorReadings(data) {
    sensorReadings = data;
    updateSensorControls();
    $('sensor-head').textContent = data.head_ready ? `前 ${data.head[0]}・中 ${data.head[1]}・後ろ ${data.head[2]}` : 'センサーが見つかりません';
    $('sensor-accel').textContent = data.imu_ready ? `${Number(data.accel_g).toFixed(2)} G` : 'センサーが見つかりません';
    $('sensor-light').textContent = data.light_ready ? `近接 ${data.proximity}・明るさ ${Number(data.lux).toFixed(1)} lux` : 'センサーが見つかりません';
    for (const [id, errors] of [['head', data.head_errors], ['accel', data.imu_errors], ['light', data.light_errors]]) {
      if (Number.isSafeInteger(errors) && errors > 0) {
        $('sensor-' + id).textContent += `（起動後の読み取り失敗 ${errors.toLocaleString('ja-JP')}回）`;
      }
    }
    const event = sensorEvents.find(([key]) => key === data.last_event);
    const delay = Number.isFinite(data.last_delay_ms) ? `、検出から動作開始まで${data.last_delay_ms}ミリ秒` : '';
    $('sensor-last').textContent = event ? `${event[1]} → ${sensorActionLabels[data.last_action] ?? '—'}（${sensorAge(data.last_event_age_ms)}${delay}）` : 'まだありません';
  }
  async function refreshSensors() {
    if (!connected || switching || sensorPolling || !sensorSupported()) return;
    sensorPolling = true; const version = generation;
    try { const data = await api('/api/command', {op: 'sensors'}); if (version === generation) showSensorReadings(data); }
    catch (error) {
      if (version === generation) {
        sensorReadings = undefined;
        updateSensorControls();
        setState('sensor-state', error.message, true);
      }
    }
    finally { sensorPolling = false; }
  }
  $('sensor-form').addEventListener('input', () => { sensorEditing = true; setState('sensor-state', '変更は未保存です。'); updateSensorControls(); });
  $('sensor-form').addEventListener('submit', async event => {
    event.preventDefault(); if (!connected || behaviorSaving || !behaviorLoaded || !sensorSupported()) return;
    // 眠り方などは本体に保存済みの値のまま、センサーの動作だけを変える。
    const values = {sleep_enabled: behaviorValue.sleep_enabled};
    for (const key of Object.keys(behaviorFields)) if (behaviorValue[key] !== undefined) values[key] = behaviorValue[key];
    values.sensor_actions = sensorEvents.map((_, index) => Number($(`sensor-action-${index}`).value));
    behaviorSaving = true; updateChatControls();
    try { const result = await api('/api/behavior', values); sensorEditing = false; showBehavior(result); }
    catch (error) { setState('sensor-state', error.message, true); }
    finally { behaviorSaving = false; updateChatControls(); }
  });
  // 「試す」。本体に保存済みの動作で、その起きたことを1回動かす。
  $('sensor-list').addEventListener('click', async event => {
    const key = event.target.dataset?.sensorTest;
    if (!key || !connected || switching || sensorTesting || event.target.disabled) return;
    const version = generation;
    sensorTesting = true; updateSensorControls();
    try {
      const data = await api('/api/command', {op: 'sensor_test', event: key});
      if (version !== generation) return;
      showSensorReadings(data);
      setState('sensor-state', '本体にテストを送りました。'); setTimeout(refreshSensors, 800);
    } catch (error) { if (version === generation) setState('sensor-state', error.message, true); }
    finally { sensorTesting = false; updateSensorControls(); }
  });

  // ---- 記憶 -------------------------------------------------------------------------
  let memoryPolling = false, memoryBusy = false, memorySignature = '';
  let memoryOffset = 0, memoryPage = 20, memoryCount = 0;
  let memoryStale = false;  // 読み込み中にページが選ばれた。読み終えたら選ばれたページを読み直す
  const memoryKinds = {fact: '本人のこと', habit: '習慣', preference: '好み', event: 'できごと', feeling: '自分の気持ち'};
  function updateMemoryControls() {
    $('memory-fields').disabled = !connected || switching || memoryBusy || !hasPlugin(plugin.memory);
    if (connected && !hasPlugin(plugin.memory)) $('memory-state').textContent = '記憶プラグインは未導入です。ランチャーで追加できます。';
  }
  // 本体が自分で持つ、きぶんなどの値。
  function renderSelf(self) {
    const rows = self ? [
      ['きぶん', `${self.mood > 40 ? 'ごきげん' : self.mood < -40 ? 'ちょっと ふきげん' : 'ふつう'}（${self.mood}）`],
      ['テンション', `${self.energy} / 100`], ['こうきしん', `${self.curiosity} / 100`],
      ['期待している反応', `${self.expected_reward}（-100〜100）`],
      ['学習の速さ', `${self.learning_rate} / 100（予想が外れるほど速く学ぶ）`],
      ['強く覚える手がかり', `感情 ${self.salience[0]}・新しさ ${self.salience[1]}・驚き ${self.salience[2]}`],
      ['記憶の種類ごとの残しやすさ', Object.values(memoryKinds).map((name, i) => `${name} ${self.kind_bias[i]}`).join('・')],
      ['反応から学んだ回数', `${self.rewards}回`]] : [['状態', '本体を0.6以降に更新すると表示します。']];
    $('self-state').replaceChildren(...rows.map(([term, value]) => {
      const row = document.createElement('div'), dt = document.createElement('dt'), dd = document.createElement('dd');
      dt.textContent = term; dd.textContent = value; row.append(dt, dd); return row;
    }));
  }
  function memoryStateText(data) {
    if (data.save_state === 'error') return '本体への保存に失敗しました。「整理する」で再試行できます。';
    if (data.save_state === 'pending') return '本体へ保存しています…';
    if (!data.organize_needed) return '';
    return data.organize_mode === 'ask' ? '記憶が75%をこえました。「今すぐ記憶を整理する」で60%まで減らすか、このまま続けるか選んでください。'
                                       : '記憶が75%をこえたので、本体が自分で整理します。';
  }
  function memoryNote(entry) {
    const origin = entry.manual ? '「覚えて」と依頼した内容' : memoryKinds[entry.kind] || '会話から自分で学んだ内容';
    const strength = entry.strength != null ? `・思い出しやすさ ${entry.strength}%・思い出した回数 ${entry.mentions}回` : '';
    const learned = entry.updated ? `・覚えた日 ${new Date(entry.updated * 1000).toLocaleDateString('ja-JP', {timeZone: 'Asia/Tokyo'})}` : '';
    return `${origin}${strength}${learned}`;
  }
  async function refreshMemory() {
    if (!connected || switching || memoryBusy || !hasPlugin(plugin.memory)) return;
    if (memoryPolling) { memoryStale = true; return; }
    memoryPolling = true; memoryStale = false;
    try {
      const data = await api('/api/memory?offset=' + memoryOffset);
      if (memoryStale) return;
      memoryOffset = data.offset || 0; memoryPage = data.page || 20; memoryCount = data.count || 0;
      $('memory-usage').textContent = data.available === false ? '本体の記憶領域を使えません。'
        : `${memoryCount} / ${data.capacity}件${data.percent != null ? `（${data.percent}%）` : ''}`;
      $('memory-organize-mode').value = data.organize_mode === 'ask' ? '1' : '0';
      $('memory-organize-mode').disabled = data.organize_mode == null;
      setState('memory-state', memoryStateText(data), data.save_state === 'error');
      $('memory-newer').disabled = memoryOffset === 0; $('memory-older').disabled = memoryOffset + memoryPage >= memoryCount;
      renderSelf(data.self);
      const signature = JSON.stringify(data.entries);
      if (signature !== memorySignature) {
        memorySignature = signature; $('memory-list').replaceChildren();
        for (const entry of data.entries) {
          const row = document.createElement('li'), text = document.createElement('p'), note = document.createElement('p'), remove = document.createElement('button');
          text.textContent = entry.text; note.className = 'hint'; note.textContent = memoryNote(entry);
          // 削除は2回押して確定する。1回目で確認の文言に変える。
          let confirming = false;
          remove.className = 'secondary'; remove.type = 'button'; remove.textContent = '削除を選ぶ';
          remove.addEventListener('click', () => {
            if (!confirming) { confirming = true; remove.textContent = 'この記憶を削除する'; return; }
            changeMemory({action: 'delete', entry_id: entry.entry_id});
          });
          row.append(text, note, remove); $('memory-list').append(row);
        }
      }
    } catch (error) { setState('memory-state', error.message, true); }
    finally { memoryPolling = false; updateMemoryControls(); if (memoryStale) refreshMemory(); }
  }
  // 整理する、整理のしかたを変える、1件削除する。
  async function changeMemory(action) {
    if (memoryBusy || !connected) return;
    memoryBusy = true; updateMemoryControls();
    try {
      const result = await api('/api/memory', action);
      setState('memory-state', action.action === 'organize' ? `${result.removed || 0}件を整理しました。`
        : action.action === 'config' ? '整理のしかたを本体に保存しました。' : '記憶を削除しました。');
      memorySignature = '';
    } catch (error) { setState('memory-state', error.message, true); }
    finally { memoryBusy = false; updateMemoryControls(); setTimeout(refreshMemory, 500); }
  }
  $('memory-organize').addEventListener('click', () => changeMemory({action: 'organize'}));
  $('memory-organize-mode').addEventListener('change', () => changeMemory({action: 'config', organize_mode: Number($('memory-organize-mode').value)}));
  $('memory-newer').addEventListener('click', () => { memoryOffset = Math.max(0, memoryOffset - memoryPage); memorySignature = ''; refreshMemory(); });
  $('memory-older').addEventListener('click', () => { memoryOffset += memoryPage; memorySignature = ''; refreshMemory(); });

  // ---- app.js から呼ばれる処理 -------------------------------------------------------
  buildSensorRows();
  panels.controls.push(() => { updateMicControls(); updateScreenControls(); updateBehaviorControls(); updateMemoryControls(); });
  // 保存中は、接続先を切り替えない。
  panels.saving.push(() => micSaving || trialSending || screenSaving || behaviorSaving);
  // 切れたときは読めたことにした値を捨てる。未保存の変更は残す。
  function resetTrial() {
    showListening();
    trial = trialId = savedSensitivity = previousSensitivity = undefined; trialError = '';
  }
  panels.offline.push(() => { resetTrial(); micLoaded = false; screenLoaded = false; behaviorLoaded = false; });
  // 接続先を切り替えるときは、未保存の変更も捨てる。
  panels.switching.push(() => {
    editedVoiceOptions.clear();
    sensorReadings = undefined;
    for (const id of ['sensor-head', 'sensor-accel', 'sensor-light', 'sensor-last']) $(id).textContent = '—';
    behaviorValue = null;
    behaviorLoaded = behaviorEditing = sensorEditing = false;
    updateBehaviorControls();
    resetTrial(); micLoaded = false; micEditing = false; updateMicControls();
    screenLoaded = false; screenEditing = false; updateScreenControls();
  });
  panels.shown['settings-panel'] = () => { refreshMic(); refreshScreen(); refreshBehavior(); refreshMemory(); refreshSensors(); };
  setInterval(() => { if (trialActive() && !document.hidden && paneShown('settings-panel')) refreshMic(); }, 350);
  setInterval(() => { if (!document.hidden && paneShown('settings-panel')) { refreshMic(); refreshScreen(); } }, 2000);
  setInterval(() => { if (!document.hidden && paneShown('settings-panel')) { refreshBehavior(); refreshMemory(); refreshSensors(); } }, 5000);
})();
