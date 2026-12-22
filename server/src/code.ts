// GoldenNote - Room codes and secrets, made from secure random bytes that the caller supplies.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

export type RandomBytes = (count: number) => Uint8Array;

/**
 * No I, L, O (look like digits or each other), no U and Y (look like V), and none of the other
 * vowels either, so that no code spells a word.
 */
export const CODE_LETTERS = "BCDFGHJKMNPQRSTVWXZ";
export const CODE_LENGTH = 5;

export function makeCode(random: RandomBytes): string {
  // Bytes past the last whole multiple are thrown away, else some letters would come more often.
  const usable = 256 - (256 % CODE_LETTERS.length);
  let code = "";
  while (code.length < CODE_LENGTH) {
    for (const byte of random(16)) {
      if (byte < usable && code.length < CODE_LENGTH) {
        code += CODE_LETTERS.charAt(byte % CODE_LETTERS.length);
      }
    }
  }
  return code;
}

/** Capital letters only: the game shows and takes nothing else. */
export function isCode(text: string): boolean {
  return text.length === CODE_LENGTH && [...text].every((letter) => CODE_LETTERS.includes(letter));
}

/** 128 bits as 32 lower-case hex digits. */
export function makeSecret(random: RandomBytes): string {
  return [...random(16)].map((byte) => byte.toString(16).padStart(2, "0")).join("");
}

/** Compares without stopping at the first difference. */
export function sameSecret(a: string, b: string): boolean {
  let difference = a.length ^ b.length;
  for (let i = 0; i < a.length; ++i) {
    difference |= a.charCodeAt(i) ^ b.charCodeAt(i % Math.max(1, b.length));
  }
  return difference === 0;
}
