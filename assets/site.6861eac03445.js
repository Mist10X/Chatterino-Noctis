const switcher = document.querySelector(".switcher");
const example = document.querySelector("#cosmetic-example img");
const views = {
  paint: ["assets/paint.png", "Тестовая карточка пользователя с открытой коллекцией пейнтов 7TV"],
  badge: ["assets/badge.png", "Тестовая карточка пользователя с открытой коллекцией бейджей 7TV"],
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
