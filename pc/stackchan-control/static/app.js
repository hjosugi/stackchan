'use strict';
// 管理画面の共通部分: 本体との接続、状態の表示、首の操作、会話。
// 各タブの処理は video.js（映像）、settings.js（設定）、info.js（情報）、packages.js（ランチャー）、
// assistant.js（話し相手）が持つ。接続状態が変わったときの処理は、各ファイルが panels へ登録する。
// 状態の宣言は先頭にまとめる。読み込み時に呼ばれる関数が、後ろで宣言した const・let を参照できないため。
const $ = (id) => document.getElementById(id);
// 本体の構成（stackchan/voice/plugins.json の bit）。
const plugin = {microphone: 0, camera: 1, bluetooth: 2, motion: 3, chat: 4, memory: 5, history: 7, autonomy: 9, liveVoice: 10};
const names = {wifi: 'Wi-Fi', ble: 'Bluetooth'};
// タブを開いたとき (shown)、つながったとき (status)、切れたとき (offline)、接続先を切り替えるとき
// (switching)、画面の操作可否を更新するとき (controls)。saving は保存中の画面があるかを答える。
const panels = {shown: {}, status: [], offline: [], switching: [], controls: [], saving: []};
function callHooks(hooks, data) { for (const hook of hooks) hook(data); }
function anySaving() { return panels.saving.some(saving => saving()); }
function paneShown(name) { return !document.querySelector(`[data-pane=${name}]`).hidden; }

let connected = false, selected = 'wifi', moving = false, holding = false;
let busy = false, switching = false, polling = false, generation = 0, commandSerial = 0;
let chain = Promise.resolve(), lastMove = 0, switchError = '';
let pose = {yaw: 0, pitch: 0}, direction = {yaw: 0, pitch: 0};
const keys = new Set();
let chatting = false, listening = false, recognition = null;
let voiceWait = null, voiceGuide = '', voiceBudget = 'ready';
let liveVoice = null, voiceMode = null, recordingSensors = [];
let devicePlugins = 0, deviceMenuOpen = false, historyLoaded = false, historyLoading = false;
const hasPlugin = bit => !!(devicePlugins & (1 << bit));

async function api(path, data) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), path === '/api/config' && data !== undefined ? 35000 : 15000);
  try {
    const response = await fetch(path, {signal: controller.signal, ...(data === undefined ? {} : {
      method: 'POST', headers: {'Content-Type': 'application/json', 'X-Stackchan-UI': '1'}, body: JSON.stringify(data),
    })});
    const result = await response.json().catch(() => ({error: 'PCから正常な応答を受信できませんでした。'}));
    if (!response.ok || result.error) throw new Error(result.error || '通信に失敗しました。');
    return result;
  } catch (error) {
    if (error.name === 'AbortError') throw new Error('PCからの応答がありません。接続を確認してください。');
    if (error instanceof TypeError) throw new Error('管理用PCと通信できません。接続を確認してください。');
    throw error;
  } finally { clearTimeout(timer); }
}
function message(text, error = false) { $('message').textContent = text; $('message').classList.toggle('error', error); }
function markOffline(error) {
  generation++;
  // 未保存の編集は残す（一時的な通信の失敗で消さない）。接続先の切り替えでは submit 側で消す。
  callHooks(panels.offline);
  connected = false; moving = false; holding = false; keys.clear();
  $('controls').disabled = true; $('connection').textContent = '未接続'; $('connection').classList.remove('online');
  $('face-home').disabled = true; $('face-stop').disabled = true;
  updateChatControls();
  $('motion-state').textContent = '停止中'; resetStick();
  if (error) message(error.message, true);
  if (!chatting && !listening) chatState('本体に接続すると送信できます。');
}
// 首の動作を導入していない構成では、サーボの準備を待たない
function servoOk(status) { return !hasPlugin(plugin.motion) || status.servo_ready; }
function clearVoiceActivity() {
  voiceWait = null; voiceGuide = ''; liveVoice = null;
  for (const id of ['voice-activity', 'voice-guide', 'agent-guide', 'name-hint']) $(id).hidden = true;
}
panels.offline.push(clearVoiceActivity);
panels.switching.push(clearVoiceActivity);
document.addEventListener('visibilitychange', () => { if (document.hidden) clearVoiceActivity(); });

