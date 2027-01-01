'use strict';
// 映像パネル: 本体の顔とカメラ映像を切り替える。共通の状態 (connected など) は app.js。
(() => {
  let videoSource = 'face', videoPaused = false, videoVersion = 0, videoUrl = null, videoRequest = null;
  function clearVideo(text) {
    $('video-image').hidden = true; $('video-placeholder').hidden = false; $('video-message').textContent = text; $('video-error').textContent = '';
  }
  // 今の画像を捨てる。取り寄せ中の画像が届いても、番号が変わっているので表示しない。
  function resetVideo(text) {
    videoVersion++; videoRequest?.abort(); clearVideo(text);
  }
  function selectVideo(source) {
    videoSource = source; videoVersion++; videoRequest?.abort();
    $('video-image').alt = videoSource === 'face' ? '本体の顔' : '本体のカメラ映像';
    for (const tab of document.querySelectorAll('[data-video]')) tab.setAttribute('aria-pressed', String(tab.dataset.video === videoSource));
    clearVideo(videoPaused ? '映像は停止中です' : '映像を切り替え中…');
    $('video-state').textContent = videoPaused ? '停止中' : '切替中';
  }
  for (const button of document.querySelectorAll('[data-video]')) button.addEventListener('click', () => selectVideo(button.dataset.video));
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
      try { response = await fetch(`/api/video/${videoSource}`, {signal: videoRequest.signal}); }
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
        const detail = error.name === 'AbortError' || error instanceof TypeError ? '映像に接続できません' : error.message;
        const text = detail.includes('本体')
          ? detail.replace(/^映像(?:を取得|に接続)できません。/, '').replace(/してください。$/, '。')
          : detail.replace(/。$/, '') + '。本体のWi-Fiを確認。';
        if ($('video-error').textContent !== text) {
          clearVideo('');
          $('video-state').textContent = '未受信';
          $('video-error').textContent = text;
        }
      }
    } finally { videoRequest = null; setTimeout(refreshVideo, 500); }
  }
  document.addEventListener('visibilitychange', () => { if (document.hidden) { videoVersion++; videoRequest?.abort(); } });

  panels.offline.push(() => { resetVideo('本体との接続を確認してください'); $('video-state').textContent = '未接続'; });
  panels.switching.push(() => resetVideo('接続先を切り替えています'));
  // カメラを導入していない本体では、顔の映像に戻す。
  panels.status.push(() => { if (!hasPlugin(plugin.camera) && videoSource === 'camera') selectVideo('face'); });
  refreshVideo();
})();
