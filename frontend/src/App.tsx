import { NavLink, Route, Routes, useNavigate } from "react-router-dom";

import { isStaff, useAuth } from "./auth";
import { Qed, UserLink } from "./components";
import { AdminPage } from "./pages/Admin";
import { LoginPage, RegisterPage } from "./pages/Auth";
import { ContestPage } from "./pages/Contest";
import { ContestsPage } from "./pages/Contests";
import { HomePage } from "./pages/Home";
import { LeaderboardPage } from "./pages/Leaderboard";
import { NotFoundPage } from "./pages/NotFound";
import { ProblemPage } from "./pages/Problem";
import { ProblemsPage } from "./pages/Problems";
import { ProfilePage } from "./pages/Profile";
import { StandingsPage } from "./pages/Standings";
import { SubmissionPage } from "./pages/Submission";

function Header() {
  const { user, logout } = useAuth();
  const navigate = useNavigate();
  return (
    <header className="topbar">
      <NavLink to="/" className="brand" aria-label="halmos.gg home">
        <span className="tombstone" aria-hidden="true" />
        halmos
      </NavLink>
      <nav className="nav">
        <NavLink to="/problems">Problems</NavLink>
        <NavLink to="/contests">Contests</NavLink>
        <NavLink to="/leaderboard">Leaderboard</NavLink>
        {isStaff(user) && <NavLink to="/admin">Admin</NavLink>}
      </nav>
      <div className="account">
        {user ? (
          <>
            <UserLink handle={user.handle} rating={user.rating} />
            <button
              className="link"
              onClick={async () => {
                await logout();
                navigate("/");
              }}
            >
              Sign out
            </button>
          </>
        ) : (
          <>
            <NavLink to="/login">Sign in</NavLink>
            <NavLink to="/register" className="button small">
              Register
            </NavLink>
          </>
        )}
      </div>
    </header>
  );
}

export function App() {
  return (
    <>
      <Header />
      <main className="page">
        <Routes>
          <Route path="/" element={<HomePage />} />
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
          <Route path="/admin" element={<AdminPage />} />
          <Route path="*" element={<NotFoundPage />} />
        </Routes>
      </main>
      <footer className="footer muted">
        halmos.gg · a complete proof ends with <Qed />
      </footer>
    </>
  );
}
