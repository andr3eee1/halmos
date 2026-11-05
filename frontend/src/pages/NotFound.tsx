import { Link } from "react-router-dom";

import { Button } from "@/components/ui/button";

export function NotFoundPage() {
  return (
    <div className="flex flex-col items-center py-24 text-center">
      <p className="text-muted-foreground font-mono text-sm">404</p>
      <h1 className="mt-3 font-serif text-4xl font-medium">
        This page does not exist
      </h1>
      <p className="text-muted-foreground mt-3">Q.E.D.</p>
      <Button asChild variant="outline" className="mt-8">
        <Link to="/">Back home</Link>
      </Button>
    </div>
  );
}
