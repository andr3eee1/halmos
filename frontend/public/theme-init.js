// Applies the saved theme (or the system preference) before the first paint,
// so dark-mode visitors never see a white flash. Loaded as a blocking script
// from index.html: an external file, because the CSP forbids inline scripts.
// Keep the storage key in sync with src/theme.ts.
(function () {
  var saved = null;
  try {
    saved = localStorage.getItem("halmos-theme");
  } catch (e) {
    saved = null;
  }
  var dark =
    saved === "dark" ||
    (saved !== "light" &&
      window.matchMedia("(prefers-color-scheme: dark)").matches);
  document.documentElement.classList.toggle("dark", dark);
})();