// 旧版は loop_age_ms が処理中に増える。Rust 版は毎フレーム更新されるので画面での経過も測る。
function voiceActivity(status) {
  const stage = status.loop_stage === 'chat' ? 'reply' : status.loop_stage;
  const age = status.loop_age_ms;
  const waiting = !status.menu_open && (stage === 'transcribe' || stage === 'reply');
  if (waiting) {
    const now = performance.now();
    if (voiceWait?.stage !== stage || (voiceWait.last >= 1000 && age < voiceWait.last))
      voiceWait = {stage, first: age, started: now};
    voiceWait.last = age;
    const seconds = Math.floor(Math.max(now - voiceWait.started, age - voiceWait.first || 0) / 1000);
    if (seconds >= 3) return stage === 'transcribe' ?
      `録音済み・音声認識を約${seconds}秒待っています` : `返事を準備中（約${seconds}秒）`;
  } else voiceWait = null;
  if (status.menu_open) return '本体で設定中';
  if (stage === 'mic_record') return 'マイクテストの録音中';
  if (stage === 'mic_transcribe') return '指定文を音声認識中';
  if (status.loop_stage === 'mic_test') return 'マイクをテスト中';
  if (stage === 'record' || stage === 'recording') return 'マイクで録音中';
  if (stage === 'reply' || stage === 'agent' || stage === 'working' || stage === 'queued') return '返事を準備中';
  if (status.loop_stage === 'transcribe') return '音声認識中';
  if (!status.hands_free) return status.hands_free === false && hasPlugin(plugin.liveVoice) ? '呼びかけ待ちはオフ' : '';
  if (status.wake_word === 'unavailable') return 'マイクの起動を再試行中';
  if (status.wake_word === 'no_trigger') return '合図を検出できません';
  if (status.microphone_running === false) return '呼びかけ待ちを休止中';
  if (status.wake_word === 'trigger') return '「ハイ、スタックチャン」の合図待ち';
  if (status.microphone_running && status.wake_word === 'device') return '呼びかけ待ち';
  if (status.microphone_running && status.wake_word === 'transcription') return '呼び名を音声認識で確認中';
  return '呼びかけ待ちを休止中';
}
// 保存前の状態応答は破棄する。次の状態応答までは本体が返した設定だけを案内する。
function voicePolicyChanged(description) {
  commandSerial++;
  clearVoiceActivity();
  voiceGuide = description;
  renderVoiceGuide();
}
function updateVoiceBudget(state) {
  if (voiceBudget === state) return;
  voiceBudget = state;
  callHooks(panels.controls);
  renderVoiceGuide();
}
function renderVoiceGuide() {
  const guide = $('voice-guide');
  guide.hidden = !voiceGuide || voiceBudget !== 'ready';
  if (guide.textContent !== voiceGuide) guide.textContent = voiceGuide;
}
// status knows whether wake listening is running. Only behavior_settings has the tap bit.
function syncVoiceMode(mode, sensors = []) {
  voiceMode = mode; recordingSensors = sensors;
  if (liveVoice) showVoiceGuide(liveVoice);
}
function triggerPrompt(mode, wake) {
  if (wake === 'unavailable') return 'マイクの起動を再試行中です。文字でも質問できます。';
  if (wake === 'no_trigger') return (mode === 3 ? '合図の代わりに本体の画面をタップしてください。'
    : mode === 2 ? '画面タップの録音はオフです。' : 'タップを設定していればタップで話せます。') + '文字でも質問できます。';
  const start = mode === 3 ? '本体の画面をタップするか、「ハイ、スタックチャン」と呼んでください。'
    : '「ハイ、スタックチャン」と呼んでください。';
  return start + '「どうぞ…」が出てから用件を1回話します。';
}
function showVoiceGuide(status) {
  liveVoice = status;
  const calls = status.hands_free && hasPlugin(plugin.microphone);
  const strict = ['trigger', 'no_trigger'].includes(status.wake_word);
  const ambient = ['device', 'transcription'].includes(status.wake_word);
  voiceGuide = '';
  if (calls && strict) {
    const prompt = triggerPrompt(voiceMode, status.wake_word);
    voiceGuide = status.wake_word === 'trigger'
      ? prompt + '待機中の音声は送りません。録音した用件を音声認識に送る設定です。'
      : '待機中の音声は送りません。' + prompt;
  } else if (calls && ambient) {
    voiceGuide = '呼び名を調べるため、待機中も検出した話し声を音声認識に送る設定です。' +
      (voiceMode === 3 ? '本体の画面をタップしても録音できます。' : '');
  } else if (status.hands_free === false && hasPlugin(plugin.microphone)) {
    if (voiceMode === 0) voiceGuide = '本体の音声入力はオフです。';
    if (voiceMode === 1) voiceGuide = '本体の画面をタップし、「どうぞ…」が出てから話します。録音した用件を音声認識に送る設定です。';
  }
  if (voiceGuide && voiceMode && recordingSensors.length)
    voiceGuide += 'センサーで録音を始める設定　' + recordingSensors.join('、') + '。';
  renderVoiceGuide();
  $('name-hint').hidden = !calls || (!strict && !ambient);
  $('name-hint').textContent = strict ? '呼び名を変えても、合図は「ハイ、スタックチャン」のままです。'
    : '保存した名前に続けて用件を話します。名前を省ける時間は「呼ばれた後の会話」で選びます。';
  $('agent-guide').hidden = !status.voice_agent;
}
function showStatus(status) {
  if (status.transport) selected = status.transport;
  devicePlugins = Number.isInteger(status.plugins_mask) ? status.plugins_mask : 511;
  const menuWasOpen = deviceMenuOpen;
  deviceMenuOpen = !!status.menu_open;
  const activity = voiceActivity(status);
  $('voice-activity').hidden = !activity;
  if ($('voice-activity').textContent !== activity) $('voice-activity').textContent = activity;
  showVoiceGuide(status);
  if (hasPlugin(plugin.microphone)) initializeVoice(); else stopReading();
  if (!connected && switchError) {
    // 切り替えに失敗した後の再接続。理由を消さず、今つながっている通信方法を選び直す。
    message(`${names[selected]}で接続中です。切り替えられませんでした: ${switchError}`, true);
    switchError = ''; $('transport').value = selected; modeFields();
  } else if (!connected && servoOk(status)) message(`${names[selected]}で接続しました。`);
  if (!connected && !chatting && !listening) chatState(hasPlugin(plugin.microphone) ? 'テキストまたは音声で話しかけられます。' : 'テキストで話しかけられます。');
  connected = true;
  updateChatControls();
  $('connection').textContent = `${names[selected]} 接続中${status.asleep ? '・おやすみ中' : ''}`;
  if (!historyLoaded && !historyLoading) restoreHistory();
  $('connection').classList.add('online');
  $('controls').disabled = !hasPlugin(plugin.motion) || !status.servo_ready || switching || $('transport').value !== selected;
  $('face-home').disabled = $('controls').disabled; $('face-stop').disabled = switching;
  pose = {yaw: Number(status.yaw), pitch: Number(status.pitch)};
  $('yaw').textContent = `${Number(status.yaw).toFixed(1)} °`;
  $('pitch').textContent = `${Number(status.pitch).toFixed(1)} °`;
  const reasons = {idle: '停止中', moving: '動作中', stopped: '停止中', at_target: '指定位置', connection_timeout: '通信途絶で停止', autonomous: '自律動作中', autonomy_paused: '自律動作を停止'};
  $('motion-state').textContent = reasons[status.reason] || 'サーボを確認してください';
  // Observing another browser's motion must never renew its deadman timer.
  moving = moving && !!status.active;
  if (status.wifi_connected && $('wifi-host').value === 'stackchan-voice.local') $('wifi-host').value = status.wifi_ip;
  if (hasPlugin(plugin.motion) && !status.servo_ready) message('サーボを初期化できません。本体の電源・接続を確認してください。', true);
  document.querySelector('#transport option[value=ble]').disabled = !hasPlugin(plugin.bluetooth);
  if (deviceMenuOpen && !chatting) chatState('本体の設定メニューを「とじる」で閉じると、顔表示と会話を再開します。');
  else if (menuWasOpen && !chatting) chatState('本体の設定を閉じました。会話できます。');
  callHooks(panels.status, status);
}
function queueCommand(command, version = generation) {
  chain = chain.catch(() => {}).then(async () => {
    if (version !== generation || switching) return;
    commandSerial++;
    busy = true;
    try {
      const status = await api('/api/command', command);
      if (version !== generation || switching) return;
      if (command.op === 'home') moving = !!status.active;
      showStatus(status);
    } catch (error) { if (version === generation && !switching) markOffline(error); }
    finally { busy = false; }
  });
  return chain;
}
function resetStick() { $('stick').style.transform = ''; }
function stop() {
  holding = false; moving = false; keys.clear(); generation++;
  resetStick();
  if (connected) queueCommand({op: 'stop'});
}
function aim(yaw, pitch) {
  if (!connected || $('controls').disabled) return;
  if (Math.hypot(yaw, pitch) < .12) { stop(); return; }
  holding = true;
  direction = {yaw, pitch};
  const now = performance.now();
  if (busy || now - lastMove < 100) return;
  lastMove = now;
  const speed = Number($('speed').value);
  // Relative motion: touching the stick never jumps toward a fixed absolute pose.
  const target = {yaw: Math.max(-60, Math.min(60, pose.yaw + yaw * speed * .5)),
    pitch: Math.max(0, Math.min(75, pose.pitch + pitch * speed * .5))};
  queueCommand({op: 'move', ...target, speed: Math.max(5, speed * Math.min(1, Math.hypot(yaw, pitch)))});
}
function modeFields() {
  $('wifi-fields').hidden = $('transport').value !== 'wifi';
  $('ble-fields').hidden = $('transport').value !== 'ble';
}

