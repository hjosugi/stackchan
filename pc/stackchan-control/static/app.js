'use strict';
const $ = (id) => document.getElementById(id);
let connected = false, selected = 'wifi', moving = false, holding = false;
let busy = false, switching = false, polling = false, generation = 0, commandSerial = 0;
let chain = Promise.resolve(), lastMove = 0, pose = {yaw: 0, pitch: 0}, direction = {yaw: 0, pitch: 0};
const keys = new Set();
const names = {wifi: 'Wi-Fi', ble: 'Bluetooth'};
let chatting = false, listening = false, recognition = null;
let micLoaded = false, micEditing = false, micSaving = false, micPolling = false, micSequence = 0;
let devicePlugins = 0;
let deviceMenuOpen = false;
let behaviorLoaded=false, behaviorEditing=false, behaviorSaving=false, behaviorPolling=false, behaviorValue=null;
let memoryPolling=false, memoryBusy=false, memorySignature="";
let infoPolling=false, usagePolling=false, historyLoaded=false, historyLoading=false;
const hasPlugin = bit => !!(devicePlugins & (1 << bit));
let screenLoaded = false, screenEditing = false, screenSaving = false, screenPolling = false, screenSequence = 0;
// センサーの動作（0.7.6 の本体から）。並びは本体の scv_sensor_policy.h と同じ。
const sensorEvents=[['head_tap','頭をタッチ'],['head_stroke','頭をなでる'],['head_hold','頭を長くさわる（1.5秒）'],['shake','本体をゆらす'],
  ['hand_over','顔の前に手をかざす'],['room_dark','部屋が暗くなる（10秒）'],['room_bright','部屋が明るくなる（3秒）']];
const sensorActions=['なにもしない','起きて聞く','起きる','よろこぶ','おどろく','眠る','ことばで返す'];
let sensorEditing=false, sensorTesting=false, sensorPolling=false, sensorValue=null;
for(const [index,[key,label]] of sensorEvents.entries()){
  const row=document.createElement('div'), name=document.createElement('label'), select=document.createElement('select'), test=document.createElement('button');
  name.htmlFor=select.id=`sensor-action-${index}`;name.textContent=label;
  for(const [value,text] of sensorActions.entries())select.add(new Option(text,value));
  test.type='button';test.className='pure-button';test.textContent='試す';test.dataset.sensorTest=key;
  test.setAttribute('aria-label',`${label}を試す`);
  row.append(name,select,test);$('sensor-list').append(row);
}

