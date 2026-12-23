(() => {
  const downloadRoot = new URL("assets/downloads/", document.baseURI);
  const manifestUrl = new URL("latest.json", downloadRoot);
  const installers = document.querySelectorAll("a[data-release-installer]");
  const versions = document.querySelectorAll("[data-release-version]");
  const sizes = document.querySelectorAll("[data-release-size]");
  const statuses = document.querySelectorAll("[data-release-status]");
  const checksums = document.querySelectorAll("a[data-release-checksums]");

  function readRelease(release) {
    const version = release?.version;
    const expectedInstaller = `ChatterinoNoctis-Setup-${version}.exe`;
    const expectedChecksums = `SHA256SUMS-${version}.txt`;
    if (typeof version !== "string" || !/^\d{1,9}\.\d{1,9}\.\d{1,9}$/.test(version) ||
        release.installer !== expectedInstaller || release.checksums !== expectedChecksums ||
        !Number.isSafeInteger(release.size) || release.size < 1000000 || release.size > 100000000 ||
        typeof release.sha256 !== "string" || !/^[a-f\d]{64}$/i.test(release.sha256)) {
      throw new Error("Invalid mirrored release metadata");
    }
    return { version, installer: expectedInstaller, checksums: expectedChecksums, size: release.size };
  }

  async function loadRelease() {
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 4500);
    try {
      const response = await fetch(manifestUrl, {
        signal: controller.signal,
        credentials: "omit",
        cache: "no-cache",
        redirect: "error",
      });
      if (!response.ok) throw new Error("Mirror metadata request failed");
      const release = readRelease(await response.json());
      const megabytes = new Intl.NumberFormat("ru-RU", { maximumFractionDigits: 1 })
        .format(release.size / 1000000);
      const installerUrl = new URL(`${release.installer}?v=${encodeURIComponent(release.version)}`, downloadRoot);
      const checksumUrl = new URL(`${release.checksums}?v=${encodeURIComponent(release.version)}`, downloadRoot);
      for (const link of installers) {
        link.href = installerUrl.href;
        link.download = release.installer;
      }
      for (const node of versions) node.textContent = `Версия ${release.version}`;
      for (const node of sizes) node.textContent = `EXE · ${megabytes} МБ`;
      for (const node of statuses) node.textContent = "Установщик скачивается прямо с сайта Noctis.";
      for (const link of checksums) {
        link.href = checksumUrl.href;
        link.download = release.checksums;
        link.hidden = false;
      }
    } catch {
      // The HTML points to the last mirrored installer, so it remains usable offline.
    } finally {
      clearTimeout(timeout);
    }
  }

  if (installers.length) void loadRelease();
})();
