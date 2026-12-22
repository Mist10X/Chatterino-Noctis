const switcher = document.querySelector(".switcher");
const example = document.querySelector("#cosmetic-example img");
const views = {
  paint: ["assets/mist1x_x-paints.png", "Карточка Mist1X_X с открытой коллекцией пейнтов 7TV"],
  badge: ["assets/mist1x_x-badges.png", "Карточка Mist1X_X с открытой коллекцией бейджей 7TV"],
};

if (switcher && example) {
  const buttons = [...switcher.querySelectorAll("button[data-view]")];
  for (const button of buttons) {
    button.addEventListener("click", () => {
      const selected = views[button.dataset.view];
      if (!selected) return;
      example.src = selected[0];
      example.alt = selected[1];
      for (const item of buttons) {
        const active = item === button;
        item.classList.toggle("selected", active);
        item.setAttribute("aria-pressed", String(active));
      }
    });
  }
  switcher.hidden = false;
}
