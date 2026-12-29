// Takes `label` and `note` of a task, and not its `id`.
export function TaskRow({ label, note }: { label: string; note: string }) {
  return (
    <div class="task">
      <span class="label">{label}</span>
      <span class="note">{note}</span>
    </div>
  )
}
