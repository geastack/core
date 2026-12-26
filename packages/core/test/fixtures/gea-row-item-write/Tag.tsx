// One field of the item, read from the props object.
export function Tag(props: { name: string }) {
  return <div class="row">{props.name}</div>
}
