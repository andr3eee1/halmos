// Pages are split into chunks loaded on demand, and prefetched (code and
// data) as soon as a link is hovered, focused or touched, so following it
// shows the page at once.

import { lazy, type ComponentType } from "react";

import { prefetch } from "@/api";
import { pageData } from "@/paths";

const chunks = {
  auth: () => import("@/pages/Auth"),
  contest: () => import("@/pages/Contest"),
  contests: () => import("@/pages/Contests"),
  home: () => import("@/pages/Home"),
  landing: () => import("@/pages/Landing"),
  leaderboard: () => import("@/pages/Leaderboard"),
  phone: () => import("@/pages/Phone"),
  problem: () => import("@/pages/Problem"),
  problems: () => import("@/pages/Problems"),
  profile: () => import("@/pages/Profile"),
  standings: () => import("@/pages/Standings"),
  submission: () => import("@/pages/Submission"),
  admin: () => import("@/pages/admin"),
};

// One named export of a chunk as a lazy component.
function page<M, K extends keyof M>(
  load: () => Promise<M>,
  name: K,
): M[K] extends ComponentType<infer P> ? ComponentType<P> : never {
  return lazy(() =>
    load().then((m) => ({ default: m[name] as ComponentType<any> })),
  ) as never;
}

export const LoginPage = page(chunks.auth, "LoginPage");
export const RegisterPage = page(chunks.auth, "RegisterPage");
export const ContestPage = page(chunks.contest, "ContestPage");
export const ContestsPage = page(chunks.contests, "ContestsPage");
export const HomePage = page(chunks.home, "HomePage");
export const LandingPage = page(chunks.landing, "LandingPage");
export const LeaderboardPage = page(chunks.leaderboard, "LeaderboardPage");
export const PhonePage = page(chunks.phone, "PhonePage");
export const ProblemPage = page(chunks.problem, "ProblemPage");
export const ProblemsPage = page(chunks.problems, "ProblemsPage");
export const ProfilePage = page(chunks.profile, "ProfilePage");
export const StandingsPage = page(chunks.standings, "StandingsPage");
export const SubmissionPage = page(chunks.submission, "SubmissionPage");
export const AdminLayout = page(chunks.admin, "AdminLayout");
export const ContestEditPage = page(chunks.admin, "ContestEditPage");
export const AdminContestsPage = page(chunks.admin, "AdminContestsPage");
export const AdminOverviewPage = page(chunks.admin, "AdminOverviewPage");
export const JudgeStatsPage = page(chunks.admin, "JudgeStatsPage");
export const PlagiarismPage = page(chunks.admin, "PlagiarismPage");
export const ProblemEditPage = page(chunks.admin, "ProblemEditPage");
export const AdminProblemsPage = page(chunks.admin, "AdminProblemsPage");
export const ReviewDetailPage = page(chunks.admin, "ReviewDetailPage");
export const ReviewQueuePage = page(chunks.admin, "ReviewQueuePage");
export const AdminSubmissionsPage = page(chunks.admin, "AdminSubmissionsPage");
export const AdminUsersPage = page(chunks.admin, "AdminUsersPage");

// The chunk of a URL's page.
function chunkFor(path: string): (() => Promise<unknown>) | null {
  const seg = path.split("/")[1] ?? "";
  switch (seg) {
    case "":
      return () => Promise.all([chunks.home(), chunks.landing()]);
    case "login":
    case "register":
      return chunks.auth;
    case "problems":
      return path.split("/").length > 2 ? chunks.problem : chunks.problems;
    case "contests":
      if (path.endsWith("/standings")) {
        return chunks.standings;
      }
      return path.split("/").length > 2 ? chunks.contest : chunks.contests;
    case "leaderboard":
      return chunks.leaderboard;
    case "users":
      return chunks.profile;
    case "submissions":
      return chunks.submission;
    case "admin":
      return chunks.admin;
  }
  return null;
}

const seen = new Set<string>();

// preloadLink fetches a link's page chunk and its first data.
export function preloadLink(href: string): void {
  const url = new URL(href, window.location.href);
  if (url.origin !== window.location.origin || seen.has(url.href)) {
    return;
  }
  seen.add(url.href);
  chunkFor(url.pathname)?.().catch(() => {});
  if (!url.pathname.startsWith("/admin")) {
    pageData(url).forEach(prefetch);
  }
  // Data goes stale: the same link may prefetch again in a minute.
  window.setTimeout(() => seen.delete(url.href), 60_000);
}

// watchLinks prefetches on the first sign of intent to follow a link, and
// loads the main public chunks once the browser is idle.
export function watchLinks(): void {
  const intent = (e: Event) => {
    const a = (e.target as Element | null)?.closest?.("a[href]");
    if (a instanceof HTMLAnchorElement && a.target !== "_blank") {
      preloadLink(a.href);
    }
  };
  document.addEventListener("pointerover", intent, { passive: true });
  document.addEventListener("focusin", intent, { passive: true });
  document.addEventListener("touchstart", intent, { passive: true });
  const idle =
    window.requestIdleCallback ??
    ((f: () => void) => window.setTimeout(f, 1500));
  idle(() => {
    for (const load of [
      chunks.problems,
      chunks.problem,
      chunks.contests,
      chunks.contest,
      chunks.leaderboard,
      chunks.submission,
    ]) {
      load().catch(() => {});
    }
  });
}
