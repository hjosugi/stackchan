'use strict';
(() => {
  const settings = document.querySelector('[data-pane="settings-panel"]');
  let busy = false, named = false, lastList = '';
  async function refreshName() {
    if (named || document.activeElement === $('assistant-name')) return;
    try {
      const data = await api('/api/assistant');
      if (!named && document.activeElement !== $('assistant-name')) {
        $('assistant-name').value = data.name;
        named = true;
      }
    } catch (error) { $('assistant-state').textContent = error.message; }
  }
  $('assistant-form').addEventListener('submit', async event => {
    event.preventDefault();
    try {
      const name = $('assistant-name').value.trim();
      let result = await api('/api/assistant', {name});
      for (let i = 0; i < 20 && result.save_state === 'pending'; i++) {
        await new Promise(resolve => setTimeout(resolve, 500));
        result = await api('/api/assistant');
      }
      if (result.save_state !== 'saved' || result.name !== name) throw Error('保存を確認できません。もう一度お試しください。');
      $('assistant-state').textContent = '呼び名を本体に保存しました。';
      named = true;
    } catch (error) { $('assistant-state').textContent = error.message; }
  });
  function render(data) {
    $('people-local').hidden = !data.local;
    if (!data.local) {
      $('people-help').textContent = '登録・削除は管理用PCで行います。';
      return;
    }
    $('people-enabled').checked = data.enabled;
    $('people-enabled').disabled = !data.names.length;
    const signature = JSON.stringify(data.names);
    if (signature !== lastList) {
      lastList = signature;
      $('people-list').replaceChildren();
      for (const name of data.names) {
        const item = document.createElement('li'), button = document.createElement('button');
        item.append(document.createTextNode(name + '　'));
        button.className = 'pure-button'; button.type = 'button'; button.textContent = '登録を削除';
        button.setAttribute('aria-label', name + 'の登録を削除');
        button.onclick = () => { if (confirm(name + 'の顔と呼び名の登録を削除しますか？')) change('delete', name); };
        item.append(button); $('people-list').append(item);
      }
    }
    $('people-state').textContent = data.error_message || (data.current ? '話し相手：' + data.current + 'さん' :
      data.enabled ? '登録した人の顔を待っています。' : '照合は停止中。');
  }
  let feedbackUntil = 0, loading = false;
  async function change(action, value) {
    if (busy) return;
    busy = true;
    try {
      render(await api('/api/people', {action, value}));
      if (action === 'enroll') $('person-name').value = '';
    } catch (error) {
      $('people-state').textContent = error.message;
      feedbackUntil = Date.now() + 6000;
    } finally { busy = false; }
  }
  $('person-form').onsubmit = event => { event.preventDefault(); change('enroll', $('person-name').value); };
  $('people-enabled').onchange = () => change('enable', $('people-enabled').checked);
  async function refresh() {
    if (document.hidden || settings.hidden || busy || loading || Date.now() < feedbackUntil) return;
    loading = true;
    try {
      await refreshName();
      const data = await api('/api/people');
      if (!busy) render(data);
    } catch (error) { $('people-state').textContent = error.message; }
    finally { loading = false; }
  }
  document.querySelector('[data-panel="settings-panel"]').addEventListener('click', refresh);
  setInterval(refresh, 1800);
  refresh();
})();