// ---- 接続先 -----------------------------------------------------------------------
$('transport').addEventListener('change', () => {
  stop(); modeFields(); $('controls').disabled = true;
  $('face-home').disabled = true;
  message('接続・切り替えを押して、この通信方法で接続してください。');
});
$('settings').addEventListener('submit', async (event) => {
  event.preventDefault();
  if (chatting || listening || switching || anySaving()) return;
  stop();
  await chain;
  switching = true; switchError = ''; updateChatControls(); $('controls').disabled = true; $('connect').disabled = true;
  $('face-home').disabled = true;
  callHooks(panels.switching);
  message('停止して接続先を確認しています…');
  try {
    const result = await api('/api/config', {transport: $('transport').value, wifi_host: $('wifi-host').value.trim(), ble_address: $('ble-device').value});
    selected = result.config.transport;
    switching = false; showStatus(result.status);
    if (servoOk(result.status)) message(`${names[selected]}で接続しました。`);
  } catch (error) { markOffline(error); switchError = error.message; }
  finally { switching = false; updateChatControls(); $('connect').disabled = false; }
});
$('scan').addEventListener('click', async () => {
  stop(); await chain;
  $('scan').disabled = true; message('近くのStackchanを検索中…');
  try {
    const result = await api('/api/scan', {});
    const current = $('ble-device').value;
    for (const device of result.devices) {
      if (![...$('ble-device').options].some((option) => option.value === device.address)) {
        $('ble-device').add(new Option(`${device.name} (${device.address.slice(-5)})`, device.address));
      }
    }
    if (!current && result.devices.length === 1) $('ble-device').value = result.devices[0].address;
    message(result.devices.length ? `${result.devices.length}台見つかりました。機器を選んで接続してください。` : '見つかりませんでした。本体が起動しているか確認してください。');
  } catch (error) { message(error.message, true); }
  finally { $('scan').disabled = false; }
});

