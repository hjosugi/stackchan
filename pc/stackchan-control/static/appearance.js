'use strict';
(() => {
  const key = 'stackchan.siteTextSize';
  let size = 'normal';
  try {
    const saved = localStorage.getItem(key);
    if (saved === 'small' || saved === 'large') size = saved;
  } catch { /* Storage can be unavailable in private browsing. */ }
  document.documentElement.dataset.textSize = size;
  document.addEventListener('DOMContentLoaded', () => {
    const select = document.getElementById('site-text-size');
    select.value = size;
    select.addEventListener('change', () => {
      document.documentElement.dataset.textSize = select.value;
      try { localStorage.setItem(key, select.value); }
      catch { /* The selected size still applies to this page. */ }
    });
  });
})();
