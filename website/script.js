(() => {
  // Quick Start tab switching
  const tabs = document.querySelectorAll('.qs-tab');
  const panels = document.querySelectorAll('.qs-panel');

  tabs.forEach((tab) => {
    tab.addEventListener('click', () => {
      const target = tab.dataset.tab;
      tabs.forEach((t) => {
        t.classList.toggle('active', t === tab);
        t.setAttribute('aria-selected', t === tab ? 'true' : 'false');
      });
      panels.forEach((p) => {
        p.classList.toggle('active', p.id === `tab-${target}`);
      });
    });
  });

  // Live release metadata from GitHub (raw version.json -> releases/latest fallback)
  const versionBadge = document.getElementById('version-badge');
  const releaseNotes = document.getElementById('release-notes');
  const winBtn = document.getElementById('download-win');
  const androidBtn = document.getElementById('download-android');

  const manifestUrl =
    'https://raw.githubusercontent.com/ppdeekshith-droid/WinDroid-Remote/master/version.json';

  fetch(manifestUrl, { cache: 'no-store' })
    .then((res) => (res.ok ? res.json() : Promise.reject(res.status)))
    .then((data) => {
      if (data.version && versionBadge) {
        versionBadge.textContent = `Latest Release: v${data.version}`;
      }
      if (data.notes && releaseNotes) {
        releaseNotes.textContent = data.notes;
      }
      if (data.windows_url && winBtn) {
        winBtn.href = data.windows_url;
      }
      if (data.android_url && androidBtn) {
        androidBtn.href = data.android_url;
      }
    })
    .catch(() => {
      // Keep static fallback metadata when offline or before first release upload.
    });

  // Activate Google AdSense slot once a real ca-pub ID is configured
  const adIns = document.querySelector('.ad-slot');
  const adPlaceholder = document.querySelector('.ad-placeholder');
  if (adIns && adIns.dataset.adClient && !adIns.dataset.adClient.includes('XXXX')) {
    if (adPlaceholder) adPlaceholder.style.display = 'none';
    (window.adsbygoogle = window.adsbygoogle || []).push({});
  }
})();
