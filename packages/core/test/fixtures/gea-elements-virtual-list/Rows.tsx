function messages() {
  const items: number[] = []
  for (let i = 0; i < 100; i++) items.push(i)
  return items
}

function Message(props: { index: number }) {
  return <div style={{ height: props.index % 2 === 0 ? 30 : 50 }}><span class="row-label">{'Row ' + props.index}</span></div>
}

export function Rows() {
  return (
    <virtual-list id="rows" class="rows" slotCount={26}>
      {messages().map(item => <Message index={item} />)}
    </virtual-list>
  )
}