// ---- 首 ----------------------------------------------------------------------------
function goHome() { holding = false; moving = true; keys.clear(); resetStick(); generation++; queueCommand({op: 'home', speed: Number($('speed').value)}); }
$('home').addEventListener('click', goHome);
$('face-home').addEventListener('click', goHome);
$('face-stop').addEventListener('click', stop);
$('stop').addEventListener('click', stop);
$('speed').addEventListener('input', () => { $('speed-value').textContent = `${$('speed').value} °/秒`; });
const joystick = $('joystick');
function point(event) {
  const rect = joystick.getBoundingClientRect();
  let x = (event.clientX - rect.left - rect.width / 2) / (rect.width * .32);
  let y = (event.clientY - rect.top - rect.height / 2) / (rect.height * .32);
  const length = Math.hypot(x, y);
  if (length > 1) { x /= length; y /= length; }
  $('stick').style.transform = `translate(${x * rect.width * .26}px, ${y * rect.height * .26}px)`;
  aim(-x, -y);
}
joystick.addEventListener('pointerdown', (event) => {
  if (!connected || $('controls').disabled || event.button !== 0) return;
  joystick.setPointerCapture(event.pointerId); joystick.focus(); point(event);
});
joystick.addEventListener('pointermove', (event) => { if (joystick.hasPointerCapture(event.pointerId)) point(event); });
for (const name of ['pointerup', 'pointercancel', 'lostpointercapture']) joystick.addEventListener(name, stop);
for (const button of document.querySelectorAll('[data-yaw]')) {
  button.addEventListener('pointerdown', (event) => { if (event.button !== 0) return; button.setPointerCapture(event.pointerId); aim(Number(button.dataset.yaw), Number(button.dataset.pitch)); });
  button.addEventListener('blur', () => { if (holding) stop(); });  // キーを押したままフォーカスが移ったら止める
  for (const name of ['pointerup', 'pointercancel', 'lostpointercapture']) button.addEventListener(name, stop);
  button.addEventListener('keydown', (event) => { if (['Enter', 'Space'].includes(event.code)) { event.preventDefault(); aim(Number(button.dataset.yaw), Number(button.dataset.pitch)); } });
  button.addEventListener('keyup', (event) => { if (['Enter', 'Space'].includes(event.code)) stop(); });
}
window.addEventListener('keydown', (event) => {
  if (/INPUT|SELECT|TEXTAREA/.test(event.target.tagName)) return;
  if (event.code === 'Space' && !/BUTTON|SUMMARY|A/.test(event.target.tagName)) { event.preventDefault(); stop(); return; }
  if (!['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight'].includes(event.code) || !connected || $('controls').disabled || !paneShown('control')) return;
  event.preventDefault(); keys.add(event.code);
  aim(Number(keys.has('ArrowLeft')) - Number(keys.has('ArrowRight')), Number(keys.has('ArrowUp')) - Number(keys.has('ArrowDown')));
});
window.addEventListener('keyup', (event) => { if (keys.has(event.code) || (holding && ['Enter', 'Space'].includes(event.code))) stop(); });
window.addEventListener('blur', () => { if (holding || moving) stop(); });
document.addEventListener('visibilitychange', () => { if (document.hidden && (holding || moving)) stop(); });
window.addEventListener('pagehide', () => {
  if (connected && (holding || moving)) fetch('/api/command', {method: 'POST', keepalive: true, headers: {'Content-Type': 'application/json', 'X-Stackchan-UI': '1'}, body: JSON.stringify({op: 'stop'})}).catch(() => {});
});
// No heartbeat is generated by the PC service. Closing/losing this page expires motion on-device.
setInterval(() => {
  if (document.hidden || switching || !connected || busy) return;
  if (holding) aim(direction.yaw, direction.pitch);
  else if (moving) queueCommand({op: 'heartbeat'});
}, 220);
setInterval(async () => {
  if (polling || switching || busy || document.hidden) return;
  const version = generation, serial = commandSerial;
  polling = true;
  try {
    const status = await api('/api/status');
    if (version === generation && serial === commandSerial && !switching) showStatus(status);
  } catch (error) { if (version === generation && serial === commandSerial && !switching) markOffline(error); }
  finally { polling = false; }
}, 1200);

