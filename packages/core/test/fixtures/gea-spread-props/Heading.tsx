export function Heading({ title, owner }: { title?: string; owner?: string }) {
  return (
    <div class="heading">
      <span class="title">{title}</span>
      <span class="owner">{owner}</span>
    </div>
  )
}
