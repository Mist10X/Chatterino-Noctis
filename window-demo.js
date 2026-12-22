(() => {
  const video = document.querySelector('#noctis-window');
  const toggle = document.querySelector('#window-demo-toggle');
  if (!video || !toggle) return;

  const reducedMotion = window.matchMedia('(prefers-reduced-motion: reduce)');
  let playing = !reducedMotion.matches;
  let onScreen = !('IntersectionObserver' in window);
  let generation = 0;
  video.muted = true;

  function update() {
    const request = ++generation;
    toggle.textContent = playing ? 'Пауза' : 'Запустить демо';
    if (!playing || !onScreen || document.hidden) {
      video.pause();
      return;
    }
    if (!video.paused) return;
    video.play().catch(() => {
      if (request !== generation) return;
      playing = false;
      toggle.textContent = 'Запустить демо';
    });
  }

  toggle.hidden = false;
  toggle.addEventListener('click', () => {
    playing = !playing;
    update();
  });
  reducedMotion.addEventListener('change', event => {
    playing = !event.matches;
    update();
  });
  document.addEventListener('visibilitychange', update);
  if ('IntersectionObserver' in window) {
    new IntersectionObserver(([entry]) => {
      onScreen = entry.isIntersecting;
      update();
    }, { threshold: 0.1 }).observe(video);
  }
  update();
})();