async function api(path, data) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), path === '/api/config' && data !== undefined ? 35000 : 15000);
  try {
    const response = await fetch(path, {signal:controller.signal, ...(data === undefined ? {} : {
      method: 'POST', headers: {'Content-Type': 'application/json', 'X-Stackchan-UI': '1'}, body: JSON.stringify(data),
    })});
    const result = await response.json().catch(() => ({error:'PCから正常な応答を受信できませんでした。'}));
    if (!response.ok || result.error) throw new Error(result.error || '通信に失敗しました。');
    return result;
  } catch (error) {
    if (error.name === 'AbortError') throw new Error('PCからの応答がありません。接続を確認してください。');
    throw error;
  } finally { clearTimeout(timer); }
}
function message(text, error = false) { $('message').textContent = text; $('message').classList.toggle('error', error); }
function markOffline(error) {
  generation++;
  // 未保存の編集は残す（一時的な通信の失敗で消さない）。接続先の切り替えでは submit 側で消す。
  micLoaded = false; screenLoaded = false; behaviorLoaded=false;
  connected = false; moving = false; holding = false; keys.clear();
  $('controls').disabled = true; $('connection').textContent = '未接続'; $('connection').classList.remove('online');
  $('face-home').disabled = true; $('face-stop').disabled = true;
  videoVersion++; videoRequest?.abort();
  clearVideo('本体との接続を確認してください'); $('video-state').textContent = '未接続';
  updateChatControls();
  $('motion-state').textContent = '停止中'; resetStick();
  if (error) message(error.message, true);
  if (!chatting && !listening) chatState('本体に接続すると送信できます。');
}
let switchError = '';
// 首の動作を導入していない構成では、サーボの準備を待たない
function servoOk(status) { return !hasPlugin(3) || status.servo_ready; }
function showStatus(status) {
  if (status.transport) selected = status.transport;
  devicePlugins = Number.isInteger(status.plugins_mask) ? status.plugins_mask : 511;
  const menuWasOpen = deviceMenuOpen;
  deviceMenuOpen = !!status.menu_open;
  if (hasPlugin(0)) initializeVoice(); else stopReading();
  if (!connected && switchError) {
    // 切り替えに失敗した後の再接続。理由を消さず、今つながっている通信方法を選び直す。
    message(`${names[selected]}で接続中です。切り替えられませんでした: ${switchError}`, true);
    switchError = ''; $('transport').value = selected; modeFields();
  } else if (!connected && servoOk(status)) message(`${names[selected]}で接続しました。`);
  if (!connected && !chatting && !listening) chatState(hasPlugin(0) ? 'テキストまたは音声で話しかけられます。' : 'テキストで話しかけられます。');
  connected = true;
  updateChatControls();
  $('connection').textContent = `${names[selected]} 接続中${status.asleep?'・おやすみ中':''}`;
  if(!historyLoaded && !historyLoading) restoreHistory();
  $('connection').classList.add('online');
  $('controls').disabled = !hasPlugin(3) || !status.servo_ready || switching || $('transport').value !== selected;
  $('face-home').disabled = $('controls').disabled; $('face-stop').disabled = switching;
  pose = {yaw:Number(status.yaw), pitch:Number(status.pitch)};
  $('yaw').textContent = `${Number(status.yaw).toFixed(1)} °`;
  $('pitch').textContent = `${Number(status.pitch).toFixed(1)} °`;
  const reasons = {idle:'停止中', moving:'動作中', stopped:'停止中', at_target:'指定位置', connection_timeout:'通信途絶で停止', autonomous:'自律動作中', autonomy_paused:'自律動作を停止'};
  $('motion-state').textContent = reasons[status.reason] || 'サーボを確認してください';
  // Observing another browser's motion must never renew its deadman timer.
  moving = moving && !!status.active;
  if (status.wifi_connected && $('wifi-host').value === 'stackchan-voice.local') $('wifi-host').value = status.wifi_ip;
  if (hasPlugin(3) && !status.servo_ready) message('サーボを初期化できません。本体の電源・接続を確認してください。', true);
  document.querySelector('#transport option[value=ble]').disabled = !hasPlugin(2);
  if (!hasPlugin(1) && videoSource === 'camera') document.querySelector('[data-video=face]').click();
  if (deviceMenuOpen && !chatting) chatState('本体の設定メニューを「とじる」で閉じると、顔表示と会話を再開します。');
  else if (menuWasOpen && !chatting) chatState('本体の設定を閉じました。会話できます。');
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
    }
    catch (error) { if (version === generation && !switching) markOffline(error); }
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
  const target = {yaw:Math.max(-60, Math.min(60, pose.yaw + yaw * speed * .5)),
    pitch:Math.max(0, Math.min(75, pose.pitch + pitch * speed * .5))};
  queueCommand({op: 'move', ...target, speed:Math.max(5, speed * Math.min(1, Math.hypot(yaw, pitch)))});
}
function modeFields() {
  $('wifi-fields').hidden = $('transport').value !== 'wifi';
  $('ble-fields').hidden = $('transport').value !== 'ble';
}
$('transport').addEventListener('change', () => {
  stop(); modeFields(); $('controls').disabled = true;
  $('face-home').disabled = true;
  message('接続・切り替えを押して、この通信方法で接続してください。');
});
$('settings').addEventListener('submit', async (event) => {
  event.preventDefault();
  if (chatting || listening || switching || micSaving || screenSaving || behaviorSaving) return;
  stop();
  await chain;
  switching = true; switchError = ''; updateChatControls(); $('controls').disabled = true; $('connect').disabled = true;
  micLoaded = false; micEditing = false; updateMicControls();
  screenLoaded = false; screenEditing = false; updateScreenControls();
  $('face-home').disabled = true;
  videoVersion++; videoRequest?.abort(); clearVideo('接続先を切り替えています');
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
function goHome() { holding = false; moving = true; keys.clear(); resetStick(); generation++; queueCommand({op:'home', speed:Number($('speed').value)}); }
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
  button.addEventListener('keydown', (event) => { if (['Enter','Space'].includes(event.code)) { event.preventDefault(); aim(Number(button.dataset.yaw), Number(button.dataset.pitch)); } });
  button.addEventListener('keyup', (event) => { if (['Enter','Space'].includes(event.code)) stop(); });
}
window.addEventListener('keydown', (event) => {
  if (/INPUT|SELECT|TEXTAREA/.test(event.target.tagName)) return;
  if (event.code === 'Space' && !/BUTTON|SUMMARY|A/.test(event.target.tagName)) { event.preventDefault(); stop(); return; }
  if (!['ArrowUp','ArrowDown','ArrowLeft','ArrowRight'].includes(event.code) || !connected || $('controls').disabled || document.querySelector('[data-pane="control"]').hidden) return;
  event.preventDefault(); keys.add(event.code);
  aim(Number(keys.has('ArrowLeft')) - Number(keys.has('ArrowRight')), Number(keys.has('ArrowUp')) - Number(keys.has('ArrowDown')));
});
window.addEventListener('keyup', (event) => { if (keys.has(event.code) || (holding && ['Enter','Space'].includes(event.code))) stop(); });
window.addEventListener('blur', () => { if(holding || moving) stop(); });
document.addEventListener('visibilitychange', () => { if (document.hidden && (holding || moving)) stop(); });
window.addEventListener('pagehide', () => {
  if (connected && (holding || moving)) fetch('/api/command', {method:'POST', keepalive:true, headers:{'Content-Type':'application/json','X-Stackchan-UI':'1'}, body:JSON.stringify({op:'stop'})}).catch(() => {});
});
// No heartbeat is generated by the PC service. Closing/losing this page expires motion on-device.
setInterval(() => {
  if (document.hidden || switching || !connected || busy) return;
  if (holding) aim(direction.yaw, direction.pitch);
  else if (moving) queueCommand({op:'heartbeat'});
}, 220);
setInterval(async () => {
  if (polling || switching || busy || document.hidden) return;
  const version = generation, serial = commandSerial;
  polling = true;
  try {
    const status = await api('/api/status');
    if (version === generation && serial === commandSerial && !switching) showStatus(status);
  }
  catch (error) { if (version === generation && serial === commandSerial && !switching) markOffline(error); }
  finally { polling = false; }
}, 1200);
(async () => {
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
})();

function chatState(text, error = false) {
  $('chat-state').textContent = text;
  $('chat-state').classList.toggle('error', error);
}
function updateChatControls() {
  updateMicControls();
  updateScreenControls();
  updateBehaviorControls();
  updateMemoryControls();
  $('chat-send').disabled = !connected || deviceMenuOpen || switching || chatting || listening;
  $('new-chat').disabled = $('chat-send').disabled;
  $('voice-input').disabled = !hasPlugin(0) || !recognition || chatting || switching;
  $('read-answer').disabled = !hasPlugin(0) || !window.speechSynthesis;
  if (!hasPlugin(0)) $('voice-help').textContent = '音声機能は未導入です。テキストで会話できます。追加するときはランチャーで音声プラグインを選んでください。';
  document.querySelector('[data-video=camera]').disabled = !hasPlugin(1);
  $('chat-input').disabled = chatting;
  // Preserve the transport while a reply is pending.
  $('transport').disabled = chatting || listening || switching || micSaving || screenSaving || behaviorSaving;
  $('connect').disabled = chatting || listening || switching || micSaving || screenSaving || behaviorSaving;
}
function addMessage(speaker, text) {
  $('chat-empty')?.remove();
  const entry = document.createElement('div');
  entry.className = speaker === 'あなた' ? 'chat-entry user-message' : 'chat-entry';
  const label = document.createElement('strong'), body = document.createElement('p');
  label.textContent = speaker; body.textContent = text;
  entry.append(label, body);
  if (speaker === 'Stackchan' && hasPlugin(0) && window.speechSynthesis) {
    const button = document.createElement('button'); button.className = 'pure-button'; button.type = 'button'; button.textContent = 'この返事を読み上げる';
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
  if (!hasPlugin(0) || (!force && !$('read-answer').checked) || !window.speechSynthesis) return;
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
  finally { chatting = false; updateChatControls(); chatState(state, failed); }
});

const SpeechRecognition = window.SpeechRecognition || window.webkitSpeechRecognition;
$('new-chat').addEventListener('click', async()=>{
  if (!connected || chatting || listening || switching) return;
  chatting = true; updateChatControls();
  try {
    await api('/api/chat/reset',{}); stopReading(); $('conversation').replaceChildren();
    chatState('新しい会話を始めました。');
  } catch (error) { chatState(error.message,true); }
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
    const reasons = {'not-allowed':'マイクが許可されていません。ブラウザーの設定を確認するか、キーボードの音声入力を使ってください。', 'no-speech':'音声を検出できませんでした。もう一度話しかけてください。', 'network':'音声認識に接続できません。ネットワークを確認してください。'};
    chatState(reasons[event.error] || '音声入力を開始できません。キーボードの音声入力も使えます。', true);
  };
  recognition.onend = () => {
    const text = $('chat-state').textContent, error = $('chat-state').classList.contains('error');
    listening = false; updateChatControls(); $('voice-input').textContent = '音声で入力'; chatState(text, error);
  };
  $('voice-help').textContent = 'マイクを許可して話してください。音声認識はブラウザーの機能を使用します。';
} else {
  $('voice-help').textContent = 'スマホのキーボードのマイクでも音声入力できます。画面のマイクボタンにはHTTPSと音声認識対応ブラウザーが必要です。';
}
}
$('voice-input').addEventListener('click', () => {
  if (!hasPlugin(0) || !recognition) return;
  if (listening) { recognition.stop(); return; }
  stop(); stopReading();
  listening = true; updateChatControls();
  try { recognition.start(); } catch { listening = false; updateChatControls(); chatState('音声入力を開始できませんでした。もう一度お試しください。', true); }
});
document.addEventListener('visibilitychange', () => { if (document.hidden && listening) recognition?.stop(); });
updateChatControls();

