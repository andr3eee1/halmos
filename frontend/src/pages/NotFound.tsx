import { Link } from "react-router-dom";

export function NotFoundPage() {
  return (
    <div className="empty">
      <h1>404</h1>
      <p className="muted">This page does not exist, Q.E.D.</p>
      <Link to="/">Back home</Link>
    </div>
  );
}
