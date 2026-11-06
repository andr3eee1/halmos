import { Moon, Sun } from "lucide-react";
import type { ReactNode } from "react";
import { Link, NavLink, Route, Routes, useNavigate } from "react-router-dom";

import { isStaff, useAuth } from "@/auth";
import { Qed, UserLink } from "@/components/common";
import { Button } from "@/components/ui/button";
import { cn } from "@/lib/utils";
import { useTheme } from "@/theme";
import { AdminLayout } from "@/pages/admin/AdminLayout";
import { ContestEditPage } from "@/pages/admin/ContestEdit";
import { AdminContestsPage } from "@/pages/admin/Contests";
import { AdminOverviewPage } from "@/pages/admin/Overview";
import { PlagiarismPage } from "@/pages/admin/Plagiarism";
import { ProblemEditPage } from "@/pages/admin/ProblemEdit";
import { AdminProblemsPage } from "@/pages/admin/Problems";
import { ReviewDetailPage, ReviewQueuePage } from "@/pages/admin/Review";
import { AdminSubmissionsPage } from "@/pages/admin/Submissions";
import { AdminUsersPage } from "@/pages/admin/Users";
import { LoginPage, RegisterPage } from "@/pages/Auth";
import { ContestPage } from "@/pages/Contest";
import { ContestsPage } from "@/pages/Contests";
import { HomePage } from "@/pages/Home";
import { LandingPage } from "@/pages/Landing";
import { LeaderboardPage } from "@/pages/Leaderboard";
import { NotFoundPage } from "@/pages/NotFound";
import { ProblemPage } from "@/pages/Problem";
import { ProblemsPage } from "@/pages/Problems";
import { ProfilePage } from "@/pages/Profile";
import { StandingsPage } from "@/pages/Standings";
import { SubmissionPage } from "@/pages/Submission";

const navClass = ({ isActive }: { isActive: boolean }) =>
  cn(
    "text-sm transition-colors hover:text-foreground",
    isActive ? "text-foreground" : "text-muted-foreground",
  );

// ThemeToggle flips between light and dark; until clicked, the page follows
// the system preference.
function ThemeToggle() {
  const { resolved, setTheme } = useTheme();
  const next = resolved === "dark" ? "light" : "dark";
  return (
    <Button
      variant="ghost"
      size="icon-sm"
      aria-label={`Switch to ${next} theme`}
      title={`Switch to ${next} theme`}
      onClick={() => setTheme(next)}
    >
      {resolved === "dark" ? <Sun /> : <Moon />}
    </Button>
  );
}

function Header() {
  const { user, logout } = useAuth();
  const navigate = useNavigate();
  return (
    <header className="bg-background/95 sticky top-0 z-20 border-b backdrop-blur-sm">
      <div className="mx-auto flex max-w-6xl flex-wrap items-center gap-x-8 px-4 sm:h-14 sm:flex-nowrap sm:px-6">
        <NavLink
          to="/"
          className="flex items-center gap-2 text-[15px] font-semibold tracking-tight"
          aria-label="halmos.gg home"
        >
          <span className="bg-foreground inline-block size-3" aria-hidden />
          halmos
        </NavLink>
        <nav className="order-last flex w-full items-center gap-6 overflow-x-auto border-t py-2.5 sm:order-none sm:w-auto sm:border-0 sm:py-0">
          <NavLink to="/problems" className={navClass}>
            Problems
          </NavLink>
          <NavLink to="/contests" className={navClass}>
            Contests
          </NavLink>
          <NavLink to="/leaderboard" className={navClass}>
            Leaderboard
          </NavLink>
          {isStaff(user) && (
            <NavLink to="/admin" className={navClass}>
              Admin
            </NavLink>
          )}
        </nav>
        <div className="account ml-auto flex h-14 items-center gap-2 text-sm sm:gap-3">
          <ThemeToggle />
          {user ? (
            <>
              <UserLink handle={user.handle} rating={user.rating} />
              <Button
                variant="ghost"
                size="sm"
                onClick={async () => {
                  await logout();
                  navigate("/");
                }}
              >
                Sign out
              </Button>
            </>
          ) : (
            <>
              <NavLink to="/login" className={navClass}>
                Sign in
              </NavLink>
              <Button asChild size="sm">
                <NavLink to="/register">Register</NavLink>
              </Button>
            </>
          )}
        </div>
      </div>
    </header>
  );
}