for (const button of document.querySelectorAll('[data-panel]')) button.addEventListener('click', () => {
  if(holding || moving) stop();
  for (const panel of document.querySelectorAll('[data-pane]')) panel.hidden = panel.dataset.pane !== button.dataset.panel;
  for (const tab of document.querySelectorAll('[data-panel]')) tab.setAttribute('aria-pressed', String(tab === button));
  history.replaceState(null, '', `#${button.dataset.panel}`);
  if (button.dataset.panel === 'launcher') refreshPackages();
  if (button.dataset.panel === 'settings-panel') { refreshMic(); refreshScreen(); refreshBehavior(); refreshMemory(); refreshSensors(); }
  if (button.dataset.panel === 'info') { refreshInfo(); refreshUsage(); }
});

function updateMicControls() {
  $('microphone-fields').disabled = !hasPlugin(0) || !connected || switching || micSaving || !micLoaded;
  $('mic-reload').disabled = !hasPlugin(0) || !connected || switching || micSaving;
  if (connected && !hasPlugin(0)) micState('本体の音声入力は未導入です。ランチャーから追加できます。');
}
function micState(text, error = false) {
  $('mic-state').textContent = text; $('mic-state').classList.toggle('error', error);
}
function micValues() {
  return {gain:Number($('mic-gain').value), sensitivity:Number($('mic-sensitivity').value), silence_ms:Number($('mic-silence').value),
    wait_start_ms:Number($('mic-wait').value), max_record_ms:Number($('mic-maximum').value)};
}
function showMic(values) {
  $('mic-gain').value = values.gain; $('mic-gain-value').textContent = `${values.gain}%`;
  $('mic-sensitivity').value = values.sensitivity; $('mic-silence').value = values.silence_ms;
  $('mic-wait').value = values.wait_start_ms ?? 4000; $('mic-maximum').value = values.max_record_ms ?? 8000;
}
function micSaveState(result) {
  if (result.save_state === 'error') micState('本体への保存に失敗しました。もう一度保存してください。', true);
  else if (result.save_state === 'pending') micState('保存待ち。録音・会話の終了後に保存します。');
  else micState('本体に保存済み。次の録音から反映します。');
}
let micReloadPending = false;  // 読み込み中に「読み直す」を押された
async function refreshMic(force = false) {
  if (micPolling && force) { micReloadPending = true; return; }
  if (!hasPlugin(0) || !connected || switching || micSaving || micPolling) return;
  micPolling = true;
  const version = generation, sequence = micSequence;
  try {
    const result = await api('/api/microphone');
    if (version !== generation || sequence !== micSequence || switching || micSaving) return;
    if (![result.gain, result.sensitivity, result.silence_ms].every(Number.isFinite))
      throw new Error('本体のマイク設定に対応したファームへ更新してください。');
    micLoaded = true;
    if (force || !micEditing) { showMic(result); micEditing = false; micSaveState(result); }
  } catch (error) { micState(error.message, true); }
  finally { micPolling = false; updateMicControls(); if (micReloadPending) { micReloadPending = false; refreshMic(true); } }
}
for (const [id, minimum, maximum, step, initial] of [['mic-silence',500,5000,250,1000],['mic-wait',1000,10000,1000,4000],['mic-maximum',4000,20000,1000,8000]]) {
  for(let value=minimum;value<=maximum;value+=step) $(id).add(new Option(`${value/1000}秒${value===initial?'（標準）':''}`,value));
  $(id).value=initial;
}
for (const id of ['mic-gain', 'mic-sensitivity', 'mic-silence', 'mic-wait', 'mic-maximum']) $(id).addEventListener('input', () => {
  micEditing = true; $('mic-gain-value').textContent = `${$('mic-gain').value}%`;
  micState('変更は未保存です。');
});
$('mic-defaults').addEventListener('click', () => {
  showMic({gain:100,sensitivity:3,silence_ms:1000,wait_start_ms:4000,max_record_ms:8000}); micEditing = true;
  micState('標準値を選びました。「マイク設定を保存する」で反映します。');
});
$('mic-reload').addEventListener('click', () => refreshMic(true));
$('microphone-form').addEventListener('submit', async event => {
  event.preventDefault();
  if (!hasPlugin(0) || !connected || switching || micSaving || !micLoaded) return;
  micSaving = true; micSequence++; updateChatControls();
  try {
    const result = await api('/api/microphone', micValues());
    showMic(result); micEditing = false; micSaveState(result);
  } catch (error) { micState(error.message, true); }
  finally { micSaving = false; updateChatControls(); }
});
setInterval(() => {
  if (!document.hidden && !document.querySelector('[data-pane=settings-panel]').hidden) { refreshMic(); refreshScreen(); }
}, 2000);

