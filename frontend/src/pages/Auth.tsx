import { useState, type FormEvent, type ReactNode } from "react";
import { Link, useLocation, useNavigate } from "react-router-dom";

import { useAuth } from "@/auth";
import { ErrorText } from "@/components/common";
import { Button } from "@/components/ui/button";
import {
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
} from "@/components/ui/card";
import { Input } from "@/components/ui/input";

// After signing in, return to the page that sent the visitor here.
function useReturnTo(): string {
  const loc = useLocation();
  return (loc.state as { from?: string } | null)?.from ?? "/";
}

function Field({
  label,
  hint,
  children,
}: {
  label: string;
  hint?: string;
  children: ReactNode;
}) {
  return (
    <label className="grid content-start gap-1.5 text-sm">
      <span className="font-medium">{label}</span>
      {children}
      {hint && <span className="text-muted-foreground text-xs">{hint}</span>}
    </label>
  );
}

function AuthCard({
  title,
  description,
  footer,
  children,
  onSubmit,
}: {
  title: string;
  description: string;
  footer: ReactNode;
  children: ReactNode;
  onSubmit: (e: FormEvent) => void;
}) {
  return (
    <Card className="mx-auto mt-12 w-full max-w-sm rounded-md shadow-none">
      <CardHeader>
        <CardTitle className="font-serif text-2xl font-medium">
          <h1>{title}</h1>
        </CardTitle>
        <CardDescription>{description}</CardDescription>
      </CardHeader>
      <CardContent>
        <form className="grid gap-4" onSubmit={onSubmit}>
          {children}
        </form>
        <p className="text-muted-foreground mt-6 text-sm">{footer}</p>
      </CardContent>
    </Card>
  );
}

export function LoginPage() {
  const { login } = useAuth();
  const navigate = useNavigate();
  const returnTo = useReturnTo();
  const [form, setForm] = useState({ login: "", password: "" });
  const [error, setError] = useState<unknown>(null);
  const [busy, setBusy] = useState(false);

  async function submit(e: FormEvent) {
    e.preventDefault();
    setBusy(true);
    setError(null);
    try {
      await login(form.login, form.password);
      navigate(returnTo, { replace: true });
    } catch (err) {
      setError(err);
    } finally {
      setBusy(false);
    }
  }

  return (
    <AuthCard
      title="Sign in"
      description="Welcome back."
      onSubmit={submit}
      footer={
        <>
          New here?{" "}
          <Link to="/register" className="text-foreground underline">
            Create an account
          </Link>
        </>
      }
    >
      <Field label="Handle or email">
        <Input
          name="login"
          autoComplete="username"
          value={form.login}
          onChange={(e) => setForm({ ...form, login: e.target.value })}
          required
        />
      </Field>
      <Field label="Password">
        <Input
          name="password"
          type="password"
          autoComplete="current-password"
          value={form.password}
          onChange={(e) => setForm({ ...form, password: e.target.value })}
          required
        />
      </Field>
      <ErrorText error={error} />
      <Button type="submit" disabled={busy}>
        {busy ? "Signing in…" : "Sign in"}
      </Button>
    </AuthCard>
  );
}

export function RegisterPage() {
  const { register } = useAuth();
  const navigate = useNavigate();
  const returnTo = useReturnTo();
  const [form, setForm] = useState({ handle: "", email: "", password: "" });
  const [error, setError] = useState<unknown>(null);
  const [busy, setBusy] = useState(false);

  async function submit(e: FormEvent) {
    e.preventDefault();
    setBusy(true);
    setError(null);
    try {
      await register(form.handle, form.email, form.password);
      navigate(returnTo, { replace: true });
    } catch (err) {
      setError(err);
    } finally {
      setBusy(false);
    }
  }

  return (
    <AuthCard
      title="Create an account"
      description="Your handle appears on scoreboards."
      onSubmit={submit}
      footer={
        <>
          Already registered?{" "}
          <Link to="/login" className="text-foreground underline">
            Sign in
          </Link>
        </>
      }
    >
      <Field label="Handle">
        <Input
          name="handle"
          autoComplete="username"
          pattern="[A-Za-z0-9_]{3,24}"
          title="3-24 letters, digits or underscores"
          value={form.handle}
          onChange={(e) => setForm({ ...form, handle: e.target.value })}
          required
        />
      </Field>
      <Field label="Email">
        <Input
          name="email"
          type="email"
          autoComplete="email"
          value={form.email}
          onChange={(e) => setForm({ ...form, email: e.target.value })}
          required
        />
      </Field>
      <Field label="Password" hint="At least 10 characters.">
        <Input
          name="password"
          type="password"
          autoComplete="new-password"
          minLength={10}
          value={form.password}
          onChange={(e) => setForm({ ...form, password: e.target.value })}
          required
        />
      </Field>
      <ErrorText error={error} />
      <Button type="submit" disabled={busy}>
        {busy ? "Creating…" : "Create account"}
      </Button>
    </AuthCard>
  );
}
