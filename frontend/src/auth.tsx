import {
  createContext,
  useCallback,
  useContext,
  useEffect,
  useMemo,
  useState,
  type ReactNode,
} from "react";

import { api, clearCache, type User } from "./api";
import { events } from "./events";

interface AuthState {
  user: User | null;
  loading: boolean;
  login: (login: string, password: string) => Promise<void>;
  register: (handle: string, email: string, password: string) => Promise<void>;
  logout: () => Promise<void>;
}

const AuthContext = createContext<AuthState | null>(null);

// Who is signed in is asked as soon as the app loads, in parallel with
// React starting up, not after the first render.
// A request cut short by a reload or navigation fails with a TypeError;
// that is not an error worth reporting.
const firstMe = api.get<{ user: User | null }>("/me").catch((e) => {
  if (!(e instanceof TypeError)) {
    console.error(e);
  }
  return { user: null };
});

export function AuthProvider({ children }: { children: ReactNode }) {
  const [user, setUser] = useState<User | null>(null);
  const [loading, setLoading] = useState(true);

  useEffect(() => {
    firstMe.then((r) => setUser(r.user)).finally(() => setLoading(false));
  }, []);

  // The WebSocket identifies the viewer by cookie at connect time, so it is
  // reopened whenever the session changes.
  const signedIn = useCallback((u: User | null) => {
    clearCache(); // cached answers belong to the previous session
    setUser(u);
    events.reconnect();
  }, []);

  const login = useCallback(
    async (login: string, password: string) => {
      const r = await api.post<{ user: User }>("/auth/login", {
        login,
        password,
      });
      signedIn(r.user);
    },
    [signedIn],
  );

  const register = useCallback(
    async (handle: string, email: string, password: string) => {
      const r = await api.post<{ user: User }>("/auth/register", {
        handle,
        email,
        password,
      });
      signedIn(r.user);
    },
    [signedIn],
  );

  const logout = useCallback(async () => {
    await api.post("/auth/logout");
    signedIn(null);
  }, [signedIn]);

  const value = useMemo(
    () => ({ user, loading, login, register, logout }),
    [user, loading, login, register, logout],
  );
  return <AuthContext.Provider value={value}>{children}</AuthContext.Provider>;
}

export function useAuth(): AuthState {
  const ctx = useContext(AuthContext);
  if (!ctx) {
    throw new Error("useAuth must be used inside <AuthProvider>");
  }
  return ctx;
}

export function isStaff(user: User | null): boolean {
  return user?.role === "setter" || user?.role === "admin";
}