const screenFields = {font_size:'display-font',bubble_width:'display-width',scroll_speed:'display-speed'};
function updateScreenControls() { $('display-fields').disabled = !connected || switching || screenSaving || !screenLoaded; }
function screenState(text, error = false) { $('display-state').textContent = text; $('display-state').classList.toggle('error', error); }
function showScreen(result) {
  for (const [key,id] of Object.entries(screenFields)) $(id).value = result[key];
  screenState(result.save_state === 'pending' ? '本体への保存待ちです。' : result.save_state === 'error' ? '保存に失敗しました。もう一度保存してください。' : '本体に保存済み。', result.save_state === 'error');
}
async function refreshScreen() {
  if (!connected || switching || screenSaving || screenPolling) return;
  screenPolling = true; const version = generation, sequence = screenSequence;
  try {
    const result = await api('/api/display');
    if (version !== generation || sequence !== screenSequence || switching || screenSaving) return;
    if (!Object.keys(screenFields).every(key=>Number.isFinite(result[key]))) throw new Error('表示設定に対応したファームへ更新してください。');
    screenLoaded = true;
    if (!screenEditing) showScreen(result);
  } catch (error) { screenState(error.message, true); }
  finally { screenPolling = false; updateScreenControls(); }
}
for (const id of Object.values(screenFields)) $(id).addEventListener('input',()=>{ screenEditing = true; screenState('変更は未保存です。'); });
$('display-defaults').addEventListener('click',()=>{
  showScreen({font_size:12,bubble_width:160,scroll_speed:38}); screenEditing = true;
  screenState('標準値を選びました。「表示設定を保存する」で反映します。');
});
$('display-form').addEventListener('submit', async event=>{
  event.preventDefault(); if (!connected || switching || screenSaving || !screenLoaded) return;
  screenSaving = true; screenSequence++; updateChatControls();
  try {
    const values = Object.fromEntries(Object.entries(screenFields).map(([key,id])=>[key,Number($(id).value)]));
    showScreen(await api('/api/display',values)); screenEditing = false;
  } catch (error) { screenState(error.message,true); }
  finally { screenSaving = false; updateChatControls(); }
});

let videoSource = 'face', videoPaused = false, videoVersion = 0, videoUrl = null, videoRequest = null;
function clearVideo(text) {
  $('video-image').hidden = true; $('video-placeholder').hidden = false; $('video-message').textContent = text; $('video-error').textContent = '';
}
for (const button of document.querySelectorAll('[data-video]')) button.addEventListener('click', () => {
  videoSource = button.dataset.video; videoVersion++; videoRequest?.abort();
  $('video-image').alt = videoSource === 'face' ? '本体の顔' : '本体のカメラ映像';
  for (const tab of document.querySelectorAll('[data-video]')) tab.setAttribute('aria-pressed', String(tab === button));
  clearVideo(videoPaused ? '映像は停止中です' : '映像を切り替え中…');
  $('video-state').textContent = videoPaused ? '停止中' : '切替中';
});
$('video-toggle').addEventListener('click', () => {
  videoPaused = !videoPaused; videoVersion++; videoRequest?.abort();
  $('video-toggle').textContent = videoPaused ? '映像を再開' : '映像を停止';
  clearVideo(videoPaused ? '映像は停止中です' : '映像の接続待ち');
  $('video-state').textContent = videoPaused ? '停止中' : '接続待ち';
});
async function refreshVideo() {
  const version = videoVersion;
  try {
    if (document.hidden || videoPaused || !connected) return;
    videoRequest = new AbortController();
    const timer = setTimeout(() => videoRequest?.abort(), 5500);
    let response;
    try { response = await fetch(`/api/video/${videoSource}`, {signal:videoRequest.signal}); }
    finally { clearTimeout(timer); }
    if (!response.ok) { const result = await response.json(); throw new Error(result.error || '映像を取得できません。'); }
    const blob = await response.blob();
    if (version !== videoVersion || videoPaused || !connected || switching) return;
    const previous = videoUrl; videoUrl = URL.createObjectURL(blob); $('video-image').src = videoUrl;
    if (previous) URL.revokeObjectURL(previous);
    $('video-image').hidden = false; $('video-placeholder').hidden = true;
    $('video-state').textContent = '受信中'; $('video-error').textContent = '';
  } catch (error) {
    if (version === videoVersion && !videoPaused) {
      clearVideo('映像を受信できません'); $('video-state').textContent = '未受信';
      $('video-error').textContent = `${error.name === 'AbortError' ? '映像の応答がありません。' : error.message} 映像には本体のWi-Fi接続が必要です。`;
    }
  } finally { videoRequest = null; setTimeout(refreshVideo, 500); }
}
document.addEventListener('visibilitychange', () => { if (document.hidden) { videoVersion++; videoRequest?.abort(); } });
refreshVideo();

