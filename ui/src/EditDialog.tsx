// Rename or remove a song or a take. Removing asks once more, in the same place.
import { useEffect, useRef, useState } from 'react'

export type Editing = { what: 'song' | 'take'; id: string; name: string; placeholder?: string; loses: string }

export default function EditDialog({ item, rename, remove, close }: {
  item: Editing; rename: (name: string) => Promise<unknown>; remove: () => Promise<unknown>; close: () => void
}) {
  const dialog = useRef<HTMLDialogElement>(null)
  const [name, setName] = useState(item.name)
  const [sure, setSure] = useState(false)
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState('')
  useEffect(() => { dialog.current?.showModal() }, [])
  const run = (f: () => Promise<unknown>) => {
    setBusy(true)
    setError('')
    f().then(close, (e) => { setBusy(false); setError((e as Error).message) })
  }
  const unnamed = item.what === 'song' && !name.trim()
  return (
    <dialog ref={dialog} className="edit-dialog" aria-label={`Rename or remove ${item.name || item.placeholder}`} onClose={close}
      onClick={(e) => e.target === dialog.current && close()}>
      <form onSubmit={(e) => { e.preventDefault(); if (!unnamed && !busy) run(() => rename(name.trim())) }}>
        <h2>{item.name || item.placeholder}</h2>
        {sure ? <p>{item.loses} This can't be undone.</p>
          : <label>Name<input autoFocus value={name} maxLength={200} placeholder={item.placeholder} onFocus={(e) => e.currentTarget.select()}
              onChange={(e) => setName(e.target.value)} /></label>}
        {error && <p className="error" role="alert">{error}</p>}
        <div className="row">
          {sure ? <>{/* "Keep it" is where "Remove…" was: a double click removes nothing */}
            <button key="keep" type="button" className="tool" autoFocus disabled={busy} onClick={() => setSure(false)}>Keep it</button>
            <span className="spacer" />
            <button key="yes" type="button" className="tool danger" disabled={busy} onClick={() => run(remove)}>Remove the {item.what}</button>
          </> : <>
            <button key="remove" type="button" className="tool danger" disabled={busy} onClick={() => setSure(true)}>Remove…</button>
            <span className="spacer" />
            <button key="cancel" type="button" className="tool" onClick={close}>Cancel</button>
            <button key="save" className="primary small" disabled={busy || unnamed}>Save</button>
          </>}
        </div>
      </form>
    </dialog>
  )
}
