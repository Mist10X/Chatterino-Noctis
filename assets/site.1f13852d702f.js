function bindCardTabs(tablist) {
  const tabs = [...tablist.querySelectorAll('[role="tab"]')];

  function select(tab) {
    for (const item of tabs) {
      const active = item === tab;
      item.setAttribute("aria-selected", String(active));
      item.tabIndex = active ? 0 : -1;
      document.getElementById(item.getAttribute("aria-controls")).hidden = !active;
    }
  }

  for (const tab of tabs) tab.addEventListener("click", () => select(tab));
  tablist.addEventListener("keydown", event => {
    const index = tabs.indexOf(event.target);
    if (index < 0) return;
    const next = {
      ArrowLeft: tabs[(index - 1 + tabs.length) % tabs.length],
      ArrowRight: tabs[(index + 1) % tabs.length],
      Home: tabs[0],
      End: tabs.at(-1),
    }[event.key];
    if (!next) return;
    event.preventDefault();
    select(next);
    next.focus();
  });
}

function badgeImage(badge) {
  const image = new Image(22, 22);
  image.src = badge.src;
  image.alt = badge.name;
  image.title = badge.name;
  image.loading = "lazy";
  return image;
}

function chooseCosmetic(list, button) {
  list.querySelector('[aria-pressed="true"]')?.setAttribute("aria-pressed", "false");
  button.setAttribute("aria-pressed", "true");
}

function resolvePaint(paint) {
  return paint.replace(/url\("([^"]+)"\)/g, (_, image) => `url("${new URL(image, document.baseURI).href}")`);
}

function showProfileInventory(card, data) {
  const featured = card.querySelector("[data-usercard-featured]");
  const twitchList = card.querySelector("[data-usercard-twitch]");
  const badgeList = card.querySelector("[data-usercard-badges]");
  const paintList = card.querySelector("[data-usercard-paints]");
  const name = card.querySelector("[data-usercard-name]");
  const chatBadges = card.querySelectorAll("[data-usercard-chat-badge]");
  const featuredBadges = data.featuredBadges.filter(Boolean);
  const featuredSources = new Set(featuredBadges.map(badge => badge.src));
  featured.append(...featuredBadges.map(badgeImage));
  twitchList.append(...data.twitchBadges.filter(badge => !featuredSources.has(badge.src)).map(badgeImage));

  for (const badge of data.sevenTvBadges) {
    const button = document.createElement("button");
    button.type = "button";
    button.className = "usercard-badge-choice";
    button.setAttribute("aria-pressed", String(Boolean(badge.active)));
    button.append(badgeImage(badge));
    button.addEventListener("click", () => {
      chooseCosmetic(badgeList, button);
      featured.lastElementChild.replaceWith(badgeImage(badge));
      for (const image of chatBadges) {
        image.src = badge.src;
        image.alt = badge.name;
      }
    });
    badgeList.append(button);
  }

  function showPaint(paint) {
    card.style.setProperty("--usercard-current-paint", paint);
    name.style.setProperty("--usercard-name-paint", paint);
  }

  name.classList.add("usercard-painted");
  showPaint(resolvePaint(data.activePaint));
  for (const paint of data.paints) {
    const button = document.createElement("button");
    button.type = "button";
    button.className = "usercard-paint-choice";
    button.setAttribute("aria-pressed", String(Boolean(paint.active)));
    const sample = document.createElement("span");
    sample.className = "usercard-painted";
    sample.textContent = name.textContent;
    sample.setAttribute("aria-hidden", "true");
    const preview = resolvePaint(paint.paint);
    sample.style.setProperty("--usercard-name-paint", preview);
    const label = document.createElement("span");
    label.textContent = paint.name;
    button.append(sample, label);
    button.addEventListener("click", () => {
      chooseCosmetic(paintList, button);
      showPaint(preview);
    });
    paintList.append(button);
  }
}

const profileCard = document.querySelector(".usercard");
if (profileCard) {
  for (const tablist of profileCard.querySelectorAll('[role="tablist"]')) bindCardTabs(tablist);
  showProfileInventory(profileCard, noctisUsercardData);

  const toggle = profileCard.querySelector(".usercard-toggle");
  const inventory = document.getElementById(toggle.getAttribute("aria-controls"));
  toggle.addEventListener("click", () => {
    inventory.hidden = !inventory.hidden;
    toggle.setAttribute("aria-expanded", String(!inventory.hidden));
  });

  const copy = profileCard.querySelector("[data-usercard-copy]");
  const status = profileCard.querySelector(".usercard-status");
  let clearStatus;
  copy.addEventListener("click", async () => {
    clearTimeout(clearStatus);
    const id = copy.dataset.usercardCopy;
    status.hidden = false;
    try {
      await navigator.clipboard.writeText(id);
      status.textContent = "ID скопирован";
      clearStatus = setTimeout(() => { status.hidden = true; }, 2500);
    } catch {
      status.textContent = `Twitch ID ${id}`;
    }
  });
}