let packageBusy = false, packageStarting = false, packagePolling = false, packageSignature = '', restartJob = null;
let pluginCatalog = [], pluginSelected = null, pluginSignature = '';
function renderPlugins(state, firmware, localOperator) {
  if (!state) return;
  pluginCatalog = state.catalog.filter(item=>item.available !== false);
  if (pluginSelected === null) pluginSelected = new Set(state.selected);
  $('plugin-fields').disabled = packageBusy || packageStarting || !localOperator;
  $('write-help').textContent = localOperator ? '「USBで本体に書き込む」で選択を反映します。' : '書き込みはUSBをつないだ管理用PCで行います。';
  let summary = '本体の反映状況は未確認です。';
  if (Array.isArray(state.installed)) {
    const differs = pluginCatalog.some(item => pluginSelected.has(item.id) !== state.installed.includes(item.id));
    if (differs) summary = '本体に反映されていない機能の変更があります。';
    else if (firmware?.program_matches === false) summary = '機能は本体と一致。プログラムの変更は未反映です。';
    else if (firmware?.program_matches === true) summary = '選んだ機能とプログラムは本体に反映済みです。';
    else summary = '機能は本体と一致。プログラムの反映状況は未確認です。';
  }
  if ($('firmware-status').textContent !== summary) $('firmware-status').textContent = summary;
  const signature = JSON.stringify([state.installed,firmware?.program_matches,localOperator,[...pluginSelected]]);
  if (signature === pluginSignature) return;
  pluginSignature = signature; $('plugin-list').replaceChildren();
  for (const item of pluginCatalog) {
    const row = document.createElement('div'), label = document.createElement('label'), box = document.createElement('input');
    box.type = 'checkbox'; box.value = item.id; box.checked = pluginSelected.has(item.id);
    label.className = 'check-label'; label.append(box,document.createTextNode(item.name));
    const info = document.createElement('p'); info.className = 'hint';
    let effect = '本体の状態は未確認';
    if (state.installed) {
      const installed = state.installed.includes(item.id);
      if (installed === box.checked) effect = installed ? '本体にあり' : '本体になし';
      else effect = box.checked ? '書き込みで追加' : '書き込みで削除';
    }
    info.textContent = item.description;
    const status = document.createElement('span');
    status.className = 'plugin-effect'; status.textContent = effect;
    box.addEventListener('change',()=>{
      if (box.checked) {
        const add = id=>{pluginSelected.add(id); for(const dependency of pluginCatalog.find(p=>p.id===id).requires) add(dependency);};
        add(item.id);
      } else {
        pluginSelected.delete(item.id);
        let removed;
        do { removed=false; for(const entry of pluginCatalog) if(pluginSelected.has(entry.id)&&entry.requires.some(id=>!pluginSelected.has(id))) {pluginSelected.delete(entry.id);removed=true;} } while(removed);
      }
      $('plugin-preset').value='custom'; renderPlugins(state, firmware, localOperator);
    });
    row.append(label, status, info); $('plugin-list').append(row);
  }
}
$('plugin-preset').addEventListener('change',()=>{
  const preset=$('plugin-preset').value;
  if(preset==='custom')return;
  pluginSelected = new Set(pluginCatalog.filter(item=>preset==='face' ? item.id==='motion' : item.id!=='autonomy' && (preset==='voice' || !['microphone','live_voice'].includes(item.id))).map(item=>item.id));
  pluginSignature=''; refreshPackages();
});
async function refreshPackages() {
  if (packagePolling) return;
  packagePolling = true;
  try {
    const result = await api('/api/packages');
    packageBusy = packageStarting || ['running', 'restarting'].includes(result.job?.state);
    const localOperator = result.local_operator === true;
    renderPlugins(result.plugins, result.packages.find(item => item.id === 'stackchan-voice'), localOperator);
    const signature = JSON.stringify([result.packages, packageBusy, localOperator]);
    if (signature !== packageSignature) {
      packageSignature = signature;
      $('firmware-package').replaceChildren();
      $('pc-packages').replaceChildren();
      for (const item of result.packages) {
        const section = document.createElement('section'); section.className = 'package';
        const title = document.createElement('h3'); title.textContent = item.name;
        const description = document.createElement('p'); description.textContent = item.description;
        const version = document.createElement('p'); version.className = 'hint';
        const firmware = item.id === 'stackchan-voice';
        if (firmware) version.textContent = `PCの更新用 ${item.version} ／ 本体 ${item.device_version}`;
        else if (item.id === 'stackchan-control') version.textContent = `バージョン ${item.version}（${item.installed}）`;
        else version.textContent = item.installed;
        const actions = document.createElement('div'); actions.className = 'package-actions';
        if (item.url) {
          const link = document.createElement('a'); link.href = item.url;
          link.textContent = item.id === 'stackchan-docs' ? '説明書を開く' : '会話を開く';
          if (item.id === 'stackchan-control') link.addEventListener('click', event => {
            event.preventDefault(); document.querySelector('[data-panel=conversation]').click();
          });
          actions.append(link);
        }
        for (const action of item.actions) {
          const button = document.createElement('button'); button.type = 'button';
          button.className = 'pure-button';
          button.textContent = action.label; button.disabled = packageBusy || !localOperator;
          button.addEventListener('click', () => runPackage(item.id, action.id)); actions.append(button);
        }
        section.append(title, description, version);
        section.append(actions);
        $(firmware ? 'firmware-package' : 'pc-packages').append(section);
      }
    }
    const job = result.job;
    if (job?.state === 'restarting') restartJob = job.id;
    if (job?.state === 'done' && restartJob === job.id) { location.reload(); return; }
    const jobLabels = {
      'stackchan-voice': {build:'PCでのビルド', install:'本体への書き込み'},
      'stackchan-control': {sync:'PCの管理アプリの同期', restart:'PCの管理アプリの再起動'},
      'stackchan-docs': {build:'PCの説明書の更新'},
    };
    const operation = jobLabels[job?.package]?.[job?.action] || '前回の処理';
    $('package-state').textContent = packageStarting ? '更新を準備しています…' : !job ? '' :
      job.state === 'restarting' ? '管理画面を再起動しています。接続が戻るまで待ってください。' :
      job.state === 'running' ? `${operation}を実行中です。` :
      job.state === 'done' ? `${operation}が完了しました。` : `${operation}に失敗しました。ログを確認してください。`;
    $('package-state').classList.toggle('error', job?.state === 'error');
    $('package-details').hidden = !job;
    $('package-log').textContent = job?.log || '処理を開始しています…';
  } catch (error) {
    $('package-state').textContent = error.message; $('package-state').classList.add('error');
  } finally { packagePolling = false; }
}
async function runPackage(packageId, action) {
  if (packageBusy || packageStarting) return;
  packageStarting = true;
  const chosen = pluginSelected ? [...pluginSelected] : null;
  $('package-state').textContent='更新を準備しています…';$('package-state').classList.remove('error');
  $('plugin-fields').disabled = true;
  for (const button of $('package-list').querySelectorAll('button,input')) button.disabled = true;
  try {
    stop(); await chain;
    const job = await api('/api/packages', {package:packageId, action,
      ...(packageId === 'stackchan-voice' && chosen ? {plugins:chosen} : {})});
    if (packageId === 'stackchan-control' && action === 'restart') restartJob = job.id;
    packageStarting = false;
    packageSignature = ''; await refreshPackages();
  } catch (error) {
    packageStarting = false;
    packageSignature = ''; await refreshPackages();
    $('package-state').textContent = error.message; $('package-state').classList.add('error');
  }
}
setInterval(() => {
  if (!document.hidden && (packageBusy || !document.querySelector('[data-pane=launcher]').hidden)) refreshPackages();
}, 3000);
function updateMemoryControls() {
  $('memory-fields').disabled=!connected || switching || memoryBusy || !hasPlugin(5);
  if(connected && !hasPlugin(5))$('memory-state').textContent='記憶プラグインは未導入です。ランチャーで追加できます。';
}
const memoryKinds={fact:'本人のこと',habit:'習慣',preference:'好み',event:'できごと',feeling:'自分の気持ち'};
let memoryOffset=0, memoryPage=20, memoryCount=0;
function renderSelf(self) {
  const rows=self?[
    ['きぶん',`${self.mood>40?'ごきげん':self.mood<-40?'ちょっと ふきげん':'ふつう'}（${self.mood}）`],
    ['テンション',`${self.energy} / 100`],['こうきしん',`${self.curiosity} / 100`],
    ['期待している反応',`${self.expected_reward}（-100〜100）`],
    ['学習の速さ',`${self.learning_rate} / 100（予想が外れるほど速く学ぶ）`],
    ['強く覚える手がかり',`感情 ${self.salience[0]}・新しさ ${self.salience[1]}・驚き ${self.salience[2]}`],
    ['記憶の種類ごとの残しやすさ',['本人のこと','習慣','好み','できごと','自分の気持ち'].map((name,i)=>`${name} ${self.kind_bias[i]}`).join('・')],
    ['反応から学んだ回数',`${self.rewards}回`]]:[['状態','本体を0.6以降に更新すると表示します。']];
  $('self-state').replaceChildren(...rows.map(([term,value])=>{const row=document.createElement('div'),dt=document.createElement('dt'),dd=document.createElement('dd');dt.textContent=term;dd.textContent=value;row.append(dt,dd);return row;}));
}
let memoryStale=false;  // 読み込み中にページが選ばれた。読み終えたら選ばれたページを読み直す
async function refreshMemory() {
  if(!connected || switching || memoryBusy || !hasPlugin(5))return;
  if(memoryPolling){memoryStale=true;return;}
  memoryPolling=true;memoryStale=false;
  try {
    const data=await api('/api/memory?offset='+memoryOffset);
    if(memoryStale)return;
    memoryOffset=data.offset||0;memoryPage=data.page||20;memoryCount=data.count||0;
    $('memory-usage').textContent=data.available===false?'本体の記憶領域を使えません。':`${memoryCount} / ${data.capacity}件${data.percent!=null?`（${data.percent}%）`:''}`;
    const ask=data.organize_mode==='ask';
    $('memory-organize-mode').value=ask?'1':'0';$('memory-organize-mode').disabled=data.organize_mode==null;
    $('memory-state').textContent=data.save_state==='error'?'本体への保存に失敗しました。「整理する」で再試行できます。':data.save_state==='pending'?'本体へ保存しています…':
      data.organize_needed?(ask?'記憶が75%をこえました。「今すぐ記憶を整理する」で60%まで減らすか、このまま続けるか選んでください。':'記憶が75%をこえたので、本体が自分で整理します。'):'';
    $('memory-state').classList.toggle('error',data.save_state==='error');
    $('memory-newer').disabled=memoryOffset===0;$('memory-older').disabled=memoryOffset+memoryPage>=memoryCount;
    renderSelf(data.self);
    const signature=JSON.stringify(data.entries);
    if(signature!==memorySignature){
      memorySignature=signature;$('memory-list').replaceChildren();
      for(const entry of data.entries){
        const row=document.createElement('li'), text=document.createElement('p'), note=document.createElement('p'), remove=document.createElement('button');
        text.textContent=entry.text;note.className='hint';
        const strength=entry.strength!=null?`・思い出しやすさ ${entry.strength}%・思い出した回数 ${entry.mentions}回`:'';
        note.textContent=`${entry.manual?'「覚えて」と依頼した内容':memoryKinds[entry.kind]||'会話から自分で学んだ内容'}${strength}${entry.updated?'・覚えた日 '+new Date(entry.updated*1000).toLocaleDateString('ja-JP',{timeZone:'Asia/Tokyo'}):''}`;
        remove.className='pure-button';remove.type='button';remove.textContent='削除を選ぶ';
        let confirming=false;
        remove.addEventListener('click',()=>{if(!confirming){confirming=true;remove.textContent='この記憶を削除する';return;}changeMemory({action:'delete',entry_id:entry.entry_id});});
        row.append(text,note,remove);$('memory-list').append(row);
      }
    }
  }catch(error){$('memory-state').textContent=error.message;$('memory-state').classList.add('error');}
  finally{memoryPolling=false;updateMemoryControls();if(memoryStale)refreshMemory();}
}
async function changeMemory(action){
  if(memoryBusy || !connected)return;
  memoryBusy=true;updateMemoryControls();
  try{const result=await api('/api/memory',action);$('memory-state').textContent=action.action==='organize'?`${result.removed || 0}件を整理しました。`:action.action==='config'?'整理のしかたを本体に保存しました。':'記憶を削除しました。';memorySignature='';}
  catch(error){$('memory-state').textContent=error.message;$('memory-state').classList.add('error');}
  finally{memoryBusy=false;updateMemoryControls();setTimeout(refreshMemory,500);}
}
$('memory-organize').addEventListener('click',()=>changeMemory({action:'organize'}));
$('memory-organize-mode').addEventListener('change',()=>changeMemory({action:'config',organize_mode:Number($('memory-organize-mode').value)}));
$('memory-newer').addEventListener('click',()=>{memoryOffset=Math.max(0,memoryOffset-memoryPage);memorySignature='';refreshMemory();});
$('memory-older').addEventListener('click',()=>{memoryOffset+=memoryPage;memorySignature='';refreshMemory();});
const behaviorFields={sleep_after_s:'sleep-after',dim_percent:'sleep-dim',history_mode:'history-mode',voice_mode:'voice-mode',follow_mode:'follow-mode',follow_minutes:'follow-minutes',autonomy_mode:'autonomy-mode',autonomy_interval_s:'autonomy-interval'};
const followHint=$('follow-hint').textContent;
function behaviorState(text,error=false) { $('behavior-state').textContent=text; $('behavior-state').classList.toggle('error',error); }
function updateBehaviorControls() {
  updateSensorControls();
  $('behavior-fields').disabled=!connected || switching || behaviorSaving || !behaviorLoaded;
  for(const option of $('voice-mode').options) option.disabled=Number(option.value)>0 && (!hasPlugin(0) || (Number(option.value)>=2 && !hasPlugin(10)));
  for(const option of $('history-mode').options) option.disabled=(option.value==='1' && !hasPlugin(7)) || (option.value==='2' && !hasPlugin(5));
  for(const option of $('autonomy-mode').options) option.disabled=Number(option.value)>0 && (!hasPlugin(9) || (option.value==='2' && !hasPlugin(3)));
  // 0.7.4 までの本体は「呼ばれた後の会話」を持たない。呼びかけで聞くときだけ選べる。
  const followSupported=behaviorValue?.follow_mode!==undefined;
  const following=followSupported && hasPlugin(10) && Number($('voice-mode').value)>=2;
  $('follow-mode').disabled=!following;
  $('follow-minutes').disabled=!following || $('follow-mode').value!=='1';
  $('follow-hint').textContent=followSupported?followHint:'本体のファームウェアを0.7.5以降に更新すると選べます。';
  for(const id of ['sleep-now','wake-now']) $(id).disabled=!connected || switching || behaviorSaving || !behaviorLoaded || deviceMenuOpen;
  for(const id of ['autonomy-resume','autonomy-pause']) $(id).disabled=!connected || switching || !hasPlugin(9) || !behaviorValue?.autonomy_mode || behaviorSaving;
}
function showBehavior(value) {
  behaviorValue=value; behaviorLoaded=true;
  showSensorActions(value);
  if(!behaviorEditing) {
    for(const [key,id] of Object.entries(behaviorFields)) if(value[key]!==undefined) $(id).value=value[key];
    $('sleep-enabled').checked=value.sleep_enabled;
    behaviorState(value.save_state==='error'?'本体への保存に失敗しました。もう一度保存してください。':value.save_state==='pending'?'本体に保存しています…':`本体に保存済み。${value.autonomy_mode?(value.autonomy_paused?' 自律動作は一時停止中。':' 自律動作中。'):''}`,value.save_state==='error');
  }
  updateBehaviorControls();
}
async function refreshBehavior() {
  if(!connected || switching || behaviorSaving || behaviorPolling)return;
  behaviorPolling=true;const version=generation;
  try {const value=await api('/api/behavior');if(version===generation && !behaviorSaving)showBehavior(value);}
  catch(error){behaviorState(error.message,true);} finally{behaviorPolling=false;}
}
$('behavior-form').addEventListener('input',()=>{behaviorEditing=true;behaviorState('変更は未保存です。');updateBehaviorControls();});
$('behavior-form').addEventListener('submit',async event=>{
  event.preventDefault();if(!connected || behaviorSaving || !behaviorLoaded)return;
  const values={sleep_enabled:$('sleep-enabled').checked};
  for(const [key,id] of Object.entries(behaviorFields))values[key]=Number($(id).value);
  behaviorSaving=true;updateChatControls();
  try {const result=await api('/api/behavior',values);behaviorEditing=false;showBehavior(result);}
  catch(error){behaviorState(error.message,true);}finally{behaviorSaving=false;updateChatControls();}
});
for(const [id,op] of [['sleep-now','sleep'],['wake-now','wake'],['autonomy-resume','autonomy_resume'],['autonomy-pause','autonomy_pause']]) $(id).addEventListener('click',async()=>{
  if(!connected || behaviorSaving)return;
  if(moving || holding){stop();await chain;}
  behaviorSaving=true;updateChatControls();
  try {showBehavior(await api('/api/command',{op}));setTimeout(refreshBehavior,500);}
  catch(error){behaviorState(error.message,true);}finally{behaviorSaving=false;updateChatControls();}
});
const sensorSupported=()=>Array.isArray(behaviorValue?.sensor_actions);
function sensorState(text,error=false){$('sensor-state').textContent=text;$('sensor-state').classList.toggle('error',error);}
function updateSensorControls(){
  $('sensor-fields').disabled=!connected || switching || behaviorSaving || !behaviorLoaded || !sensorSupported();
  // 起きて聞くは音声、ことばで返すはAI会話を導入した本体だけ。
  for(const [index] of sensorEvents.entries())for(const option of $(`sensor-action-${index}`).options)
    option.disabled=(option.value==='1' && !hasPlugin(0)) || (option.value==='6' && !hasPlugin(4));
  for(const button of document.querySelectorAll('[data-sensor-test]'))button.disabled=sensorTesting || sensorEditing || deviceMenuOpen;
}
function showSensorActions(value){
  if(!Array.isArray(value.sensor_actions)){
    sensorState('本体のファームウェアを0.7.6以降に更新すると選べます。');updateSensorControls();return;
  }
  if(!sensorEditing){
    value.sensor_actions.forEach((action,index)=>{$(`sensor-action-${index}`).value=action;});
    sensorState(value.save_state==='error'?'本体への保存に失敗しました。もう一度保存してください。':'本体に保存済み。',value.save_state==='error');
  }
  updateSensorControls();
}
function sensorAge(ms){return ms<60000?`${Math.round(ms/1000)}秒前`:`${Math.round(ms/60000)}分前`;}
function showSensorReadings(data){
  sensorValue=data;
  $('sensor-head').textContent=data.head_ready?`前 ${data.head[0]}・中 ${data.head[1]}・後ろ ${data.head[2]}`:'センサーが見つかりません';
  $('sensor-accel').textContent=data.imu_ready?`${Number(data.accel_g).toFixed(2)} G`:'センサーが見つかりません';
  $('sensor-light').textContent=data.light_ready?`近接 ${data.proximity}・明るさ ${Number(data.lux).toFixed(1)} lux`:'センサーが見つかりません';
  const event=sensorEvents.find(([key])=>key===data.last_event);
  $('sensor-last').textContent=event?`${event[1]} → ${sensorActions[data.last_action] ?? '—'}（${sensorAge(data.last_event_age_ms)}）`:'まだありません';
}
async function refreshSensors(){
  if(!connected || switching || sensorPolling || !sensorSupported())return;
  sensorPolling=true;const version=generation;
  try{const data=await api('/api/command',{op:'sensors'});if(version===generation)showSensorReadings(data);}
  catch(error){sensorState(error.message,true);}finally{sensorPolling=false;}
}
$('sensor-form').addEventListener('input',()=>{sensorEditing=true;sensorState('変更は未保存です。');updateSensorControls();});
$('sensor-form').addEventListener('submit',async event=>{
  event.preventDefault();if(!connected || behaviorSaving || !behaviorLoaded || !sensorSupported())return;
  // 眠り方などは本体に保存済みの値のまま、センサーの動作だけを変える。
  const values={sleep_enabled:behaviorValue.sleep_enabled};
  for(const key of Object.keys(behaviorFields))if(behaviorValue[key]!==undefined)values[key]=behaviorValue[key];
  values.sensor_actions=sensorEvents.map((_,index)=>Number($(`sensor-action-${index}`).value));
  behaviorSaving=true;updateChatControls();
  try{const result=await api('/api/behavior',values);sensorEditing=false;showBehavior(result);}
  catch(error){sensorState(error.message,true);}finally{behaviorSaving=false;updateChatControls();}
});
$('sensor-list').addEventListener('click',async event=>{
  const key=event.target.dataset?.sensorTest;
  if(!key || !connected || sensorTesting)return;
  sensorTesting=true;updateSensorControls();
  try{showSensorReadings(await api('/api/command',{op:'sensor_test',event:key}));sensorState('本体で試しました。');setTimeout(refreshSensors,800);}
  catch(error){sensorState(error.message,true);}finally{sensorTesting=false;updateSensorControls();}
});
function bytesLabel(value) {
  const gib=1024**3;return value>=gib?`${(value/gib).toFixed(1)} GiB`:`${(value/1024**2).toFixed(1)} MiB`;
}
async function refreshInfo() {
  if(!connected || switching || infoPolling)return;
  infoPolling=true;
  try {
    const data=await api('/api/hardware');
    $('device-version').textContent=`AKFW ${data.version}`;
    const charges={charging:'充電中',discharging:'電池を使用中',idle:'充電・放電は少量',unknown:'確認できません'};
    $('device-battery').textContent=data.battery_percent>=0?`約${data.battery_percent}%・${charges[data.charge_state] || '状態不明'}（${(data.battery_mv/1000).toFixed(2)} V）`:'確認できません';
    $('device-storage').textContent=data.sd_mounted?`空き ${bytesLabel(data.sd_free)} / 合計 ${bytesLabel(data.sd_total)}（使用 ${bytesLabel(data.sd_used)}）`:'未認識・カードを確認してください';
    $('info-state').textContent=data.age_ms>15000?'情報の更新が遅れています。':'本体から取得しました。電池の%は目安です。';
    $('info-state').classList.remove('error');
  } catch(error){$('info-state').textContent=error.message;$('info-state').classList.add('error');}
  finally{infoPolling=false;}
}
let usageSequence=0;
function usageRange() {
  const today=new Date(Date.now()+9*3600*1000), end=today.toISOString().slice(0,10);
  today.setUTCHours(0,0,0,0);
  switch($('usage-period').value){
    case 'today':break;
    case 'week':today.setUTCDate(today.getUTCDate()-6);break;
    case '30days':today.setUTCDate(today.getUTCDate()-29);break;
    case 'month':today.setUTCDate(1);break;
    case 'custom':return {from:$('usage-from').value,to:$('usage-to').value};
  }
  return {from:today.toISOString().slice(0,10),to:end};
}
async function refreshUsage() {
  if(!connected || switching || usagePolling)return;
  const range=usageRange();if(!range.from || !range.to){$('usage-state').textContent='開始日と終了日を選んでください。';return;}
  usagePolling=true;const sequence=usageSequence;
  try {
    const data=await api(`/api/usage?${new URLSearchParams(range)}`);
    if(sequence!==usageSequence)return;
    for(const [key,id] of [['input_tokens','usage-input'],['cached_input_tokens','usage-cached'],['output_tokens','usage-output'],['calls','usage-calls']]) $(id).textContent=data.time_ready?Number(data[key]).toLocaleString('ja-JP'):'—';
    $('usage-stt').textContent=data.time_ready?`${(data.stt_ms/1000).toFixed(1)} 秒`:'—';
    $('usage-state').textContent=!data.time_ready?'本体の時刻を同期しています。':`${range.from} 〜 ${range.to}${data.partial?'。指定期間の一部だけ記録されています。':''}${data.save_error?' 本体への記録に失敗しています。':''}`;
    $('usage-state').classList.toggle('error',!!data.save_error);
  } catch(error){$('usage-state').textContent=error.message;$('usage-state').classList.add('error');}
  finally{usagePolling=false;if(sequence!==usageSequence)refreshUsage();}
}
$('usage-period').addEventListener('change',()=>{
  usageSequence++;$('usage-dates').hidden=$('usage-period').value!=='custom';
  if($('usage-period').value==='custom' && !$('usage-to').value){const d=new Date(Date.now()+9*3600*1000).toISOString().slice(0,10);$('usage-from').value=d;$('usage-to').value=d;}
  refreshUsage();
});
$('usage-form').addEventListener('submit',event=>{event.preventDefault();usageSequence++;refreshUsage();});
async function restoreHistory() {
  historyLoading=true;const version=generation;
  try {
    const result=await api('/api/history');
    if(version!==generation)return;  // 接続し直した。次の接続でもう一度読む
    historyLoaded=true;
    if(chatting || $('conversation').querySelector('.chat-entry'))return;
    for(const entry of result.entries || []){addMessage('あなた',entry.question);addMessage('Stackchan',entry.answer);}
  } catch { historyLoaded=true; /* Older firmware can still use the control page. */ }
  finally{historyLoading=false;}
}
setInterval(()=>{
  if(document.hidden)return;
  if(!document.querySelector('[data-pane="settings-panel"]').hidden){refreshBehavior();refreshMemory();refreshSensors();}
  if(!document.querySelector('[data-pane="info"]').hidden){refreshInfo();refreshUsage();}
},5000);
const initialPane = [...document.querySelectorAll('[data-panel]')].find(button => `#${button.dataset.panel}` === location.hash);
if (initialPane) initialPane.click();
