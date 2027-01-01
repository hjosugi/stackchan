'use strict';
// ランチャー: 本体の構成（プラグイン）の選択と、ファームウェア・PCアプリ・説明書の更新。
// 共通の api・stop・chain は app.js。
(() => {
  let packageBusy = false, packageStarting = false, packagePolling = false, packageSignature = '', restartJob = null;
  let pluginCatalog = [], pluginSelected = null, pluginSignature = '';
  const jobLabels = {
    'stackchan-voice': {build: 'PCでのビルド', install: '本体への書き込み'},
    'stackchan-control': {sync: 'PCの管理アプリの同期', restart: 'PCの管理アプリの再起動'},
    'stackchan-docs': {build: 'PCの説明書の更新'},
  };
  function renderPlugins(state, firmware, localOperator) {
    if (!state) return;
    pluginCatalog = state.catalog.filter(item => item.available !== false);
    if (pluginSelected === null) pluginSelected = new Set(state.selected);
    $('plugin-fields').disabled = packageBusy || packageStarting || !localOperator;
    $('write-help').textContent = localOperator ? '「USBで本体に書き込む」で選択を反映します。' : '書き込みはUSBをつないだ管理用PCで行います。';
    let summary = '本体の反映状況は未確認です。';
    if (Array.isArray(state.installed)) {
      const changes = pluginCatalog.filter(item => pluginSelected.has(item.id) !== state.installed.includes(item.id));
      const added = changes.filter(item => pluginSelected.has(item.id)).map(item => item.name);
      const removed = changes.filter(item => !pluginSelected.has(item.id)).map(item => item.name);
      if (changes.length) summary = (added.length ? '書き込みで追加する機能　' + added.join('、') + '。' : '') +
        (removed.length ? '書き込みで削除する機能　' + removed.join('、') + '。' : '');
      else if (firmware?.program_matches === false) summary = '機能は本体と一致。プログラムの変更は未反映です。';
      else if (firmware?.program_matches === true) summary = '選んだ機能とプログラムは本体に反映済みです。';
      else summary = '機能は本体と一致。プログラムの反映状況は未確認です。';
    }
    if ($('firmware-status').textContent !== summary) $('firmware-status').textContent = summary;
    const signature = JSON.stringify([state.installed, firmware?.program_matches, localOperator, [...pluginSelected]]);
    if (signature === pluginSignature) return;
    pluginSignature = signature; $('plugin-list').replaceChildren();
    for (const item of pluginCatalog) {
      const row = document.createElement('div'), label = document.createElement('label'), box = document.createElement('input');
      box.type = 'checkbox'; box.value = item.id; box.checked = pluginSelected.has(item.id);
      label.className = 'check-label'; label.append(box, document.createTextNode(item.name));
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
      box.addEventListener('change', () => {
        if (box.checked) {
          // 選んだ機能と、それが依存する機能を選ぶ。
          const add = id => {
            pluginSelected.add(id);
            for (const dependency of pluginCatalog.find(p => p.id === id).requires) add(dependency);
          };
          add(item.id);
        } else {
          pluginSelected.delete(item.id);
          // 依存する機能を選ばなくなった機能も外す。
          let removed;
          do {
            removed = false;
            for (const entry of pluginCatalog)
              if (pluginSelected.has(entry.id) && entry.requires.some(id => !pluginSelected.has(id))) {
                pluginSelected.delete(entry.id); removed = true;
              }
          } while (removed);
        }
        $('plugin-preset').value = 'custom'; renderPlugins(state, firmware, localOperator);
      });
      row.append(label, status, info); $('plugin-list').append(row);
    }
  }
  // 一覧が前回と同じなら、作り直さずに状態だけを更新する。
  function renderPackages(result) {
    const signature = JSON.stringify([result.packages, packageBusy, result.local_operator === true]);
    if (signature === packageSignature) return;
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
        button.className = 'secondary';
        button.textContent = action.label; button.disabled = packageBusy || !result.local_operator;
        button.addEventListener('click', () => runPackage(item.id, action.id)); actions.append(button);
      }
      section.append(title, description, version, actions);
      $(firmware ? 'firmware-package' : 'pc-packages').append(section);
    }
  }
  function showJob(job) {
    if (job?.state === 'restarting') restartJob = job.id;
    if (job?.state === 'done' && restartJob === job.id) { location.reload(); return; }
    const operation = jobLabels[job?.package]?.[job?.action] || '前回の処理';
    $('package-state').textContent = packageStarting ? '更新を準備しています…' : !job ? '' :
      job.state === 'restarting' ? '管理画面を再起動しています。接続が戻るまで待ってください。' :
      job.state === 'running' ? `${operation}を実行中です。` :
      job.state === 'done' ? `${operation}が完了しました。` : `${operation}に失敗しました。ログを確認してください。`;
    $('package-state').classList.toggle('error', job?.state === 'error');
    $('package-details').hidden = !job;
    $('package-log').textContent = job?.log || '処理を開始しています…';
  }
  async function refreshPackages() {
    if (packagePolling) return;
    packagePolling = true;
    try {
      const result = await api('/api/packages');
      packageBusy = packageStarting || ['running', 'restarting'].includes(result.job?.state);
      const localOperator = result.local_operator === true;
      renderPlugins(result.plugins, result.packages.find(item => item.id === 'stackchan-voice'), localOperator);
      renderPackages(result);
      showJob(result.job);
    } catch (error) {
      $('package-state').textContent = error.message; $('package-state').classList.add('error');
    } finally { packagePolling = false; }
  }
  async function runPackage(packageId, action) {
    if (packageBusy || packageStarting) return;
    packageStarting = true;
    const chosen = pluginSelected ? [...pluginSelected] : null;
    $('package-state').textContent = '更新を準備しています…'; $('package-state').classList.remove('error');
    $('plugin-fields').disabled = true;
    for (const button of $('package-list').querySelectorAll('button,input')) button.disabled = true;
    try {
      stop(); await chain;
      const job = await api('/api/packages', {package: packageId, action,
        ...(packageId === 'stackchan-voice' && chosen ? {plugins: chosen} : {})});
      if (packageId === 'stackchan-control' && action === 'restart') restartJob = job.id;
      packageStarting = false;
      packageSignature = ''; await refreshPackages();
    } catch (error) {
      packageStarting = false;
      packageSignature = ''; await refreshPackages();
      $('package-state').textContent = error.message; $('package-state').classList.add('error');
    }
  }
  $('plugin-preset').addEventListener('change', () => {
    const preset = $('plugin-preset').value;
    if (preset === 'custom') return;
    pluginSelected = new Set(pluginCatalog.filter(item => preset === 'face' ? item.id === 'motion'
      : item.id !== 'autonomy' && (preset === 'voice' || !['microphone', 'live_voice'].includes(item.id))).map(item => item.id));
    pluginSignature = ''; refreshPackages();
  });
  setInterval(() => {
    if (!document.hidden && (packageBusy || paneShown('launcher'))) refreshPackages();
  }, 3000);
  panels.shown.launcher = refreshPackages;
})();
