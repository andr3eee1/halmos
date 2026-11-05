// Light/dark theme. "system" follows prefers-color-scheme live; an explicit
// choice is saved per browser. public/theme-init.js applies the same rule
// before React loads.

import { useCallback, useEffect, useState } from "react";

export type ThemeChoice = "light" | "dark" | "system";

const KEY = "halmos-theme";
const media = () => window.matchMedia("(prefers-color-scheme: dark)");

function readChoice(): ThemeChoice {
  try {
    const v = localStorage.getItem(KEY);
    return v === "light" || v === "dark" ? v : "system";
  } catch {
    return "system";
  }
}

export function resolveTheme(
  choice: ThemeChoice,
  systemDark: boolean,
): "light" | "dark" {
  if (choice === "system") {
    return systemDark ? "dark" : "light";
  }
  return choice;
}

export function useTheme() {
  const [choice, setChoice] = useState<ThemeChoice>(readChoice);
  const [systemDark, setSystemDark] = useState(() => media().matches);

  useEffect(() => {
    const m = media();
    const onChange = (e: MediaQueryListEvent) => setSystemDark(e.matches);
    m.addEventListener("change", onChange);
    return () => m.removeEventListener("change", onChange);
  }, []);

  const resolved = resolveTheme(choice, systemDark);
  useEffect(() => {
    document.documentElement.classList.toggle("dark", resolved === "dark");
  }, [resolved]);

  const setTheme = useCallback((next: ThemeChoice) => {
    setChoice(next);
    try {
      if (next === "system") {
        localStorage.removeItem(KEY);
      } else {
        localStorage.setItem(KEY, next);
      }
    } catch {
      // Storage can be unavailable (private mode); the choice still applies
      // for this page view.
    }
  }, []);

  return { choice, resolved, setTheme };
}
