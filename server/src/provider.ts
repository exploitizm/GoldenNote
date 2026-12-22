// GoldenNote - What worker and room share about Cloudflare: bindings, limits used up.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

export interface Env {
  ROOMS: DurableObjectNamespace;
  CREATE_LIMIT: RateLimit;
  JOIN_LIMIT: RateLimit;
  /** The oldest game version that may join. */
  MIN_GAME: string;
}

/**
 * Cloudflare reports a used-up free plan as an ordinary exception; only its words tell it from
 * a fault ("Exceeded allowed ... in Durable Objects free tier.").
 */
export function errorKind(error: unknown): "limit" | "broken" {
  const words = error instanceof Error ? error.message : String(error);
  return /free (tier|plan)|exceeded allowed|daily .*limit/i.test(words) ? "limit" : "broken";
}

/** The free plan's day ends at midnight UTC. */
export function nextMidnight(now: number): number {
  const day = 86_400_000;
  return (Math.floor(now / day) + 1) * day;
}