// IndexPage shows the landing page to visitors and the home page to members.
// Nothing renders until the session is known, so members never see the
// landing page flash.
function IndexPage() {
  const { user, loading } = useAuth();
  if (loading) {
    return null;
  }
  return user ? <HomePage user={user} /> : <LandingPage />;
}

function FooterLink({ to, children }: { to: string; children: ReactNode }) {
  return (
    <Link to={to} className="hover:text-foreground transition-colors">
      {children}
    </Link>
  );
}

function Footer() {
  const { user } = useAuth();
  return (
    <footer className="text-muted-foreground border-t text-sm">
      <div className="mx-auto flex max-w-6xl flex-col gap-6 px-6 py-10 sm:flex-row sm:items-start sm:justify-between">
        <div>
          <div className="text-foreground flex items-center gap-2 font-semibold tracking-tight">
            <span className="bg-foreground inline-block size-3" aria-hidden />
            halmos
          </div>
          <p className="mt-2 text-xs">
            Competitive mathematics. A complete proof ends with <Qed />
          </p>
        </div>
        <nav
          aria-label="Footer"
          className="grid grid-cols-2 gap-x-12 gap-y-2 sm:grid-cols-3"
        >
          <FooterLink to="/problems">Problems</FooterLink>
          <FooterLink to="/contests">Contests</FooterLink>
          <FooterLink to="/leaderboard">Leaderboard</FooterLink>
          {user ? (
            <FooterLink to={`/users/${user.handle}`}>Your profile</FooterLink>
          ) : (
            <>
              <FooterLink to="/register">Register</FooterLink>
              <FooterLink to="/login">Sign in</FooterLink>
            </>
          )}
        </nav>
      </div>
    </footer>
  );
}

export function App() {
  return (
    <>
      <Header />
      <main className="mx-auto flex w-full max-w-6xl flex-1 flex-col gap-6 px-6 py-8">
        <Routes>
          <Route path="/" element={<IndexPage />} />
          <Route path="/login" element={<LoginPage />} />
          <Route path="/register" element={<RegisterPage />} />
          <Route path="/problems" element={<ProblemsPage />} />
          <Route path="/problems/:slug" element={<ProblemPage />} />
          <Route path="/contests" element={<ContestsPage />} />
          <Route path="/contests/:slug" element={<ContestPage />} />
          <Route path="/contests/:slug/standings" element={<StandingsPage />} />
          <Route path="/leaderboard" element={<LeaderboardPage />} />
          <Route path="/users/:handle" element={<ProfilePage />} />
          <Route path="/submissions/:id" element={<SubmissionPage />} />
          <Route path="/admin" element={<AdminLayout />}>
            <Route index element={<AdminOverviewPage />} />
            <Route path="problems" element={<AdminProblemsPage />} />
            <Route path="problems/new" element={<ProblemEditPage />} />
            <Route path="problems/:slug" element={<ProblemEditPage />} />
            <Route path="contests" element={<AdminContestsPage />} />
            <Route path="contests/new" element={<ContestEditPage />} />
            <Route path="contests/:slug" element={<ContestEditPage />} />
            <Route path="submissions" element={<AdminSubmissionsPage />} />
            <Route path="review" element={<ReviewQueuePage />} />
            <Route path="review/:id" element={<ReviewDetailPage />} />
            <Route path="plagiarism" element={<PlagiarismPage />} />
            <Route path="users" element={<AdminUsersPage />} />
          </Route>
          <Route path="*" element={<NotFoundPage />} />
        </Routes>
      </main>
      <Footer />
    </>
  );
}
