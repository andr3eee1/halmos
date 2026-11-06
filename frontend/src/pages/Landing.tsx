import {
  Camera,
  Check,
  Hash,
  Radio,
  ShieldCheck,
  Sigma,
  TrendingUp,
  type LucideIcon,
} from "lucide-react";
import type { ReactNode } from "react";
import { Link } from "react-router-dom";

import { Qed, Tex } from "@/components/common";
import {
  Accordion,
  AccordionContent,
  AccordionItem,
  AccordionTrigger,
} from "@/components/ui/accordion";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Card, CardContent } from "@/components/ui/card";
import { TIERS } from "@/format";
import { cn } from "@/lib/utils";
import { LivePanels, VerdictDemo } from "@/pages/Home";

// The landing page is what signed-out visitors see at "/". Every claim on it
// describes something the platform does today.

function Eyebrow({ children }: { children: ReactNode }) {
  return (
    <p className="text-muted-foreground mb-4 font-mono text-xs tracking-widest uppercase">
      {children}
    </p>
  );
}

function Section({
  id,
  eyebrow,
  title,
  lead,
  children,
}: {
  id: string;
  eyebrow: string;
  title: string;
  lead?: ReactNode;
  children: ReactNode;
}) {
  return (
    <section id={id} aria-labelledby={`${id}-title`} className="border-t pt-14">
      <div className="mb-10 max-w-2xl">
        <Eyebrow>{eyebrow}</Eyebrow>
        <h2
          id={`${id}-title`}
          className="font-serif text-3xl font-medium tracking-tight md:text-4xl"
        >
          {title}
        </h2>
        {lead && (
          <p className="text-muted-foreground mt-4 text-[15px] leading-relaxed">
            {lead}
          </p>
        )}
      </div>
      {children}
    </section>
  );
}

// ---------------------------------------------------------------- hero

function Hero() {
  return (
    <section className="grid gap-10 pt-4 pb-14 md:grid-cols-[1.35fr_1fr] md:items-center">
      <div>
        <Eyebrow>Competitive mathematics</Eyebrow>
        <h1 className="font-serif text-5xl leading-[1.05] font-medium tracking-tight md:text-6xl">
          Mathematics, judged to the last <Qed />
        </h1>
        <p className="text-muted-foreground mt-6 max-w-xl text-[15px] leading-relaxed">
          Solve olympiad-style problems with your own parameters, get a verdict
          in seconds, and climb a rating ladder in live contests. A perfect 7/7
          is a <span className="text-foreground font-medium">HALMOS</span>.
        </p>
        <div className="mt-8 flex flex-wrap gap-3">
          <Button asChild>
            <Link to="/register">Create a free account</Link>
          </Button>
          <Button asChild variant="outline">
            <Link to="/problems">Browse problems</Link>
          </Button>
        </div>
      </div>
      <VerdictDemo />
    </section>
  );
}

// -------------------------------------------------------- how it works

const STEPS: { title: string; body: ReactNode }[] = [
  {
    title: "Open a problem",
    body: (
      <>
        Your copy comes with its own numbers, for example{" "}
        <Tex latex="a = 17,\ b = 403,\ p = 7919" />. Nobody else gets the same
        instance, so there is no answer to copy.
      </>
    ),
  },
  {
    title: "Work it out",
    body: "Checkpoints break long problems into intermediate results, each worth partial credit. Type a closed form and see it typeset as you go.",
  },
  {
    title: "Submit",
    body: "Send a number, a closed form, or a proof, written out or photographed on your phone.",
  },
  {
    title: "Get the verdict",
    body: "Automatic verdicts arrive live, without reloading. Rated contests then move your rating.",
  },
];

function HowItWorks() {
  return (
    <Section
      id="how"
      eyebrow="How it works"
      title="From statement to verdict"
      lead="Every problem is generated per contestant and judged by an engine that checks mathematics, not strings."
    >
      <ol className="grid gap-px overflow-hidden rounded-md border bg-border sm:grid-cols-2 lg:grid-cols-4">
        {STEPS.map((s, i) => (
          <li key={s.title} className="bg-card flex flex-col gap-3 p-5">
            <span className="text-muted-foreground font-mono text-xs tabular-nums">
              0{i + 1}
            </span>
            <h3 className="font-medium">{s.title}</h3>
            <p className="text-muted-foreground text-sm leading-relaxed">
              {s.body}
            </p>
          </li>
        ))}
      </ol>
    </Section>
  );
}

