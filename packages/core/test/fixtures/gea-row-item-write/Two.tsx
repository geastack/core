// Two fields of the item.
export function Two({ name, note }: { name: string; note: string }) {
  return (
    <div class="row">
      <span class="name">{name}</span>
      <span class="note">{note}</span>
    </div>
  )
}
