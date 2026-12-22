(() => {
  const project = "Mist10X/Chatterino-Noctis";
  const releasePage = `https://github.com/${project}/releases/latest`;
  const api = `https://api.github.com/repos/${project}/releases/latest`;
  const installers = document.querySelectorAll("a[data-release-installer]");
  const versions = document.querySelectorAll("[data-release-version]");
  const sizes = document.querySelectorAll("[data-release-size]");
  const statuses = document.querySelectorAll("[data-release-status]");
  const checksums = document.querySelectorAll("a[data-release-checksums]");

  function getDownload(release, tag, name) {
    const url = `https://github.com/${project}/releases/download/${tag}/${name}`;
    const asset = release.assets.find(entry => entry?.name === name);
    if (asset?.browser_download_url !== url || asset.state !== "uploaded" ||
        !Number.isSafeInteger(asset.size) || asset.size <= 0) {
      return null;
    }
    return { url, size: asset.size };
  }

  function readRelease(release) {
    const tag = release?.tag_name;
    if (typeof tag !== "string" || !/^v\d{1,9}\.\d{1,9}\.\d{1,9}$/.test(tag) ||
        release.draft !== false || release.prerelease !== false ||
        release.html_url !== `https://github.com/${project}/releases/tag/${tag}` ||
        !Array.isArray(release.assets)) {
      throw new Error("Missing or unexpected release metadata");
    }
    const version = tag.slice(1);
    const installer = getDownload(release, tag, `ChatterinoNoctis-Setup-${version}.exe`);
    if (!installer) throw new Error("Missing Windows installer");
    return { version, installer, checksum: getDownload(release, tag, "SHA256SUMS.txt") };
  }

  async function loadRelease() {
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 4500);
    try {
      const response = await fetch(api, {
        signal: controller.signal,
        credentials: "omit",
        referrerPolicy: "no-referrer",
        redirect: "error",
        headers: { Accept: "application/vnd.github+json" },
      });
      if (!response.ok) throw new Error("Release request failed");
      const { version, installer, checksum } = readRelease(await response.json());
      const megabytes = new Intl.NumberFormat("ru-RU", { maximumFractionDigits: 1 })
        .format(installer.size / 1000000);
      for (const link of installers) link.href = installer.url;
      for (const node of versions) node.textContent = `Версия ${version}`;
      for (const node of sizes) node.textContent = `EXE · ${megabytes} МБ`;
      for (const node of statuses) node.textContent = "Установщик последнего релиза на GitHub.";
      if (checksum) {
        for (const link of checksums) {
          link.href = checksum.url;
          link.hidden = false;
        }
      }
    } catch {
      for (const link of installers) link.href = releasePage;
      for (const node of versions) node.textContent = "Последний релиз на GitHub";
      for (const node of statuses) {
        node.textContent = "Не удалось загрузить номер версии. Установщик есть на странице релиза GitHub.";
      }
    } finally {
      clearTimeout(timeout);
    }
  }

  if (installers.length) void loadRelease();
})();
