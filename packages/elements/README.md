# @geastack/elements

GeaStack components and native element backends.

```sh
npm install @geastack/elements
```

`CameraView` is a live camera preview bound to the host camera service.
The `CameraController` types are re-exported from `@geastack/core`.

## Virtual lists

Use the native `<virtual-list>` directly. Give the list a viewport height and
map the data to a single JSX element or component per row.

```tsx
function Messages(props: { messages: string[] }) {
  return (
    <virtual-list class="messages" slotCount={16}>
      {props.messages.map(message => <div><span>{message}</span></div>)}
    </virtual-list>
  )
}
```

```css
.messages {
  height: 100vh;
  overflow: scroll;
}
```

The native compiler evaluates a direct child array `.map()` with an inline
arrow lazily. Row code runs when a slot needs an item, so keep it free of side
effects. The recycler keeps overlapping rows mounted and replaces the content
of slots that leave the window. Keep persistent state in the data.

- `slotCount` defaults to 16. The pool can grow to fill the viewport and
  never needs more slots than there are items.
- Set `itemHeight={80}` for a fixed stride of 80 native pixels. Omit it for
  variable heights. The engine measures mounted rows and estimates the scroll
  range of unseen rows from the initial measurements.
- Explicit `item-count` or `content-height` selects the existing manual mode
  for apps that position their own rows.

The old `VirtualList` component and its subpath export have been removed.
Replace `itemTemplate` with the mapped JSX above. The native element handles
scrolling without a scroll store.

The native backends are compiled into a target through `@geastack/core`'s
source manifest; apps only import the components.

To add a component, follow the
[component contribution contract](https://github.com/geastack/core/blob/main/docs/COMPONENTS.md).

## License

Apache-2.0. See `LICENSE`.
