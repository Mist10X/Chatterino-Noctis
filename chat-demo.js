(() => {
  const demo = document.querySelector('#demo');
  if (!demo) return;

  const feed = demo.querySelector('#demo-feed');
  const list = feed.querySelector('.demo-messages');
  const pause = demo.querySelector('#demo-pause');
  const highlights = demo.querySelector('#demo-highlights');
  const tabs = [...demo.querySelectorAll('[data-demo-channel]')];
  const motion = window.matchMedia('(prefers-reduced-motion: reduce)');
  const people = {
    liska: { login: 'noctis_liska', color: 'mint' },
    kotik: { login: 'retro_kotik', color: 'violet', badge: 'VIP' },
    pixel: { login: 'pixel_baton', color: 'sky' },
    grom: { login: 'grom_na_lune', color: 'peach' },
    mira: { login: 'mira_sunset', color: 'rose', badge: 'Мод' },
    limon: { login: 'limonovyi', color: 'lime' },
    sever: { login: 'север', color: 'violet' },
    yuki: { login: 'YukiTost', color: 'sky' },
    radio: { login: 'radio_kometa', color: 'peach' },
  };

  const channels = {
    stream: {
      label: 'Игровой стрим',
      interval: [1100, 1750],
      messages: [
        ['liska', 'я отошла на минуту, а тут уже финал?'],
        ['kotik', 'он сказал последняя катка полчаса назад'],
        ['pixel', 'верим 🙏'],
        ['grom', 'КУДА ОН ПОЛЕТЕЛ'],
        ['mira', '@север ты это видел?'],
        ['pixel', 'записывайте клип'],
        ['liska', 'вот это красиво 😭'],
        ['sever', 'я видел только как он исчез за картой'],
        ['limon', 'это фича'],
        ['yuki', 'у босса же хп было на один тычок'],
        ['kotik', 'щас без урона будет (нет)'],
        ['grom', 'ОПА'],
        ['liska', 'верните камеру, я не досмотрела'],
        ['mira', 'минуточку чат, щас перерыв'],
        ['radio', 'подарил 5 подписок сообществу', 'event'],
        ['sever', 'спасибо за подарки 🫶'],
        ['pixel', 'я пришёл за билдом, а остался ради этого'],
        ['grom', 'дайте ему ещё одну попытку'],
        ['yuki', '@север а какой это уровень?'],
        ['liska', 'в чате все уже прошли а на стриме квест ищем'],
        ['limon', 'простой квест на пять минут, говорили они'],
        ['mira', 'без спойлеров плз'],
        ['kotik', 'он не видел, что там рычаг?'],
        ['pixel', 'погодите погодите я выйду на полный экран'],
        ['grom', 'ЕСТЬ'],
        ['liska', 'гг наконец-то'],
        ['radio', 'следующая катка точно последняя'],
        ['sever', 'ну да, мы в это уже верили'],
      ],
    },
    talk: {
      label: 'Вечерний чат',
      interval: [1750, 2600],
      messages: [
        ['yuki', 'всем вечер, я что пропустил?'],
        ['radio', 'пока выбираем что смотреть'],
        ['mira', 'чат, музыку сейчас слышно?'],
        ['sever', 'да норм'],
        ['liska', 'кто за зелёный чай 🍵'],
        ['kotik', 'я за то чтобы наконец поесть'],
        ['grom', '@север ты тот клип нашёл?'],
        ['sever', 'да, он сверху закреплён'],
        ['pixel', 'у меня звук был на нуле, зря паниковал'],
        ['liska', 'почему эта история с каждым пересказом смешнее'],
        ['radio', 'я слушаю как подкаст пока посуду мою'],
        ['mira', 'щас опрос сделаем'],
        ['limon', 'голосую за третий если он будет'],
        ['mira', 'запустила опрос «Что смотрим?»', 'event'],
        ['kotik', 'ну всё, я уже проголосовал и передумал'],
        ['grom', 'а завтра стрим будет?'],
        ['yuki', 'я только зашёл и уже хочу пересмотреть начало'],
        ['liska', '@север чайник включил? через минуту начнётся'],
        ['pixel', 'вот этот момент надо было клипать'],
        ['radio', 'эх чат, мне завтра вставать рано'],
        ['mira', 'спокойной всем, кто уходит 💜'],
      ],
    },
  };

  const visibleRows = 10;
  const timeFormatter = new Intl.DateTimeFormat('ru', { hour: '2-digit', minute: '2-digit' });
  let channel = channels.stream;
  let index = 0;
  let paused = motion.matches;
  let highlightsOn = true;
  let onScreen = !('IntersectionObserver' in window);
  let timer;

  function makeLine([speaker, message, mode], at = Date.now()) {
    const person = people[speaker];
    const line = document.createElement('li');
    const time = document.createElement('time');
    const content = document.createElement('span');
    const nickname = document.createElement('b');

    line.className = 'chat-line';
    const clock = timeFormatter.format(at);
    time.dateTime = clock;
    time.textContent = clock;
    nickname.className = `chat-nick ${person.color}`;
    nickname.textContent = person.login;

    if (mode === 'event') {
      line.classList.add('is-event');
      const eventLabel = document.createElement('span');
      eventLabel.className = 'event-symbol';
      eventLabel.setAttribute('aria-hidden', 'true');
      eventLabel.textContent = '✦';
      content.append(eventLabel, nickname, ' ', message);
    } else {
      if (person.badge) {
        const badge = document.createElement('span');
        badge.className = person.badge === 'VIP' ? 'chat-badge vip' : 'chat-badge mod';
        badge.textContent = person.badge;
        content.append(badge);
      }
      content.append(nickname, ': ');
      for (const part of message.split(/(@север)/u)) {
        if (part === '@север') {
          const mention = document.createElement('span');
          mention.className = 'chat-mention';
          mention.textContent = part;
          content.append(mention);
          line.classList.add('is-mention');
        } else {
          content.append(part);
        }
      }
    }

    line.append(time, content);
    return line;
  }

  function nextLine(at) {
    const line = makeLine(channel.messages[index], at);
    index = (index + 1) % channel.messages.length;
    return line;
  }

  function addLine() {
    const animate = !motion.matches && typeof list.animate === 'function';
    const previous = animate
      ? new Map([...list.children].map(line => [line, line.getBoundingClientRect().top]))
      : new Map();
    const incoming = nextLine();
    list.append(incoming);
    while (list.children.length > visibleRows) list.firstElementChild.remove();
    if (!animate) return;
    const moves = [...list.children].map(line => [
      line,
      (previous.get(line) ?? line.getBoundingClientRect().top + 8) - line.getBoundingClientRect().top,
    ]);
    for (const [line, delta] of moves) {
      if (!delta) continue;
      line.animate([
        { transform: `translateY(${delta}px)`, opacity: line === incoming ? 0 : 1 },
        { transform: 'translateY(0)', opacity: 1 },
      ], { duration: 230, easing: 'cubic-bezier(.15,.55,.3,1)' });
    }
  }

  function schedule() {
    window.clearTimeout(timer);
    if (paused || !onScreen || document.hidden) return;
    const [min, max] = channel.interval;
    timer = window.setTimeout(() => {
      addLine();
      schedule();
    }, min + Math.random() * (max - min));
  }

  function showChannel(key) {
    if (!(key in channels)) return;
    channel = channels[key];
    index = 0;
    const seed = document.createDocumentFragment();
    const now = Date.now();
    for (let position = 0; position < visibleRows; position += 1) {
      seed.append(nextLine(now - (visibleRows - position) * 6600));
    }
    list.replaceChildren(seed);
    list.setAttribute('aria-label', `Пример сообщений · ${channel.label}`);
    for (const tab of tabs) {
      tab.setAttribute('aria-pressed', String(tab.dataset.demoChannel === key));
    }
    schedule();
  }

  function updatePause() {
    pause.dataset.paused = String(paused);
    pause.querySelector('[data-pause-label]').textContent = paused ? 'Продолжить' : 'Пауза';
    schedule();
  }

  for (const tab of tabs) {
    tab.addEventListener('click', () => {
      if (tab.getAttribute('aria-pressed') !== 'true') showChannel(tab.dataset.demoChannel);
    });
  }
  pause.addEventListener('click', () => {
    paused = !paused;
    updatePause();
  });
  highlights.addEventListener('click', () => {
    highlightsOn = !highlightsOn;
    feed.dataset.highlights = highlightsOn ? 'on' : 'off';
    highlights.setAttribute('aria-pressed', String(highlightsOn));
  });
  motion.addEventListener('change', () => {
    paused = motion.matches;
    updatePause();
  });
  document.addEventListener('visibilitychange', schedule);
  if ('IntersectionObserver' in window) {
    const observer = new IntersectionObserver(([entry]) => {
      onScreen = entry.isIntersecting;
      schedule();
    }, { threshold: 0.1 });
    observer.observe(feed);
  }
  for (const control of demo.querySelectorAll('[data-demo-controls]')) control.hidden = false;
  showChannel('stream');
  updatePause();
})();
