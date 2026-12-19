// The theme for code that draws on canvas (docs/THEMING.md §6): tokens are read from CSS once,
// cached here, and read again only when the theme changes; renderers never call
// getComputedStyle per frame. Parts' colours are generated here in OKLCH (§3).
import { useEffect, useState } from 'react'

const TOKENS = [
  'surface-app', 'surface-panel', 'row-black', 'surface-raised', 'surface-lane', 'border-subtle', 'border-strong', 'text-primary',
  'text-muted', 'text-error', 'accent-select', 'accent-select-soft', 'loop-region', 'playhead', 'grid-bar', 'grid-beat', 'grid-sub', 'grid-shade',
  'pitch-stable', 'pitch-vibrato', 'pitch-bend', 'take-on', 'take-early', 'take-late', 'wave', 'key-white', 'key-black',
  'key-label', 'state-record', 'state-play', 'meter-ok', 'meter-warn', 'meter-clip',
] as const
export type Token = (typeof TOKENS)[number]
export type ThemeName = 'dark' | 'high-contrast'
export const THEMES: [ThemeName, string][] = [['dark', 'Dark'], ['high-contrast', 'High contrast']]

export const theme = {} as Record<Token, string>

export function loadTheme() {
  const cs = getComputedStyle(document.documentElement)
  for (const t of TOKENS) theme[t] = cs.getPropertyValue(`--${t}`).trim()
}

export function currentTheme(): ThemeName {
  return document.documentElement.dataset.theme === 'high-contrast' ? 'high-contrast' : 'dark'
}

export function setTheme(name: ThemeName) {
  document.documentElement.dataset.theme = name
  localStorage.setItem('f0craft.theme', name)
  loadTheme()
  window.dispatchEvent(new CustomEvent('themechange'))
}

// Before the first render: the saved theme, else dark.
// Interface size, 80% to 150%: every size in the CSS scales with --ui-scale.
export const uiScale = () => Math.min(1.5, Math.max(0.8, Number(localStorage.getItem('f0craft.scale')) || 1))
export function setUiScale(v: number) {
  localStorage.setItem('f0craft.scale', String(v))
  document.documentElement.style.setProperty('--ui-scale', String(v))
  window.dispatchEvent(new Event('themechange'))  // canvases measure again
}

export function initTheme() {
  document.documentElement.dataset.theme = localStorage.getItem('f0craft.theme') === 'high-contrast' ? 'high-contrast' : 'dark'
  document.documentElement.style.setProperty('--ui-scale', String(uiScale()))
  loadTheme()
}

// Re-renders a component when the theme changes, for canvases drawn on render.
export function useThemeVersion(): number {
  const [v, setV] = useState(0)
  useEffect(() => {
    const on = () => setV((x) => x + 1)
    window.addEventListener('themechange', on)
    return () => window.removeEventListener('themechange', on)
  }, [])
  return v
}

// --- Parts' colours -------------------------------------------------------------------------
// From the validated categorical palette (dataviz reference, dark steps), without its blue,
// which selection owns, and its amber, which is too near the gold of what was played right. Order checked with its validator: vocals, guitar and bass (the parts
// most often studied side by side) pass every pairwise check, colour-blind ones included; all
// five pass as neighbours. Past those, parts share colours; a part's name is always shown
// beside its colour, so colour is never the only way to tell parts apart.
type Lch = [number, number, number]
const PARTS: Record<string, Lch> = {
  vocals: [0.641, 0.192, 358.4], guitar: [0.647, 0.209, 143.8], bass: [0.683, 0.15, 289.3],
  piano: [0.652, 0.126, 172.7], other: [0.661, 0.177, 43.7], harmonica: [0.652, 0.126, 172.7],
}
const SPARE: Lch[] = [[0.669, 0.17, 22.4], [0.652, 0.126, 172.7], [0.661, 0.177, 43.7]]

export function partSwatch(instrument: string, id = instrument): Lch {
  if (instrument in PARTS) return PARTS[instrument]
  let h = 0
  for (const c of id) h = (h * 31 + c.charCodeAt(0)) >>> 0
  return SPARE[h % SPARE.length]
}

// The variants of a part's colour (THEMING §3), computed, never hand-picked: header (the base),
// body (darker, for areas a lighter header sits on), and a pale tint. High contrast lifts them.
export function partColor([l, c, h]: Lch, variant: 'header' | 'body' | 'tint' = 'header'): string {
  const lift = currentTheme() === 'high-contrast' ? 0.12 : 0
  if (variant === 'body') return `oklch(${l - 0.12 + lift} ${c} ${h})`
  if (variant === 'tint') return `oklch(0.94 ${c * 0.4} ${h})`
  return `oklch(${l + lift} ${c} ${h})`
}