// ---- 会話 -------------------------------------------------------------------------
function chatState(text, error = false) {
  $('chat-state').textContent = text;
  $('chat-state').classList.toggle('error', error);
}
function updateChatControls() {
  callHooks(panels.controls);
  $('chat-send').disabled = !connected || deviceMenuOpen || switching || chatting || listening;
  $('new-chat').disabled = $('chat-send').disabled;
  $('voice-input').disabled = !listening && (!connected || !hasPlugin(plugin.microphone) || !recognition || chatting || switching);
  $('read-answer').disabled = !hasPlugin(plugin.microphone) || !window.speechSynthesis;
  $('voice-help').textContent = !connected ? '本体に接続すると音声入力の対応状況がわかります。'
    : !hasPlugin(plugin.microphone) ? '音声機能は未導入です。テキストで会話できます。追加するときはランチャーで音声プラグインを選んでください。'
    : recognition ? 'この端末のマイクを使います。文字起こしのためにブラウザーが外部へ音声を送る場合があります。'
    : 'スマホのキーボードのマイクでも音声入力できます。画面のマイクボタンにはHTTPSと音声認識対応ブラウザーが必要です。';
  document.querySelector('[data-video=camera]').disabled = !hasPlugin(plugin.camera);
  $('chat-input').disabled = chatting;
  // Preserve the transport while a reply is pending.
  const locked = chatting || listening || switching || anySaving();
  $('transport').disabled = locked;
  $('connect').disabled = locked;
}
function addMessage(speaker, text) {
  $('chat-empty')?.remove();
  const entry = document.createElement('div');
  entry.className = speaker === 'あなた' ? 'chat-entry user-message' : 'chat-entry';
  const label = document.createElement('strong'), body = document.createElement('p');
  label.textContent = speaker; body.textContent = text;
  entry.append(label, body);
  if (speaker === 'Stackchan' && hasPlugin(plugin.microphone) && window.speechSynthesis) {
    const button = document.createElement('button'); button.className = 'secondary'; button.type = 'button'; button.textContent = 'この返事を読み上げる';
    button.setAttribute('aria-label', 'この返事を読み上げる「' + [...text].slice(0, 24).join('') + '」');
    button.addEventListener('click', () => readAnswer(text, true)); entry.append(button);
  }
  $('conversation').append(entry);
  $('conversation').scrollTop = $('conversation').scrollHeight;
}
let reading = null;
function stopReading() { reading = null; window.speechSynthesis?.cancel(); $('stop-reading').hidden = true; }
$('stop-reading').addEventListener('click', stopReading);
if (!window.speechSynthesis) $('read-answer').disabled = true;
function readAnswer(text, force = false) {
  if (!hasPlugin(plugin.microphone) || (!force && !$('read-answer').checked) || !window.speechSynthesis) return;
  stopReading();
  const speech = new SpeechSynthesisUtterance(text); speech.lang = 'ja-JP'; reading = speech;
  speech.onend = () => { if (reading === speech) $('stop-reading').hidden = true; };
  speech.onerror = (event) => {
    if (reading !== speech || ['interrupted', 'canceled'].includes(event.error)) return;  // 止めた・次を読み始めた
    $('stop-reading').hidden = true; chatState('返事は表示しました。読み上げはこのブラウザーで開始できませんでした。', true);
  };
  $('stop-reading').hidden = false; window.speechSynthesis.speak(speech);
}
$('chat-form').addEventListener('submit', async (event) => {
  event.preventDefault();
  if (chatting || !connected || switching || listening) return;
  const text = $('chat-input').value.trim();
  if (!text) return;
  if ([...text].length > 80 || new TextEncoder().encode(text).length > 280) {
    chatState('80文字以内で入力してください。絵文字が多い場合は、もう少し短くしてください。', true); return;
  }
  chatting = true; updateChatControls(); chatState('本体へ送っています…');
  let state = '返事を受け取りました。', failed = false;
  try {
    stop(); await chain; stopReading();
    if (!connected) throw new Error('本体との接続を確認してから、もう一度送信してください。');
    const job = await api('/api/chat', {text});
    addMessage('あなた', text); $('chat-input').value = '';
    chatState('Stackchanが考えています…');
    const deadline = Date.now() + 150000;
    let misses = 0;  // 本体が返事を作っている間は Wi-Fi の応答が遅れることがある。数回の失敗では待つのをやめない
    while (true) {
      await new Promise(resolve => setTimeout(resolve, 1000));
      let reply;
      try { reply = await api('/api/chat'); misses = 0; }
      catch (error) { if (++misses >= 5 || Date.now() > deadline) throw error; continue; }
      if (reply.chat_id !== job.chat_id) throw new Error('別の会話に切り替わりました。もう一度送信してください。');
      if (reply.chat_state === 'done') { addMessage('Stackchan', reply.answer); readAnswer(reply.answer); break; }
      if (reply.chat_state === 'error') throw new Error(reply.answer || '返事を作れませんでした。本体のWi-Fiと会話設定を確認してください。');
      if (Date.now() > deadline) throw new Error('返事を待つ時間を超えました。本体の設定メニューを閉じ、Wi-Fiと会話設定を確認してください。');
    }
  } catch (error) { state = error.message; failed = true; }
  finally { chatting = false; updateChatControls(); chatState(state, failed); panels.shown.conversation?.(); }
});
const SpeechRecognition = window.SpeechRecognition || window.webkitSpeechRecognition;
$('new-chat').addEventListener('click', async () => {
  if (!connected || chatting || listening || switching) return;
  chatting = true; updateChatControls();
  try {
    await api('/api/chat/reset', {}); stopReading(); $('conversation').replaceChildren();
    chatState('新しい会話を始めました。');
  } catch (error) { chatState(error.message, true); }
  finally { chatting = false; updateChatControls(); }
});
function initializeVoice() {
  if (recognition) return;
  if (SpeechRecognition && window.isSecureContext) {
    recognition = new SpeechRecognition();
    recognition.lang = 'ja-JP'; recognition.continuous = false; recognition.interimResults = false;
    recognition.onstart = () => {
      listening = true; updateChatControls(); $('voice-input').textContent = '音声入力を終える';
      chatState('聞いています。話し終わると入力欄に表示します。');
    };
    recognition.onresult = event => {
      const text = [...event.results].map(result => result[0].transcript).join('');
      $('chat-input').value = [...text].slice(0, 80).join('');
      chatState('入力した内容を確認して「送信する」を押してください。');
    };
    recognition.onerror = event => {
      const reasons = {'not-allowed': 'マイクが許可されていません。ブラウザーの設定を確認するか、キーボードの音声入力を使ってください。', 'no-speech': '音声を検出できませんでした。もう一度話しかけてください。', 'network': '音声認識に接続できません。ネットワークを確認してください。'};
      chatState(reasons[event.error] || '音声入力を開始できません。キーボードの音声入力も使えます。', true);
    };
    recognition.onend = () => {
      const text = $('chat-state').textContent, error = $('chat-state').classList.contains('error');
      listening = false; updateChatControls(); $('voice-input').textContent = 'この端末で音声入力'; chatState(text, error);
    };
  }
}
$('voice-input').addEventListener('click', () => {
  if (!hasPlugin(plugin.microphone) || !recognition) return;
  if (listening) { recognition.stop(); return; }
  stop(); stopReading();
  listening = true; updateChatControls();
  try { recognition.start(); } catch { listening = false; updateChatControls(); chatState('音声入力を開始できませんでした。もう一度お試しください。', true); }
});
document.addEventListener('visibilitychange', () => { if (document.hidden && listening) recognition?.stop(); });
async function restoreHistory() {
  historyLoading = true; const version = generation;
  try {
    const result = await api('/api/history');
    if (version !== generation) return;  // 接続し直した。次の接続でもう一度読む
    historyLoaded = true;
    if (chatting || $('conversation').querySelector('.chat-entry')) return;
    for (const entry of result.entries || []) { addMessage('あなた', entry.question); addMessage('Stackchan', entry.answer); }
  } catch { historyLoaded = true; /* Older firmware can still use the control page. */ }
  finally { historyLoading = false; }
}