// ------------------------------------------------------------ features

function Feature({
  icon: Icon,
  title,
  children,
}: {
  icon: LucideIcon;
  title: string;
  children: ReactNode;
}) {
  return (
    <Card className="gap-0 rounded-md py-0 shadow-none">
      <CardContent className="flex flex-col gap-3 p-5">
        <Icon className="text-muted-foreground size-5" aria-hidden />
        <h3 className="font-medium">{title}</h3>
        <div className="text-muted-foreground text-sm leading-relaxed">
          {children}
        </div>
      </CardContent>
    </Card>
  );
}

function Features() {
  return (
    <Section
      id="features"
      eyebrow="What gets judged"
      title="Three kinds of answers, one standard"
      lead="Whatever the answer looks like, a verdict is either right or tells you where it went wrong."
    >
      <div className="grid gap-4 md:grid-cols-3">
        <Feature icon={Hash} title="Final answers">
          A compiled reference solver computes the answer for your parameters,
          so a numeric answer is checked exactly, even modulo a large prime.
        </Feature>
        <Feature icon={Sigma} title="Closed forms">
          <p>
            <code className="font-mono text-xs">(2n^3+3n^2+n)/6</code> and{" "}
            <Tex latex="\tfrac{n(n+1)(2n+1)}{6}" /> are the same answer. The
            judge tests equivalence at random points of a finite field. A wrong
            form is shown where it differs.
          </p>
        </Feature>
        <Feature icon={Camera} title="Proofs">
          Write the proof in Typst markup, or photograph up to six handwritten
          pages with your phone. Typed algebra proofs are checked line by line;
          anything the judge cannot settle goes to a reviewer. Proofs are scored
          out of 7.
        </Feature>
        <Feature icon={Radio} title="Live contests">
          Countdowns, a scoreboard that updates as verdicts land, and a freeze
          before the end. Penalty time rewards solving early and cleanly.
        </Feature>
        <Feature icon={TrendingUp} title="Ratings">
          Rated rounds feed an Elo-MMR ladder. Everyone starts at 1500 and
          climbs from Lemma to Halmos.
        </Feature>
        <Feature icon={ShieldCheck} title="Fair play">
          Personal parameters make shared answers useless. Suspiciously similar
          closed forms from different contestants on the same problem are
          flagged for staff review.
        </Feature>
      </div>
    </Section>
  );
}

// --------------------------------------------------------------- tiers

function Tiers() {
  const ladder = TIERS.slice().reverse();
  return (
    <Section
      id="ratings"
      eyebrow="The ladder"
      title="Seven tiers, named for the way mathematics is built"
      lead="Your tier colours your handle everywhere: on scoreboards, in the leaderboard and on your profile."
    >
      <ol className="bg-card divide-y rounded-md border lg:grid lg:grid-cols-7 lg:divide-x lg:divide-y-0">
        {ladder.map((t) => (
          <li
            key={t.name}
            className="flex items-baseline justify-between gap-1 px-4 py-3 lg:flex-col lg:py-4"
          >
            <span className={cn("font-semibold", t.className)}>{t.name}</span>
            <span className="text-muted-foreground font-mono text-xs tabular-nums">
              {Number.isFinite(t.min) ? `${t.min}+` : "below 1200"}
            </span>
          </li>
        ))}
      </ol>
    </Section>
  );
}

// ------------------------------------------------------------- pricing

const FREE_FEATURES = [
  "Every practice problem, with your own parameters",
  "All contests, rated and unrated",
  "Live verdicts, checkpoints and partial credit",
  "Proofs typed or photographed",
  "Rating, tier and contest history",
];

