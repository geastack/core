import { Heading } from './Heading'

// Hands every prop it is given on to the heading.
export function Card(props: { title?: string; owner?: string }) {
  return (
    <div class="card">
      <Heading {...props} />
    </div>
  )
}
