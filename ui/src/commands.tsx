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
