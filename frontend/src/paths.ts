// API paths of the pages' data, shared by the pages (useApi) and the link
// prefetcher (routes.tsx), so both ask for exactly the same thing and a
// prefetched response is the one the page finds in the cache.

export const LEADERBOARD_PAGE = 50;

export const apiPath = {
  problems: (tag = "") =>
    `/problems?limit=100${tag ? `&tag=${encodeURIComponent(tag)}` : ""}`,
  problem: (slug: string) => `/problems/${slug}`,
  contests: () => "/contests",
  contest: (slug: string) => `/contests/${slug}`,
  standings: (slug: string, live = false) =>
    `/contests/${slug}/standings${live ? "?view=live" : ""}`,
  leaderboard: (page = 0) =>
    `/leaderboard?limit=${LEADERBOARD_PAGE}&offset=${page * LEADERBOARD_PAGE}`,
  topRated: () => "/leaderboard?limit=10",
  user: (handle: string) => `/users/${handle}`,
  submission: (id: string) => `/submissions/${id}`,
};

// The data a public page loads first, by its URL.
export function pageData(url: URL): string[] {
  const p = url.pathname.replace(/\/+$/, "") || "/";
  const seg = p.split("/").slice(1).map(decodeURIComponent);
  const q = url.searchParams;
  if (p === "/") {
    return [apiPath.contests(), apiPath.topRated()];
  }
  switch (seg[0]) {
    case "problems":
      if (seg.length === 1) {
        return [apiPath.problems(q.get("tag") ?? "")];
      }
      return [
        apiPath.problem(seg[1]),
        ...(q.get("contest") ? [apiPath.contest(q.get("contest")!)] : []),
      ];
    case "contests":
      if (seg.length === 1) {
        return [apiPath.contests()];
      }
      return seg[2] === "standings"
        ? [apiPath.contest(seg[1]), apiPath.standings(seg[1])]
        : [apiPath.contest(seg[1])];
    case "leaderboard":
      return [
        apiPath.leaderboard(Math.max(0, Number(q.get("page") ?? 0) || 0)),
      ];
    case "users":
      return seg[1] ? [apiPath.user(seg[1])] : [];
    case "submissions":
      return seg[1] ? [apiPath.submission(seg[1])] : [];
  }
  return [];
}
