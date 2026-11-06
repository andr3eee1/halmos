import { Search } from "lucide-react";
import { useState } from "react";
import { Link, Navigate } from "react-router-dom";

import { api, type AdminUserRow, type Role } from "@/api";
import { useAuth } from "@/auth";
import { Empty, Panel, Status, useApi } from "@/components/common";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";

import { PageHeader, Result, Select, TABLE, ago, useAction } from "./shared";

export function AdminUsersPage() {
  const { user } = useAuth();
  const [q, setQ] = useState("");
  const loaded = useApi<{ users: AdminUserRow[] }>(
    user?.role === "admin"
      ? `/admin/users?limit=100&q=${encodeURIComponent(q.trim())}`
      : null,
  );
  const action = useAction();
  if (user?.role !== "admin") {
    return <Navigate to="/admin" replace />;
  }
  const list = loaded.data?.users ?? [];

  async function update(
    u: AdminUserRow,
    patch: { role?: Role; banned?: boolean },
  ) {
    if (
      patch.banned &&
      !window.confirm(
        `Ban ${u.handle}? They are signed out and cannot sign in.`,
      )
    ) {
      return;
    }
    await action.run(async () => {
      await api.put(`/admin/users/${u.handle}`, patch);
      loaded.reload();
      if (patch.role) {
        return `${u.handle} is now a ${patch.role}.`;
      }
      return `${u.handle} ${patch.banned ? "banned" : "unbanned"}.`;
    });
  }

  return (
    <>
      <PageHeader
        title="Users"
        description="Roles and bans. Setters author problems and review proofs; admins also moderate and manage users."
      />
      <div className="relative max-w-sm">
        <Search className="text-muted-foreground absolute top-2.5 left-3 size-4" />
        <Input
          className="pl-9"
          placeholder="Search by handle or email"
          aria-label="Search users"
          value={q}
          onChange={(e) => setQ(e.target.value)}
        />
      </div>
      <Result action={action} />
      <Panel bodyClassName="p-0">
        <Status loaded={loaded} />
        {loaded.data && list.length === 0 ? (
          <div className="px-5">
            <Empty>No users match.</Empty>
          </div>
        ) : (
          <div className="overflow-x-auto">
            <table className={TABLE}>
              <thead>
                <tr>
                  <th>User</th>
                  <th className="w-36">Role</th>
                  <th className="text-right">Rating</th>
                  <th className="text-right">Submissions</th>
                  <th className="text-right">Joined</th>
                  <th />
                </tr>
              </thead>
              <tbody>
                {list.map((u) => {
                  const me =
                    u.handle.toLowerCase() === user.handle.toLowerCase();
                  return (
                    <tr key={u.handle} data-handle={u.handle}>
                      <td>
                        <Link
                          to={`/users/${u.handle}`}
                          className="font-medium hover:underline"
                        >
                          {u.handle}
                        </Link>
                        {u.banned && (
                          <Badge
                            variant="outline"
                            className="text-bad ml-2 font-normal"
                          >
                            banned
                          </Badge>
                        )}
                        {me && (
                          <Badge
                            variant="outline"
                            className="text-muted-foreground ml-2 font-normal"
                          >
                            you
                          </Badge>
                        )}
                        <div className="text-muted-foreground text-xs">
                          {u.email}
                        </div>
                      </td>
                      <td>
                        <Select
                          aria-label={`Role of ${u.handle}`}
                          value={u.role}
                          disabled={me || action.busy}
                          onChange={(e) =>
                            update(u, { role: e.target.value as Role })
                          }
                        >
                          <option value="member">member</option>
                          <option value="setter">setter</option>
                          <option value="admin">admin</option>
                        </Select>
                      </td>
                      <td className="text-right font-mono tabular-nums">
                        {u.rating}
                      </td>
                      <td className="text-right font-mono tabular-nums">
                        {u.submissions}
                      </td>
                      <td className="text-muted-foreground text-right">
                        {ago(u.created_at)}
                      </td>
                      <td className="text-right">
                        {!me && (
                          <Button
                            variant="ghost"
                            size="sm"
                            className={u.banned ? "" : "text-bad"}
                            onClick={() => update(u, { banned: !u.banned })}
                            disabled={action.busy}
                          >
                            {u.banned ? "Unban" : "Ban"}
                          </Button>
                        )}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        )}
      </Panel>
    </>
  );
}