function Pricing() {
  return (
    <Section
      id="pricing"
      eyebrow="Pricing"
      title="Free to compete"
      lead="Everything on halmos.gg today is free. No card needed."
    >
      <div className="grid gap-4 md:grid-cols-2">
        <Card className="gap-0 rounded-md py-0 shadow-none">
          <CardContent className="flex h-full flex-col gap-5 p-6">
            <div>
              <h3 className="font-medium">Free</h3>
              <p className="mt-2">
                <span className="font-serif text-4xl font-medium">$0</span>
              </p>
            </div>
            <ul className="flex flex-col gap-2.5 text-sm">
              {FREE_FEATURES.map((f) => (
                <li key={f} className="flex gap-2.5">
                  <Check
                    className="text-ok mt-0.5 size-4 shrink-0"
                    aria-hidden
                  />
                  {f}
                </li>
              ))}
            </ul>
            <Button asChild className="mt-auto">
              <Link to="/register">Create a free account</Link>
            </Button>
          </CardContent>
        </Card>
        <Card className="bg-muted/30 gap-0 rounded-md py-0 shadow-none">
          <CardContent className="flex h-full flex-col gap-5 p-6">
            <div className="flex items-center justify-between gap-3">
              <h3 className="flex items-center gap-2 font-medium">
                Halmos Black <Qed />
              </h3>
              <Badge
                variant="outline"
                className="text-muted-foreground font-normal"
              >
                In the works
              </Badge>
            </div>
            <p className="text-muted-foreground text-sm leading-relaxed">
              An optional subscription for contestants who want more from the
              platform. Its price and benefits will be announced here before it
              launches. Until then, every feature is part of the free plan.
            </p>
          </CardContent>
        </Card>
      </div>
    </Section>
  );
}

// ----------------------------------------------------------------- FAQ

const FAQ: { q: string; a: ReactNode }[] = [
  {
    q: "Is halmos.gg free?",
    a: "Yes. Practice problems, contests, ratings and proof submissions cost nothing. Halmos Black, an optional paid tier, is planned.",
  },
  {
    q: "Why are my numbers different from my friend's?",
    a: "Each contestant gets a personal instance of every problem, derived from their account and the problem. The method is the same for everyone; the numbers, and so the answers, are not.",
  },
  {
    q: "How can a closed form be checked automatically?",
    a: "Two different polynomials agree at only a few points, so the judge evaluates your expression and the reference at random points modulo a large prime. Agreement at every point means equivalence, with an error chance far below one in a billion. A mismatch is reported together with where it occurred.",
  },
  {
    q: "How do I type mathematics?",
    a: (
      <>
        Closed forms use plain syntax such as{" "}
        <code className="font-mono text-xs">n(n+1)/2</code> or{" "}
        <code className="font-mono text-xs">2^n - 1</code>, with a live preview
        that flags typos and unknown variables before you submit. Proofs are
        written in Typst markup, with math between dollar signs.
      </>
    ),
  },
  {
    q: "Can I hand in a handwritten proof?",
    a: "Yes. On a proof problem, tap Take photo to use your phone camera, or Choose photos to pick pages you already shot. Up to six pages per proof. The server straightens each photo and strips its metadata, including location.",
  },
  {
    q: "How does the rating work?",
    a: "After a rated contest ends and every submission is judged, ratings are updated with Elo-MMR. Beating stronger contestants moves you further. Everyone starts at 1500.",
  },
];

function Faq() {
  return (
    <Section id="faq" eyebrow="FAQ" title="Questions, answered">
      <Accordion
        type="multiple"
        defaultValue={["faq-0"]}
        className="flex max-w-3xl flex-col gap-2"
      >
        {FAQ.map((item, i) => (
          <AccordionItem
            key={item.q}
            value={`faq-${i}`}
            className="bg-card rounded-md border px-5 last:border-b"
          >
            <AccordionTrigger className="text-[15px] hover:no-underline">
              {item.q}
            </AccordionTrigger>
            <AccordionContent className="text-muted-foreground leading-relaxed">
              {item.a}
            </AccordionContent>
          </AccordionItem>
        ))}
      </Accordion>
    </Section>
  );
}

// ---------------------------------------------------------------- page

export function LandingPage() {
  return (
    <div className="flex flex-col gap-14 pb-6">
      <Hero />
      <section aria-label="Live now" className="-mt-6">
        <LivePanels />
      </section>
      <HowItWorks />
      <Features />
      <Tiers />
      <Pricing />
      <Faq />
      <section className="flex flex-col items-start gap-6 rounded-md border px-6 py-10 sm:flex-row sm:items-center sm:justify-between sm:px-10">
        <div>
          <h2 className="font-serif text-2xl font-medium tracking-tight md:text-3xl">
            Your first HALMOS is one problem away <Qed />
          </h2>
          <p className="text-muted-foreground mt-2 text-sm">
            Make an account in under a minute and start with any problem.
          </p>
        </div>
        <div className="flex flex-wrap gap-3">
          <Button asChild>
            <Link to="/register">Create a free account</Link>
          </Button>
          <Button asChild variant="outline">
            <Link to="/login">Sign in</Link>
          </Button>
        </div>
      </section>
    </div>
  );
}
