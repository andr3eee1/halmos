import {
  ChartColumn,
  ClipboardCheck,
  FileText,
  Inbox,
  LayoutDashboard,
  ShieldAlert,
  Trophy,
  Users,
  type LucideIcon,
} from "lucide-react";
import { Navigate, NavLink, Outlet, useLocation } from "react-router-dom";
import { useEffect } from "react";

import type { AdminOverview } from "@/api";
import { isStaff, useAuth } from "@/auth";
import { useApi } from "@/components/common";
import { cn } from "@/lib/utils";

interface Item {
  to: string;
  label: string;
  icon: LucideIcon;
  count?: number;
  admin?: boolean;
  end?: boolean;
}

// The admin area: a section menu on the left (a scrolling row on phones)
// and the section on the right. Setters see authoring and review; admins
// also see moderation and users.
export function AdminLayout() {
  const { user, loading } = useAuth();
  const location = useLocation();
  const stats = useApi<{ overview: AdminOverview }>(
    isStaff(user) ? "/admin/overview" : null,
  );
  const reload = stats.reload;
  // Counts in the menu follow what happens on the other pages.
  useEffect(() => {
    reload();
  }, [location.pathname]);
  if (loading) {
    return null;
  }
  if (!isStaff(user)) {
    return <Navigate to="/" replace />;
  }
  const o = stats.data?.overview;
  const items: Item[] = [
    { to: "/admin", label: "Overview", icon: LayoutDashboard, end: true },
    { to: "/admin/problems", label: "Problems", icon: FileText },
    { to: "/admin/contests", label: "Contests", icon: Trophy },
    { to: "/admin/submissions", label: "Submissions", icon: Inbox },
    {
      to: "/admin/review",
      label: "Review",
      icon: ClipboardCheck,
      count: o?.review,
    },
    { to: "/admin/stats", label: "Judge statistics", icon: ChartColumn },
    {
      to: "/admin/plagiarism",
      label: "Plagiarism",
      icon: ShieldAlert,
      count: o?.flagged,
      admin: true,
    },
    { to: "/admin/users", label: "Users", icon: Users, admin: true },
  ];
  return (
    <div className="grid grid-cols-[minmax(0,1fr)] gap-6 lg:grid-cols-[13rem_minmax(0,1fr)] lg:gap-10">
      <aside className="min-w-0">
        <nav
          aria-label="Admin"
          className="-mx-4 flex gap-1 overflow-x-auto px-4 pb-1 lg:sticky lg:top-20 lg:mx-0 lg:flex-col lg:px-0"
        >
          <div className="text-muted-foreground mb-2 hidden px-3 text-xs font-medium tracking-wide uppercase lg:block">
            Admin
          </div>
          {items
            .filter((i) => !i.admin || user!.role === "admin")
            .map((i) => (
              <NavLink
                key={i.to}
                to={i.to}
                end={i.end}
                className={({ isActive }) =>
                  cn(
                    "flex shrink-0 items-center gap-2.5 rounded-md px-3 py-2 text-sm transition-colors",
                    isActive
                      ? "bg-muted text-foreground font-medium"
                      : "text-muted-foreground hover:text-foreground hover:bg-muted/50",
                  )
                }
              >
                <i.icon className="size-4" aria-hidden />
                {i.label}
                {!!i.count && (
                  <span className="bg-foreground text-background ml-auto rounded-full px-1.5 font-mono text-[11px] leading-5 tabular-nums">
                    {i.count}
                  </span>
                )}
              </NavLink>
            ))}
        </nav>
      </aside>
      <div className="flex min-w-0 flex-col gap-6">
        <Outlet />
      </div>
    </div>
  );
}
