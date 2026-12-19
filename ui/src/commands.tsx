// Commands for the Ctrl+K palette, registered by whichever views are mounted, and toasts: short
// notes that something finished (an export, an import) which fade on their own.
import { useEffect, useRef, useState } from 'react'

export type Command = { label: string; keys?: string; run: () => void; off?: boolean }
const sources = new Map<string, () => Command[]>()

// A component's commands, read fresh each time the palette opens.
export function useCommands(key: string, list: () => Command[]) {
  const ref = useRef(list)
  useEffect(() => { ref.current = list })
  useEffect(() => {
    sources.set(key, () => ref.current())
    return () => { sources.delete(key) }
  }, [key])
}

export const toast = (text: string) => window.dispatchEvent(new CustomEvent('f0craft-toast', { detail: text }))

export function Toasts() {
  const [list, setList] = useState<{ id: number; text: string }[]>([])
  useEffect(() => {
    let id = 0
    const on = (e: Event) => {
      const t = { id: ++id, text: (e as CustomEvent<string>).detail }
      setList((l) => [...l.slice(-2), t])
      setTimeout(() => setList((l) => l.filter((x) => x.id !== t.id)), 4000)
    }
    window.addEventListener('f0craft-toast', on)
    return () => window.removeEventListener('f0craft-toast', on)
  }, [])
  return <div className="toasts" role="status" aria-live="polite">{list.map((t) => <p key={t.id} className="toast">{t.text}</p>)}</div>
}

// The right-click menu: one for the whole app. A null is a line between groups. The keyboard's menu
// key and Shift+F10 open it too, as the browser sends the same event for them.
type Entry = Command | null
export const openMenu = (e: React.MouseEvent, items: Entry[]) => {
  e.preventDefault()
  window.dispatchEvent(new CustomEvent('f0craft-menu', { detail: { x: e.clientX, y: e.clientY, items } }))
}

export function Menu() {
  const el = useRef<HTMLDivElement>(null)
  const back = useRef<HTMLElement | null>(null)  // what had the focus
  const [at, setAt] = useState<{ x: number; y: number; items: Entry[] } | null>(null)
  useEffect(() => {
    const on = (e: Event) => { back.current = document.activeElement as HTMLElement; setAt((e as CustomEvent).detail) }
    window.addEventListener('f0craft-menu', on)
    return () => window.removeEventListener('f0craft-menu', on)
  }, [])
  useEffect(() => {
    const m = el.current
    if (!at || !m) return
    m.showPopover()
    m.style.left = `${Math.max(4, Math.min(at.x, innerWidth - m.offsetWidth - 4))}px`
    m.style.top = `${Math.max(4, Math.min(at.y, innerHeight - m.offsetHeight - 4))}px`
    m.querySelector<HTMLElement>('button:not(:disabled)')?.focus()
    // Not popover="auto": where the menu opens as the button goes down, its release would close it.
    const away = (e: Event) => { if (!m.contains(e.target as Node)) setAt(null) }
    const gone = () => setAt(null)
    window.addEventListener('pointerdown', away, true)
    window.addEventListener('wheel', away, true)
    window.addEventListener('blur', gone)
    window.addEventListener('resize', gone)
    return () => {
      window.removeEventListener('pointerdown', away, true)
      window.removeEventListener('wheel', away, true)
      window.removeEventListener('blur', gone)
      window.removeEventListener('resize', gone)
    }
  }, [at])
  if (!at) return null
  const close = () => { setAt(null); back.current?.focus() }
  const onKeyDown = (e: React.KeyboardEvent) => {
    e.stopPropagation()
    if (e.key === 'Tab' || e.key === 'Escape') { e.preventDefault(); return close() }
    const all = [...el.current!.querySelectorAll<HTMLElement>('button:not(:disabled)')], i = all.indexOf(document.activeElement as HTMLElement)
    const to = { ArrowDown: i + 1, ArrowUp: i - 1, Home: 0, End: all.length - 1 }[e.key]
    if (to !== undefined) { e.preventDefault(); all[(to + all.length) % all.length]?.focus() }
  }
  return (
    <div ref={el} className="menu" popover="manual" role="menu" onKeyDown={onKeyDown} onContextMenu={(e) => e.preventDefault()}>
      {at.items.map((c, i) => c
        ? <button key={i} role="menuitem" disabled={c.off} onClick={() => { close(); c.run() }}>{c.label}{c.keys && <kbd>{c.keys}</kbd>}</button>
        : <hr key={i} />)}
    </div>
  )
}

export function Palette() {
  const dialog = useRef<HTMLDialogElement>(null)
  const [query, setQuery] = useState('')
  const [at, setAt] = useState(0)
  const [all, setAll] = useState<Command[]>([])
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'k') {
        e.preventDefault()
        setAll([...sources.values()].flatMap((f) => f()).filter((c) => !c.off))
        setQuery('')
        setAt(0)
        dialog.current?.showModal()
      }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [])
  const words = query.toLowerCase().split(/\s+/).filter(Boolean)
  const shown = all.filter((c) => words.every((w) => c.label.toLowerCase().includes(w))).slice(0, 40)
  const run = (c?: Command) => { if (!c) return; dialog.current?.close(); c.run() }
  return (
    <dialog ref={dialog} className="palette" aria-label="Commands" onClick={(e) => e.target === dialog.current && dialog.current?.close()}>
      <input autoFocus value={query} placeholder="Type a command or a song" aria-label="Command"
        role="combobox" aria-expanded="true" aria-controls="palette-list" aria-activedescendant={shown[at] ? `cmd-${at}` : undefined}
        onChange={(e) => { setQuery(e.target.value); setAt(0) }}
        onKeyDown={(e) => {
          if (e.key === 'ArrowDown') { e.preventDefault(); setAt((a) => Math.min(shown.length - 1, a + 1)) }
          else if (e.key === 'ArrowUp') { e.preventDefault(); setAt((a) => Math.max(0, a - 1)) }
          else if (e.key === 'Enter') { e.preventDefault(); run(shown[at]) }
        }} />
      <ul id="palette-list" role="listbox">
        {shown.map((c, i) => (
          <li key={c.label} id={`cmd-${i}`} role="option" aria-selected={i === at} className={i === at ? 'on' : ''}
            onMouseMove={() => setAt(i)} onClick={() => run(c)}>
            <span>{c.label}</span>{c.keys && <kbd>{c.keys}</kbd>}
          </li>))}
        {!shown.length && <li className="muted">Nothing matches.</li>}
      </ul>
    </dialog>
  )
}