// ---- タブ --------------------------------------------------------------------------
for (const button of document.querySelectorAll('[data-panel]')) button.addEventListener('click', () => {
  if (holding || moving) stop();
  for (const panel of document.querySelectorAll('[data-pane]')) panel.hidden = panel.dataset.pane !== button.dataset.panel;
  for (const tab of document.querySelectorAll('[data-panel]')) tab.setAttribute('aria-pressed', String(tab === button));
  history.replaceState(null, '', `#${button.dataset.panel}`);
  panels.shown[button.dataset.panel]?.();
});

// ---- 起動 --------------------------------------------------------------------------
// 各タブのファイル (defer) が panels へ登録してから始める。DOMContentLoaded は defer のスクリプトを
// すべて実行した後に来る。先に始めると、URL の #launcher で開いたランチャーをすぐに読まない。
async function connectFirst() {
  try {
    const result = await api('/api/config');
    selected = result.config.transport; $('transport').value = selected;
    $('wifi-host').value = result.config.wifi_host;
    if (result.config.ble_address) { $('ble-device').add(new Option('保存済みのStackchan', result.config.ble_address)); $('ble-device').value = result.config.ble_address; }
    modeFields();
    const status = await api('/api/status');
    showStatus(status);
    if (servoOk(status)) message(`${names[selected]}で接続しました。`);
  } catch (error) { markOffline(error); }
}
document.addEventListener('DOMContentLoaded', () => {
  updateChatControls();
  connectFirst();
  const initialPane = [...document.querySelectorAll('[data-panel]')].find(button => `#${button.dataset.panel}` === location.hash);
  if (initialPane) initialPane.click();
});
