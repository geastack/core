import { extendLottieShims } from "./lottie-shims.js";
import { extendRtcShims } from "./rtc-shims.js";
import { extendWorkerShims } from "./worker-shims.js";
import { extendAudioWorkletShims } from "./audio-worklet-shims.js";
import { fileURLToPath } from "node:url";
import type { HostShimDefinitions, NativeMemberBinding } from "./types.js";
import {
  geaHostDeclarations,
  geaHostExternDeclarations,
  geaVirtualListRowHeightEmit,
} from "./host-declarations.js";
import {
  CSS_STYLE_DECLARATION_NATIVE_TYPES,
  CSS_STYLE_DECLARATION_NATIVE_MEMBER_METHODS,
} from "./css-style-declaration-shims.js";

// Receiver types a DOM-node property getter binding matches: the concrete C++
// handle plus every DOM interface name that lowers to it (see `nativeTypes`).
// geatsc probes a property read with both the TS type display name and the C++
// storage type, so listing both forms makes the binding fire regardless of
// which the checker resolved.
const NODE_HANDLE_RECEIVER_TYPES = [
  "gea::embedded::ui::NodeHandle",
  "Node",
  "ChildNode",
  "ParentNode",
  "Element",
  "HTMLElement",
  "DocumentFragment",
  "Text",
  "Comment",
  "GeaNode",
  "GeaElement",
  "GeaCanvasElement",
  "GeaCameraElement",
  "VirtualListElement",
  "ButtonElement",
  "InputElement",
  "HTMLInputElement",
  "HTMLTextAreaElement",
  "HTMLCanvasElement",
  "HTMLButtonElement",
  "HTMLDivElement",
  "HTMLSelectElement",
  "HTMLOptionElement",
  "HTMLOutputElement",
  "HTMLDetailsElement",
];
const DOM_ELEMENT_METHOD_PRESENT = "(static_cast<int>(({receiver}).nodeType) == 1)";

// Receiver type names for the event a listener is handed. One native struct
// backs every gea event (`gea::framework::events::PointerEvent`), so the
// qualified storage type and every declared interface that lowers to it are
// listed together -- the same "one runtime type, many declared names" join
// `NODE_HANDLE_RECEIVER_TYPES` above states.
const DOM_RECT_RECEIVER_TYPES = ["gea::host::DOMRect", "DOMRect"];
const WINDOW_EVENT_VALUE = "([] { const auto* event = gea::framework::events::EventListener::currentEvent(); using Event = gea::Optional<gea::framework::events::PointerEvent>; return event ? Event(*event) : Event{}; }())";

const EVENT_RECEIVER_TYPES = [
  "gea::framework::events::PointerEvent",
  // The base interface every event extends, and the parameter `onScroll` and
  // `EventTarget.addEventListener(type, listener)` declare.
  "Event",
  "PointerEvent",
  "MouseEvent",
  "PressEvent",
  "PressEventArgument",
  "TouchEvent",
  "RotaryEvent",
  "WheelEvent",
  "KeyboardEvent",
  // `InputEvent` and `KeyEvent` (index.d.ts) are the same one runtime struct:
  // the engine dispatches `PointerEvent&` for `input`/`keydown` exactly as it
  // does for the pointer types, with `target`/`currentTarget`/`keyCode` already
  // filled in (`GeaTextAreaView textDidChange:` sets type + targetId, the
  // listener adapter sets currentTarget). Leaving them off this list -- and off
  // `nativeTypes` -- gave an `onInput={e => ...}` handler's parameter no host
  // carrier, so it lowered to a synthesized record and the runtime listener
  // adapter took its `abort()` arm on the FIRST keystroke.
  "InputEvent",
  "KeyEvent",
];

const TOUCH_POINT = "gea::framework::events::TouchPoint";
const TOUCH_POINT_RECEIVER_TYPES = [TOUCH_POINT, "TouchPoint"];
const TOUCH_LIST_RECEIVER_TYPES = [
  "gea::framework::events::PointerEvent",
  "TouchEvent",
];
const touchListGetter = (
  field: "touches" | "targetTouches" | "changedTouches",
): NativeMemberBinding => ({
  // The event owns fixed buffers. The source array can outlive the dispatch,
  // so copy exactly the active points into independently owned native storage.
  emit: `([](const auto &event) { const auto &points = event.${field}; const auto count = std::clamp(event.${field}Length, 0, static_cast<int>(std::size(points))); auto list = gea::makeRef<gea::ArrayObject<${TOUCH_POINT}>>(); list->reserve(count); for (int i = 0; i < count; ++i) list->push(points[i]); return list; })({receiver})`,
  returnType: `gea::Ref<gea::ArrayObject<${TOUCH_POINT}>>`,
  resultArrayElementDeclaration: "TouchPoint",
  receiverTypes: TOUCH_LIST_RECEIVER_TYPES,
  doesNotPublishReceiver: true,
});

// Receiver type names for the two WebRTC/WebSocket host wrappers. Both the
// qualified storage type and the interface name a declaration site spells
// (`index.d.ts` names the instance interfaces `WebSocketInstance` /
// `RTCPeerConnectionInstance`; the bare `WebSocket` / `RTCPeerConnection` are
// the ambient CONSTRUCTOR globals), the same join every list here states.
const WEB_SOCKET_RECEIVER_TYPES = ["gea::host::WebSocket", "WebSocketInstance"];

const RTC_PEER_CONNECTION_RECEIVER_TYPES = [
  "gea::host::RTCPeerConnection",
  "RTCPeerConnectionInstance",
];

// Receiver type names for the node an event names as its target. The engine
// hands `gea::framework::events::EventTarget` (a node id plus attribute
// accessors), which is what `InputEvent.target` / `.currentTarget` -- declared
// as `InputEventTarget` in index.d.ts -- actually are at runtime.
const EVENT_TARGET_RECEIVER_TYPES = [
  "gea::framework::events::EventTarget",
  "InputEventTarget",
  "PressEventTarget",
];

// Receiver type names for a concrete `gea::host::GeaEmbeddedImage` value: the
// qualified storage type, the unqualified TS interface name, and the `LoadedImage`
// alias used by app code (TS resolves the alias, but list it defensively).
const IMAGE_RECEIVER_TYPES = [
  "gea::host::GeaEmbeddedImage",
  "GeaEmbeddedImage",
  "LoadedImage",
];

// Receiver type names for `gea_ir::ImageData565` (ctx.createImageData565).
const IMAGE_DATA_565_RECEIVER_TYPES = ["gea_ir::ImageData565", "ImageData565"];

const DISPLAY_NO_THROW_METHODS = [
  "getBrightness",
  "setBrightness",
  "getDevicePixelRatio",
  "setDevicePixelRatio",
  "getFrameIntervalMs",
  "setFrameIntervalMs",
  "getFrameRate",
  "setFrameRate",
  "getOrientation",
  "setOrientation",
  "getSupportedOrientations",
  "setSupportedOrientations",
  "getAutoRotate",
  "setAutoRotate",
  "setVSync",
  "setTextRasterCache",
  "getPixelFormat",
  "setPixelFormat",
  "getPanelPixelFormat",
  "getSupportedPixelFormats",
  "setAA",
  "setFlushConfig",
  "invalidate",
  "setMemoryConfig",
  "setEpaperRefreshConfig",
  "epaperFullRefresh",
  "sleep",
  "wake",
  "awake",
];

const MEMORY_NO_THROW_METHODS = [
  "internalFree",
  "internalLargestFreeBlock",
  "internalMinimumFree",
  "psramFree",
  "currentTaskStackHighWaterMark",
  "geaMainStackBytes",
  "geaInitStackBytes",
  "appFrameStackWords",
  "appFrameStackBytes",
  "displayFlushConfiguredRows",
  "displayFlushConfiguredDepth",
  "displayFlushBufferMaxBytes",
  "displayFlushRows",
  "displayFlushDepth",
  "displayFlushBufferBytes",
  "beginInternal",
  "endInternal",
];

const HOST_NATIVE_CALLABLE_SIDECARS: NonNullable<
  HostShimDefinitions["frameworkProtocols"]
> = [
  ...(
    [
      ["reactive-text-value", "reactiveTextValue", 3],
      ["reactive-text", "reactiveText", 3],
      ["reactive-attr", "reactiveAttr", 4],
      ["reactive-class", "reactiveClass", 3],
      ["reactive-class-name", "reactiveClassName", 3],
      ["reactive-style", "reactiveStyle", 3],
      ["reactive-style-prop", "reactiveStyleProp", 4],
      ["reactive-bool-attr", "reactiveBoolAttr", 4],
      ["reactive-bool", "reactiveBool", 4],
      ["reactive-value-read", "reactiveValueRead", 3],
      ["reactive-value", "reactiveValue", 3],
      ["reactive-html", "reactiveHtml", 3],
    ] as const
  ).map(([id, exportName, parameterIndex]) => ({
    kind: "host-native-callable-sidecar-v1" as const,
    semanticCategory: "framework-protocol" as const,
    id: `gea.host-native-callable.${id}`,
    version: 1 as const,
    payload: {
      callable: { moduleSpecifier: "/", exportName },
      operations: {
        disposerContainedCallbacks: { parameterIndices: [parameterIndex] },
        structuralDynamicParameters: [
          {
            parameterIndex: 2,
            structuralType: "object" as const,
            transport: "declared-dynamic" as const,
          },
        ],
      },
    },
  })),
  {
    kind: "host-native-callable-sidecar-v1",
    semanticCategory: "framework-protocol",
    id: "gea.host-native-callable.conditional",
    version: 1,
    payload: {
      callable: { moduleSpecifier: "/", exportName: "conditional" },
      operations: {
        structuralDynamicParameters: [
          {
            parameterIndex: 3,
            structuralType: "object",
            transport: "declared-dynamic",
          },
        ],
        retainedCleanupLifecycle: {
          disposerParameterIndex: 2,
          registrationTarget: {
            owner: {
              moduleSpecifier: "/runtime/disposer.ts",
              exportName: "Disposer",
            },
            instanceMethod: "add",
          },
          cleanupParameterIndex: 0,
        },
      },
    },
  },
  {
    kind: "host-native-callable-sidecar-v1",
    semanticCategory: "framework-protocol",
    id: "gea.host-native-callable.with-tracking",
    version: 1,
    payload: {
      callable: { moduleSpecifier: "/", exportName: "withTracking" },
      operations: {
        disposerContainedCallbacks: { parameterIndices: [2] },
      },
    },
  },
  {
    kind: "host-native-callable-sidecar-v1",
    semanticCategory: "framework-protocol",
    id: "gea.host-native-callable.bind-apply",
    version: 1,
    payload: {
      callable: {
        moduleSpecifier: "/",
        exportName: "bind",
      },
      operations: {
        disposerContainedCallbacks: { parameterIndices: [3] },
      },
    },
  },
  {
    kind: "host-native-callable-sidecar-v1",
    semanticCategory: "framework-protocol",
    id: "gea.host-native-callable.delegate-click",
    version: 1,
    payload: {
      callable: {
        moduleSpecifier: "/",
        exportName: "delegateClick",
      },
      operations: {
        disposerContainedCallbacks: { parameterIndices: [1] },
        callableExpandoProperties: [
          {
            key: "__gc",
            receiverTypes: ["gea::embedded::ui::NodeHandle"],
            receiverRole: "host-native-handle",
            valueRole: "callable",
            parameterTransports: [
              {
                kind: "dynamic-record",
                protocolId: "gea.pointer-event-record-v1",
              },
            ],
          },
        ],
        dataExpandoProperties: [
          {
            key: "__gdc",
            receiverTypes: ["gea::embedded::ui::Document"],
            receiverRole: "host-native-handle",
            valueRole: "dynamic",
          },
        ],
      },
    },
  },
];

export function createGeaHostShims(): HostShimDefinitions {
  const declarations = { ...geaHostExternDeclarations };
  function domBinding(receiverTypes: string[], emit: string): NativeMemberBinding {
    declarations[emit] = [...geaHostDeclarations, '#include "gea/dom_bindings.h"'];
    return { receiverTypes, returnType: "void", emit };
  }
  const classListMutation = (method: "add" | "remove") =>
    domBinding(["gea::embedded::ui::ClassList"], `gea_ir::domClassListMutation<${method === "add"}>({receiver})({args})`);
  const eventPropertySetter = (type: string) =>
    domBinding(NODE_HANDLE_RECEIVER_TYPES, `gea_ir::domSetEventProperty({receiver}, ${JSON.stringify(type)}, {value})`);

  return extendAudioWorkletShims(
    extendWorkerShims(
      extendLottieShims(extendRtcShims({
        commonJsGlobals: Object.fromEntries(
          (["require", "exports", "module"] as const).map((global) => [
            global,
            {
              global,
              declarationName: global,
              declarationFileName: fileURLToPath(
                new URL("../commonjs-wrapper.d.ts", import.meta.url),
              ),
            },
          ]),
        ),
        // Gea embedded has no dynamic Symbol type: a `unique symbol` const used as a
        // property key lowers to its named string key (`__sym_<name>`) and well-known
        // symbol protocols read named members, so nothing boxes to a `gea_cpp_value`
        // symbol. (The general TypeScript/test262 path leaves this off.)
        lowerSymbolsAsNamedMembers: true,
        // On the gea embedded/IR backend a rendered node IS a `NodeHandle` (a typed
        // id into the retained UI tree). The DOM-shaped `Node`/`Element`/… types the
        // gea runtime is written against all lower to that one concrete handle, so
        // component templates flow as `NodeHandle` end-to-end with no `gea_cpp_value`
        // record bridge.
        nativeNonNullableCarriers: ["gea::host::DocumentFacade", "gea::host::SelectionFacade", TOUCH_POINT],
        nativeReferenceIdentities: [
          "gea::host::WindowFacade",
          "gea::embedded::ui::NodeHandle",
          "gea::embedded::ui::ChildNodeList",
          "gea::embedded::ui::ElementTagCollection",
          "gea::framework::events::EventTarget",
          "gea::framework::events::PointerEvent",
        ],
        nativeTypes: {
          // Both document and window.document can flow through native cells.
          // Their facade names the engine singleton without constructing it.
          Document: "gea::host::DocumentFacade",
          Node: "gea::embedded::ui::NodeHandle",
          NodeList: "gea::embedded::ui::ChildNodeList",
          HTMLCollection: "gea::embedded::ui::ElementTagCollection",
          ChildNode: "gea::embedded::ui::NodeHandle",
          ParentNode: "gea::embedded::ui::NodeHandle",
          HTMLSelectElement: "gea::embedded::ui::NodeHandle",
          HTMLOptionElement: "gea::embedded::ui::NodeHandle",
          HTMLOutputElement: "gea::embedded::ui::NodeHandle",
          HTMLDetailsElement: "gea::embedded::ui::NodeHandle",
          OptionConstructor: "gea::embedded::ui::NodeHandle",
          Element: "gea::embedded::ui::NodeHandle",
          HTMLElement: "gea::embedded::ui::NodeHandle",
          DOMTokenList: "gea::embedded::ui::ClassList",
          DocumentFragment: "gea::embedded::ui::NodeHandle",
          Text: "gea::embedded::ui::NodeHandle",
          Comment: "gea::embedded::ui::NodeHandle",
          // An event target IS a DOM node on this backend; without this mapping
          // `event.target` flows as a boxed __gea_type_EventTarget record that won't
          // convert to NodeHandle (delegate-click assigns it to one).
          EventTarget: "gea::embedded::ui::NodeHandle",
          // The event a listener DECLARES (`onTouchMove={e => pan(e.clientX,
          // e.clientY)}`). One native struct backs every gea event -- the engine
          // hands `gea::framework::events::PointerEvent&` to every listener it
          // dispatches, and that struct already carries the full surface these
          // interfaces declare (`clientX`/`clientY`/`x`/`y`/`pageX`/`pageY`/
          // `screenX`/`screenY`/`pointerId`/`target`/`currentTarget`/`touches`).
          // So this is the same "one runtime type, many declared names" join the
          // DOM-alias rows above already state, not several carriers.
          //
          // Without these rows an event PARAMETER has no carrier at all, so the
          // emitter registered the handler as an arity-1 callable it could not
          // call: the runtime's listener overload refused at dispatch. And because
          // that refusal registered on the node rather than the body, the engine --
          // which dispatches to the hit-test target and does not walk ancestors --
          // never reached it either. A wrapper `<div>`'s drag handlers received
          // nothing, silently, and the app just did not respond.
          PointerEvent: "gea::framework::events::PointerEvent",
          PressEvent: "gea::framework::events::PointerEvent",
          PressEventArgument: "gea::framework::events::PointerEvent",
          TouchEvent: "gea::framework::events::PointerEvent",
          RotaryEvent: "gea::framework::events::PointerEvent",
          // `onWheel={e => ...}` -- the engine dispatches the same struct with
          // its wheel fields (`deltaX`/`deltaY`/`phase`...) filled by the host.
          WheelEvent: "gea::framework::events::PointerEvent",
          // The base interface, for `onScroll={e => ...}` and any listener typed by
          // `EventTarget.addEventListener`. Without it `e` lowered to a synthesized
          // record the listener adapter cannot build from `PointerEvent&`, so the
          // app aborted on the first scroll.
          Event: "gea::framework::events::PointerEvent",
          TouchPoint: TOUCH_POINT,
          // The text-input half of the same join. `onInput={e => ...}` /
          // `onKeyDown={e => ...}` declare `InputEvent` / `KeyEvent` (index.d.ts),
          // and the engine dispatches the SAME `PointerEvent&` for them: the macOS
          // text bridge writes the edited string into the node's `value` attribute
          // and posts `PointerEventType::Input` with `targetId` set
          // (`apple/targets/macos/main/macos_renderer.mm`), and the keydown path
          // fills `keyCode`. Without these two rows the handler parameter had no
          // carrier, so it lowered to a synthesized record
          // (`std::shared_ptr<gea_record_type_NNN>`) that
          // `gea::jsx::detail::addNodeListener` cannot construct from a
          // `PointerEvent&` -- its `if constexpr` fell to the `std::abort()` arm and
          // the app died on the first keystroke in any `<input>` / `<textarea>`.
          InputEvent: "gea::framework::events::PointerEvent",
          KeyEvent: "gea::framework::events::PointerEvent",
          MouseEvent: "gea::framework::events::PointerEvent",
          KeyboardEvent: "gea::framework::events::PointerEvent",
          InputEventTarget: "gea::framework::events::EventTarget",
          GeaWindow: "gea::host::WindowFacade",
          GeaHTMLIFrameElementInterface: "gea::host::HTMLIFrameElementInterface",
          GeaHTMLInputElementInterface: "gea::host::HTMLInputElementInterface",
          GeaHTMLTextAreaElementInterface: "gea::host::HTMLTextAreaElementInterface",
          GeaHTMLCanvasElementInterface: "gea::host::HTMLCanvasElementInterface",
          GeaDocumentSelection: "gea::host::SelectionFacade",
          PressEventTarget: "gea::framework::events::EventTarget",
          // gea-embedded's own element interfaces (index.d.ts) — without these a
          // `Component<GeaCanvasElement>`'s `this.el` lowers to a record-alias struct
          // of std::functions whose boxed form has no `__gea_node_id`, so
          // `getContext('2d')` binds a CanvasRenderingContext2D to node -1 and every
          // draw silently no-ops (black screen, zero flush).
          GeaNode: "gea::embedded::ui::NodeHandle",
          GeaElement: "gea::embedded::ui::NodeHandle",
          GeaCanvasElement: "gea::embedded::ui::NodeHandle",
          GeaCameraElement: "gea::embedded::ui::NodeHandle",
          // `<virtual-list>`'s own element interface (index.d.ts). Same family and
          // same reason as the three above: without the mapping a
          // `VirtualListElement | null` field is not a node at all, and its
          // `rowHeight`/`scrollTop` reads fall to the dynamic path.
          VirtualListElement: "gea::embedded::ui::NodeHandle",
          ButtonElement: "gea::embedded::ui::NodeHandle",
          InputElement: "gea::embedded::ui::NodeHandle",
          HTMLInputElement: "gea::embedded::ui::NodeHandle",
          HTMLTextAreaElement: "gea::embedded::ui::NodeHandle",
          HTMLCanvasElement: "gea::embedded::ui::NodeHandle",
          HTMLButtonElement: "gea::embedded::ui::NodeHandle",
          HTMLDivElement: "gea::embedded::ui::NodeHandle",
          // The result of `fetch(...)` flows as the concrete C++ struct (which carries
          // `ok`/`status`/`body` data members plus `text()`/`bytes()`/`arrayBuffer()`
          // methods), not a `gea_cpp_value` record — so `await fetch(url).arrayBuffer()`
          // hands the raw body bytes straight to `loadImage` with no boxing.
          FetchResponse: "gea::host::FetchResponse",
          // `response.headers` is its own concrete struct, so `headers.get(name)` and
          // `headers.has(name)` are direct native calls and nothing is boxed.
          FetchHeaders: "gea::host::FetchHeaders",
          // Device-hosted HTTP server handle (Node-style `http.createServer`). Keeps
          // `const server = http.createServer(...)` a concrete `gea::host::HttpServer`
          // (a thin handle) so `server.listen(...)` / `server.close()` lower to direct
          // native calls instead of boxing into a gea_cpp_value record.
          HttpServer: "gea::host::HttpServer",
          // `loadImage(...)` yields this concrete handle (id + cached width/height/
          // frameCount/isAnimated + play/pause/seek/dispose methods), so decoded
          // images — including a `GeaEmbeddedImage[]` tile cache — flow as native
          // structs with no `gea_cpp_value` boxing. `canvasImageId` reads `.id`.
          GeaEmbeddedImage: "gea::host::GeaEmbeddedImage",
          // `ctx.createImageData565(w, h)` yields this record (width, height, the
          // `data16` Uint16Array, and the image-store slot it is drawn through);
          // see `imageData565InteropSource` in cpp-ir.ts.
          Path2D: "gea::embedded::ui::Path2D",
          CanvasPattern: "gea::embedded::ui::CanvasPattern",
          CanvasAttributes: "gea::embedded::ui::CanvasAttributes",
          CanvasMatrix: "gea::embedded::ui::CanvasMatrix",
          CanvasGradient: "gea::embedded::ui::CanvasGradient",
          ImageData: "gea_ir::CanvasImageData",
          ImageData565: "gea_ir::ImageData565",
          TextMetrics: "gea::embedded::ui::CanvasTextMetrics",
          // `touch.read()` yields this concrete {touching,x,y} struct. Without the
          // native mapping the binding boxes it to a gea_cpp_value whose fields the
          // host struct can't expose, so `sample.touching` reads nullish — the device
          // touch poll then clears every frame and on-screen buttons never register.
          TouchSample: "gea::host::TouchSample",
          GeolocationCoordinates: "gea::host::GeolocationCoordinates",
          GeolocationPosition: "gea::host::GeolocationPosition",
          GeolocationPositionError: "gea::host::GeolocationPositionError",
          PositionOptions: "gea::host::GeolocationOptions",
          MediaStream: "gea::host::MediaStream",
          MediaStreamTrack: "gea::host::MediaStreamTrack",
          MediaRecorder: "gea::host::MediaRecorder",
          MediaRecorderDataAvailableEvent: "gea::host::MediaRecorderDataEvent",
          MediaRecorderErrorEvent: "gea::host::MediaRecorderErrorEvent",
          GeaAudioBlob: "gea::host::GeaAudioBlob",
          // `navigator.mediaDevices.enumerateDevices()` rows: a plain struct of four strings.
          MediaDeviceInfo: "gea::host::MediaDeviceInfo",
          HTMLAudioElement: "gea::host::HTMLAudioElement",
          DOMRect: "gea::host::DOMRect",
          // `Display.safeAreaInsets`: four doubles read from the engine.
          SafeAreaInsets: "gea::host::SafeAreaInsets",
          NativeComputedStyle: "gea::embedded::ui::NativeComputedStyle",
          GeaMediaQueryMatch: "gea::embedded::ui::MediaQueryMatch",
          GeaNetworkInformation: "gea::host::NetworkInformation",
          GeaPerformance: "gea::host::PerformanceFacade",
          GeaResourceTiming: "gea::host::ResourceTiming",
          HTMLVideoElement: "gea::host::HTMLVideoElement",
          // The three ambient CONSTRUCTOR interfaces (`declare var Audio:
          // AudioConstructor`, etc.) share their instance type's own carrier
          // above: `new Audio(...)` and every `audio.play()` afterward flow
          // through the identical `gea::host::HTMLAudioElement`, so this is the
          // same "one runtime type, many declared names" join the file's other
          // DOM-alias rows already state (see `NODE_HANDLE_RECEIVER_TYPES`'s own
          // comment) — never a second, constructor-only C++ type. See
          // `nativeConstructors` below for the actual `new` spelling.
          AudioConstructor: "gea::host::HTMLAudioElement",
          MediaStreamConstructor: "gea::host::MediaStream",
          MediaRecorderConstructor: "gea::host::MediaRecorder",
          AudioContext: "gea::host::AudioContext",
          AudioDestinationNode: "gea::host::AudioDestinationNode",
          AudioParam: "gea::host::AudioParam",
          OscillatorNode: "gea::host::OscillatorNode",
          AudioBuffer: "gea::host::AudioBuffer",
          AudioBufferSourceNode: "gea::host::AudioBufferSourceNode",
          // A colour already in the board's native pixel (`rgb565()` -> constexpr
          // `pixel::nativeColorValue`). Keep it wrapped as `NativeColor` instead of
          // aliasing it to `native_t`: on RGBA8888 targets `native_t` is uint32_t, the
          // same C++ type as `Uint32Array` authored 0xRRGGBBAA colours. The wrapper
          // preserves the zero-cost native palette path without letting plain JS
          // numbers masquerade as native pixels.
          Rgb565: "gea::framework::graphics::pixel::NativeColor",
          // Raw byte buffers are native vectors, end to end. Without this mapping a
          // `Uint8Array` binding (e.g. `const bytes: Uint8Array = await
          // res.arrayBuffer()`) stores as gea_cpp_value, which boxes EVERY BYTE into a
          // ~292-byte gea_cpp_value at the conversion boundary — a 25 KB PNG tile
          // becomes a ~7 MB contiguous temporary that fragments PSRAM and aborts on
          // device. `FetchResponse.bytes()/arrayBuffer()` and the `image.loadBytes*` /
          // `image.writeFile` host methods already speak std::vector<std::uint8_t>
          // natively, so with this mapping the whole fetch→decode→write path is
          // zero-boxing.
          Uint8Array: "std::vector<std::uint8_t>",
          ArrayBuffer: "std::vector<std::uint8_t>",
          // Real, unboxed handle wrappers already shipped for the device target
          // (packages/host/include/host/websocket.h, rtc.h) -- nativeHandle plus
          // real methods (send/close, addTrack/createOffer/setLocalDescription/...)
          // and mutable on-event property slots. Instance and constructor share
          // one carrier, the same "one runtime type, many declared names" join
          // HTMLAudioElement/AudioConstructor already state above.
          WebSocket: "gea::host::WebSocket",
          WebSocketConstructor: "gea::host::WebSocket",
          RTCPeerConnection: "gea::host::RTCPeerConnection",
          RTCPeerConnectionConstructor: "gea::host::RTCPeerConnection",
          // The INSTANCE interfaces, which are the names an app actually annotates
          // with: `index.d.ts` declares the globals as
          // `const WebSocket: WebSocketConstructor` /
          // `const RTCPeerConnection: RTCPeerConnectionConstructor`, so
          // `WebSocket`/`RTCPeerConnection` above are value names this table --
          // keyed by TYPE name -- never matches, and `WebSocketInstance` /
          // `RTCPeerConnectionInstance` are what a declaration site spells
          // (`shared/Dialer/store.tsx`: `pc: RTCPeerConnectionInstance | null`).
          // Without these rows the constructor call emitted the right host type and
          // the variable holding it derived a synthesized record, so clang rejected
          // `v33 = gea::host::RTCPeerConnection(...)` -- "no known conversion to
          // Ref<gea_record_type_265>" -- on a program with zero refusals.
          WebSocketInstance: "gea::host::WebSocket",
          RTCPeerConnectionInstance: "gea::host::RTCPeerConnection",
          ...CSS_STYLE_DECLARATION_NATIVE_TYPES,
        },
        // `new <AmbientConstructor>(...)` spellings for the three WebAudio/media
        // constructors above — real `gea::host` constructors already shipped for
        // the device target (`packages/host/include/host/audio.h`,
        // `.../media.h`), so this states the call rather than adding any new C++.
        // Keyed by the CONSTRUCTOR interface's own declared name (see
        // `nativeConstructors`'s own field comment, types.ts, for why).
        nativeConstructors: {
          Path2D: "gea::embedded::ui::Path2D::create({args})",
          DOMRect: "gea::host::DOMRect::create({args})",
          // `new Option(text, value)`: an <option> with that text and value attribute.
          OptionConstructor:
            "([&](const std::string& gea_text, const std::string& gea_value) { auto gea_option = gea::embedded::ui::Document::instance().createElement(\"option\"); gea_option.setDomTextContent(gea_text.c_str()); gea_option.setAttribute(std::string(\"value\"), gea_value); return gea_option; }({args}))",
          // Creation allocates shared element state; the default native handle
          // remains null for nullable audio-element fields.
          AudioConstructor: "gea::host::HTMLAudioElement::create({args})",
          // A JS stream gets a valid, independently mutable container. The C++
          // default handle remains the null sentinel for nullable host results.
          MediaStreamConstructor:
            "gea::host::media::create_media_stream({args})",
          // `new MediaRecorder(stream, options?): MediaRecorder` -> the two-
          // argument constructor (media.h's `MediaRecorder(MediaStream, const
          // Options&)` template, `Options` deduced). A call that omits `options`
          // is padded the same way `AudioConstructor` pads `src` -- the templated
          // constructor reads only the members an actually-passed options object
          // states (`media::recorder_path_from_options`/`_mime_from_options`,
          // both SFINAE'd on `requires { options.path/mimeType; }`), so a padded
          // placeholder with neither member compiles and falls to the same
          // default path/mimeType the JS call's own omission means.
          MediaRecorderConstructor: "gea::host::MediaRecorder({arg0}, {arg1})",
          // `new WebSocket(url: string): WebSocket` -> `WebSocket(NativeWebSocketHandle)`
          // wrapping `gea::host::websocket::create_handle(const std::string&)`
          // (websocket.h). One argument, no padding needed -- the declared
          // constructor takes `url` as required.
          WebSocketConstructor:
            "gea::host::WebSocket(gea::host::websocket::create_handle({args}))",
          // Standard RTC construction and object members are installed by extendRtcShims.
        },
        hostGlobalObjects: {
          performance: "gea::host::performance",
          document: "gea::host::documentValue",
          navigator: "gea::host::navigator",
          window: "gea::host::window",
          // `localStorage` (a browser global, no import) resolves to the persistent
          // NVS-backed facade rather than the standalone in-memory runtime store. This
          // also makes the `localStorage.length` property read lower to the facade.
          localStorage: "gea::host::Storage",
          HTMLInputElement: "gea::host::htmlInputElementInterface",
          HTMLTextAreaElement: "gea::host::htmlTextAreaElementInterface",
          HTMLCanvasElement: "gea::host::htmlCanvasElementInterface",
        },
        hostInstanceTests: {
          "gea::host::HTMLIFrameElementInterface": "gea::host::isHtmlIFrame",
          "gea::host::HTMLInputElementInterface": "gea::host::isHtmlInput",
          "gea::host::HTMLTextAreaElementInterface": "gea::host::isHtmlTextArea",
          "gea::host::HTMLCanvasElementInterface": "gea::host::isHtmlCanvas",
        },
        // The C++ type of each object named above, read off the host's own headers
        // (`packages/host/include/host/{navigator,window,storage}.h`). See
        // `HostShimDefinitions.hostGlobalObjectTypes` for why the value spelling
        // alone is not enough.
        hostGlobalObjectTypes: {
          performance: "gea::host::PerformanceFacade",
          document: "gea::host::DocumentFacade",
          // `inline constexpr Navigator navigator{}` -- navigator.h.
          navigator: "gea::host::Navigator",
          // `inline constexpr WindowFacade window{}` -- window.h.
          window: "gea::host::WindowFacade",
          // `inline StorageFacade Storage` -- storage.h. The global is spelled
          // `gea::host::Storage` and its type is `gea::host::StorageFacade`; the
          // two names differ here where they coincide for the other two rows,
          // which is precisely why this table cannot be derived from its sibling.
          localStorage: "gea::host::StorageFacade",
          HTMLInputElement: "gea::host::HTMLInputElementInterface",
          HTMLTextAreaElement: "gea::host::HTMLTextAreaElementInterface",
          HTMLCanvasElement: "gea::host::HTMLCanvasElementInterface",
        },
        hostNamespaces: {
          CSS: "gea::host::css",
          Node: "gea::embedded::ui::DocumentPosition",
          navigator: "gea::host::navigator",
          // Fixed singleton member paths are native host calls, alongside its value carrier.
          window: "gea::host::window",
          image: "image",
          // Async tile/image loader (second-core worker: SD read -> HTTP fetch ->
          // decode, drained per frame). See packages/core/host/tile_loader.h.
          tiles: "tiles",
          touch: "touch",
          apps: "apps",
          Apps: "gea::host::apps",
          BLE: "gea::host::navigator.bluetooth",
          bluetooth: "gea::host::navigator.bluetooth",
          Geolocation: "gea::host::navigator.geolocation",
          geolocation: "gea::host::navigator.geolocation",
          WiFi: "gea::host::navigator.wifi",
          wifi: "gea::host::navigator.wifi",
          http: "gea::host::http",
          __gea_http: "gea::host::http",
          Accelerometer: "Accelerometer",
          __gea_Accelerometer: "gea::host::Accelerometer",
          Camera: "gea::host::Camera",
          __gea_Camera: "gea::host::Camera",
          Display: "gea::host::Display",
          display: "gea::host::Display",
          Memory: "gea::host::Memory",
          memory: "gea::host::Memory",
          Input: "gea::host::Input",
          // `Gpio` itself is a TS class (core runtime/gpio.ts) over `__gea_Gpio`.
          Buttons: "gea::host::Buttons",
          Led: "gea::host::Led",
          Clock: "gea::host::Clock",
          Cryptography: "gea::host::Cryptography",
          __gea_Cryptography: "gea::host::Cryptography",
          Opus: "gea::host::Opus",
          __gea_Opus: "gea::host::Opus",
          Files: "gea::host::Files",
          __gea_Files: "gea::host::Files",
          MenuBar: "gea::host::MenuBar",
          __gea_MenuBar: "gea::host::MenuBar",
          Haptics: "gea::host::Haptics",
          BackgroundSession: "gea::host::BackgroundSession",
          Profiler: "gea::host::Profiler",
          Battery: "gea::host::Battery",
          Notify: "gea::host::Notify",
          DeviceControl: "gea::host::DeviceControl",
          nativeBench: "gea::host::native_bench",
          epubArchive: "gea::host::epub_archive",
          deviceInfo: "gea::host::device_info",
          gea3dNative: "gea::host::gea3d",
          __gea_Audio: "audio",
          __gea_Display: "gea::host::Display",
          __gea_Memory: "gea::host::Memory",
          __gea_Input: "gea::host::Input",
          __gea_Gpio: "gea::host::Gpio",
          // `Menu`/`MenuItem` are TS classes (core runtime/menu.ts) over `__gea_Menu`.
          __gea_Menu: "gea::host::Menu",
          __gea_Buttons: "gea::host::Buttons",
          __gea_LoRaWAN: "gea::host::LoRaWAN",
          __gea_LoRa: "gea::host::LoRa",
          __gea_EspNow: "gea::host::EspNow",
          __gea_Ieee802154: "gea::host::Ieee802154",
          __gea_UsbDrive: "gea::host::UsbDrive",
          __gea_BluetoothSpeaker: "gea::host::BluetoothSpeaker",
          __gea_Magnetometer: "gea::host::Magnetometer",
          __gea_I2C: "gea::host::I2C",
          __gea_DevicePower: "gea::host::DevicePower",
          __gea_Uart: "gea::host::Uart",
          __gea_Led: "gea::host::Led",
          __gea_Clock: "gea::host::Clock",
          __gea_Haptics: "gea::host::Haptics",
          __gea_BackgroundSession: "gea::host::BackgroundSession",
          __gea_Profiler: "gea::host::Profiler",
          __gea_Battery: "gea::host::Battery",
          __gea_Notify: "gea::host::Notify",
          PhoneLink: "gea::host::PhoneLink",
          __gea_PhoneLink: "gea::host::PhoneLink",
          LocalNotifications: "gea::host::LocalNotifications",
          __gea_LocalNotifications: "gea::host::LocalNotifications",
          NotificationRelay: "gea::host::NotificationRelay",
          __gea_NotificationRelay: "gea::host::NotificationRelay",
          Simd: "gea::host::Simd",
          __gea_Simd: "gea::host::Simd",
          __gea_DeviceControl: "gea::host::DeviceControl",
          // `console` is a PATH, not a value. An app that declares its own
          // `declare const console: { log(message: string): void }` (several in
          // `examples/` do, in their `env.d.ts`) gives the global an anonymous
          // object type, so no protocol named `Console` matches it and a compiler
          // with only that declaration to go on materializes a record global --
          // `extern std::shared_ptr<gea_record_type_222> console;`, which nothing
          // defines and which surfaces only at link. Stating the path here is the
          // package answering for its own host, the same way `window` and
          // `navigator` are answered above.
          console: "gea::host::console",
        },
        hostNamespaceIdentities: {
          Display: { moduleSpecifier: "/", exportName: "Display" },
        },
        hostNamespaceMethods: {
          performance: {
            now: "gea::host::performance.now",
            getEntriesByType: "gea::host::performance.getEntriesByType",
          },
          CSS: {
            escape: "gea::host::css::escape",
          },
          window: {
            addEventListener: "gea::host::window.addEventListener",
            getSelection: "gea::host::window.getSelection",
            removeEventListener: "gea::host::window.removeEventListener",
            setTimeout: "gea::host::setTimeout",
            clearTimeout: "gea::host::clearTimeout",
            setInterval: "gea::host::setInterval",
            clearInterval: "gea::host::clearInterval",
            requestAnimationFrame: "gea::host::requestAnimationFrame",
          },
          // Free functions in `gea::host::console` (geatsc's `gea_runtime.h`
          // declares them unconditionally, outside any `GEA_HOST_DECLARED` guard,
          // so they are reachable from a gea build too). `warn` writes to stderr, as
          // Node does. `info`/`debug` are deliberately absent: no runtime function backs them, and a member no
          // row claims is refused by name rather than silently accepted.
          console: {
            log: "gea::host::console::log",
            error: "gea::host::console::error",
            warn: "gea::host::console::warn",
          },
          "navigator.mediaDevices": {
            getUserMedia: "gea::host::media::get_user_media_audio",
            enumerateDevices: "gea::host::media::enumerate_devices",
          },
          nativeBench: {
            loopOverhead: "gea::host::native_bench::loopOverhead",
            arrayRead: "gea::host::native_bench::arrayRead",
            arrayWrite: "gea::host::native_bench::arrayWrite",
            closure: "gea::host::native_bench::closure",
            methodCalls: "gea::host::native_bench::methodCalls",
            mathIntensive: "gea::host::native_bench::mathIntensive",
            modulo: "gea::host::native_bench::modulo",
            factorial: "gea::host::native_bench::factorial",
            fibonacci: "gea::host::native_bench::fibonacci",
            nestedLoops: "gea::host::native_bench::nestedLoops",
            matrixMultiply: "gea::host::native_bench::matrixMultiply",
            mandelbrot: "gea::host::native_bench::mandelbrot",
            binaryTrees: "gea::host::native_bench::binaryTrees",
            primeSieve: "gea::host::native_bench::primeSieve",
            stringConcat: "gea::host::native_bench::stringConcat",
            objectCreate: "gea::host::native_bench::objectCreate",
            jsonStringify: "gea::host::native_bench::jsonStringify",
            jsonParse: "gea::host::native_bench::jsonParse",
            ttfFontReady: "gea::host::native_bench::ttfFontReady",
            ttfFontBytes: "gea::host::native_bench::ttfFontBytes",
            ttfCMalloc64: "gea::host::native_bench::ttfCMalloc64",
            ttfScaleForSize: "gea::host::native_bench::ttfScaleForSize",
            ttfGlyphIndex: "gea::host::native_bench::ttfGlyphIndex",
            ttfGlyphAdvance: "gea::host::native_bench::ttfGlyphAdvance",
            ttfGlyphWidth: "gea::host::native_bench::ttfGlyphWidth",
            ttfGlyphHeight: "gea::host::native_bench::ttfGlyphHeight",
            ttfShapeCount: "gea::host::native_bench::ttfShapeCount",
            ttfShapeChecksum: "gea::host::native_bench::ttfShapeChecksum",
            ttfFlattenGlyph: "gea::host::native_bench::ttfFlattenGlyph",
            ttfRasterEmptyStatic:
              "gea::host::native_bench::ttfRasterEmptyStatic",
            ttfManualBoxStatic: "gea::host::native_bench::ttfManualBoxStatic",
            ttfSortEdgesStatic: "gea::host::native_bench::ttfSortEdgesStatic",
            ttfScanEdgesStatic: "gea::host::native_bench::ttfScanEdgesStatic",
            ttfRasterBoxSimple: "gea::host::native_bench::ttfRasterBoxSimple",
            ttfRasterBoxStatic: "gea::host::native_bench::ttfRasterBoxStatic",
            ttfRasterGlyphStatic:
              "gea::host::native_bench::ttfRasterGlyphStatic",
            ttfSpecimenWidth: "gea::host::native_bench::ttfSpecimenWidth",
            ttfSpecimenHeight: "gea::host::native_bench::ttfSpecimenHeight",
            ttfSpecimenReady: "gea::host::native_bench::ttfSpecimenReady",
            ttfSpecimenColumnBits:
              "gea::host::native_bench::ttfSpecimenColumnBits",
            ttfColdGlyph: "gea::host::native_bench::ttfColdGlyph",
            ttfColdRun: "gea::host::native_bench::ttfColdRun",
            ttfCachedRun: "gea::host::native_bench::ttfCachedRun",
          },
          epubArchive: {
            inflateRaw: "gea::host::epub_archive::inflateRaw",
            parse: "gea::host::epub_archive::parse",
            meta: "gea::host::epub_archive::meta",
            chapter: "gea::host::epub_archive::chapter",
            readTextFile: "gea::host::epub_archive::readTextFile",
            writeTextFile: "gea::host::epub_archive::writeTextFile",
            coverBytes: "gea::host::epub_archive::coverBytes",
            cacheCover: "gea::host::epub_archive::cacheCover",
            thumbnailCover: "gea::host::epub_archive::thumbnailCover",
            imageBytes: "gea::host::epub_archive::imageBytes",
          },
          deviceInfo: {
            deviceId: "gea::host::device_info::deviceId",
            platform: "gea::host::device_info::platform",
            chipModel: "gea::host::device_info::chipModel",
            chipArch: "gea::host::device_info::chipArch",
            chipRevision: "gea::host::device_info::chipRevision",
            cores: "gea::host::device_info::cores",
            cpuMhz: "gea::host::device_info::cpuMhz",
            flashSizeBytes: "gea::host::device_info::flashSizeBytes",
            ramSizeBytes: "gea::host::device_info::ramSizeBytes",
            uniqueId: "gea::host::device_info::uniqueId",
            osVersion: "gea::host::device_info::osVersion",
            resetReason: "gea::host::device_info::resetReason",
            uptimeMs: "gea::host::device_info::uptimeMs",
            dieTemperatureC: "gea::host::device_info::dieTemperatureC",
          },
          gea3dNative: {
            createBuffer: "gea::host::gea3d::createBuffer",
            bufferDataF32: "gea::host::gea3d::bufferDataF32",
            bufferDataU32: "gea::host::gea3d::bufferDataU32",
            beginFrame: "gea::host::gea3d::beginFrame",
            ambientLight: "gea::host::gea3d::ambientLight",
            directionalLight: "gea::host::gea3d::directionalLight",
            drawElements: "gea::host::gea3d::drawElements",
            endFrame: "gea::host::gea3d::endFrame",
            stat: "gea::host::gea3d::stat",
            // The scene-graph engine (gea3d's three.js-style API): geometry,
            // materials and nodes live natively and one drawScene renders a frame.
            deleteBuffer: "gea::host::gea3d::deleteBuffer",
            createGeometry: "gea::host::gea3d::createGeometry",
            deleteGeometry: "gea::host::gea3d::deleteGeometry",
            geometryBuffers: "gea::host::gea3d::geometryBuffers",
            createMaterial: "gea::host::gea3d::createMaterial",
            deleteMaterial: "gea::host::gea3d::deleteMaterial",
            materialSet: "gea::host::gea3d::materialSet",
            createNode: "gea::host::gea3d::createNode",
            deleteNode: "gea::host::gea3d::deleteNode",
            nodeParent: "gea::host::gea3d::nodeParent",
            nodeTransform: "gea::host::gea3d::nodeTransform",
            nodeMatrix: "gea::host::gea3d::nodeMatrix",
            nodeFlags: "gea::host::gea3d::nodeFlags",
            nodeGeometry: "gea::host::gea3d::nodeGeometry",
            nodeInstances: "gea::host::gea3d::nodeInstances",
            nodeLight: "gea::host::gea3d::nodeLight",
            nodeLightTarget: "gea::host::gea3d::nodeLightTarget",
            cameraProjection: "gea::host::gea3d::cameraProjection",
            sceneEnvironment: "gea::host::gea3d::sceneEnvironment",
            renderOptions: "gea::host::gea3d::renderOptions",
            renderTarget: "gea::host::gea3d::renderTarget",
            createSurface: "gea::host::gea3d::createSurface",
            drawScene: "gea::host::gea3d::drawScene",
            raycast: "gea::host::gea3d::raycast",
            rayResult: "gea::host::gea3d::rayResult",
          },
          "navigator.geolocation": {
            hasFix: "gea::host::navigator.geolocation.hasFix",
            currentPosition: "gea::host::navigator.geolocation.currentPosition",
            coords: "gea::host::navigator.geolocation.coords",
            latitude: "gea::host::navigator.geolocation.latitude",
            longitude: "gea::host::navigator.geolocation.longitude",
            accuracy: "gea::host::navigator.geolocation.accuracy",
            getCurrentPosition:
              "gea::host::navigator.geolocation.getCurrentPosition",
            watchPosition: "gea::host::navigator.geolocation.watchPosition",
            clearWatch: "gea::host::navigator.geolocation.clearWatch",
          },
          tiles: {
            request: "gea::host::tiles.request",
            setNetworkAllowed: "gea::host::tiles.setNetworkAllowed",
            purgeQueued: "gea::host::tiles.purgeQueued",
            pruneLevels: "gea::host::tiles.pruneLevels",
            poll: "gea::host::tiles.poll",
            key: "gea::host::tiles.key",
            keyNum: "gea::host::tiles.keyNum",
            imageId: "gea::host::tiles.imageId",
            status: "gea::host::tiles.status",
          },
          image: {
            loadBytes: "gea::host::image.loadBytes",
            loadBytesOpaque: "gea::host::image.loadBytesOpaque",
            loadFile: "gea::host::image.loadFile",
            loadFileOpaque: "gea::host::image.loadFileOpaque",
            loadAssetPath: "gea::host::image.loadAssetPath",
            writeFile: "gea::host::image.writeFile",
            removeFile: "gea::host::image.removeFile",
            readFile: "gea::host::image.readFile",
            readMapArchive: "gea::host::image.readMapArchive",
            readFileRange: "gea::host::image.readFileRange",
            listFiles: "gea::host::image.listFiles",
            fetchBytes: "gea::host::image.fetchBytes",
            fetchText: "gea::host::image.fetchText",
            draw: "gea::host::image.draw",
            width: "gea::host::image.width",
            height: "gea::host::image.height",
            frameCount: "gea::host::image.frameCount",
            isAnimated: "gea::host::image.isAnimated",
            setPlaying: "gea::host::image.setPlaying",
            seek: "gea::host::image.seek",
            advance: "gea::host::image.advance",
            dispose: "gea::host::image.dispose",
          },
          touch: {
            read: "gea::host::touch.read",
          },
          apps: {
            launch: "gea::host::apps.launch",
          },
          Apps: {
            launch: "gea::host::apps.launch",
          },
          BLE: {
            init: "gea::host::navigator.bluetooth.init",
            enabled: "gea::host::navigator.bluetooth.enabled",
            setEnabled: "gea::host::navigator.bluetooth.setEnabled",
            startAdvertising: "gea::host::navigator.bluetooth.startAdvertising",
            stopAdvertising: "gea::host::navigator.bluetooth.stopAdvertising",
            connected: "gea::host::navigator.bluetooth.connected",
            bound: "gea::host::navigator.bluetooth.bound",
            batteryLevel: "gea::host::navigator.bluetooth.batteryLevel",
            mac: "gea::host::navigator.bluetooth.mac",
            deviceName: "gea::host::navigator.bluetooth.deviceName",
          },
          bluetooth: {
            init: "gea::host::navigator.bluetooth.init",
            enabled: "gea::host::navigator.bluetooth.enabled",
            setEnabled: "gea::host::navigator.bluetooth.setEnabled",
            startAdvertising: "gea::host::navigator.bluetooth.startAdvertising",
            stopAdvertising: "gea::host::navigator.bluetooth.stopAdvertising",
            connected: "gea::host::navigator.bluetooth.connected",
            bound: "gea::host::navigator.bluetooth.bound",
            batteryLevel: "gea::host::navigator.bluetooth.batteryLevel",
            mac: "gea::host::navigator.bluetooth.mac",
            deviceName: "gea::host::navigator.bluetooth.deviceName",
          },
          "navigator.bluetooth": {
            init: "gea::host::navigator.bluetooth.init",
            enabled: "gea::host::navigator.bluetooth.enabled",
            setEnabled: "gea::host::navigator.bluetooth.setEnabled",
            startAdvertising: "gea::host::navigator.bluetooth.startAdvertising",
            stopAdvertising: "gea::host::navigator.bluetooth.stopAdvertising",
            connected: "gea::host::navigator.bluetooth.connected",
            bound: "gea::host::navigator.bluetooth.bound",
            batteryLevel: "gea::host::navigator.bluetooth.batteryLevel",
            mac: "gea::host::navigator.bluetooth.mac",
            deviceName: "gea::host::navigator.bluetooth.deviceName",
          },
          "BLE.keyboard": {
            tap: "gea::host::navigator.bluetooth.keyboard.tap",
            down: "gea::host::navigator.bluetooth.keyboard.down",
            up: "gea::host::navigator.bluetooth.keyboard.up",
          },
          "bluetooth.keyboard": {
            tap: "gea::host::navigator.bluetooth.keyboard.tap",
            down: "gea::host::navigator.bluetooth.keyboard.down",
            up: "gea::host::navigator.bluetooth.keyboard.up",
          },
          "navigator.bluetooth.keyboard": {
            tap: "gea::host::navigator.bluetooth.keyboard.tap",
            down: "gea::host::navigator.bluetooth.keyboard.down",
            up: "gea::host::navigator.bluetooth.keyboard.up",
          },
          "BLE.mouse": {
            move: "gea::host::navigator.bluetooth.mouse.move",
            click: "gea::host::navigator.bluetooth.mouse.click",
          },
          "BLE.midi": {
            enable: "gea::host::navigator.bluetooth.midi.enable",
            bound: "gea::host::navigator.bluetooth.midi.bound",
            send: "gea::host::navigator.bluetooth.midi.send",
            startScan: "gea::host::navigator.bluetooth.midi.startScan",
            stopScan: "gea::host::navigator.bluetooth.midi.stopScan",
            scanning: "gea::host::navigator.bluetooth.midi.scanning",
            scanCount: "gea::host::navigator.bluetooth.midi.scanCount",
            scanNameAt: "gea::host::navigator.bluetooth.midi.scanNameAt",
            connect: "gea::host::navigator.bluetooth.midi.connect",
            disconnect: "gea::host::navigator.bluetooth.midi.disconnect",
          },
          "bluetooth.midi": {
            enable: "gea::host::navigator.bluetooth.midi.enable",
            bound: "gea::host::navigator.bluetooth.midi.bound",
            send: "gea::host::navigator.bluetooth.midi.send",
            startScan: "gea::host::navigator.bluetooth.midi.startScan",
            stopScan: "gea::host::navigator.bluetooth.midi.stopScan",
            scanning: "gea::host::navigator.bluetooth.midi.scanning",
            scanCount: "gea::host::navigator.bluetooth.midi.scanCount",
            scanNameAt: "gea::host::navigator.bluetooth.midi.scanNameAt",
            connect: "gea::host::navigator.bluetooth.midi.connect",
            disconnect: "gea::host::navigator.bluetooth.midi.disconnect",
          },
          "navigator.bluetooth.midi": {
            enable: "gea::host::navigator.bluetooth.midi.enable",
            bound: "gea::host::navigator.bluetooth.midi.bound",
            send: "gea::host::navigator.bluetooth.midi.send",
            startScan: "gea::host::navigator.bluetooth.midi.startScan",
            stopScan: "gea::host::navigator.bluetooth.midi.stopScan",
            scanning: "gea::host::navigator.bluetooth.midi.scanning",
            scanCount: "gea::host::navigator.bluetooth.midi.scanCount",
            scanNameAt: "gea::host::navigator.bluetooth.midi.scanNameAt",
            connect: "gea::host::navigator.bluetooth.midi.connect",
            disconnect: "gea::host::navigator.bluetooth.midi.disconnect",
          },
          "BLE.hidHost": {
            startScan: "gea::host::navigator.bluetooth.hidHost.startScan",
            stopScan: "gea::host::navigator.bluetooth.hidHost.stopScan",
            scanning: "gea::host::navigator.bluetooth.hidHost.scanning",
            scanCount: "gea::host::navigator.bluetooth.hidHost.scanCount",
            scanNameAt: "gea::host::navigator.bluetooth.hidHost.scanNameAt",
            connect: "gea::host::navigator.bluetooth.hidHost.connect",
            disconnect: "gea::host::navigator.bluetooth.hidHost.disconnect",
            bound: "gea::host::navigator.bluetooth.hidHost.bound",
            reportCount: "gea::host::navigator.bluetooth.hidHost.reportCount",
            reportIdAt: "gea::host::navigator.bluetooth.hidHost.reportIdAt",
            reportLenAt: "gea::host::navigator.bluetooth.hidHost.reportLenAt",
            reportByteAt: "gea::host::navigator.bluetooth.hidHost.reportByteAt",
            clearReports: "gea::host::navigator.bluetooth.hidHost.clearReports",
          },
          "bluetooth.hidHost": {
            startScan: "gea::host::navigator.bluetooth.hidHost.startScan",
            stopScan: "gea::host::navigator.bluetooth.hidHost.stopScan",
            scanning: "gea::host::navigator.bluetooth.hidHost.scanning",
            scanCount: "gea::host::navigator.bluetooth.hidHost.scanCount",
            scanNameAt: "gea::host::navigator.bluetooth.hidHost.scanNameAt",
            connect: "gea::host::navigator.bluetooth.hidHost.connect",
            disconnect: "gea::host::navigator.bluetooth.hidHost.disconnect",
            bound: "gea::host::navigator.bluetooth.hidHost.bound",
            reportCount: "gea::host::navigator.bluetooth.hidHost.reportCount",
            reportIdAt: "gea::host::navigator.bluetooth.hidHost.reportIdAt",
            reportLenAt: "gea::host::navigator.bluetooth.hidHost.reportLenAt",
            reportByteAt: "gea::host::navigator.bluetooth.hidHost.reportByteAt",
            clearReports: "gea::host::navigator.bluetooth.hidHost.clearReports",
          },
          "navigator.bluetooth.hidHost": {
            startScan: "gea::host::navigator.bluetooth.hidHost.startScan",
            stopScan: "gea::host::navigator.bluetooth.hidHost.stopScan",
            scanning: "gea::host::navigator.bluetooth.hidHost.scanning",
            scanCount: "gea::host::navigator.bluetooth.hidHost.scanCount",
            scanNameAt: "gea::host::navigator.bluetooth.hidHost.scanNameAt",
            connect: "gea::host::navigator.bluetooth.hidHost.connect",
            disconnect: "gea::host::navigator.bluetooth.hidHost.disconnect",
            bound: "gea::host::navigator.bluetooth.hidHost.bound",
            reportCount: "gea::host::navigator.bluetooth.hidHost.reportCount",
            reportIdAt: "gea::host::navigator.bluetooth.hidHost.reportIdAt",
            reportLenAt: "gea::host::navigator.bluetooth.hidHost.reportLenAt",
            reportByteAt: "gea::host::navigator.bluetooth.hidHost.reportByteAt",
            clearReports: "gea::host::navigator.bluetooth.hidHost.clearReports",
          },
          "BLE.connections": {
            count: "gea::host::navigator.bluetooth.connections.count",
            kindAt: "gea::host::navigator.bluetooth.connections.kindAt",
            nameAt: "gea::host::navigator.bluetooth.connections.nameAt",
          },
          "bluetooth.connections": {
            count: "gea::host::navigator.bluetooth.connections.count",
            kindAt: "gea::host::navigator.bluetooth.connections.kindAt",
            nameAt: "gea::host::navigator.bluetooth.connections.nameAt",
          },
          "navigator.bluetooth.connections": {
            count: "gea::host::navigator.bluetooth.connections.count",
            kindAt: "gea::host::navigator.bluetooth.connections.kindAt",
            nameAt: "gea::host::navigator.bluetooth.connections.nameAt",
          },
          "BLE.config": {
            setDocument: "gea::host::navigator.bluetooth.config.setDocument",
            pendingLength:
              "gea::host::navigator.bluetooth.config.pendingLength",
            pendingByteAt:
              "gea::host::navigator.bluetooth.config.pendingByteAt",
            consumePending:
              "gea::host::navigator.bluetooth.config.consumePending",
            pairing: "gea::host::navigator.bluetooth.config.pairing",
            pairCode: "gea::host::navigator.bluetooth.config.pairCode",
            dismissPairing:
              "gea::host::navigator.bluetooth.config.dismissPairing",
            pushActivity: "gea::host::navigator.bluetooth.config.pushActivity",
          },
          "bluetooth.config": {
            setDocument: "gea::host::navigator.bluetooth.config.setDocument",
            pendingLength:
              "gea::host::navigator.bluetooth.config.pendingLength",
            pendingByteAt:
              "gea::host::navigator.bluetooth.config.pendingByteAt",
            consumePending:
              "gea::host::navigator.bluetooth.config.consumePending",
            pairing: "gea::host::navigator.bluetooth.config.pairing",
            pairCode: "gea::host::navigator.bluetooth.config.pairCode",
            dismissPairing:
              "gea::host::navigator.bluetooth.config.dismissPairing",
            pushActivity: "gea::host::navigator.bluetooth.config.pushActivity",
          },
          "navigator.bluetooth.config": {
            setDocument: "gea::host::navigator.bluetooth.config.setDocument",
            pendingLength:
              "gea::host::navigator.bluetooth.config.pendingLength",
            pendingByteAt:
              "gea::host::navigator.bluetooth.config.pendingByteAt",
            consumePending:
              "gea::host::navigator.bluetooth.config.consumePending",
            pairing: "gea::host::navigator.bluetooth.config.pairing",
            pairCode: "gea::host::navigator.bluetooth.config.pairCode",
            dismissPairing:
              "gea::host::navigator.bluetooth.config.dismissPairing",
            pushActivity: "gea::host::navigator.bluetooth.config.pushActivity",
          },
          // Peripheral data channel (navigator.bluetooth.peripheral.channel): one
          // GATT service of the app's own, served by this device. See
          // BluetoothPeripheralChannel in core index.d.ts.
          "BLE.peripheral.channel": {
            open: "gea::host::navigator.bluetooth.peripheral.channel.open",
            close: "gea::host::navigator.bluetooth.peripheral.channel.close",
            bound: "gea::host::navigator.bluetooth.peripheral.channel.bound",
            send: "gea::host::navigator.bluetooth.peripheral.channel.send",
            read: "gea::host::navigator.bluetooth.peripheral.channel.read",
          },
          "bluetooth.peripheral.channel": {
            open: "gea::host::navigator.bluetooth.peripheral.channel.open",
            close: "gea::host::navigator.bluetooth.peripheral.channel.close",
            bound: "gea::host::navigator.bluetooth.peripheral.channel.bound",
            send: "gea::host::navigator.bluetooth.peripheral.channel.send",
            read: "gea::host::navigator.bluetooth.peripheral.channel.read",
          },
          "navigator.bluetooth.peripheral.channel": {
            open: "gea::host::navigator.bluetooth.peripheral.channel.open",
            close: "gea::host::navigator.bluetooth.peripheral.channel.close",
            bound: "gea::host::navigator.bluetooth.peripheral.channel.bound",
            send: "gea::host::navigator.bluetooth.peripheral.channel.send",
            read: "gea::host::navigator.bluetooth.peripheral.channel.read",
          },
          // Generic GATT central (navigator.bluetooth.central): any peripheral,
          // any service. See BluetoothCentral in core index.d.ts.
          "BLE.central": {
            state: "gea::host::navigator.bluetooth.central.state",
            startScan: "gea::host::navigator.bluetooth.central.startScan",
            stopScan: "gea::host::navigator.bluetooth.central.stopScan",
            scanning: "gea::host::navigator.bluetooth.central.scanning",
            scanCount: "gea::host::navigator.bluetooth.central.scanCount",
            scanIdAt: "gea::host::navigator.bluetooth.central.scanIdAt",
            scanNameAt: "gea::host::navigator.bluetooth.central.scanNameAt",
            scanRssiAt: "gea::host::navigator.bluetooth.central.scanRssiAt",
            scanServicesAt: "gea::host::navigator.bluetooth.central.scanServicesAt",
            scanManufacturerDataAt: "gea::host::navigator.bluetooth.central.scanManufacturerDataAt",
            clearScan: "gea::host::navigator.bluetooth.central.clearScan",
            connect: "gea::host::navigator.bluetooth.central.connect",
            link: "gea::host::navigator.bluetooth.central.link",
            linkError: "gea::host::navigator.bluetooth.central.linkError",
            subscribe: "gea::host::navigator.bluetooth.central.subscribe",
            subscribed: "gea::host::navigator.bluetooth.central.subscribed",
            write: "gea::host::navigator.bluetooth.central.write",
            read: "gea::host::navigator.bluetooth.central.read",
            requestRead: "gea::host::navigator.bluetooth.central.requestRead",
            select: "gea::host::navigator.bluetooth.central.select",
            disconnect: "gea::host::navigator.bluetooth.central.disconnect",
          },
          "bluetooth.central": {
            state: "gea::host::navigator.bluetooth.central.state",
            startScan: "gea::host::navigator.bluetooth.central.startScan",
            stopScan: "gea::host::navigator.bluetooth.central.stopScan",
            scanning: "gea::host::navigator.bluetooth.central.scanning",
            scanCount: "gea::host::navigator.bluetooth.central.scanCount",
            scanIdAt: "gea::host::navigator.bluetooth.central.scanIdAt",
            scanNameAt: "gea::host::navigator.bluetooth.central.scanNameAt",
            scanRssiAt: "gea::host::navigator.bluetooth.central.scanRssiAt",
            scanServicesAt: "gea::host::navigator.bluetooth.central.scanServicesAt",
            scanManufacturerDataAt: "gea::host::navigator.bluetooth.central.scanManufacturerDataAt",
            clearScan: "gea::host::navigator.bluetooth.central.clearScan",
            connect: "gea::host::navigator.bluetooth.central.connect",
            link: "gea::host::navigator.bluetooth.central.link",
            linkError: "gea::host::navigator.bluetooth.central.linkError",
            subscribe: "gea::host::navigator.bluetooth.central.subscribe",
            subscribed: "gea::host::navigator.bluetooth.central.subscribed",
            write: "gea::host::navigator.bluetooth.central.write",
            read: "gea::host::navigator.bluetooth.central.read",
            requestRead: "gea::host::navigator.bluetooth.central.requestRead",
            select: "gea::host::navigator.bluetooth.central.select",
            disconnect: "gea::host::navigator.bluetooth.central.disconnect",
          },
          "navigator.bluetooth.central": {
            state: "gea::host::navigator.bluetooth.central.state",
            startScan: "gea::host::navigator.bluetooth.central.startScan",
            stopScan: "gea::host::navigator.bluetooth.central.stopScan",
            scanning: "gea::host::navigator.bluetooth.central.scanning",
            scanCount: "gea::host::navigator.bluetooth.central.scanCount",
            scanIdAt: "gea::host::navigator.bluetooth.central.scanIdAt",
            scanNameAt: "gea::host::navigator.bluetooth.central.scanNameAt",
            scanRssiAt: "gea::host::navigator.bluetooth.central.scanRssiAt",
            scanServicesAt: "gea::host::navigator.bluetooth.central.scanServicesAt",
            scanManufacturerDataAt: "gea::host::navigator.bluetooth.central.scanManufacturerDataAt",
            clearScan: "gea::host::navigator.bluetooth.central.clearScan",
            connect: "gea::host::navigator.bluetooth.central.connect",
            link: "gea::host::navigator.bluetooth.central.link",
            linkError: "gea::host::navigator.bluetooth.central.linkError",
            subscribe: "gea::host::navigator.bluetooth.central.subscribe",
            subscribed: "gea::host::navigator.bluetooth.central.subscribed",
            write: "gea::host::navigator.bluetooth.central.write",
            read: "gea::host::navigator.bluetooth.central.read",
            requestRead: "gea::host::navigator.bluetooth.central.requestRead",
            select: "gea::host::navigator.bluetooth.central.select",
            disconnect: "gea::host::navigator.bluetooth.central.disconnect",
          },
          "bluetooth.mouse": {
            move: "gea::host::navigator.bluetooth.mouse.move",
            click: "gea::host::navigator.bluetooth.mouse.click",
          },
          "navigator.bluetooth.mouse": {
            move: "gea::host::navigator.bluetooth.mouse.move",
            click: "gea::host::navigator.bluetooth.mouse.click",
          },
          Geolocation: {
            hasFix: "gea::host::navigator.geolocation.hasFix",
            currentPosition: "gea::host::navigator.geolocation.currentPosition",
            coords: "gea::host::navigator.geolocation.coords",
            latitude: "gea::host::navigator.geolocation.latitude",
            longitude: "gea::host::navigator.geolocation.longitude",
            accuracy: "gea::host::navigator.geolocation.accuracy",
            getCurrentPosition:
              "gea::host::navigator.geolocation.getCurrentPosition",
            watchPosition: "gea::host::navigator.geolocation.watchPosition",
            clearWatch: "gea::host::navigator.geolocation.clearWatch",
          },
          geolocation: {
            hasFix: "gea::host::navigator.geolocation.hasFix",
            currentPosition: "gea::host::navigator.geolocation.currentPosition",
            coords: "gea::host::navigator.geolocation.coords",
            latitude: "gea::host::navigator.geolocation.latitude",
            longitude: "gea::host::navigator.geolocation.longitude",
            accuracy: "gea::host::navigator.geolocation.accuracy",
            getCurrentPosition:
              "gea::host::navigator.geolocation.getCurrentPosition",
            watchPosition: "gea::host::navigator.geolocation.watchPosition",
            clearWatch: "gea::host::navigator.geolocation.clearWatch",
          },
          WiFi: {
            enabled: "gea::host::navigator.wifi.enabled",
            setEnabled: "gea::host::navigator.wifi.setEnabled",
            connected: "gea::host::navigator.wifi.connected",
            isConnected: "gea::host::navigator.wifi.connected",
            rssi: "gea::host::navigator.wifi.rssi",
            getRSSI: "gea::host::navigator.wifi.rssi",
            ssid: "gea::host::navigator.wifi.ssid",
            getSSID: "gea::host::navigator.wifi.ssid",
            ip: "gea::host::navigator.wifi.ip",
            getIP: "gea::host::navigator.wifi.ip",
            mac: "gea::host::navigator.wifi.mac",
            configure: "gea::host::navigator.wifi.configure",
            startAccessPoint: "gea::host::navigator.wifi.startAccessPoint",
            stopAccessPoint: "gea::host::navigator.wifi.stopAccessPoint",
            accessPointMac: "gea::host::navigator.wifi.accessPointMac",
            startCaptivePortal: "gea::host::navigator.wifi.startCaptivePortal",
            stopCaptivePortal: "gea::host::navigator.wifi.stopCaptivePortal",
            waitForConnection: "gea::host::navigator.wifi.waitForConnection",
            startScan: "gea::host::navigator.wifi.startScan",
            scanning: "gea::host::navigator.wifi.scanning",
            scanCount: "gea::host::navigator.wifi.scanCount",
            scanSsidAt: "gea::host::navigator.wifi.scanSsidAt",
            scanRssiAt: "gea::host::navigator.wifi.scanRssiAt",
            scanSecuredAt: "gea::host::navigator.wifi.scanSecuredAt",
          },
          wifi: {
            enabled: "gea::host::navigator.wifi.enabled",
            setEnabled: "gea::host::navigator.wifi.setEnabled",
            connected: "gea::host::navigator.wifi.connected",
            isConnected: "gea::host::navigator.wifi.connected",
            rssi: "gea::host::navigator.wifi.rssi",
            getRSSI: "gea::host::navigator.wifi.rssi",
            ssid: "gea::host::navigator.wifi.ssid",
            getSSID: "gea::host::navigator.wifi.ssid",
            ip: "gea::host::navigator.wifi.ip",
            getIP: "gea::host::navigator.wifi.ip",
            mac: "gea::host::navigator.wifi.mac",
            configure: "gea::host::navigator.wifi.configure",
            startAccessPoint: "gea::host::navigator.wifi.startAccessPoint",
            stopAccessPoint: "gea::host::navigator.wifi.stopAccessPoint",
            accessPointMac: "gea::host::navigator.wifi.accessPointMac",
            startCaptivePortal: "gea::host::navigator.wifi.startCaptivePortal",
            stopCaptivePortal: "gea::host::navigator.wifi.stopCaptivePortal",
            waitForConnection: "gea::host::navigator.wifi.waitForConnection",
            startScan: "gea::host::navigator.wifi.startScan",
            scanning: "gea::host::navigator.wifi.scanning",
            scanCount: "gea::host::navigator.wifi.scanCount",
            scanSsidAt: "gea::host::navigator.wifi.scanSsidAt",
            scanRssiAt: "gea::host::navigator.wifi.scanRssiAt",
            scanSecuredAt: "gea::host::navigator.wifi.scanSecuredAt",
          },
          "navigator.wifi": {
            enabled: "gea::host::navigator.wifi.enabled",
            setEnabled: "gea::host::navigator.wifi.setEnabled",
            connected: "gea::host::navigator.wifi.connected",
            isConnected: "gea::host::navigator.wifi.connected",
            rssi: "gea::host::navigator.wifi.rssi",
            getRSSI: "gea::host::navigator.wifi.rssi",
            ssid: "gea::host::navigator.wifi.ssid",
            getSSID: "gea::host::navigator.wifi.ssid",
            ip: "gea::host::navigator.wifi.ip",
            getIP: "gea::host::navigator.wifi.ip",
            mac: "gea::host::navigator.wifi.mac",
            configure: "gea::host::navigator.wifi.configure",
            startAccessPoint: "gea::host::navigator.wifi.startAccessPoint",
            stopAccessPoint: "gea::host::navigator.wifi.stopAccessPoint",
            accessPointMac: "gea::host::navigator.wifi.accessPointMac",
            startCaptivePortal: "gea::host::navigator.wifi.startCaptivePortal",
            stopCaptivePortal: "gea::host::navigator.wifi.stopCaptivePortal",
            waitForConnection: "gea::host::navigator.wifi.waitForConnection",
            startScan: "gea::host::navigator.wifi.startScan",
            scanning: "gea::host::navigator.wifi.scanning",
            scanCount: "gea::host::navigator.wifi.scanCount",
            scanSsidAt: "gea::host::navigator.wifi.scanSsidAt",
            scanRssiAt: "gea::host::navigator.wifi.scanRssiAt",
            scanSecuredAt: "gea::host::navigator.wifi.scanSecuredAt",
          },
          Accelerometer: {
            start: "gea::host::Accelerometer.start",
            init: "gea::host::Accelerometer.init",
            close: "gea::host::Accelerometer.close",
            calibrateBias: "gea::host::Accelerometer.calibrateBias",
          },
          __gea_Accelerometer: {
            start: "gea::host::Accelerometer.start",
            init: "gea::host::Accelerometer.init",
            close: "gea::host::Accelerometer.close",
            calibrateBias: "gea::host::Accelerometer.calibrateBias",
          },
          Camera: {
            isAvailable: "gea::host::Camera.isAvailable",
            hasPermission: "gea::host::Camera.hasPermission",
            requestPermission: "gea::host::Camera.requestPermission",
            open: "gea::host::Camera.open",
            close: "gea::host::Camera.close",
            isOpen: "gea::host::Camera.isOpen",
            draw: "gea::host::Camera.draw",
            // capture/capturePhoto/stopRecording return typed synchronous promises
            // (CameraPhotoPromise/CameraClipPromise with a native `then`) so the
            // app-facing `.then(photo => …)` chain stays box-free. The raw id/ms
            // forms remain on the __gea_Camera table for the runtime shim's own use.
            capture: "gea::host::Camera.capturePhoto",
            capturePhoto: "gea::host::Camera.capturePhoto",
            captureFrame: "gea::host::Camera.captureFrame",
            captureMirrored: "gea::host::Camera.captureMirrored",
            startRecording: "gea::host::Camera.startRecording",
            stopRecording: "gea::host::Camera.stopRecordingClip",
            isRecording: "gea::host::Camera.isRecording",
            setFlash: "gea::host::Camera.setFlash",
            setZoom: "gea::host::Camera.setZoom",
            setMirror: "gea::host::Camera.setMirror",
            setExposure: "gea::host::Camera.setExposure",
            setWhiteBalance: "gea::host::Camera.setWhiteBalance",
            setFocus: "gea::host::Camera.setFocus",
            setTorch: "gea::host::Camera.setTorch",
            switchCamera: "gea::host::Camera.open",
            deviceIdAt: "gea::host::Camera.deviceIdAt",
            deviceFacingAt: "gea::host::Camera.deviceFacingAt",
          },
          __gea_Camera: {
            isAvailable: "gea::host::Camera.isAvailable",
            hasPermission: "gea::host::Camera.hasPermission",
            requestPermission: "gea::host::Camera.requestPermission",
            open: "gea::host::Camera.open",
            close: "gea::host::Camera.close",
            isOpen: "gea::host::Camera.isOpen",
            draw: "gea::host::Camera.draw",
            capture: "gea::host::Camera.capture",
            captureFrame: "gea::host::Camera.captureFrame",
            captureMirrored: "gea::host::Camera.captureMirrored",
            startRecording: "gea::host::Camera.startRecording",
            stopRecording: "gea::host::Camera.stopRecording",
            isRecording: "gea::host::Camera.isRecording",
            setFlash: "gea::host::Camera.setFlash",
            setZoom: "gea::host::Camera.setZoom",
            setMirror: "gea::host::Camera.setMirror",
            setExposure: "gea::host::Camera.setExposure",
            setWhiteBalance: "gea::host::Camera.setWhiteBalance",
            setFocus: "gea::host::Camera.setFocus",
            setTorch: "gea::host::Camera.setTorch",
            deviceIdAt: "gea::host::Camera.deviceIdAt",
            deviceFacingAt: "gea::host::Camera.deviceFacingAt",
          },
          __gea_audioContext: {
            createOscillator:
              "gea::host::sharedAudioContext().createOscillator",
            createBufferSource:
              "gea::host::sharedAudioContext().createBufferSource",
            createBuffer: "gea::host::sharedAudioContext().createBuffer",
            decodeAudioData: "gea::host::sharedAudioContext().decodeAudioData",
          },
          audioContext: {
            createOscillator:
              "gea::host::sharedAudioContext().createOscillator",
            createBufferSource:
              "gea::host::sharedAudioContext().createBufferSource",
            createBuffer: "gea::host::sharedAudioContext().createBuffer",
            decodeAudioData: "gea::host::sharedAudioContext().decodeAudioData",
          },
          __gea_Audio: {
            getVolume: "gea::host::Audio.getVolume",
            setVolume: "gea::host::Audio.setVolume",
          },
          Display: {
            getBrightness: "gea::host::Display.getBrightness",
            setBrightness: "gea::host::Display.setBrightness",
            getDevicePixelRatio: "gea::host::Display.getDevicePixelRatio",
            setDevicePixelRatio: "gea::host::Display.setDevicePixelRatio",
            getFrameIntervalMs: "gea::host::Display.getFrameIntervalMs",
            setFrameIntervalMs: "gea::host::Display.setFrameIntervalMs",
            getFrameRate: "gea::host::Display.getFrameRate",
            setFrameRate: "gea::host::Display.setFrameRate",
            getOrientation: "gea::host::Display.getOrientation",
            setOrientation: "gea::host::Display.setOrientation",
            getSupportedOrientations:
              "gea::host::Display.getSupportedOrientations",
            setSupportedOrientations:
              "gea::host::Display.setSupportedOrientations",
            getAutoRotate: "gea::host::Display.getAutoRotate",
            setAutoRotate: "gea::host::Display.setAutoRotate",
            setVSync: "gea::host::Display.setVSync",
            setTextRasterCache: "gea::host::Display.setTextRasterCache",
            setTextSolidBackdrop: "gea::host::Display.setTextSolidBackdrop",
            getPixelFormat: "gea::host::Display.getPixelFormat",
            setPixelFormat: "gea::host::Display.setPixelFormat",
            getPanelPixelFormat: "gea::host::Display.getPanelPixelFormat",
            getSupportedPixelFormats:
              "gea::host::Display.getSupportedPixelFormats",
            setAA: "gea::host::Display.setAA",
            setFlushConfig: "gea::host::Display.setFlushConfig",
            invalidate: "gea::host::Display.invalidate",
            setMemoryConfig: "gea::host::Display.setMemoryConfig",
            setEpaperRefreshConfig: "gea::host::Display.setEpaperRefreshConfig",
            epaperFullRefresh: "gea::host::Display.epaperFullRefresh",
            sleep: "gea::host::Display.sleep",
            wake: "gea::host::Display.wake",
            awake: "gea::host::Display.awake",
          },
          display: {
            getBrightness: "gea::host::Display.getBrightness",
            setBrightness: "gea::host::Display.setBrightness",
            getDevicePixelRatio: "gea::host::Display.getDevicePixelRatio",
            setDevicePixelRatio: "gea::host::Display.setDevicePixelRatio",
            getFrameIntervalMs: "gea::host::Display.getFrameIntervalMs",
            setFrameIntervalMs: "gea::host::Display.setFrameIntervalMs",
            getFrameRate: "gea::host::Display.getFrameRate",
            setFrameRate: "gea::host::Display.setFrameRate",
            getOrientation: "gea::host::Display.getOrientation",
            setOrientation: "gea::host::Display.setOrientation",
            getSupportedOrientations:
              "gea::host::Display.getSupportedOrientations",
            setSupportedOrientations:
              "gea::host::Display.setSupportedOrientations",
            getAutoRotate: "gea::host::Display.getAutoRotate",
            setAutoRotate: "gea::host::Display.setAutoRotate",
            setVSync: "gea::host::Display.setVSync",
            setTextRasterCache: "gea::host::Display.setTextRasterCache",
            setTextSolidBackdrop: "gea::host::Display.setTextSolidBackdrop",
            getPixelFormat: "gea::host::Display.getPixelFormat",
            setPixelFormat: "gea::host::Display.setPixelFormat",
            getPanelPixelFormat: "gea::host::Display.getPanelPixelFormat",
            getSupportedPixelFormats:
              "gea::host::Display.getSupportedPixelFormats",
            setAA: "gea::host::Display.setAA",
            setFlushConfig: "gea::host::Display.setFlushConfig",
            invalidate: "gea::host::Display.invalidate",
            setMemoryConfig: "gea::host::Display.setMemoryConfig",
            setEpaperRefreshConfig: "gea::host::Display.setEpaperRefreshConfig",
            epaperFullRefresh: "gea::host::Display.epaperFullRefresh",
            sleep: "gea::host::Display.sleep",
            wake: "gea::host::Display.wake",
            awake: "gea::host::Display.awake",
          },
          __gea_Display: {
            getBrightness: "gea::host::Display.getBrightness",
            setBrightness: "gea::host::Display.setBrightness",
            getDevicePixelRatio: "gea::host::Display.getDevicePixelRatio",
            setDevicePixelRatio: "gea::host::Display.setDevicePixelRatio",
            getFrameIntervalMs: "gea::host::Display.getFrameIntervalMs",
            setFrameIntervalMs: "gea::host::Display.setFrameIntervalMs",
            getFrameRate: "gea::host::Display.getFrameRate",
            setFrameRate: "gea::host::Display.setFrameRate",
            getOrientation: "gea::host::Display.getOrientation",
            setOrientation: "gea::host::Display.setOrientation",
            getSupportedOrientations:
              "gea::host::Display.getSupportedOrientations",
            setSupportedOrientations:
              "gea::host::Display.setSupportedOrientations",
            getAutoRotate: "gea::host::Display.getAutoRotate",
            setAutoRotate: "gea::host::Display.setAutoRotate",
            setVSync: "gea::host::Display.setVSync",
            setTextRasterCache: "gea::host::Display.setTextRasterCache",
            setTextSolidBackdrop: "gea::host::Display.setTextSolidBackdrop",
            getPixelFormat: "gea::host::Display.getPixelFormat",
            setPixelFormat: "gea::host::Display.setPixelFormat",
            getPanelPixelFormat: "gea::host::Display.getPanelPixelFormat",
            getSupportedPixelFormats:
              "gea::host::Display.getSupportedPixelFormats",
            setAA: "gea::host::Display.setAA",
            setFlushConfig: "gea::host::Display.setFlushConfig",
            invalidate: "gea::host::Display.invalidate",
            setMemoryConfig: "gea::host::Display.setMemoryConfig",
            setEpaperRefreshConfig: "gea::host::Display.setEpaperRefreshConfig",
            epaperFullRefresh: "gea::host::Display.epaperFullRefresh",
            sleep: "gea::host::Display.sleep",
            wake: "gea::host::Display.wake",
            awake: "gea::host::Display.awake",
          },
          Memory: {
            internalFree: "gea::host::Memory.internalFree",
            internalLargestFreeBlock:
              "gea::host::Memory.internalLargestFreeBlock",
            internalMinimumFree: "gea::host::Memory.internalMinimumFree",
            psramFree: "gea::host::Memory.psramFree",
            currentTaskStackHighWaterMark:
              "gea::host::Memory.currentTaskStackHighWaterMark",
            geaMainStackBytes: "gea::host::Memory.geaMainStackBytes",
            geaInitStackBytes: "gea::host::Memory.geaInitStackBytes",
            appFrameStackWords: "gea::host::Memory.appFrameStackWords",
            appFrameStackBytes: "gea::host::Memory.appFrameStackBytes",
            displayFlushConfiguredRows:
              "gea::host::Memory.displayFlushConfiguredRows",
            displayFlushConfiguredDepth:
              "gea::host::Memory.displayFlushConfiguredDepth",
            displayFlushBufferMaxBytes:
              "gea::host::Memory.displayFlushBufferMaxBytes",
            displayFlushRows: "gea::host::Memory.displayFlushRows",
            displayFlushDepth: "gea::host::Memory.displayFlushDepth",
            displayFlushBufferBytes:
              "gea::host::Memory.displayFlushBufferBytes",
            allocationSramCount: "gea::host::Memory.allocationSramCount",
            allocationPsramCount: "gea::host::Memory.allocationPsramCount",
            allocationSramBytes: "gea::host::Memory.allocationSramBytes",
            allocationPsramBytes: "gea::host::Memory.allocationPsramBytes",
            allocationSramPeakBytes:
              "gea::host::Memory.allocationSramPeakBytes",
            allocationPsramPeakBytes:
              "gea::host::Memory.allocationPsramPeakBytes",
            beginInternal: "gea::host::Memory.beginInternal",
            endInternal: "gea::host::Memory.endInternal",
          },
          memory: {
            internalFree: "gea::host::Memory.internalFree",
            internalLargestFreeBlock:
              "gea::host::Memory.internalLargestFreeBlock",
            internalMinimumFree: "gea::host::Memory.internalMinimumFree",
            psramFree: "gea::host::Memory.psramFree",
            currentTaskStackHighWaterMark:
              "gea::host::Memory.currentTaskStackHighWaterMark",
            geaMainStackBytes: "gea::host::Memory.geaMainStackBytes",
            geaInitStackBytes: "gea::host::Memory.geaInitStackBytes",
            appFrameStackWords: "gea::host::Memory.appFrameStackWords",
            appFrameStackBytes: "gea::host::Memory.appFrameStackBytes",
            displayFlushConfiguredRows:
              "gea::host::Memory.displayFlushConfiguredRows",
            displayFlushConfiguredDepth:
              "gea::host::Memory.displayFlushConfiguredDepth",
            displayFlushBufferMaxBytes:
              "gea::host::Memory.displayFlushBufferMaxBytes",
            displayFlushRows: "gea::host::Memory.displayFlushRows",
            displayFlushDepth: "gea::host::Memory.displayFlushDepth",
            displayFlushBufferBytes:
              "gea::host::Memory.displayFlushBufferBytes",
            allocationSramCount: "gea::host::Memory.allocationSramCount",
            allocationPsramCount: "gea::host::Memory.allocationPsramCount",
            allocationSramBytes: "gea::host::Memory.allocationSramBytes",
            allocationPsramBytes: "gea::host::Memory.allocationPsramBytes",
            allocationSramPeakBytes:
              "gea::host::Memory.allocationSramPeakBytes",
            allocationPsramPeakBytes:
              "gea::host::Memory.allocationPsramPeakBytes",
            beginInternal: "gea::host::Memory.beginInternal",
            endInternal: "gea::host::Memory.endInternal",
          },
          __gea_Memory: {
            internalFree: "gea::host::Memory.internalFree",
            internalLargestFreeBlock:
              "gea::host::Memory.internalLargestFreeBlock",
            internalMinimumFree: "gea::host::Memory.internalMinimumFree",
            psramFree: "gea::host::Memory.psramFree",
            currentTaskStackHighWaterMark:
              "gea::host::Memory.currentTaskStackHighWaterMark",
            geaMainStackBytes: "gea::host::Memory.geaMainStackBytes",
            geaInitStackBytes: "gea::host::Memory.geaInitStackBytes",
            appFrameStackWords: "gea::host::Memory.appFrameStackWords",
            appFrameStackBytes: "gea::host::Memory.appFrameStackBytes",
            displayFlushConfiguredRows:
              "gea::host::Memory.displayFlushConfiguredRows",
            displayFlushConfiguredDepth:
              "gea::host::Memory.displayFlushConfiguredDepth",
            displayFlushBufferMaxBytes:
              "gea::host::Memory.displayFlushBufferMaxBytes",
            displayFlushRows: "gea::host::Memory.displayFlushRows",
            displayFlushDepth: "gea::host::Memory.displayFlushDepth",
            displayFlushBufferBytes:
              "gea::host::Memory.displayFlushBufferBytes",
            allocationSramCount: "gea::host::Memory.allocationSramCount",
            allocationPsramCount: "gea::host::Memory.allocationPsramCount",
            allocationSramBytes: "gea::host::Memory.allocationSramBytes",
            allocationPsramBytes: "gea::host::Memory.allocationPsramBytes",
            allocationSramPeakBytes:
              "gea::host::Memory.allocationSramPeakBytes",
            allocationPsramPeakBytes:
              "gea::host::Memory.allocationPsramPeakBytes",
            beginInternal: "gea::host::Memory.beginInternal",
            endInternal: "gea::host::Memory.endInternal",
          },
          Input: {
            consumeBackButton: "gea::host::Input.consumeBackButton",
          },
          __gea_Input: {
            consumeBackButton: "gea::host::Input.consumeBackButton",
          },
          // The one backend under the `Gpio` and ECMA-419 `Digital` classes.
          __gea_Gpio: {
            configureOutput: "gea::host::Gpio.configureOutput",
            configureInput: "gea::host::Gpio.configureInput",
            write: "gea::host::Gpio.write",
            read: "gea::host::Gpio.read",
            open: "gea::host::Gpio.open",
            get: "gea::host::Gpio.get",
            set: "gea::host::Gpio.set",
            close: "gea::host::Gpio.close",
          },
          // The handle API under the `Menu` and `MenuItem` classes.
          __gea_Menu: {
            create: "gea::host::Menu.create",
            item: "gea::host::Menu.item",
            separator: "gea::host::Menu.separator",
            append: "gea::host::Menu.append",
            clear: "gea::host::Menu.clear",
            setLabel: "gea::host::Menu.setLabel",
            setEnabled: "gea::host::Menu.setEnabled",
            setChecked: "gea::host::Menu.setChecked",
            setVisible: "gea::host::Menu.setVisible",
            setSymbol: "gea::host::Menu.setSymbol",
            setSubmenu: "gea::host::Menu.setSubmenu",
            release: "gea::host::Menu.release",
          },
          Buttons: {
            count: "gea::host::Buttons.count",
            code: "gea::host::Buttons.code",
            key: "gea::host::Buttons.key",
            pin: "gea::host::Buttons.pin",
            pressed: "gea::host::Buttons.pressed",
          },
          __gea_Buttons: {
            count: "gea::host::Buttons.count",
            code: "gea::host::Buttons.code",
            key: "gea::host::Buttons.key",
            pin: "gea::host::Buttons.pin",
            pressed: "gea::host::Buttons.pressed",
          },
          __gea_Magnetometer: {
            open: "gea::host::Magnetometer.open",
            close: "gea::host::Magnetometer.close",
            count: "gea::host::Magnetometer.count",
            read: "gea::host::Magnetometer.read",
          },
          __gea_LoRaWAN: {
            join: "gea::host::LoRaWAN.join",
            joined: "gea::host::LoRaWAN.joined",
            send: "gea::host::LoRaWAN.send",
            receive: "gea::host::LoRaWAN.receive",
            downlinkPort: "gea::host::LoRaWAN.downlinkPort",
            close: "gea::host::LoRaWAN.close",
            complete: "gea::host::LoRaWAN.complete",
            listen: "gea::host::LoRaWAN.listen",
            unsubscribe: "gea::host::LoRaWAN.unsubscribe",
          },
          __gea_LoRa: {
            openSecure: "gea::host::LoRa.openSecure",
            sendTo: "gea::host::LoRa.sendTo",
            sender: "gea::host::LoRa.sender",
            available: "gea::host::LoRa.available",
            open: "gea::host::LoRa.open",
            send: "gea::host::LoRa.send",
            receive: "gea::host::LoRa.receive",
            rssi: "gea::host::LoRa.rssi",
            snr: "gea::host::LoRa.snr",
            close: "gea::host::LoRa.close",
            complete: "gea::host::LoRa.complete",
            listen: "gea::host::LoRa.listen",
            unsubscribe: "gea::host::LoRa.unsubscribe",
          },
          __gea_EspNow: {
            open: "gea::host::EspNow.open",
            isOpen: "gea::host::EspNow.isOpen",
            canSend: "gea::host::EspNow.canSend",
            setMaxTxPower: "gea::host::EspNow.setMaxTxPower",
            getMaxTxPower: "gea::host::EspNow.getMaxTxPower",
            close: "gea::host::EspNow.close",
            addPeer: "gea::host::EspNow.addPeer",
            send: "gea::host::EspNow.send",
            receive: "gea::host::EspNow.receive",
          },
          __gea_Ieee802154: {
            available: "gea::host::Ieee802154.available",
            open: "gea::host::Ieee802154.open",
            isOpen: "gea::host::Ieee802154.isOpen",
            close: "gea::host::Ieee802154.close",
            setChannel: "gea::host::Ieee802154.setChannel",
            extendedAddress: "gea::host::Ieee802154.extendedAddress",
            send: "gea::host::Ieee802154.send",
            sent: "gea::host::Ieee802154.sent",
            receive: "gea::host::Ieee802154.receive",
            rssi: "gea::host::Ieee802154.rssi",
            lqi: "gea::host::Ieee802154.lqi",
            dropped: "gea::host::Ieee802154.dropped",
            measure: "gea::host::Ieee802154.measure",
            energy: "gea::host::Ieee802154.energy",
          },
          __gea_UsbDrive: {
            available: "gea::host::UsbDrive.available",
            start: "gea::host::UsbDrive.start",
            stop: "gea::host::UsbDrive.stop",
            isRunning: "gea::host::UsbDrive.isRunning",
            connected: "gea::host::UsbDrive.connected",
          },
          __gea_BluetoothSpeaker: {
            available: "gea::host::BluetoothSpeaker.available",
            start: "gea::host::BluetoothSpeaker.start",
            stop: "gea::host::BluetoothSpeaker.stop",
            isRunning: "gea::host::BluetoothSpeaker.isRunning",
            connected: "gea::host::BluetoothSpeaker.connected",
            playing: "gea::host::BluetoothSpeaker.playing",
            device: "gea::host::BluetoothSpeaker.device",
            title: "gea::host::BluetoothSpeaker.title",
            artist: "gea::host::BluetoothSpeaker.artist",
            album: "gea::host::BluetoothSpeaker.album",
            play: "gea::host::BluetoothSpeaker.play",
            pause: "gea::host::BluetoothSpeaker.pause",
            next: "gea::host::BluetoothSpeaker.next",
            previous: "gea::host::BluetoothSpeaker.previous",
            volume: "gea::host::BluetoothSpeaker.volume",
            setVolume: "gea::host::BluetoothSpeaker.setVolume",
            seq: "gea::host::BluetoothSpeaker.seq",
          },
          __gea_I2C: {
            open: "gea::host::I2C.open",
            close: "gea::host::I2C.close",
            transfer: "gea::host::I2C.transfer",
            submit: "gea::host::I2C.submit",
          },
          __gea_DevicePower: {
            sleep: "gea::host::DevicePower.sleep",
            reason: "gea::host::DevicePower.reason",
            external: "gea::host::DevicePower.external",
            radioSleep: "gea::host::DevicePower.radioSleep",
          },
          __gea_Uart: {
            open: "gea::host::Uart.open",
            isOpen: "gea::host::Uart.isOpen",
            close: "gea::host::Uart.close",
            read: "gea::host::Uart.read",
            write: "gea::host::Uart.write",
            available: "gea::host::Uart.available",
            writable: "gea::host::Uart.writable",
          },
          Led: {
            set: "gea::host::Led.set",
            off: "gea::host::Led.off",
            attach: "gea::host::Led.attach",
            setPixel: "gea::host::Led.setPixel",
            show: "gea::host::Led.show",
            detach: "gea::host::Led.detach",
          },
          __gea_Led: {
            set: "gea::host::Led.set",
            off: "gea::host::Led.off",
            attach: "gea::host::Led.attach",
            setPixel: "gea::host::Led.setPixel",
            show: "gea::host::Led.show",
            detach: "gea::host::Led.detach",
          },
          Clock: {
            setEpochMs: "gea::host::Clock.setEpochMs",
            epochMs: "gea::host::Clock.epochMs",
          },
          __gea_Clock: {
            setEpochMs: "gea::host::Clock.setEpochMs",
            epochMs: "gea::host::Clock.epochMs",
          },
          Profiler: {
            nowUs: "gea::host::Profiler.nowUs",
            nowCycles: "gea::host::Profiler.nowCycles",
          },
          __gea_Profiler: {
            nowUs: "gea::host::Profiler.nowUs",
            nowCycles: "gea::host::Profiler.nowCycles",
          },
          localStorage: {
            getItem: "gea::host::Storage.getItem",
            setItem: "gea::host::Storage.setItem",
            removeItem: "gea::host::Storage.removeItem",
            clear: "gea::host::Storage.clear",
            key: "gea::host::Storage.key",
          },
          Cryptography: {
            sha256: "gea::host::Cryptography.sha256",
            hmacSha256: "gea::host::Cryptography.hmacSha256",
            hkdfSha256: "gea::host::Cryptography.hkdfSha256",
            aesCtr: "gea::host::Cryptography.aesCtr",
            randomBytes: "gea::host::Cryptography.randomBytes",
            p256GenerateKey: "gea::host::Cryptography.p256GenerateKey",
            p256SharedSecret: "gea::host::Cryptography.p256SharedSecret",
            p256Supported: "gea::host::Cryptography.p256Supported",
          },
          __gea_Cryptography: {
            sha256: "gea::host::Cryptography.sha256",
            hmacSha256: "gea::host::Cryptography.hmacSha256",
            hkdfSha256: "gea::host::Cryptography.hkdfSha256",
            aesCtr: "gea::host::Cryptography.aesCtr",
            randomBytes: "gea::host::Cryptography.randomBytes",
            p256GenerateKey: "gea::host::Cryptography.p256GenerateKey",
            p256SharedSecret: "gea::host::Cryptography.p256SharedSecret",
            p256Supported: "gea::host::Cryptography.p256Supported",
          },
          Opus: {
            supported: "gea::host::Opus.supported",
            createDecoder: "gea::host::Opus.createDecoder",
            decode: "gea::host::Opus.decode",
            destroyDecoder: "gea::host::Opus.destroyDecoder",
          },
          __gea_Opus: {
            supported: "gea::host::Opus.supported",
            createDecoder: "gea::host::Opus.createDecoder",
            decode: "gea::host::Opus.decode",
            destroyDecoder: "gea::host::Opus.destroyDecoder",
          },
          Files: {
            dataDirectory: "gea::host::Files.dataDirectory",
            makeDirectory: "gea::host::Files.makeDirectory",
            exists: "gea::host::Files.exists",
            size: "gea::host::Files.size",
            read: "gea::host::Files.read",
            append: "gea::host::Files.append",
            writeAt: "gea::host::Files.writeAt",
            truncate: "gea::host::Files.truncate",
            remove: "gea::host::Files.remove",
            rename: "gea::host::Files.rename",
          },
          __gea_Files: {
            dataDirectory: "gea::host::Files.dataDirectory",
            makeDirectory: "gea::host::Files.makeDirectory",
            exists: "gea::host::Files.exists",
            size: "gea::host::Files.size",
            read: "gea::host::Files.read",
            append: "gea::host::Files.append",
            writeAt: "gea::host::Files.writeAt",
            truncate: "gea::host::Files.truncate",
            remove: "gea::host::Files.remove",
            rename: "gea::host::Files.rename",
          },
          MenuBar: {
            supported: "gea::host::MenuBar.supported",
            install: "gea::host::MenuBar.install",
            setSymbol: "gea::host::MenuBar.setSymbol",
            shown: "gea::host::MenuBar.shown",
            show: "gea::host::MenuBar.show",
            hide: "gea::host::MenuBar.hide",
            setMenu: "gea::host::MenuBar.setMenu",
            setAppMenu: "gea::host::MenuBar.setAppMenu",
            showHelp: "gea::host::MenuBar.showHelp",
          },
          __gea_MenuBar: {
            supported: "gea::host::MenuBar.supported",
            install: "gea::host::MenuBar.install",
            setSymbol: "gea::host::MenuBar.setSymbol",
            shown: "gea::host::MenuBar.shown",
            show: "gea::host::MenuBar.show",
            hide: "gea::host::MenuBar.hide",
            setMenu: "gea::host::MenuBar.setMenu",
            setAppMenu: "gea::host::MenuBar.setAppMenu",
            showHelp: "gea::host::MenuBar.showHelp",
          },
          Haptics: {
            vibrate: "gea::host::Haptics.vibrate",
          },
          BackgroundSession: {
            start: "gea::host::BackgroundSession.start",
            stop: "gea::host::BackgroundSession.stop",
            state: "gea::host::BackgroundSession.state",
            active: "gea::host::BackgroundSession.active",
          },
          Battery: {
            charging: "gea::host::Battery.charging",
            level: "gea::host::Battery.level",
          },
          __gea_Haptics: {
            vibrate: "gea::host::Haptics.vibrate",
          },
          __gea_BackgroundSession: {
            start: "gea::host::BackgroundSession.start",
            stop: "gea::host::BackgroundSession.stop",
            state: "gea::host::BackgroundSession.state",
            active: "gea::host::BackgroundSession.active",
          },
          __gea_Battery: {
            charging: "gea::host::Battery.charging",
            level: "gea::host::Battery.level",
          },
          Notify: {
            text: "gea::host::Notify.text",
            seq: "gea::host::Notify.seq",
          },
          __gea_Notify: {
            text: "gea::host::Notify.text",
            seq: "gea::host::Notify.seq",
          },
          PhoneLink: {
            start: "gea::host::PhoneLink.start",
            stop: "gea::host::PhoneLink.stop",
            state: "gea::host::PhoneLink.state",
            platform: "gea::host::PhoneLink.platform",
            peerName: "gea::host::PhoneLink.peerName",
            passkey: "gea::host::PhoneLink.passkey",
            forget: "gea::host::PhoneLink.forget",
            phoneTime: "gea::host::PhoneLink.phoneTime",
            seq: "gea::host::PhoneLink.seq",
            next: "gea::host::PhoneLink.next",
            kind: "gea::host::PhoneLink.kind",
            uid: "gea::host::PhoneLink.uid",
            appId: "gea::host::PhoneLink.appId",
            appName: "gea::host::PhoneLink.appName",
            title: "gea::host::PhoneLink.title",
            subtitle: "gea::host::PhoneLink.subtitle",
            message: "gea::host::PhoneLink.message",
            time: "gea::host::PhoneLink.time",
            category: "gea::host::PhoneLink.category",
            flags: "gea::host::PhoneLink.flags",
            positiveLabel: "gea::host::PhoneLink.positiveLabel",
            negativeLabel: "gea::host::PhoneLink.negativeLabel",
            performAction: "gea::host::PhoneLink.performAction",
          },
          __gea_PhoneLink: {
            start: "gea::host::PhoneLink.start",
            stop: "gea::host::PhoneLink.stop",
            state: "gea::host::PhoneLink.state",
            platform: "gea::host::PhoneLink.platform",
            peerName: "gea::host::PhoneLink.peerName",
            passkey: "gea::host::PhoneLink.passkey",
            forget: "gea::host::PhoneLink.forget",
            phoneTime: "gea::host::PhoneLink.phoneTime",
            seq: "gea::host::PhoneLink.seq",
            next: "gea::host::PhoneLink.next",
            kind: "gea::host::PhoneLink.kind",
            uid: "gea::host::PhoneLink.uid",
            appId: "gea::host::PhoneLink.appId",
            appName: "gea::host::PhoneLink.appName",
            title: "gea::host::PhoneLink.title",
            subtitle: "gea::host::PhoneLink.subtitle",
            message: "gea::host::PhoneLink.message",
            time: "gea::host::PhoneLink.time",
            category: "gea::host::PhoneLink.category",
            flags: "gea::host::PhoneLink.flags",
            positiveLabel: "gea::host::PhoneLink.positiveLabel",
            negativeLabel: "gea::host::PhoneLink.negativeLabel",
            performAction: "gea::host::PhoneLink.performAction",
          },
          LocalNotifications: {
            permission: "gea::host::LocalNotifications.permission",
            requestPermission: "gea::host::LocalNotifications.requestPermission",
            post: "gea::host::LocalNotifications.post",
            cancelAll: "gea::host::LocalNotifications.cancelAll",
          },
          __gea_LocalNotifications: {
            permission: "gea::host::LocalNotifications.permission",
            requestPermission: "gea::host::LocalNotifications.requestPermission",
            post: "gea::host::LocalNotifications.post",
            cancelAll: "gea::host::LocalNotifications.cancelAll",
          },
          NotificationRelay: {
            supported: "gea::host::NotificationRelay.supported",
            listenerEnabled: "gea::host::NotificationRelay.listenerEnabled",
            openListenerSettings: "gea::host::NotificationRelay.openListenerSettings",
            pair: "gea::host::NotificationRelay.pair",
            paired: "gea::host::NotificationRelay.paired",
            deviceName: "gea::host::NotificationRelay.deviceName",
            forget: "gea::host::NotificationRelay.forget",
            link: "gea::host::NotificationRelay.link",
            enabled: "gea::host::NotificationRelay.enabled",
            setEnabled: "gea::host::NotificationRelay.setEnabled",
            mutedApps: "gea::host::NotificationRelay.mutedApps",
            setMutedApps: "gea::host::NotificationRelay.setMutedApps",
            forwardedCount: "gea::host::NotificationRelay.forwardedCount",
            lastForwarded: "gea::host::NotificationRelay.lastForwarded",
            appCount: "gea::host::NotificationRelay.appCount",
            appIdAt: "gea::host::NotificationRelay.appIdAt",
            appNameAt: "gea::host::NotificationRelay.appNameAt",
            sendTest: "gea::host::NotificationRelay.sendTest",
          },
          __gea_NotificationRelay: {
            supported: "gea::host::NotificationRelay.supported",
            listenerEnabled: "gea::host::NotificationRelay.listenerEnabled",
            openListenerSettings: "gea::host::NotificationRelay.openListenerSettings",
            pair: "gea::host::NotificationRelay.pair",
            paired: "gea::host::NotificationRelay.paired",
            deviceName: "gea::host::NotificationRelay.deviceName",
            forget: "gea::host::NotificationRelay.forget",
            link: "gea::host::NotificationRelay.link",
            enabled: "gea::host::NotificationRelay.enabled",
            setEnabled: "gea::host::NotificationRelay.setEnabled",
            mutedApps: "gea::host::NotificationRelay.mutedApps",
            setMutedApps: "gea::host::NotificationRelay.setMutedApps",
            forwardedCount: "gea::host::NotificationRelay.forwardedCount",
            lastForwarded: "gea::host::NotificationRelay.lastForwarded",
            appCount: "gea::host::NotificationRelay.appCount",
            appIdAt: "gea::host::NotificationRelay.appIdAt",
            appNameAt: "gea::host::NotificationRelay.appNameAt",
            sendTest: "gea::host::NotificationRelay.sendTest",
          },
          Simd: {
            sumWindowsU8: "gea::host::Simd.sumWindowsU8",
            interleave: "gea::host::Simd.interleave",
            enlarge565: "gea::host::Simd.enlarge565",
            enlarge: "gea::host::Simd.enlarge",
            blend565: "gea::host::Simd.blend565",
            lanes: "gea::host::Simd.lanes",
          },
          __gea_Simd: {
            sumWindowsU8: "gea::host::Simd.sumWindowsU8",
            interleave: "gea::host::Simd.interleave",
            enlarge565: "gea::host::Simd.enlarge565",
            enlarge: "gea::host::Simd.enlarge",
            blend565: "gea::host::Simd.blend565",
            lanes: "gea::host::Simd.lanes",
          },
          DeviceControl: {
            exec: "gea::host::DeviceControl.exec",
          },
          __gea_DeviceControl: {
            exec: "gea::host::DeviceControl.exec",
          },
        },
        hostNamespaceNoThrowMethods: {
          navigator: ["bluetooth", "wifi", "geolocation"],
          Display: DISPLAY_NO_THROW_METHODS,
          display: DISPLAY_NO_THROW_METHODS,
          __gea_Display: DISPLAY_NO_THROW_METHODS,
          Memory: MEMORY_NO_THROW_METHODS,
          memory: MEMORY_NO_THROW_METHODS,
          __gea_Memory: MEMORY_NO_THROW_METHODS,
          Input: ["consumeBackButton"],
          __gea_Input: ["consumeBackButton"],
          // open() stores its callback; it runs later, from Application::frame.
          __gea_Gpio: ["configureOutput", "configureInput", "write", "read", "open", "get", "set", "close"],
          // item() stores its callback; it runs later, from Application::frame.
          __gea_Menu: ["create", "item", "separator", "append", "clear", "setLabel", "setEnabled", "setChecked", "setVisible", "setSymbol", "setSubmenu", "release"],
          Buttons: ["count", "code", "key", "pin", "pressed"],
          __gea_Buttons: ["count", "code", "key", "pin", "pressed"],
          __gea_LoRaWAN: ["joined", "downlinkPort", "close", "unsubscribe"],
          __gea_LoRa: ["sender", "available", "open", "rssi", "snr", "close", "unsubscribe"],
          __gea_EspNow: ["open", "isOpen", "canSend", "setMaxTxPower", "getMaxTxPower", "close"],
          __gea_Ieee802154: ["available", "open", "isOpen", "close", "setChannel", "sent", "rssi", "lqi", "dropped", "measure", "energy"],
          __gea_UsbDrive: ["available", "start", "stop", "isRunning", "connected"],
          __gea_BluetoothSpeaker: ["available", "start", "stop", "isRunning", "connected", "playing", "device", "title", "artist", "album", "play", "pause", "next", "previous", "volume", "setVolume", "seq"],
          __gea_Magnetometer: ["open", "close", "count"],
          __gea_I2C: ["open", "close"],
          __gea_DevicePower: ["sleep", "reason", "external", "radioSleep"],
          __gea_Uart: ["open", "isOpen", "close", "available", "writable"],
          Led: ["set", "off", "attach", "setPixel", "show", "detach"],
          __gea_Led: ["set", "off", "attach", "setPixel", "show", "detach"],
          Clock: ["epochMs"],
          __gea_Clock: ["epochMs"],
          Profiler: ["nowUs", "nowCycles"],
          __gea_Profiler: ["nowUs", "nowCycles"],
          Battery: ["level"],
          __gea_Battery: ["level"],
          Notify: ["seq"],
          __gea_Notify: ["seq"],
          PhoneLink: ["state", "platform", "peerName", "passkey", "phoneTime", "seq", "next", "kind", "uid", "appId", "appName", "title", "subtitle", "message", "time", "category", "flags", "positiveLabel", "negativeLabel"],
          __gea_PhoneLink: ["state", "platform", "peerName", "passkey", "phoneTime", "seq", "next", "kind", "uid", "appId", "appName", "title", "subtitle", "message", "time", "category", "flags", "positiveLabel", "negativeLabel"],
          LocalNotifications: ["permission", "post"],
          __gea_LocalNotifications: ["permission", "post"],
          NotificationRelay: ["supported", "listenerEnabled", "paired", "deviceName", "link", "enabled", "mutedApps", "forwardedCount", "lastForwarded", "appCount", "appIdAt", "appNameAt"],
          __gea_NotificationRelay: ["supported", "listenerEnabled", "paired", "deviceName", "link", "enabled", "mutedApps", "forwardedCount", "lastForwarded", "appCount", "appIdAt", "appNameAt"],
          Simd: ["sumWindowsU8", "interleave", "enlarge565", "enlarge", "blend565", "lanes"],
          __gea_Simd: ["sumWindowsU8", "interleave", "enlarge565", "enlarge", "blend565", "lanes"],
        },
        hostNamespaceProperties: {
          Node: {
            DOCUMENT_POSITION_DISCONNECTED: "static_cast<double>(gea::embedded::ui::DocumentPosition::disconnected)",
            DOCUMENT_POSITION_PRECEDING: "static_cast<double>(gea::embedded::ui::DocumentPosition::preceding)",
            DOCUMENT_POSITION_FOLLOWING: "static_cast<double>(gea::embedded::ui::DocumentPosition::following)",
            DOCUMENT_POSITION_CONTAINS: "static_cast<double>(gea::embedded::ui::DocumentPosition::contains)",
            DOCUMENT_POSITION_CONTAINED_BY: "static_cast<double>(gea::embedded::ui::DocumentPosition::containedBy)",
            DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC: "static_cast<double>(gea::embedded::ui::DocumentPosition::implementationSpecific)",
          },
          window: {
            document: "gea::host::documentValue",
            HTMLIFrameElement: "gea::host::htmlIFrameElementInterface",
            HTMLInputElement: "gea::host::htmlInputElementInterface",
            HTMLTextAreaElement: "gea::host::htmlTextAreaElementInterface",
            HTMLCanvasElement: "gea::host::htmlCanvasElementInterface",
            ErrorEvent: "gea::Undefined{}",
            attachEvent: "gea::Undefined{}",
            detachEvent: "gea::Undefined{}",
            event: WINDOW_EVENT_VALUE,
            clipboardData: "gea::Undefined{}",
            innerWidth: "gea::host::window.innerWidth",
            innerHeight: "gea::host::window.innerHeight",
            scrollX: "gea::host::window.scrollX",
            scrollY: "gea::host::window.scrollY",
            devicePixelRatio: "gea::host::window.devicePixelRatio",
          },
          navigator: {
            // The C++ fields are `const char *`; JS strings compare by value,
            // so they surface as std::string (never a pointer compare).
            userAgent: "std::string(gea::host::navigator.userAgent)",
            language: "std::string(gea::host::navigator.language)",
            platform: "std::string(gea::host::navigator.platform)",
            onLine: "gea::host::navigator.onLine",
            connection: "gea::Optional<gea::host::NetworkInformation>{}",
          },
          Display: {
            ctx: "gea::host::Display.ctx",
            width: "gea::host::Display.width",
            height: "gea::host::Display.height",
            nativeWidth: "gea::host::Display.nativeWidth",
            nativeHeight: "gea::host::Display.nativeHeight",
            orientation: "gea::host::Display.orientation",
            supportedOrientations: "gea::host::Display.supportedOrientations",
            autoRotate: "gea::host::Display.autoRotate",
            pixelFormat: "gea::host::Display.pixelFormat",
            panelPixelFormat: "gea::host::Display.panelPixelFormat",
            supportedPixelFormats: "gea::host::Display.supportedPixelFormats",
            safeAreaInsets: "gea::host::Display.safeAreaInsets",
          },
          display: {
            ctx: "gea::host::Display.ctx",
            width: "gea::host::Display.width",
            height: "gea::host::Display.height",
            nativeWidth: "gea::host::Display.nativeWidth",
            nativeHeight: "gea::host::Display.nativeHeight",
            orientation: "gea::host::Display.orientation",
            supportedOrientations: "gea::host::Display.supportedOrientations",
            autoRotate: "gea::host::Display.autoRotate",
            pixelFormat: "gea::host::Display.pixelFormat",
            panelPixelFormat: "gea::host::Display.panelPixelFormat",
            supportedPixelFormats: "gea::host::Display.supportedPixelFormats",
            safeAreaInsets: "gea::host::Display.safeAreaInsets",
          },
          __gea_Display: {
            ctx: "gea::host::Display.ctx",
            width: "gea::host::Display.width",
            height: "gea::host::Display.height",
            nativeWidth: "gea::host::Display.nativeWidth",
            nativeHeight: "gea::host::Display.nativeHeight",
            orientation: "gea::host::Display.orientation",
            supportedOrientations: "gea::host::Display.supportedOrientations",
            autoRotate: "gea::host::Display.autoRotate",
            pixelFormat: "gea::host::Display.pixelFormat",
            panelPixelFormat: "gea::host::Display.panelPixelFormat",
            supportedPixelFormats: "gea::host::Display.supportedPixelFormats",
            safeAreaInsets: "gea::host::Display.safeAreaInsets",
          },
          Accelerometer: {
            tiltX: "gea::host::Accelerometer.tiltX",
            tiltY: "gea::host::Accelerometer.tiltY",
            x: "gea::host::Accelerometer.x",
            y: "gea::host::Accelerometer.y",
            z: "gea::host::Accelerometer.z",
            accelerationX: "gea::host::Accelerometer.accelerationX",
            accelerationY: "gea::host::Accelerometer.accelerationY",
            accelerationZ: "gea::host::Accelerometer.accelerationZ",
            gyroscopeX: "gea::host::Accelerometer.gyroscopeX",
            gyroscopeY: "gea::host::Accelerometer.gyroscopeY",
            gyroscopeZ: "gea::host::Accelerometer.gyroscopeZ",
            attitudeX: "gea::host::Accelerometer.attitudeX",
            attitudeY: "gea::host::Accelerometer.attitudeY",
            attitudeZ: "gea::host::Accelerometer.attitudeZ",
            attitudeW: "gea::host::Accelerometer.attitudeW",
          },
          __gea_Accelerometer: {
            tiltX: "gea::host::Accelerometer.tiltX",
            tiltY: "gea::host::Accelerometer.tiltY",
            x: "gea::host::Accelerometer.x",
            y: "gea::host::Accelerometer.y",
            z: "gea::host::Accelerometer.z",
            accelerationX: "gea::host::Accelerometer.accelerationX",
            accelerationY: "gea::host::Accelerometer.accelerationY",
            accelerationZ: "gea::host::Accelerometer.accelerationZ",
            gyroscopeX: "gea::host::Accelerometer.gyroscopeX",
            gyroscopeY: "gea::host::Accelerometer.gyroscopeY",
            gyroscopeZ: "gea::host::Accelerometer.gyroscopeZ",
            attitudeX: "gea::host::Accelerometer.attitudeX",
            attitudeY: "gea::host::Accelerometer.attitudeY",
            attitudeZ: "gea::host::Accelerometer.attitudeZ",
            attitudeW: "gea::host::Accelerometer.attitudeW",
          },
          Camera: {
            width: "gea::host::Camera.width",
            height: "gea::host::Camera.height",
            orientation: "gea::host::Camera.orientation",
            facing: "gea::host::Camera.facing",
            deviceCount: "gea::host::Camera.deviceCount",
          },
          __gea_Camera: {
            width: "gea::host::Camera.width",
            height: "gea::host::Camera.height",
            orientation: "gea::host::Camera.orientation",
            facing: "gea::host::Camera.facing",
            deviceCount: "gea::host::Camera.deviceCount",
          },
        },
        hostNamespacePropertyAccessors: {
          window: ["innerWidth", "innerHeight", "scrollX", "scrollY", "devicePixelRatio"],
          Display: [
            "ctx",
            "width",
            "height",
            "nativeWidth",
            "nativeHeight",
            "orientation",
            "supportedOrientations",
            "autoRotate",
            "pixelFormat",
            "panelPixelFormat",
            "supportedPixelFormats",
            "safeAreaInsets",
          ],
          display: [
            "ctx",
            "width",
            "height",
            "nativeWidth",
            "nativeHeight",
            "orientation",
            "supportedOrientations",
            "autoRotate",
            "pixelFormat",
            "panelPixelFormat",
            "supportedPixelFormats",
            "safeAreaInsets",
          ],
          __gea_Display: [
            "ctx",
            "width",
            "height",
            "nativeWidth",
            "nativeHeight",
            "orientation",
            "supportedOrientations",
            "autoRotate",
            "pixelFormat",
            "panelPixelFormat",
            "supportedPixelFormats",
            "safeAreaInsets",
          ],
        },
        hostNamespacePropertySetters: {
          Display: {
            orientation: "gea::host::Display.setOrientation",
            supportedOrientations:
              "gea::host::Display.setSupportedOrientations",
            autoRotate: "gea::host::Display.setAutoRotate",
            pixelFormat: "gea::host::Display.setPixelFormat",
          },
          display: {
            orientation: "gea::host::Display.setOrientation",
            supportedOrientations:
              "gea::host::Display.setSupportedOrientations",
            autoRotate: "gea::host::Display.setAutoRotate",
            pixelFormat: "gea::host::Display.setPixelFormat",
          },
          __gea_Display: {
            orientation: "gea::host::Display.setOrientation",
            supportedOrientations:
              "gea::host::Display.setSupportedOrientations",
            autoRotate: "gea::host::Display.setAutoRotate",
            pixelFormat: "gea::host::Display.setPixelFormat",
          },
        },
        domElementMethods: {
          getContext: "gea_ir::getCanvasContext($receiver, $args)",
        },
        // The tags v1 collapses into a text node when their content is a single
        // text run: `isTextNodeTag` in `cpp-template-renderer.ts`, verbatim. A
        // heading is in the list for the same reason a span is -- it is a leaf that
        // carries characters -- and `<div>`/`<button>` are not, because they are
        // containers whose children are laid out.
        //
        // Why it matters, measured: `<span class="cube-face-label">front</span>`
        // built as a view meant the classed node carried no text and emitted no
        // draw command at all (css-3d-cube), and `<button><span>L</span></button>`
        // put one extra level between the button and its characters, so the app's
        // own pressed-state binding was on a node nothing looked at (sky-hop-jsx).
        elementTextLeafTags: ["span", "p", "h1", "h2", "h3", "h4", "h5", "h6"],
        nativeDocumentMethods: {
          // Typed generic-tag factory (Document::createElement maps known embedded
          // tags to their typed creators, anything else to a tagged view). The
          // NodeHandle return keeps the whole document.createElement path native —
          // a dynamic slot (`let input: any = …`) still boxes at the ASSIGNMENT via
          // the gea_cpp_key(NodeHandle) → nodeValue bridge, so the record protocol
          // (setAttribute/getAttribute/…) stays available there. Without a binding
          // the call falls through to the generic member-call emit, which for a
          // record-typed `document` (an app-side ambient `declare const document:
          // {…}`) produces `document()->createElement(…)` — a compile error on the
          // by-reference host Document.
          // The native factory takes the tag after the DOMString conversion.
          createElement: {
            emit: "gea::embedded::ui::Document::instance().createElement(({arg0}))",
            returnType: "gea::embedded::ui::NodeHandle",
            untypedResultDeclaration: "Element",
            // The native document has no custom element registry. The JavaScript
            // options operand is evaluated, but only the tag reaches the factory.
            ignoredTrailingArguments: 1,
            stringArguments: [0],
          },
          createElementNS: {
            emit: "gea::host::documentCreateElementNS(({arg0}), ({arg1}))",
            returnType: "gea::embedded::ui::NodeHandle",
            untypedResultDeclaration: "Element",
            stringArguments: [1],
          },
          createTextNode: {
            emit: "gea::embedded::ui::Document::instance().createText(({arg0}))",
            returnType: "gea::embedded::ui::NodeHandle",
            stringArguments: [0],
          },
          // Like `createElement`/`createText` above, the argument passes through
          // untouched: `Document::getElementById`/`querySelector`/`querySelectorAll`
          // now overload both `const char *` and `const std::string &` (see
          // `packages/engine/ui/document.h`), so no `.c_str()` adaptation belongs in
          // the template. `host-document-calls.ts`'s `callSymbolFromTemplate` only
          // ever plans a template shaped exactly `symbol({arg0}, ...)` — a
          // `.c_str()` suffix (the previous spelling here) is a shape it cannot
          // read, so every typed `document.getElementById(id)` reached lowering
          // with no call plan at all, even though this binding, the runtime method,
          // and the receiver's own native carrier were all in place.
          getElementById: {
            stringArguments: [0],
            emit: "gea::embedded::ui::Document::instance().getElementById(({arg0}))",
            returnType: "gea::embedded::ui::NodeHandle",
          },
          querySelector: {
            emit: "gea::embedded::ui::Document::instance().querySelector(({arg0}))",
            returnType: "gea::embedded::ui::NodeHandle",
          },
          querySelectorAll: {
            emit: "gea::embedded::ui::Document::instance().querySelectorAll(({arg0}))",
            returnType: "std::vector<gea::embedded::ui::NodeHandle>",
          },
          getElementsByTagName: {
            emit: "gea::embedded::ui::Document::instance().getElementsByTagName(({arg0}))",
            returnType: "gea::embedded::ui::ElementTagCollection",
            stringArguments: [0],
          },
          // The compiled-component runtime builds a fragment for batched list /
          // conditional children. Map it to the native embedded Document so it returns
          // a real NodeHandle (children append, then it appends to the parent) instead
          // of falling through to the boxed gea_cpp_value path -- which produced a
          // 'gea_cpp_value -> NodeHandle' conversion error at `NodeHandle frag = ...`.
          createDocumentFragment: {
            emit: "gea::embedded::ui::Document::instance().createDocumentFragment()",
            returnType: "gea::embedded::ui::NodeHandle",
          },
          // Structural comments retain their data and insertion identity without
          // becoming text, layout boxes, paint commands or pointer targets.
          createComment: {
            emit: "gea::embedded::ui::Document::instance().createComment(({arg0}))",
            returnType: "gea::embedded::ui::NodeHandle",
          },
        },
        // DOM `Node` accessor PROPERTIES on a concrete NodeHandle receiver. The gea
        // backend flows DOM nodes as `gea::embedded::ui::NodeHandle` (see nativeTypes
        // above), which carries methods (appendChild/remove/…) but not data members,
        // so geatsc would otherwise emit `node.nodeType` / `node.parentNode` as struct
        // field reads that don't exist. Route them through the gea_ir accessors, which
        // resolve against the retained tree — matching the gea_cpp_value record
        // protocol (nodeValue) used when a node is value-bridged instead of typed.
        nativeMemberPropertyGetters: {
          font: [{ emit: "({receiver}).font()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"] }],
          fillStyle: [{ emit: "({receiver}).fillStyle()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"] }],
          strokeStyle: [{ emit: "({receiver}).strokeStyle()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"] }],

          actualBoundingBoxAscent: [{ emit: "({receiver}).actualBoundingBoxAscent", returnType: "double", receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"] }],
          actualBoundingBoxDescent: [{ emit: "({receiver}).actualBoundingBoxDescent", returnType: "double", receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"] }],
          actualBoundingBoxLeft: [{ emit: "({receiver}).actualBoundingBoxLeft", returnType: "double", receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"] }],
          actualBoundingBoxRight: [{ emit: "({receiver}).actualBoundingBoxRight", returnType: "double", receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"] }],
          alphabeticBaseline: [{ emit: "({receiver}).alphabeticBaseline", returnType: "double", receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"] }],
          fontBoundingBoxAscent: [{ emit: "({receiver}).fontBoundingBoxAscent", returnType: "double", receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"] }],
          fontBoundingBoxDescent: [{ emit: "({receiver}).fontBoundingBoxDescent", returnType: "double", receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"] }],
          hangingBaseline: [{ emit: "({receiver}).hangingBaseline", returnType: "double", receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"] }],
          ideographicBaseline: [{ emit: "({receiver}).ideographicBaseline", returnType: "double", receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"] }],

          canvas: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).canvasElement()", returnType: "gea::embedded::ui::NodeHandle" }],
          direction: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).direction()", returnType: "std::string" }],
          lang: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).lang()", returnType: "std::string" }],
          fontStretch: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).fontStretch()", returnType: "std::string" }],
          fontKerning: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).fontKerning()", returnType: "std::string" }],
          fontVariantCaps: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).fontVariantCaps()", returnType: "std::string" }],
          textRendering: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).textRendering()", returnType: "std::string" }],
          letterSpacing: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).letterSpacing()", returnType: "std::string" }],
          wordSpacing: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).wordSpacing()", returnType: "std::string" }],
          imageSmoothingEnabled: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).imageSmoothingEnabled()", returnType: "bool" }],
          imageSmoothingQuality: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).imageSmoothingQuality()", returnType: "std::string" }],
          a: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).a", returnType: "double" }],
          b: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).b", returnType: "double" }],
          c: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).c", returnType: "double" }],
          d: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).d", returnType: "double" }],
          e: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).e", returnType: "double" }],
          f: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).f", returnType: "double" }],
          m11: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).m11", returnType: "double" }],
          m12: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).m12", returnType: "double" }],
          m21: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).m21", returnType: "double" }],
          m22: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).m22", returnType: "double" }],
          m41: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).m41", returnType: "double" }],
          m42: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).m42", returnType: "double" }],
          isIdentity: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).isIdentity", returnType: "bool" }],
          is2D: [{ receiverTypes: ["gea::embedded::ui::CanvasMatrix", "CanvasMatrix"], emit: "({receiver}).is2D", returnType: "bool" }],
          alpha: [{ receiverTypes: ["gea::embedded::ui::CanvasAttributes", "CanvasAttributes"], emit: "({receiver}).alpha", returnType: "bool" }],
          willReadFrequently: [{ receiverTypes: ["gea::embedded::ui::CanvasAttributes", "CanvasAttributes"], emit: "({receiver}).willReadFrequently", returnType: "bool" }],
          desynchronized: [{ receiverTypes: ["gea::embedded::ui::CanvasAttributes", "CanvasAttributes"], emit: "({receiver}).desynchronized", returnType: "bool" }],
          colorSpace: [{ receiverTypes: ["gea::embedded::ui::CanvasAttributes", "CanvasAttributes", "gea_ir::CanvasImageData", "ImageData"], emit: "({receiver}).colorSpace", returnType: "std::string" }],
          colorType: [{ receiverTypes: ["gea::embedded::ui::CanvasAttributes", "CanvasAttributes"], emit: "({receiver}).colorType", returnType: "std::string" }],
          pixelFormat: [{ receiverTypes: ["gea_ir::CanvasImageData", "ImageData"], emit: "({receiver}).pixelFormat", returnType: "std::string" }],
          textAlign: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).textAlign()", returnType: "std::string" }],
          textBaseline: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).textBaseline()", returnType: "std::string" }],
          shadowColor: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).shadowColor()", returnType: "std::string" }],
          globalCompositeOperation: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).globalCompositeOperation()", returnType: "std::string" }],
          lineCap: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).lineCap()", returnType: "std::string" }],
          lineJoin: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).lineJoin()", returnType: "std::string" }],
          shadowOffsetX: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).shadowOffsetX()", returnType: "double" }],
          shadowOffsetY: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).shadowOffsetY()", returnType: "double" }],
          shadowBlur: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).shadowBlur()", returnType: "double" }],
          lineWidth: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).lineWidth()", returnType: "double" }],
          lineDashOffset: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).lineDashOffset()", returnType: "double" }],
          miterLimit: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).miterLimit()", returnType: "double" }],
          globalAlpha: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).globalAlpha()", returnType: "double" }],

          title: [{ emit: 'std::string(({receiver}).getAttribute("title"))', returnType: "std::string", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          name: [{ emit: 'std::string(({receiver}).getAttribute("name"))', returnType: "std::string", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          min: [{ emit: 'std::string(({receiver}).getAttribute("min"))', returnType: "std::string", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          max: [{ emit: 'std::string(({receiver}).getAttribute("max"))', returnType: "std::string", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          step: [{ emit: 'std::string(({receiver}).getAttribute("step"))', returnType: "std::string", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          label: [{ emit: 'std::string(({receiver}).getAttribute("label"))', returnType: "std::string", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          hidden: [{ emit: '({receiver}).hasAttribute(std::string("hidden"))', returnType: "bool", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          checked: [{ emit: '({receiver}).hasAttribute(std::string("checked"))', returnType: "bool", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          open: [{ emit: '({receiver}).hasAttribute(std::string("open"))', returnType: "bool", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          valueAsNumber: [{ emit: 'gea::host::formNumber(std::string(({receiver}).getAttribute("value")))', returnType: "double", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          options: [{ emit: 'gea::embedded::ui::NodeHandle({receiver}).querySelectorAll("option")', returnType: "std::vector<gea::embedded::ui::NodeHandle>", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          className: [{
            emit: "({receiver}).classList().value()",
            returnType: "std::string",
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
          }],
          filter: [{ emit: "({receiver}).filter()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::NativeComputedStyle", "gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"] }],
          display: [{ emit: "({receiver}).display()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::NativeComputedStyle"] }],
          position: [{ emit: "({receiver}).position()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::NativeComputedStyle"] }],
          overflow: [{ emit: "({receiver}).overflow()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::NativeComputedStyle"] }],
          borderRadius: [{ emit: "({receiver}).borderRadius()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::NativeComputedStyle"] }],
          paddingTop: [{ emit: "({receiver}).paddingTop()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::NativeComputedStyle"] }],
          paddingBottom: [{ emit: "({receiver}).paddingBottom()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::NativeComputedStyle"] }],
          animate: [{
            emit: "((void)({receiver}), gea::Undefined{})",
            returnType: "gea::Undefined",
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
          }],
          getAnimations: [{
            emit: "((void)({receiver}), gea::Undefined{})",
            returnType: "gea::Undefined",
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
          }],
          ErrorEvent: [{
            emit: "((void)({receiver}), gea::Undefined{})",
            returnType: "gea::Undefined",
            receiverTypes: ["gea::host::WindowFacade"],
          }],
          attachEvent: [{
            emit: "((void)({receiver}), gea::Undefined{})",
            returnType: "gea::Undefined",
            receiverTypes: ["gea::host::WindowFacade"],
          }],
          detachEvent: [{
            emit: "((void)({receiver}), gea::Undefined{})",
            returnType: "gea::Undefined",
            receiverTypes: ["gea::host::WindowFacade"],
          }],
          nodeName: [
            { emit: "((void)({receiver}), std::string(\"#document\"))", returnType: "std::string", receiverTypes: ["gea::host::DocumentFacade"] },
            { emit: "({receiver}).domNodeName()", returnType: "std::string", receiverTypes: NODE_HANDLE_RECEIVER_TYPES },
          ],
          contentEditable: [{
            emit: "([&]() -> gea::Optional<std::string> { auto value = ({receiver}).domContentEditable(); return value.empty() ? gea::Optional<std::string>{} : gea::Optional<std::string>(std::move(value)); }())",
            returnType: "gea::Optional<std::string>",
            optionalResultAbsence: "undefined",
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
          }],
          textContent: [
            { emit: "((void)({receiver}), nullptr)", returnType: "std::nullptr_t", receiverTypes: ["gea::host::DocumentFacade"] },
            { emit: "({receiver}).domTextContent()", returnType: "std::string", receiverTypes: NODE_HANDLE_RECEIVER_TYPES },
          ],
          tagName: [{
            emit: "({receiver}).domNodeName()",
            returnType: "std::string",
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
          }],
          localName: [{
            emit: "std::string(({receiver}).tagName())",
            returnType: "std::string",
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
          }],
          namespaceURI: [{
            emit: "([&]() -> gea::Optional<std::string> { const auto* value = ({receiver}).namespaceURI(); return value ? gea::Optional<std::string>(*value) : gea::Optional<std::string>{}; }())",
            returnType: "gea::Optional<std::string>",
            optionalResultAbsence: "null",
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
          }],
          prefix: [{
            emit: "([&]() -> gea::Optional<std::string> { const auto* value = ({receiver}).namespacePrefix(); return value ? gea::Optional<std::string>(*value) : gea::Optional<std::string>{}; }())",
            returnType: "gea::Optional<std::string>",
            optionalResultAbsence: "null",
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
          }],
          // The document's handler property stays null. An element's is settable
          // (a setter row below) and has no getter row: a read is a build error.
          oninput: [{
            emit: "((void)({receiver}), nullptr)",
            returnType: "std::nullptr_t",
            receiverTypes: ["gea::host::DocumentFacade"],
          }],
          clipboardData: [{
            emit: "((void)({receiver}), gea::Undefined{})",
            returnType: "gea::Undefined",
            receiverTypes: ["gea::host::WindowFacade"],
          }],
          connection: [{
            emit: "((void)({receiver}), gea::Optional<gea::host::NetworkInformation>{})",
            returnType: "gea::Optional<gea::host::NetworkInformation>",
            receiverTypes: ["gea::host::Navigator"],
          }],
          downlink: [{
            emit: "([](const gea::Optional<gea::host::NetworkInformation>& connection) { if (!connection.has_value()) gea::detail::throwNullDereference(true); return connection->downlink; })({receiver})",
            returnType: "double",
            receiverTypes: ["gea::host::NetworkInformation"],
          }],
          documentMode: [{
            emit: "((void)({receiver}), gea::Optional<double>{})",
            returnType: "gea::Optional<double>",
            receiverTypes: ["gea::host::DocumentFacade"],
          }],
          matches: [{
            emit: "({receiver}).matches()",
            returnType: "bool",
            receiverTypes: ["gea::embedded::ui::MediaQueryMatch", "GeaMediaQueryMatch"],
          }],
          event: [{
            emit: WINDOW_EVENT_VALUE,
            returnType: "gea::Optional<gea::framework::events::PointerEvent>",
            receiverTypes: ["gea::host::WindowFacade", "GeaWindow"],
            returnsAmbientEventSnapshot: true,
          }],
          window: [{
            emit: "((void)({receiver}), gea::host::window)",
            returnType: "gea::host::WindowFacade",
            resultDeclaration: "GeaWindow",
            receiverTypes: ["gea::host::WindowFacade", "GeaWindow"],
          }],
          document: [{
            emit: "gea::host::documentValue",
            returnType: "gea::host::DocumentFacade",
            receiverTypes: ["gea::host::WindowFacade", "GeaWindow"],
          }],
          HTMLIFrameElement: [{
            emit: "gea::host::htmlIFrameElementInterface",
            returnType: "gea::host::HTMLIFrameElementInterface",
            receiverTypes: ["gea::host::WindowFacade", "GeaWindow"],
          }],
          HTMLInputElement: [{
            emit: "gea::host::htmlInputElementInterface",
            returnType: "gea::host::HTMLInputElementInterface",
            receiverTypes: ["gea::host::WindowFacade", "GeaWindow"],
          }],
          HTMLTextAreaElement: [{
            emit: "gea::host::htmlTextAreaElementInterface",
            returnType: "gea::host::HTMLTextAreaElementInterface",
            receiverTypes: ["gea::host::WindowFacade", "GeaWindow"],
          }],
          HTMLCanvasElement: [{
            emit: "gea::host::htmlCanvasElementInterface",
            returnType: "gea::host::HTMLCanvasElementInterface",
            receiverTypes: ["gea::host::WindowFacade", "GeaWindow"],
          }],
          defaultView: [{
            emit: "gea::host::window",
            returnType: "gea::host::WindowFacade",
            resultDeclaration: "GeaWindow",
            receiverTypes: ["gea::host::DocumentFacade", "Document"],
          }],
          createRange: [{
            emit: "((void)({receiver}), gea::Undefined{})",
            returnType: "gea::Undefined",
            receiverTypes: ["gea::host::DocumentFacade"],
          }],
          rangeCount: [{
            emit: "static_cast<double>(({receiver}).rangeCount())",
            returnType: "double",
            receiverTypes: ["gea::host::SelectionFacade"],
          }],
          extend: [{
            emit: "((void)({receiver}), gea::Undefined{})",
            returnType: "gea::Undefined",
            receiverTypes: ["gea::host::SelectionFacade"],
          }],
          addRange: [{
            emit: "((void)({receiver}), gea::Undefined{})",
            returnType: "gea::Undefined",
            receiverTypes: ["gea::host::SelectionFacade"],
          }],
          anchorNode: [{
            emit: "({receiver}).state().anchorNode",
            returnType: "gea::embedded::ui::NodeHandle",
            resultDeclaration: "Node",
            receiverTypes: ["gea::host::SelectionFacade"],
          }],
          focusNode: [{
            emit: "({receiver}).state().focusNode",
            returnType: "gea::embedded::ui::NodeHandle",
            resultDeclaration: "Node",
            receiverTypes: ["gea::host::SelectionFacade"],
          }],
          anchorOffset: [{ emit: "static_cast<double>(({receiver}).state().anchorOffset)", returnType: "double", receiverTypes: ["gea::host::SelectionFacade"] }],
          focusOffset: [{ emit: "static_cast<double>(({receiver}).state().focusOffset)", returnType: "double", receiverTypes: ["gea::host::SelectionFacade"] }],
          innerWidth: [{
            emit: "({receiver}).innerWidth()",
            returnType: "double",
            receiverTypes: ["gea::host::WindowFacade", "GeaWindow"],
          }],
          innerHeight: [{
            emit: "({receiver}).innerHeight()",
            returnType: "double",
            receiverTypes: ["gea::host::WindowFacade", "GeaWindow"],
          }],
          scrollX: [{ emit: "({receiver}).scrollX()", returnType: "double", receiverTypes: ["gea::host::WindowFacade", "GeaWindow"] }],
          scrollY: [{ emit: "({receiver}).scrollY()", returnType: "double", receiverTypes: ["gea::host::WindowFacade", "GeaWindow"] }],
          devicePixelRatio: [{ emit: "({receiver}).devicePixelRatio()", returnType: "double", receiverTypes: ["gea::host::WindowFacade", "GeaWindow"] }],
          documentElement: [{
            emit: "gea::embedded::ui::Document::instance().documentElement()",
            returnType: "gea::embedded::ui::NodeHandle",
            receiverTypes: ["gea::host::DocumentFacade", "Document"],
          }],
          head: [{
            emit: "gea::embedded::ui::Document::instance().head()",
            returnType: "gea::embedded::ui::NodeHandle",
            receiverTypes: ["gea::host::DocumentFacade", "Document"],
          }],
          top: [{ emit: "({receiver}).top()", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES }],
          right: [{ emit: "({receiver}).right()", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES }],
          bottom: [{ emit: "({receiver}).bottom()", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES }],
          left: [{ emit: "({receiver}).left()", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES }],
          // `document.body`, the one PROPERTY the document singleton publishes.
          // `Document::body()` (engine/ui/document.h) is a method in C++ and a
          // readonly property in TypeScript (`Document.body: Element`), which is
          // exactly the shape this table exists to bridge -- the document's own
          // METHODS are stated in `nativeDocumentMethods`, and that table has no
          // entry that could ever answer a property read. Without this row a typed
          // `document.body.appendChild(node)` refused at emission ("Document.body
          // is claimed by no host member table"), which is the fail-closed guard
          // correctly naming the missing statement.
          activeElement: [{
            emit: "gea::embedded::ui::Document::instance().activeElement()",
            returnType: "gea::embedded::ui::NodeHandle",
            receiverTypes: ["gea::host::DocumentFacade", "Document"],
          }],
          body: [
            {
              emit: "gea::embedded::ui::Document::instance().body()",
              returnType: "gea::embedded::ui::NodeHandle",
              receiverTypes: ["gea::host::DocumentFacade", "Document"],
            },
          ],
          // The event a listener DECLARES. Every field the TS `PointerEvent` /
          // `TouchEvent` / `RotaryEvent` interfaces publish is already a data
          // member of the engine's own event struct (events.h), so each getter is
          // the member read itself -- no bridge, no boxed record. Widened to
          // `double` because the engine stores each as `int` while the declared
          // property is a `number`, exactly as the virtual-list geometry rows
          // below are widened.
          //
          // Without these the event parameter had a carrier (`nativeTypes`) but no
          // member spellings, so emission refused `TouchEvent.clientX` by name --
          // the fail-closed guard reporting, correctly, that this table was the
          // thing missing.
          // `Event.type`: the engine keeps the kind as an enum and names it with
          // `typeName()` (events.cpp), the same string a listener was bound for.
          type: [
            {
              emit: "std::string(({receiver}).typeName())",
              returnType: "std::string",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
            {
              emit: "([&]() -> gea::Optional<std::string> { auto value = ({receiver}).domInputType(); return value.empty() ? gea::Optional<std::string>{} : gea::Optional<std::string>(std::move(value)); }())",
              returnType: "gea::Optional<std::string>",
              optionalResultAbsence: "undefined",
              receiverTypes: ["InputElement", "HTMLInputElement"],
            },
            {
              emit: "({receiver}).type",
              returnType: "std::string",
              receiverTypes: ["gea::host::GeaAudioBlob", "GeaAudioBlob"],
            },
          ],
          button: [{ emit: "static_cast<double>(({receiver}).button)", returnType: "double", receiverTypes: EVENT_RECEIVER_TYPES, doesNotPublishReceiver: true }],
          buttons: [{ emit: "static_cast<double>(({receiver}).buttons)", returnType: "double", receiverTypes: EVENT_RECEIVER_TYPES, doesNotPublishReceiver: true }],
          touches: [touchListGetter("touches")],
          targetTouches: [touchListGetter("targetTouches")],
          changedTouches: [touchListGetter("changedTouches")],
          identifier: [{
            emit: "static_cast<double>(({receiver}).identifier)",
            returnType: "double",
            receiverTypes: TOUCH_POINT_RECEIVER_TYPES,
            doesNotPublishReceiver: true,
          }],
          pointerId: [
            {
              emit: "static_cast<double>(({receiver}).pointerId)",
              returnType: "double",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          pressId: [
            {
              emit: "static_cast<double>(({receiver}).pressId)",
              returnType: "double",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          pressValue: [
            {
              emit: "static_cast<double>(({receiver}).pressValue)",
              returnType: "double",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          // `KeyEvent.keyCode` / `.which` (index.d.ts). One engine field backs both,
          // exactly as the DOM's own two spellings alias one value; `keydown` is
          // filled by `Tree::dispatchDocumentKey` and by the macOS key bridge.
          keyCode: [
            {
              emit: "static_cast<double>(({receiver}).keyCode)",
              returnType: "double",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          which: [
            {
              emit: "static_cast<double>(({receiver}).keyCode)",
              returnType: "double",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          eventPhase: [
            {
              emit: "static_cast<double>(({receiver}).eventPhase)",
              returnType: "double",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          bubbles: [
            {
              emit: "(({receiver}).bubbles)",
              returnType: "bool",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          cancelable: [
            {
              emit: "(({receiver}).cancelable)",
              returnType: "bool",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          defaultPrevented: [
            {
              emit: "static_cast<bool>(({receiver}).defaultPrevented)",
              returnType: "bool",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          // Typed native keyboard carrier fields, populated by the host. No
          // reconstructed browser records or permissive synthetic defaults.
          key: [
            {
              emit: "(({receiver}).key)",
              returnType: "std::string",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          code: [
            {
              emit: "(({receiver}).code)",
              returnType: "std::string",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          altKey: [
            {
              emit: "(({receiver}).altKey)",
              returnType: "bool",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          ctrlKey: [
            {
              emit: "(({receiver}).ctrlKey)",
              returnType: "bool",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          metaKey: [
            {
              emit: "(({receiver}).metaKey)",
              returnType: "bool",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          shiftKey: [
            {
              emit: "(({receiver}).shiftKey)",
              returnType: "bool",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          repeat: [
            {
              emit: "(({receiver}).repeat)",
              returnType: "bool",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          isComposing: [
            {
              emit: "(({receiver}).isComposing)",
              returnType: "bool",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          // The node an event names. Both are real members of the engine's event
          // struct, so the getter is the member read itself -- but it must be
          // STATED, because without a row here the emitter has no spelling for
          // `event.currentTarget` and the whole `onInput` handler falls to the
          // boxed path (or refuses).
          target: [
            {
              emit: "(({receiver}).target)",
              returnType: "gea::framework::events::EventTarget",
              receiverTypes: EVENT_RECEIVER_TYPES,
              nullableNativeResult: {
                backing: "gea::embedded::ui::NodeHandle",
                emit: "([](const auto &target) { using Node = gea::embedded::ui::NodeHandle; return target.valid() ? gea::Optional<Node>{Node(target)} : gea::Optional<Node>{}; })(({receiver}).target)",
              },
            },
            {
              emit: "gea::embedded::ui::NodeHandle(({receiver}).target)",
              returnType: "gea::embedded::ui::NodeHandle",
              resultDeclaration: "Element",
              receiverTypes: TOUCH_POINT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          currentTarget: [
            {
              emit: "(({receiver}).currentTarget)",
              returnType: "gea::framework::events::EventTarget",
              receiverTypes: EVENT_RECEIVER_TYPES,
            },
          ],
          x: [
            { emit: "({receiver}).x()", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES },
            {
              emit: "static_cast<double>(({receiver}).x)",
              returnType: "double",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          y: [
            { emit: "({receiver}).y()", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES },
            {
              emit: "static_cast<double>(({receiver}).y)",
              returnType: "double",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          timeStamp: [
            {
              emit: "static_cast<double>(({receiver}).timeStamp)",
              returnType: "double",
              receiverTypes: EVENT_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          clientX: [
            {
              emit: "static_cast<double>(({receiver}).clientX)",
              returnType: "double",
              receiverTypes: [...EVENT_RECEIVER_TYPES, ...TOUCH_POINT_RECEIVER_TYPES],
              doesNotPublishReceiver: true,
            },
          ],
          clientY: [
            {
              emit: "static_cast<double>(({receiver}).clientY)",
              returnType: "double",
              receiverTypes: [...EVENT_RECEIVER_TYPES, ...TOUCH_POINT_RECEIVER_TYPES],
              doesNotPublishReceiver: true,
            },
          ],
          pageX: [
            {
              emit: "static_cast<double>(({receiver}).pageX)",
              returnType: "double",
              receiverTypes: [...EVENT_RECEIVER_TYPES, ...TOUCH_POINT_RECEIVER_TYPES],
              doesNotPublishReceiver: true,
            },
          ],
          pageY: [
            {
              emit: "static_cast<double>(({receiver}).pageY)",
              returnType: "double",
              receiverTypes: [...EVENT_RECEIVER_TYPES, ...TOUCH_POINT_RECEIVER_TYPES],
              doesNotPublishReceiver: true,
            },
          ],
          screenX: [
            {
              emit: "static_cast<double>(({receiver}).screenX)",
              returnType: "double",
              receiverTypes: [...EVENT_RECEIVER_TYPES, ...TOUCH_POINT_RECEIVER_TYPES],
              doesNotPublishReceiver: true,
            },
          ],
          screenY: [
            {
              emit: "static_cast<double>(({receiver}).screenY)",
              returnType: "double",
              receiverTypes: [...EVENT_RECEIVER_TYPES, ...TOUCH_POINT_RECEIVER_TYPES],
              doesNotPublishReceiver: true,
            },
          ],
          // `RotaryEvent.delta` -- the engine's own field, written by
          // `dispatchDocumentRotary` (`engine/ui/tree_events.cpp`) as
          // `event.delta = delta`. Not `keyCode`: `PointerEvent` carries both, and
          // a rotary tick would have read the key code instead.
          delta: [
            {
              emit: "static_cast<double>(({receiver}).delta)",
              returnType: "double",
              doesNotPublishReceiver: true,
              receiverTypes: [
                "gea::framework::events::PointerEvent",
                "RotaryEvent",
              ],
            },
          ],
          // `WheelEvent` (index.d.ts): the engine's own wheel fields, written by
          // the host's wheel bridge (macOS `geaDispatchWheel`) before dispatch
          // and converted to CSS px with clientX/clientY. `phase` /
          // `momentumPhase` are the gea trackpad-phase extension.
          deltaX: [{ emit: "(({receiver}).deltaX)", returnType: "double", receiverTypes: EVENT_RECEIVER_TYPES, doesNotPublishReceiver: true }],
          deltaY: [{ emit: "(({receiver}).deltaY)", returnType: "double", receiverTypes: EVENT_RECEIVER_TYPES, doesNotPublishReceiver: true }],
          deltaZ: [{ emit: "(({receiver}).deltaZ)", returnType: "double", receiverTypes: EVENT_RECEIVER_TYPES, doesNotPublishReceiver: true }],
          deltaMode: [{ emit: "static_cast<double>(({receiver}).deltaMode)", returnType: "double", receiverTypes: EVENT_RECEIVER_TYPES, doesNotPublishReceiver: true }],
          phase: [{ emit: "(({receiver}).wheelPhase)", returnType: "std::string", receiverTypes: EVENT_RECEIVER_TYPES, doesNotPublishReceiver: true }],
          momentumPhase: [{ emit: "(({receiver}).momentumPhase)", returnType: "std::string", receiverTypes: EVENT_RECEIVER_TYPES, doesNotPublishReceiver: true }],
          // `<virtual-list>`'s scroll geometry, read off the engine's own
          // accessors rather than through the dynamic element-property table.
          // `scrollTop`/`scrollLeft` are the standard layout scroll offsets every
          // scrollable node has (`Tree::scrollTop`, tree_internal.h); `rowHeight`
          // is the measured height of the first slot child, which
          // `VirtualListRenderer` caches while computing the virtual content
          // height (internal.h) and which the app windows its recycled slots
          // from. Each is an engine `int`, widened here because the declared
          // property is a `number`.
          rowHeight: [
            {
              emit: geaVirtualListRowHeightEmit,
              returnType: "double",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          scrollTop: [
            {
              emit: "static_cast<double>(gea::embedded::ui::Tree::instance().scrollTop(({receiver}).id()))",
              returnType: "double",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          scrollLeft: [
            {
              emit: "static_cast<double>(gea::embedded::ui::Tree::instance().scrollLeft(({receiver}).id()))",
              returnType: "double",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              doesNotPublishReceiver: true,
            },
          ],
          classList: [
            {
              emit: "({receiver}).classList()",
              returnType: "gea::embedded::ui::ClassList",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          // `fetch(...)` returns a concrete `gea::host::FetchResponse` whose `ok` /
          // `status` / `statusText` are plain C++ data members (see
          // packages/core/include/host/fetch.h). Without a getter binding a typed
          // `if (!response.ok)` finds no native accessor and falls through to the
          // dynamic `record_get` path, which for a native struct SFINAEs out to
          // `gea_cpp_value::missing()` — a boxed value AND a correctness bug, since
          // `!missing()` is constant-true so the failure branch always runs. Read the
          // fields directly. The `.text()`/`.bytes()` methods are in nativeMemberMethods.
          ok: [
            {
              emit: "({receiver}).ok",
              returnType: "bool",
              receiverTypes: ["gea::host::FetchResponse"],
            },
          ],
          status: [
            {
              emit: "({receiver}).status",
              returnType: "double",
              receiverTypes: ["gea::host::FetchResponse"],
            },
          ],
          statusText: [
            {
              emit: "({receiver}).status_text",
              returnType: "std::string",
              receiverTypes: ["gea::host::FetchResponse"],
            },
          ],
          headers: [
            {
              emit: "gea::host::FetchHeaders(({receiver}).headers)",
              returnType: "gea::host::FetchHeaders",
              receiverTypes: ["gea::host::FetchResponse"],
            },
          ],
          // `loadImage(...)` / cached tiles flow as a concrete `gea::host::GeaEmbeddedImage`
          // (see packages/host/include/host/image.h): `width`/`height`/`frameCount` are
          // plain C++ `int` DATA MEMBERS and `isAnimated` a `bool` member, while
          // `play()`/`pause()`/`seek()`/`dispose()` are methods (handled by the default
          // native method-call path). Without these getter bindings a typed
          // `image.width` finds no native accessor and the property-read path falls
          // through to a getter-method-call form (`image.width()`), which fails to
          // compile because the field is not callable. Read the fields directly. The
          // type alias `LoadedImage = GeaEmbeddedImage` resolves to `GeaEmbeddedImage`,
          // so the unqualified name covers aliased receivers too.
          width: [
            { emit: "({receiver}).width()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::NativeComputedStyle"] },
            { emit: "({receiver}).width()", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES },
            { emit: "({receiver}).canvasWidth()", returnType: "double", receiverTypes: ["gea::embedded::ui::NodeHandle", "GeaCanvasElement", "HTMLCanvasElement"] },
            {
              emit: "({receiver}).width",
              returnType: "double",
              receiverTypes: ["gea::embedded::ui::CanvasTextMetrics", "TextMetrics"],
            },
            {
              emit: "({receiver}).width",
              returnType: "double",
              receiverTypes: IMAGE_RECEIVER_TYPES,
            },
            {
              emit: "({receiver}).width",
              returnType: "double",
              receiverTypes: [...IMAGE_DATA_565_RECEIVER_TYPES, "gea_ir::CanvasImageData", "ImageData"],
            },
          ],
          height: [
            { emit: "({receiver}).height()", returnType: "std::string", receiverTypes: ["gea::embedded::ui::NativeComputedStyle"] },
            { emit: "({receiver}).height()", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES },
            { emit: "({receiver}).canvasHeight()", returnType: "double", receiverTypes: ["gea::embedded::ui::NodeHandle", "GeaCanvasElement", "HTMLCanvasElement"] },
            {
              emit: "({receiver}).height",
              returnType: "double",
              receiverTypes: IMAGE_RECEIVER_TYPES,
            },
            {
              emit: "({receiver}).height",
              returnType: "double",
              receiverTypes: [...IMAGE_DATA_565_RECEIVER_TYPES, "gea_ir::CanvasImageData", "ImageData"],
            },
          ],
          data16: [
            {
              emit: "({receiver}).data16",
              returnType: "gea::Ref<gea::TypedArray<std::uint16_t>>",
              receiverTypes: IMAGE_DATA_565_RECEIVER_TYPES,
            },
          ],
          frameCount: [
            {
              emit: "({receiver}).frameCount",
              returnType: "double",
              receiverTypes: IMAGE_RECEIVER_TYPES,
            },
          ],
          isAnimated: [
            {
              emit: "({receiver}).isAnimated",
              returnType: "bool",
              receiverTypes: IMAGE_RECEIVER_TYPES,
            },
          ],
          // Flat `gea_ir::domStyle({receiver})` call, NOT the dot-call `({receiver}).style()`
          // this used to read: `solveHostNativeMemberPropertyRead`
          // (`property-access-plan-solver.ts`) only plans a property-GET whose emit
          // template is exactly `symbol({receiver})` — a dot-call has no template slot
          // at all (see that function's own doc comment, which used to name `.style`
          // as one of the two accessors "declined... nothing regresses, since neither
          // has a plan today either", alongside `.content`). Without a plan here
          // `const style = el.style` (gea's own `reactiveStyle`/`reactiveStyleProp`
          // runtime helpers, packages/gea/src/runtime/reactive-style.ts) failed
          // `missing-property-access-plan` before ever reaching `.setProperty`/
          // `.removeProperty`. `gea_ir::domStyle` (cpp-ir-dom-style.ts) is the flat
          // wrapper `node.style()` needed to make this producer's shape match.
          style: [
            {
              emit: "gea_ir::domStyle({receiver})",
              returnType: "gea::embedded::ui::Style",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          disabled: [{ emit: "gea::embedded::ui::NodeHandle({receiver}).disabled()", returnType: "bool", receiverTypes: [...NODE_HANDLE_RECEIVER_TYPES, ...EVENT_TARGET_RECEIVER_TYPES] }],
          isConnected: [
            {
              emit: "gea::embedded::ui::NodeHandle({receiver}).isConnected()",
              returnType: "bool",
              receiverTypes: EVENT_TARGET_RECEIVER_TYPES,
            },
            {
              emit: "({receiver}).isConnected()",
              returnType: "bool",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          nodeType: [
            {
              emit: "((void)({receiver}), 9.0)",
              returnType: "double",
              receiverTypes: ["gea::host::DocumentFacade"],
            },
            {
              emit: "static_cast<double>(static_cast<int>(({receiver}).nodeType))",
              returnType: "double",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          parentNode: [
            {
              emit: "({receiver}).parentHandle()",
              returnType: "gea::embedded::ui::NodeHandle",
              resultDeclaration: "Node",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          lastElementChild: [
            {
              emit: "({receiver}).lastElementChildHandle()",
              returnType: "gea::embedded::ui::NodeHandle",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          // Nodes in the embedded tree all belong to the same document.
          ownerDocument: [
            {
              emit: "((void)({receiver}), nullptr)",
              returnType: "std::nullptr_t",
              receiverTypes: ["gea::host::DocumentFacade"],
            },
            {
              emit: "gea::host::documentValue",
              returnType: "gea::host::DocumentFacade",
              resultDeclaration: "Document",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          // Embedded templates retain their parsed children directly on the template
          // node, so `template.content` IS the receiver: the same NodeHandle, not a
          // boxed copy of it. `DocumentFragment` lowers to NodeHandle, so boxing here
          // would hand a statically typed handle to the dynamic carrier for nothing.
          // Keep the row itself: without it geatsc falls back to a missing dynamic
          // property and lowers `template.content.firstChild` to
          // `domFirstChild(missing())`, which makes every multi-node JSX template
          // mount an invalid root.
          content: [
            {
              emit: "({receiver})",
              returnType: "gea::embedded::ui::NodeHandle",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          firstChild: [
            {
              emit: "({receiver}).firstChildHandle()",
              returnType: "gea::embedded::ui::NodeHandle",
              resultDeclaration: "Node",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          lastChild: [
            {
              emit: "({receiver}).lastChildHandle()",
              returnType: "gea::embedded::ui::NodeHandle",
              resultDeclaration: "Node",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          // `node.nextSibling` -> a typed NodeHandle (not boxed): the compiled-component
          // keyed-list reconciler does `NodeHandle ref = entry.element.nextSibling` then
          // `container.insertBefore(ref, ...)`, so keeping it native avoids a box/unbox
          // round-trip on the reconcile hot path.
          nextSibling: [
            {
              emit: "gea_ir::domNextSibling({receiver})",
              returnType: "gea::embedded::ui::NodeHandle",
              resultDeclaration: "Node",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          previousSibling: [
            {
              emit: "({receiver}).previousSiblingHandle()",
              returnType: "gea::embedded::ui::NodeHandle",
              resultDeclaration: "Node",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          childNodes: [
            {
              emit: "({receiver}).childNodesHandle()",
              returnType: "gea::embedded::ui::ChildNodeList",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          children: [
            {
              emit: "({receiver}).elementChildren()",
              returnType: "std::vector<gea::embedded::ui::NodeHandle>",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          id: [
            { emit: 'std::string(({receiver}).getAttribute("id"))', returnType: "std::string", receiverTypes: NODE_HANDLE_RECEIVER_TYPES },
            {
              emit: "({receiver}).id()",
              returnType: "std::string",
              receiverTypes: [
                "gea::host::MediaStream",
                "MediaStream",
                "gea::host::MediaStreamTrack",
                "MediaStreamTrack",
              ],
            },
          ],
          kind: [
            {
              emit: "({receiver}).kind()",
              returnType: "std::string",
              receiverTypes: [
                "gea::host::MediaStreamTrack",
                "MediaStreamTrack",
              ],
            },
          ],
          readyState: [
            {
              emit: "({receiver}).readyState()",
              returnType: "std::string",
              receiverTypes: [
                "gea::host::MediaStreamTrack",
                "MediaStreamTrack",
              ],
            },
          ],
          // `pc.connectionState` -- a TS PROPERTY (`readonly connectionState:
          // 'new' | 'connecting' | ...`) and a C++ ACCESSOR (`std::string
          // connectionState() const`, `host/rtc.h`), which is exactly why it is a
          // property-getter row whose template calls: the access itself is a
          // value, and the parentheses belong to the host's spelling of it rather
          // than to the program's syntax.
          //
          // Read-only on both sides, so no `nativeMemberPropertySetters` twin: the
          // engine publishes the state and `enqueue_connection_state_change` is
          // the only thing that writes it. A write is refused by name at the site.
          //
          // Every arm of the declared union is a string literal, so the carrier
          // collapses to `std::string` -- the same type the accessor returns, and
          // what makes `cs === 'connected'` an ordinary string comparison.
          connectionState: [
            {
              emit: "({receiver}).connectionState()",
              returnType: "std::string",
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
            },
          ],
          enabled: [
            {
              emit: "({receiver}).enabled()",
              returnType: "bool",
              receiverTypes: [
                "gea::host::MediaStreamTrack",
                "MediaStreamTrack",
              ],
            },
          ],
          state: [
            {
              emit: "static_cast<std::string>(({receiver}).state)",
              returnType: "std::string",
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
            },
          ],
          mimeType: [
            {
              emit: "({receiver}).mimeType()",
              returnType: "std::string",
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
            },
          ],
          // The recorder's handlers live in a table keyed by its handle, not in
          // the value (`MediaRecorderHandlerProperty` in `host/media.h`), so
          // audio delivered after `start()` returns finds the handler set on any
          // copy of the recorder; a read gives the stored handler back.
          ondataavailable: [
            {
              emit: "({receiver}).ondataavailable.get()",
              returnType:
                "std::function<void(gea::host::MediaRecorderDataEvent)>",
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
            },
          ],
          onstop: [
            {
              emit: "({receiver}).onstop.get()",
              returnType: "std::function<void()>",
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
            },
          ],
          onerror: [
            {
              emit: "({receiver}).onerror.get()",
              returnType:
                "std::function<void(gea::host::MediaRecorderErrorEvent)>",
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
            },
          ],
          // Samples a recorder in memory lost because the app fell behind: the
          // recorder's total since start(), or one gap's on its error event.
          droppedSamples: [
            {
              emit: "({receiver}).droppedSamples()",
              returnType: "double",
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
            },
            {
              emit: "({receiver}).droppedSamples",
              returnType: "double",
              receiverTypes: [
                "gea::host::MediaRecorderErrorEvent",
                "MediaRecorderErrorEvent",
              ],
            },
          ],
          message: [
            {
              emit: "({receiver}).message",
              returnType: "std::string",
              receiverTypes: [
                "gea::host::MediaRecorderErrorEvent",
                "MediaRecorderErrorEvent",
              ],
            },
          ],
          // What the `ondataavailable` handler is HANDED. The event and the blob
          // are both plain engine structs (`MediaRecorderDataEvent { GeaAudioBlob
          // data; }`, `GeaAudioBlob { std::string path; ... }` in `host/media.h`),
          // so each read is the data-member read itself -- no bridge, no boxed
          // record. `nativeTypes` above already gives both declarations a carrier;
          // without these two rows the carrier existed and the member spellings did
          // not, which is the same one-sided statement the recorder's own `stop`
          // and `ondataavailable` write were missing. Keyed by carrier, so the very
          // generic names `data` and `path` answer only for these two structs.
          nodeValue: [
            {
              emit: "([&]() -> gea::Optional<std::string> { const auto* value = ({receiver}).characterData(); return value ? gea::Optional<std::string>(*value) : gea::Optional<std::string>{}; }())",
              returnType: "gea::Optional<std::string>",
              optionalResultAbsence: "null",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          data: [
            {
              emit: "({receiver}).data",
              returnType: "gea::Ref<gea::TypedArray<gea::ClampedUint8>>",
              receiverTypes: ["gea_ir::CanvasImageData", "ImageData"],
            },
            {
              emit: "([&]() -> gea::Optional<std::string> { const auto* value = ({receiver}).characterData(); return value ? gea::Optional<std::string>(*value) : gea::Optional<std::string>{}; }())",
              returnType: "gea::Optional<std::string>",
              optionalResultAbsence: "undefined",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
            {
              emit: "({receiver}).data",
              returnType: "gea::host::GeaAudioBlob",
              receiverTypes: [
                "gea::host::MediaRecorderDataEvent",
                "MediaRecorderDataAvailableEvent",
              ],
            },
          ],
          path: [
            {
              emit: "({receiver}).path",
              returnType: "std::string",
              receiverTypes: ["gea::host::GeaAudioBlob", "GeaAudioBlob"],
            },
          ],
          // A recorder's blob: its length in bytes and its MIME type.
          size: [
            {
              emit: "({receiver}).size",
              returnType: "double",
              receiverTypes: ["gea::host::GeaAudioBlob", "GeaAudioBlob"],
            },
          ],
          currentTime: [
            {
              emit: "static_cast<double>(({receiver}).currentTime)",
              returnType: "double",
              receiverTypes: ["gea::host::AudioContext", "AudioContext"],
            },
          ],
          destination: [
            {
              emit: "static_cast<gea::host::AudioDestinationNode>(({receiver}).destination)",
              returnType: "gea::host::AudioDestinationNode",
              receiverTypes: ["gea::host::AudioContext", "AudioContext"],
            },
          ],
          frequency: [
            {
              emit: "static_cast<gea::host::AudioParam>(({receiver}).frequency)",
              returnType: "gea::host::AudioParam",
              receiverTypes: ["gea::host::OscillatorNode", "OscillatorNode"],
            },
          ],
          value: [
            { emit: "gea::host::formValue(gea::embedded::ui::NodeHandle({receiver}))", returnType: "std::string", receiverTypes: ["HTMLOutputElement", "HTMLSelectElement"] },
            {
              emit: "static_cast<double>(({receiver}).value)",
              returnType: "double",
              receiverTypes: ["gea::host::AudioParam", "AudioParam"],
            },
            // `InputEvent.currentTarget.value` -- the edited text. Not a data member
            // anywhere: the engine keeps an input's text in the node's `value`
            // ATTRIBUTE (the macOS text bridge writes it in `textDidChange:`, the
            // renderer reads it back to seed the field), and `EventTarget` publishes
            // exactly that accessor. `getAttribute` never answers `nullptr` (it
            // returns `""` for a missing attribute and for an invalid node), so the
            // `std::string` construction is total. This is byte-for-byte the
            // spelling v1 emitted for `event.currentTarget.value`.
            {
              emit: 'std::string(({receiver}).getAttribute("value"))',
              returnType: "std::string",
              receiverTypes: EVENT_TARGET_RECEIVER_TYPES,
            },
            // The same property on a NODE receiver, for `el.value` written against
            // a `Component`'s own element rather than off an event.
            {
              emit: 'std::string(gea::embedded::ui::Tree::instance().getAttribute(({receiver}).id(), "value"))',
              returnType: "std::string",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            },
          ],
          length: [
            {
              emit: "static_cast<double>(({receiver}).length())",
              returnType: "double",
              receiverTypes: ["gea::embedded::ui::ChildNodeList", "NodeList", "gea::embedded::ui::ElementTagCollection", "HTMLCollection"],
            },
            {
              emit: "({receiver}).getLength()",
              returnType: "double",
              receiverTypes: ["gea::host::AudioBuffer", "AudioBuffer"],
            },
          ],
          duration: [
            {
              emit: "({receiver}).getDuration()",
              returnType: "double",
              receiverTypes: ["gea::host::AudioBuffer", "AudioBuffer"],
            },
          ],
          numberOfChannels: [
            {
              emit: "({receiver}).getNumberOfChannels()",
              returnType: "double",
              receiverTypes: ["gea::host::AudioBuffer", "AudioBuffer"],
            },
          ],
          buffer: [
            {
              emit: "static_cast<gea::host::AudioBuffer>(({receiver}).buffer)",
              returnType: "gea::host::AudioBuffer",
              receiverTypes: [
                "gea::host::AudioBufferSourceNode",
                "AudioBufferSourceNode",
              ],
            },
          ],
        },
        nativeMemberPropertySetters: {
          direction: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setDirection(gea_ir::canvasString({value}))", returnType: "void" }],
          lang: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setLang(gea_ir::canvasString({value}))", returnType: "void" }],
          fontStretch: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setFontStretch(gea_ir::canvasString({value}))", returnType: "void" }],
          fontKerning: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setFontKerning(gea_ir::canvasString({value}))", returnType: "void" }],
          fontVariantCaps: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setFontVariantCaps(gea_ir::canvasString({value}))", returnType: "void" }],
          textRendering: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setTextRendering(gea_ir::canvasString({value}))", returnType: "void" }],
          letterSpacing: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setLetterSpacing(gea_ir::canvasString({value}))", returnType: "void" }],
          wordSpacing: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setWordSpacing(gea_ir::canvasString({value}))", returnType: "void" }],
          imageSmoothingEnabled: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setImageSmoothingEnabled({value})", returnType: "void" }],
          imageSmoothingQuality: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setImageSmoothingQuality(gea_ir::canvasString({value}))", returnType: "void" }],
          filter: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setFilter(gea_ir::canvasString({value}))", returnType: "void" }],
          textAlign: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "gea_ir::canvasSetTextAlign({receiver}, {value})", returnType: "void" }],
          textBaseline: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "gea_ir::canvasSetTextBaseline({receiver}, {value})", returnType: "void" }],
          lineWidth: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "gea_ir::canvasSetLineWidth({receiver}, {value})", returnType: "void" }],
          globalAlpha: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "gea_ir::canvasSetGlobalAlpha({receiver}, {value})", returnType: "void" }],
          lineDashOffset: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setLineDashOffset({value})", returnType: "void" }],
          miterLimit: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setMiterLimit({value})", returnType: "void" }],
          lineJoin: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setLineJoin({value})", returnType: "void" }],
          lineCap: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setLineCap({value})", returnType: "void" }],
          shadowOffsetY: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setShadowOffsetY({value})", returnType: "void" }],
          shadowOffsetX: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setShadowOffsetX({value})", returnType: "void" }],
          shadowBlur: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setShadowBlur({value})", returnType: "void" }],
          shadowColor: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setShadowColor({value})", returnType: "void" }],
          globalCompositeOperation: [{ receiverTypes: ["gea::embedded::ui::CanvasRenderingContext2D", "CanvasRenderingContext2D"], emit: "({receiver}).setGlobalCompositeOperation({value})", returnType: "void" }],
          title: [{ emit: '({receiver}).setAttribute(std::string("title"), std::string({value}))', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          name: [{ emit: '({receiver}).setAttribute(std::string("name"), std::string({value}))', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          min: [{ emit: '({receiver}).setAttribute(std::string("min"), std::string({value}))', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          max: [{ emit: '({receiver}).setAttribute(std::string("max"), std::string({value}))', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          step: [{ emit: '({receiver}).setAttribute(std::string("step"), std::string({value}))', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          label: [{ emit: '({receiver}).setAttribute(std::string("label"), std::string({value}))', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          id: [{ emit: '({receiver}).setAttribute(std::string("id"), std::string({value}))', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          hidden: [{ emit: 'gea::runtime::host::domToggleAttribute({receiver}, std::string("hidden"), {value})', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          checked: [{ emit: 'gea::runtime::host::domToggleAttribute({receiver}, std::string("checked"), {value})', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          open: [{ emit: 'gea::runtime::host::domToggleAttribute({receiver}, std::string("open"), {value})', returnType: "void", receiverTypes: NODE_HANDLE_RECEIVER_TYPES }],
          onclick: [eventPropertySetter("click")],
          onchange: [eventPropertySetter("change")],
          ontoggle: [eventPropertySetter("toggle")],
          oninput: [eventPropertySetter("input")],
          className: [{
            emit: "({receiver}).classList().set({value})",
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            returnType: "void",
          }],
          x: [{ emit: "(({receiver}).x() = ({value}))", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES }],
          y: [{ emit: "(({receiver}).y() = ({value}))", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES }],
          width: [
            { emit: "(({receiver}).width() = ({value}))", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES },
            { emit: "(({receiver}).setCanvasWidth({value}), static_cast<double>({value}))", returnType: "double", receiverTypes: ["gea::embedded::ui::NodeHandle", "GeaCanvasElement", "HTMLCanvasElement"] },
          ],
          height: [
            { emit: "(({receiver}).height() = ({value}))", returnType: "double", receiverTypes: DOM_RECT_RECEIVER_TYPES },
            { emit: "(({receiver}).setCanvasHeight({value}), static_cast<double>({value}))", returnType: "double", receiverTypes: ["gea::embedded::ui::NodeHandle", "GeaCanvasElement", "HTMLCanvasElement"] },
          ],
          // Installing an event handler on a WebSocket / RTCPeerConnection.
          //
          // `packages/host/include/host/websocket.h` and `.../rtc.h` already ship
          // the per-handle `CallbackTable`, the platform producers and
          // `runCallbacks()`. Their `on*Property::operator=` overloads, though,
          // take v1's `gea_cpp_value` and are compiled only
          // `#ifdef GEA_CPP_VALUE_AVAILABLE`, so on the unboxed backend
          // `ws.onopen = fn` resolved no overload at all and `examples/dialer`
          // could not compile -- a socket it opened could never call back.
          //
          // These rows route each assignment to the native adapter in the
          // compiler's own runtime (`gea::runtime::hostevent`), which builds the
          // declared event record field by field from the native callback's
          // arguments. The adapters live there rather than on the host classes
          // because they name `gea::Ref`/`gea::Optional`/`gea::CallableObject` --
          // runtime types `gea/embedded-host.h` exists to keep the host package
          // free of.
          onopen: [
            {
              emit: "gea::runtime::hostevent::setWebSocketOnOpen({receiver}, {value})",
              receiverTypes: WEB_SOCKET_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          onmessage: [
            {
              emit: "gea::runtime::hostevent::setWebSocketOnMessage({receiver}, {value})",
              receiverTypes: WEB_SOCKET_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          onclose: [
            {
              emit: "gea::runtime::hostevent::setWebSocketOnClose({receiver}, {value})",
              receiverTypes: WEB_SOCKET_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          onerror: [
            {
              emit: "gea::runtime::hostevent::setWebSocketOnError({receiver}, {value})",
              receiverTypes: WEB_SOCKET_RECEIVER_TYPES,
              returnType: "void",
            },
            // `MediaRecorder.onerror`: stored like its `ondataavailable` below.
            {
              emit: "({receiver}).onerror = {value}",
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
              returnType: "void",
            },
          ],
          onicecandidate: [
            {
              emit: "gea::runtime::hostevent::setRtcOnIceCandidate({receiver}, {value})",
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          onconnectionstatechange: [
            {
              emit: "gea::runtime::hostevent::setRtcOnConnectionStateChange({receiver}, {value})",
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          oniceconnectionstatechange: [
            {
              emit: "gea::runtime::hostevent::setRtcOnIceConnectionStateChange({receiver}, {value})",
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          // The write half of the two scroll offsets above. `setScrollTop` narrows
          // to the engine's `int`, exactly as the dynamic path already does before
          // calling the same setter.
          disabled: [{ emit: "gea::embedded::ui::NodeHandle({receiver}).setDisabled({value})", returnType: "void", receiverTypes: [...NODE_HANDLE_RECEIVER_TYPES, ...EVENT_TARGET_RECEIVER_TYPES] }],
          scrollTop: [
            {
              emit: "gea::embedded::ui::Tree::instance().setScrollTop(({receiver}).id(), static_cast<int>({value}))",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              returnType: "void",
              preservesOwnDescriptor: true,
            },
          ],
          scrollLeft: [
            {
              emit: "gea::embedded::ui::Tree::instance().setScrollLeft(({receiver}).id(), static_cast<int>({value}))",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              returnType: "void",
              preservesOwnDescriptor: true,
            },
          ],
          // Generated JSX template factories initialize retained DOM nodes through
          // these two standard properties. Keep the templates in geatsc's exact
          // flat-call setter shape so the sealed property plan can name one symbol
          // and the typed emitter can pass receiver/value without interpreting C++.
          innerHTML: [
            {
              emit: "gea_ir::domSetInnerHtml({receiver}, {value})",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          textContent: [
            {
              emit: "gea_ir::domSetTextContent({receiver}, {value})",
              storeArgument: "nullable-dom-string",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          nodeValue: [
            {
              emit: "({receiver}).setCharacterData({value})",
              storeArgument: "nullable-dom-string",
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          display: [
            {
              emit: "({receiver}).display(gea_ir::styleDisplayValue({value}))",
              receiverTypes: ["gea::embedded::ui::Style"],
            },
          ],
          enabled: [
            {
              emit: "({receiver}).setEnabled({value})",
              receiverTypes: [
                "gea::host::MediaStreamTrack",
                "MediaStreamTrack",
              ],
            },
          ],
          buffer: [
            {
              emit: "({receiver}).buffer = {value}",
              receiverTypes: [
                "gea::host::AudioBufferSourceNode",
                "AudioBufferSourceNode",
              ],
            },
          ],
          type: [
            {
              emit: "({receiver}).type = {value}",
              receiverTypes: ["gea::host::OscillatorNode", "OscillatorNode"],
            },
          ],
          value: [
            { emit: "gea::host::setFormValue(gea::embedded::ui::NodeHandle({receiver}), std::string({value}))", returnType: "void", receiverTypes: ["HTMLOutputElement", "HTMLSelectElement"] },
            {
              emit: "({receiver}).value = {value}",
              receiverTypes: ["gea::host::AudioParam", "AudioParam"],
            },
            // ButtonElement.value reflects the actual node attribute; it is not
            // a label mutation or an event. NodeHandle guards allocation lifetime.
            {
              emit: 'gea::embedded::ui::NodeHandle({receiver}).setAttribute(std::string("value"), {value})',
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              returnType: "void",
            },
          ],
          // The recorder's two callbacks. `MediaRecorder.ondataavailable` and
          // `.onstop` are DECLARED settable (`core/index.d.ts`: `ondataavailable:
          // ((event) => void) | null`) and are plain public `std::function` data
          // members on the engine class (`host/media.h`), so the write is the
          // member assignment itself. The read half was already stated above and
          // the write was not, which is exactly the asymmetry that made
          // `recorder.ondataavailable = handler` refuse by name ("claimed by no
          // host member table as a settable property") while `recorder.onstop`
          // read fine -- one member, one direction stated.
          ondataavailable: [
            {
              emit: "({receiver}).ondataavailable = {value}",
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
              returnType: "void",
            },
          ],
          onstop: [
            {
              emit: "({receiver}).onstop = {value}",
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
              returnType: "void",
            },
          ],
        },
        canvasContextMethods: {
          drawElementImage: "($receiver).drawElementImage($args)",
          drawFocusIfNeeded: "($receiver).drawFocusIfNeeded($args)",
          getContextAttributes: "($receiver).getContextAttributes()",
          isContextLost: "($receiver).isContextLost()",
          reset: "($receiver).reset()",
          getTransform: "($receiver).getTransform()",
          isPointInPath: "($receiver).isPointInPath($args)",
          isPointInStroke: "($receiver).isPointInStroke($args)",
          strokeText: "gea_ir::canvasStrokeText($receiver, $args)",
          createPattern: "gea_ir::canvasCreatePattern($receiver, $args)",
          clear: "gea_ir::canvasClear($receiver /*$args*/)",
          clearRect: "gea_ir::canvasClearRect($receiver, $args)",
          fillRect: "gea_ir::canvasFillRect($receiver, $args)",
          strokeRect: "gea_ir::canvasStrokeRect($receiver, $args)",
          fillCircle: "gea_ir::canvasFillCircle($receiver, $args)",
          strokeCircle: "gea_ir::canvasStrokeCircle($receiver, $args)",
          fillCircleRgb565: "gea_ir::canvasFillCircleRgb565($receiver, $args)",
          fillTriangleRgb565:
            "gea_ir::canvasFillTriangleRgb565($receiver, $args)",
          fillCirclesRgb565:
            "gea_ir::canvasFillCirclesRgb565($receiver, $args)",
          fillCirclesRgb565Uniform:
            "gea_ir::canvasFillCirclesRgb565Uniform($receiver, $args)",
          fillTrianglesRgb565Sorted:
            "gea_ir::canvasFillTrianglesRgb565Sorted($receiver, $args)",
          beginPath: "gea_ir::canvasBeginPath($receiver /*$args*/)",
          moveTo: "($receiver).moveTo($args)",
          lineTo: "($receiver).lineTo($args)",
          closePath: "($receiver).closePath($args)",
          rect: "($receiver).rect($args)",
          arc: "($receiver).arc($args)",
          arcTo: "($receiver).arcTo($args)",
          ellipse: "($receiver).ellipse($args)",
          roundRect: "($receiver).roundRect($args)",
          quadraticCurveTo: "($receiver).quadraticCurveTo($args)",
          bezierCurveTo: "($receiver).bezierCurveTo($args)",
          fill: "($receiver).fill($args)",
          stroke: "($receiver).stroke($args)",
          clip: "($receiver).clip($args)",
          createLinearGradient: "($receiver).createLinearGradient($args)",
          createRadialGradient: "($receiver).createRadialGradient($args)",
          createConicGradient: "($receiver).createConicGradient($args)",
          getImageData: "gea_ir::canvasGetImageData($receiver, $args)",
          save: "($receiver).save()",
          restore: "($receiver).restore()",
          setTransform: "($receiver).setTransform($args)",
          resetTransform: "($receiver).resetTransform()",
          transform: "($receiver).transform($args)",
          scale: "($receiver).scale($args)",
          translate: "($receiver).translate($args)",
          rotate: "($receiver).rotate($args)",
          setLineDash: "($receiver).setLineDash($args)",
          getLineDash: "($receiver).getLineDash()",
          fillText: "gea_ir::canvasFillText($receiver, $args)",
          drawImage: "gea_ir::canvasDrawImage($receiver, $args)",
          measureText: "gea_ir::canvasMeasureText($receiver, $args)",
          measureTextInkCenter:
            "gea_ir::canvasMeasureTextInkCenter($receiver, $args)",
          drawImageCircle: "gea_ir::canvasDrawImageCircle($receiver, $args)",
          drawImageRotated90CW:
            "gea_ir::canvasDrawImageRotated90CW($receiver, $args)",
          drawImageTiledX: "gea_ir::canvasDrawImageTiledX($receiver, $args)",
          createImageData: "gea_ir::canvasCreateImageData($receiver, $args)",
          __createPackedImage: "gea_ir::canvasCreateImageData($receiver, $args, true)",
          __storeOpaque: "gea_ir::canvasStoreOpaque($receiver, $args)",
          __drawPixels: "gea_ir::canvasDrawPixels($receiver, $args)",
          createImageData565:
            "gea_ir::canvasCreateImageData565($receiver, $args)",
          panelBufferCount: "gea_ir::canvasPanelBufferCount($receiver /*$args*/)",
          createPanelImageData565:
            "gea_ir::canvasCreatePanelImageData565($receiver, $args)",
          acquirePanelBuffer: "gea_ir::canvasAcquirePanelBuffer($receiver /*$args*/)",
          putImageData: "gea_ir::canvasPutImageData($receiver, $args)",
          drawImageData: "gea_ir::canvasDrawImageData($receiver, $args)",
          drawRows: "gea_ir::canvasDrawRows($receiver, $args)",
          pushClip: "gea_ir::canvasPushClip($receiver, $args)",
          popClip: "gea_ir::canvasPopClip($receiver /*$args*/)",
          storeBackground: "gea_ir::canvasStoreBackground($receiver, $args)",
          restoreBackground: "gea_ir::canvasRestoreBackground($receiver, $args)",
          flush: "gea_ir::canvasFlush($receiver /*$args*/)",
          beginBatch: "gea_ir::canvasBeginBatch($receiver /*$args*/)",
          endBatch: "gea_ir::canvasEndBatch($receiver /*$args*/)",
        },
        canvasContextNoThrowMethods: [
          "clear",
          "clearRect",
          "fillRect",
          "strokeRect",
          "strokeCircle",
          "fillCircleRgb565",
          "fillTriangleRgb565",
          "fillCirclesRgb565",
          "fillCirclesRgb565Uniform",
          "fillTrianglesRgb565Sorted",
          "putImageData",
          "drawImageData",
          "beginPath",
          "arc",
          "moveTo",
          "lineTo",
          "rect",
          "closePath",
          "clip",
          "save",
          "restore",
          "setTransform",
          "resetTransform",
          "transform",
          "scale",
          "translate",
          "rotate",
          "setLineDash",
          "fill",
          "stroke",
          "pushClip",
          "popClip",
          "storeBackground",
          "restoreBackground",
          "flush",
          "beginBatch",
          "endBatch",
        ],
        canvasContextPropertySetters: {

          fillStyle: "gea_ir::canvasSetFillStyle($receiver, $value)",
          strokeStyle: "gea_ir::canvasSetStrokeStyle($receiver, $value)",
          font: "gea_ir::canvasSetFont($receiver, $value)",
        },
        frameworkProtocols: [
          {
            kind: "runtime-record-layout-v1",
            semanticCategory: "framework-protocol",
            id: "gea.runtime-record-layout",
            version: 1,
            payload: {
              keyedEntry: {
                fields: {
                  key: "key",
                  item: "item",
                  element: "element",
                  disposer: "disposer",
                  observer: "obs",
                },
                factory: "gea_ir::keyedEntryRecord",
              },
              change: {
                previousValueField: "previousValue",
                newValueField: "newValue",
                factory: "gea_ir::changeRecord",
              },
              arrayItemChange: {
                markerField: "aipu",
                markerValue: true,
                indexField: "arix",
                previousValueField: "previousValue",
                newValueField: "newValue",
                itemDirtyField: "itemDirty",
                factory: "gea_ir::arrayItemChange",
              },
              listChange: {
                typeField: "type",
                startField: "start",
                countField: "count",
                appendType: "append",
                removeType: "remove",
                reorderType: "reorder",
                updateType: "update",
                factory: "gea_ir::listChangeRecord",
              },
            },
          },
          ...HOST_NATIVE_CALLABLE_SIDECARS,
        ],
        // `subscribe.ts`'s local `Observable` interface (`observe(path, handler):
        // () => void`) is duck-typed (`isObservable`) with no `implements` link to
        // any class. `Store` is its one runtime implementer in gea today — this is
        // NOT re-derived or verified by the compiler; it is the same kind of
        // framework-author knowledge `frameworkProtocols` above already
        // declares. Framework and compiler ship together: if gea ever grows a
        // second `Observable` implementer, this fact goes stale and it is this
        // plugin's job to update it, not the compiler's job to catch the drift.
        declaredClosedWorldInterfaceDispatch: [
          {
            interfaceName: "Observable",
            implementingClasses: [
              { moduleSpecifier: "/store.ts", exportName: "Store" },
            ],
          },
        ],
        nullishPropertyFallbackProtocols: [
          {
            propertyName: "id",
            helper: "gea_cpp_default_keyed_list_key",
          },
        ],
        classFactoryHooks: [
          {
            baseClassName: "BLEServer",
            returnedValueStatements: ["bleServers.push_back({value});"],
            defaultValueStatements: ["bleServers.push_back({out});"],
          },
        ],
        hostExternDeclarations: declarations,
        nativeFunctionSignatureSources: {
          requestAnimationFrame: { packageName: "@geastack/host", header: "include/host/timers.h" },
        },
        embeddedHostFunctions: {
          // These are declared by core/index.d.ts rather than the standard lib;
          // btoa also has the host's existing ArrayBuffer/Uint8Array overloads.
          atob: "gea::runtime::hostbase64::decode",
          btoa: "gea::runtime::hostbase64::encode",
          requestAnimationFrame: "gea::host::requestAnimationFrame",
          // The WHATWG timer globals, from the same engine header and the same
          // translation unit as `requestAnimationFrame` above
          // (`core/packages/host/include/host/timers.h`, implemented in
          // `host/timers.cpp`) -- so a program that links the engine at all
          // already links these.
          //
          // They belong in THIS table for the reason `requestAnimationFrame` does:
          // a host global is a PATH, not a value. Left unstated, `setTimeout` is
          // read as an object and emitted as `extern gea::CallableObject<...>
          // setTimeout;` -- a symbol nothing anywhere defines, which compiles
          // cleanly and fails at `ld` (`examples/weather`: "undefined symbol:
          // setTimeout"). Naming the spelling makes the call
          // `gea::host::setTimeout(cb, ms)`, which is the function the engine
          // actually exports.
          // Promise jobs and author microtasks share one FIFO, not a zero-delay timer.
          queueMicrotask: "gea::detail::queuePromiseJob",
          matchMedia: "gea::embedded::ui::matchMedia",
          getComputedStyle: "gea::host::getComputedStyle",
          setTimeout: "gea::host::setTimeout",
          clearTimeout: "gea::host::clearTimeout",
          setInterval: "gea::host::setInterval",
          clearInterval: "gea::host::clearInterval",
          native565: "gea::framework::graphics::pixel::native565",
          standard565: "gea::framework::graphics::pixel::standard565",
          native565Pair: "gea::framework::graphics::pixel::native565Pair",
          standard565Pair: "gea::framework::graphics::pixel::standard565Pair",
          // Author a native pixel directly. Lowers to the constexpr
          // nativeColorValue(r,g,b), so literal args fold to a native pixel constant at
          // build time and the result is a NativeColor marker (see the Rgb565
          // nativeType) -- no 0xRRGGBBAA carrier, no per-draw repack.
          rgb565: "gea::framework::graphics::pixel::nativeColorValue",
          fetch: "gea::host::fetch",
          fetchAsync: "gea::host::fetchAsync",
          fetchUploadFileAsync: "gea::host::fetchUploadFileAsync",
          fetchDownloadFileAsync: "gea::host::fetchDownloadFileAsync",
          fetchUploadProgress: "gea::host::fetchUploadProgress",
          fetchUploadSent: "gea::host::fetchUploadSent",
          fetchUploadTotal: "gea::host::fetchUploadTotal",
          fetchReady: "gea::host::fetchReady",
          fetchResult: "gea::host::fetchResult",
          fetchRelease: "gea::host::fetchRelease",
        },
        embeddedHostNoThrowFunctions: [
          "requestAnimationFrame",
          // Same as `requestAnimationFrame`: registering or cancelling a timer
          // schedules work, it does not run the callback, so none of the four has
          // a throwing path of its own.
          "setTimeout",
          "clearTimeout",
          "setInterval",
          "clearInterval",
          "fetchUploadProgress",
          "fetchUploadSent",
          "fetchUploadTotal",
          "fetchReady",
          "fetchRelease",
        ],
        // `fetch(...)` yields the concrete C++ struct so the result binds as
        // `gea::host::FetchResponse response = gea::host::fetch(...)` (typed members +
        // methods), not a boxed `gea_cpp_value` record. Pairs with the `FetchResponse`
        // entry in `nativeTypes` for explicit `FetchResponse` annotations.
        embeddedHostFunctionReturnTypes: {
          matchMedia: "gea::embedded::ui::MediaQueryMatch",
          getComputedStyle: "gea::embedded::ui::NativeComputedStyle",
          native565: "std::int32_t",
          standard565: "std::int32_t",
          native565Pair: "std::int32_t",
          standard565Pair: "std::int32_t",
          // Native-pixel marker. Registered so an inferred `const COLORS =
          // [rgb565(...), ...]` (no annotation) still lowers to a
          // `std::vector<NativeColor>`, and the value flows native through the canvas
          // APIs while staying distinct from authored uint32 colour arrays.
          rgb565: "gea::framework::graphics::pixel::NativeColor",
          fetch: "gea::host::FetchResponse",
          fetchAsync: "double",
          fetchUploadFileAsync: "double",
          fetchDownloadFileAsync: "double",
          fetchUploadProgress: "double",
          fetchUploadSent: "double",
          fetchUploadTotal: "double",
          fetchReady: "bool",
          fetchResult: "gea::host::FetchResponse",
          fetchRelease: "void",
        },
        // `image.make(id)` yields the native `GeaEmbeddedImage` handle. The return type
        // is registered here (not just an emit string) so `loadImage()`'s inferred
        // return — and therefore `await loadImage(...)` and any `GeaEmbeddedImage[]`
        // cache — stays the concrete struct, even though the bundle erased the
        // declared `make(id): GeaEmbeddedImage` type.
        nativeNamespaceMethods: {
          performance: {
            now: {
              emit: "gea::host::performance.now({args})",
              returnType: "double",
              noThrow: true,
            },
            getEntriesByType: {
              emit: "gea::host::performance.getEntriesByType({args})",
              returnType: "std::vector<gea::host::ResourceTiming>",
            },
          },
          // So do the bytes a peer wrote to the peripheral data channel.
          "BLE.peripheral.channel": {
            read: {
              emit: "gea::host::navigator.bluetooth.peripheral.channel.read({args})",
              returnType: "std::vector<std::uint8_t>",
            },
          },
          "bluetooth.peripheral.channel": {
            read: {
              emit: "gea::host::navigator.bluetooth.peripheral.channel.read({args})",
              returnType: "std::vector<std::uint8_t>",
            },
          },
          "navigator.bluetooth.peripheral.channel": {
            read: {
              emit: "gea::host::navigator.bluetooth.peripheral.channel.read({args})",
              returnType: "std::vector<std::uint8_t>",
            },
          },
          // BLE central byte reads come back as native byte vectors, never boxed.
          "BLE.central": {
            scanManufacturerDataAt: {
              emit: "gea::host::navigator.bluetooth.central.scanManufacturerDataAt({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            read: {
              emit: "gea::host::navigator.bluetooth.central.read({args})",
              returnType: "std::vector<std::uint8_t>",
            },
          },
          "bluetooth.central": {
            scanManufacturerDataAt: {
              emit: "gea::host::navigator.bluetooth.central.scanManufacturerDataAt({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            read: {
              emit: "gea::host::navigator.bluetooth.central.read({args})",
              returnType: "std::vector<std::uint8_t>",
            },
          },
          "navigator.bluetooth.central": {
            scanManufacturerDataAt: {
              emit: "gea::host::navigator.bluetooth.central.scanManufacturerDataAt({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            read: {
              emit: "gea::host::navigator.bluetooth.central.read({args})",
              returnType: "std::vector<std::uint8_t>",
            },
          },
          "navigator.mediaDevices": {
            getUserMedia: {
              emit: "gea::host::MediaStream(gea::host::media::get_user_media_audio({args}))",
              returnType: "gea::host::MediaStream",
            },
            enumerateDevices: {
              emit: "gea::detail::hostArrayResult(gea::host::media::enumerate_devices())",
              returnType: "gea::Ref<gea::ArrayObject<gea::host::MediaDeviceInfo>>",
            },
          },
          Geolocation: {
            currentPosition: {
              emit: "gea::host::navigator.geolocation.currentPosition({args})",
              returnType: "gea::host::GeolocationPosition",
              noThrow: true,
            },
            coords: {
              emit: "gea::host::navigator.geolocation.coords({args})",
              returnType: "gea::host::GeolocationCoordinates",
              noThrow: true,
            },
          },
          geolocation: {
            currentPosition: {
              emit: "gea::host::navigator.geolocation.currentPosition({args})",
              returnType: "gea::host::GeolocationPosition",
              noThrow: true,
            },
            coords: {
              emit: "gea::host::navigator.geolocation.coords({args})",
              returnType: "gea::host::GeolocationCoordinates",
              noThrow: true,
            },
          },
          Cryptography: {
            sha256: {
              emit: "gea::host::Cryptography.sha256({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            hmacSha256: {
              emit: "gea::host::Cryptography.hmacSha256({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            hkdfSha256: {
              emit: "gea::host::Cryptography.hkdfSha256({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            aesCtr: {
              emit: "gea::host::Cryptography.aesCtr({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            randomBytes: {
              emit: "gea::host::Cryptography.randomBytes({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            p256GenerateKey: {
              emit: "gea::host::Cryptography.p256GenerateKey({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            p256SharedSecret: {
              emit: "gea::host::Cryptography.p256SharedSecret({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            p256Supported: {
              emit: "gea::host::Cryptography.p256Supported({args})",
              returnType: "bool",
            },
          },
          __gea_Cryptography: {
            sha256: {
              emit: "gea::host::Cryptography.sha256({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            hmacSha256: {
              emit: "gea::host::Cryptography.hmacSha256({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            hkdfSha256: {
              emit: "gea::host::Cryptography.hkdfSha256({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            aesCtr: {
              emit: "gea::host::Cryptography.aesCtr({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            randomBytes: {
              emit: "gea::host::Cryptography.randomBytes({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            p256GenerateKey: {
              emit: "gea::host::Cryptography.p256GenerateKey({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            p256SharedSecret: {
              emit: "gea::host::Cryptography.p256SharedSecret({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            p256Supported: {
              emit: "gea::host::Cryptography.p256Supported({args})",
              returnType: "bool",
            },
          },
          Opus: {
            supported: {
              emit: "gea::host::Opus.supported({args})",
              returnType: "bool",
            },
            createDecoder: {
              emit: "gea::host::Opus.createDecoder({args})",
              returnType: "double",
            },
            decode: {
              emit: "gea::host::Opus.decode({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            destroyDecoder: {
              emit: "gea::host::Opus.destroyDecoder({args})",
              returnType: "void",
            },
          },
          __gea_Opus: {
            supported: {
              emit: "gea::host::Opus.supported({args})",
              returnType: "bool",
            },
            createDecoder: {
              emit: "gea::host::Opus.createDecoder({args})",
              returnType: "double",
            },
            decode: {
              emit: "gea::host::Opus.decode({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            destroyDecoder: {
              emit: "gea::host::Opus.destroyDecoder({args})",
              returnType: "void",
            },
          },
          Files: {
            dataDirectory: {
              emit: "gea::host::Files.dataDirectory({args})",
              returnType: "std::string",
            },
            makeDirectory: {
              emit: "gea::host::Files.makeDirectory({args})",
              returnType: "bool",
            },
            exists: {
              emit: "gea::host::Files.exists({args})",
              returnType: "bool",
            },
            size: {
              emit: "gea::host::Files.size({args})",
              returnType: "double",
            },
            read: {
              emit: "gea::host::Files.read({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            append: {
              emit: "gea::host::Files.append({args})",
              returnType: "bool",
            },
            writeAt: {
              emit: "gea::host::Files.writeAt({args})",
              returnType: "bool",
            },
            truncate: {
              emit: "gea::host::Files.truncate({args})",
              returnType: "bool",
            },
            remove: {
              emit: "gea::host::Files.remove({args})",
              returnType: "bool",
            },
            rename: {
              emit: "gea::host::Files.rename({args})",
              returnType: "bool",
            },
          },
          __gea_Files: {
            dataDirectory: {
              emit: "gea::host::Files.dataDirectory({args})",
              returnType: "std::string",
            },
            makeDirectory: {
              emit: "gea::host::Files.makeDirectory({args})",
              returnType: "bool",
            },
            exists: {
              emit: "gea::host::Files.exists({args})",
              returnType: "bool",
            },
            size: {
              emit: "gea::host::Files.size({args})",
              returnType: "double",
            },
            read: {
              emit: "gea::host::Files.read({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            append: {
              emit: "gea::host::Files.append({args})",
              returnType: "bool",
            },
            writeAt: {
              emit: "gea::host::Files.writeAt({args})",
              returnType: "bool",
            },
            truncate: {
              emit: "gea::host::Files.truncate({args})",
              returnType: "bool",
            },
            remove: {
              emit: "gea::host::Files.remove({args})",
              returnType: "bool",
            },
            rename: {
              emit: "gea::host::Files.rename({args})",
              returnType: "bool",
            },
          },
          MenuBar: {
            supported: {
              emit: "gea::host::MenuBar.supported({args})",
              returnType: "bool",
            },
            install: {
              emit: "gea::host::MenuBar.install({args})",
              returnType: "bool",
            },
            setSymbol: {
              emit: "gea::host::MenuBar.setSymbol({args})",
              returnType: "void",
            },
            shown: {
              emit: "gea::host::MenuBar.shown({args})",
              returnType: "bool",
            },
            show: {
              emit: "gea::host::MenuBar.show({args})",
              returnType: "void",
            },
            hide: {
              emit: "gea::host::MenuBar.hide({args})",
              returnType: "void",
            },
            setMenu: {
              emit: "gea::host::MenuBar.setMenu({args})",
              returnType: "void",
            },
            setAppMenu: {
              emit: "gea::host::MenuBar.setAppMenu({args})",
              returnType: "void",
            },
            showHelp: {
              emit: "gea::host::MenuBar.showHelp({args})",
              returnType: "void",
            },
          },
          __gea_MenuBar: {
            supported: {
              emit: "gea::host::MenuBar.supported({args})",
              returnType: "bool",
            },
            install: {
              emit: "gea::host::MenuBar.install({args})",
              returnType: "bool",
            },
            setSymbol: {
              emit: "gea::host::MenuBar.setSymbol({args})",
              returnType: "void",
            },
            shown: {
              emit: "gea::host::MenuBar.shown({args})",
              returnType: "bool",
            },
            show: {
              emit: "gea::host::MenuBar.show({args})",
              returnType: "void",
            },
            hide: {
              emit: "gea::host::MenuBar.hide({args})",
              returnType: "void",
            },
            setMenu: {
              emit: "gea::host::MenuBar.setMenu({args})",
              returnType: "void",
            },
            setAppMenu: {
              emit: "gea::host::MenuBar.setAppMenu({args})",
              returnType: "void",
            },
            showHelp: {
              emit: "gea::host::MenuBar.showHelp({args})",
              returnType: "void",
            },
          },
          Haptics: {
            vibrate: {
              emit: "gea::host::Haptics.vibrate({args})",
              returnType: "bool",
            },
          },
          BackgroundSession: {
            start: {
              emit: "gea::host::BackgroundSession.start({args})",
              returnType: "bool",
            },
            stop: {
              emit: "gea::host::BackgroundSession.stop({args})",
              returnType: "void",
            },
            state: {
              emit: "gea::host::BackgroundSession.state({args})",
              returnType: "std::string",
            },
            active: {
              emit: "gea::host::BackgroundSession.active({args})",
              returnType: "bool",
            },
          },
          Battery: {
            charging: {
              emit: "gea::host::Battery.charging({args})",
              returnType: "bool",
            },
            level: {
              emit: "gea::host::Battery.level({args})",
              returnType: "double",
              noThrow: true,
            },
          },
          __gea_Haptics: {
            vibrate: {
              emit: "gea::host::Haptics.vibrate({args})",
              returnType: "bool",
            },
          },
          __gea_BackgroundSession: {
            start: {
              emit: "gea::host::BackgroundSession.start({args})",
              returnType: "bool",
            },
            stop: {
              emit: "gea::host::BackgroundSession.stop({args})",
              returnType: "void",
            },
            state: {
              emit: "gea::host::BackgroundSession.state({args})",
              returnType: "std::string",
            },
            active: {
              emit: "gea::host::BackgroundSession.active({args})",
              returnType: "bool",
            },
          },
          __gea_Battery: {
            charging: {
              emit: "gea::host::Battery.charging({args})",
              returnType: "bool",
            },
            level: {
              emit: "gea::host::Battery.level({args})",
              returnType: "double",
              noThrow: true,
            },
          },
          Profiler: {
            nowUs: {
              emit: "gea::host::Profiler.nowUs({args})",
              returnType: "double",
              noThrow: true,
            },
            nowCycles: {
              emit: "gea::host::Profiler.nowCycles({args})",
              returnType: "double",
              noThrow: true,
            },
          },
          __gea_Profiler: {
            nowUs: {
              emit: "gea::host::Profiler.nowUs({args})",
              returnType: "double",
              noThrow: true,
            },
            nowCycles: {
              emit: "gea::host::Profiler.nowCycles({args})",
              returnType: "double",
              noThrow: true,
            },
          },
          PhoneLink: {
            start: {
              emit: "gea::host::PhoneLink.start({args})",
              returnType: "void",
            },
            stop: {
              emit: "gea::host::PhoneLink.stop({args})",
              returnType: "void",
            },
            state: {
              emit: "gea::host::PhoneLink.state({args})",
              returnType: "std::string",
              noThrow: true,
            },
            platform: {
              emit: "gea::host::PhoneLink.platform({args})",
              returnType: "std::string",
              noThrow: true,
            },
            peerName: {
              emit: "gea::host::PhoneLink.peerName({args})",
              returnType: "std::string",
              noThrow: true,
            },
            passkey: {
              emit: "gea::host::PhoneLink.passkey({args})",
              returnType: "std::string",
              noThrow: true,
            },
            forget: {
              emit: "gea::host::PhoneLink.forget({args})",
              returnType: "void",
            },
            phoneTime: {
              emit: "gea::host::PhoneLink.phoneTime({args})",
              returnType: "double",
              noThrow: true,
            },
            seq: {
              emit: "gea::host::PhoneLink.seq({args})",
              returnType: "double",
              noThrow: true,
            },
            next: {
              emit: "gea::host::PhoneLink.next({args})",
              returnType: "bool",
              noThrow: true,
            },
            kind: {
              emit: "gea::host::PhoneLink.kind({args})",
              returnType: "std::string",
              noThrow: true,
            },
            uid: {
              emit: "gea::host::PhoneLink.uid({args})",
              returnType: "double",
              noThrow: true,
            },
            appId: {
              emit: "gea::host::PhoneLink.appId({args})",
              returnType: "std::string",
              noThrow: true,
            },
            appName: {
              emit: "gea::host::PhoneLink.appName({args})",
              returnType: "std::string",
              noThrow: true,
            },
            title: {
              emit: "gea::host::PhoneLink.title({args})",
              returnType: "std::string",
              noThrow: true,
            },
            subtitle: {
              emit: "gea::host::PhoneLink.subtitle({args})",
              returnType: "std::string",
              noThrow: true,
            },
            message: {
              emit: "gea::host::PhoneLink.message({args})",
              returnType: "std::string",
              noThrow: true,
            },
            time: {
              emit: "gea::host::PhoneLink.time({args})",
              returnType: "double",
              noThrow: true,
            },
            category: {
              emit: "gea::host::PhoneLink.category({args})",
              returnType: "double",
              noThrow: true,
            },
            flags: {
              emit: "gea::host::PhoneLink.flags({args})",
              returnType: "double",
              noThrow: true,
            },
            positiveLabel: {
              emit: "gea::host::PhoneLink.positiveLabel({args})",
              returnType: "std::string",
              noThrow: true,
            },
            negativeLabel: {
              emit: "gea::host::PhoneLink.negativeLabel({args})",
              returnType: "std::string",
              noThrow: true,
            },
            performAction: {
              emit: "gea::host::PhoneLink.performAction({args})",
              returnType: "void",
            },
          },
          __gea_PhoneLink: {
            start: {
              emit: "gea::host::PhoneLink.start({args})",
              returnType: "void",
            },
            stop: {
              emit: "gea::host::PhoneLink.stop({args})",
              returnType: "void",
            },
            state: {
              emit: "gea::host::PhoneLink.state({args})",
              returnType: "std::string",
              noThrow: true,
            },
            platform: {
              emit: "gea::host::PhoneLink.platform({args})",
              returnType: "std::string",
              noThrow: true,
            },
            peerName: {
              emit: "gea::host::PhoneLink.peerName({args})",
              returnType: "std::string",
              noThrow: true,
            },
            passkey: {
              emit: "gea::host::PhoneLink.passkey({args})",
              returnType: "std::string",
              noThrow: true,
            },
            forget: {
              emit: "gea::host::PhoneLink.forget({args})",
              returnType: "void",
            },
            phoneTime: {
              emit: "gea::host::PhoneLink.phoneTime({args})",
              returnType: "double",
              noThrow: true,
            },
            seq: {
              emit: "gea::host::PhoneLink.seq({args})",
              returnType: "double",
              noThrow: true,
            },
            next: {
              emit: "gea::host::PhoneLink.next({args})",
              returnType: "bool",
              noThrow: true,
            },
            kind: {
              emit: "gea::host::PhoneLink.kind({args})",
              returnType: "std::string",
              noThrow: true,
            },
            uid: {
              emit: "gea::host::PhoneLink.uid({args})",
              returnType: "double",
              noThrow: true,
            },
            appId: {
              emit: "gea::host::PhoneLink.appId({args})",
              returnType: "std::string",
              noThrow: true,
            },
            appName: {
              emit: "gea::host::PhoneLink.appName({args})",
              returnType: "std::string",
              noThrow: true,
            },
            title: {
              emit: "gea::host::PhoneLink.title({args})",
              returnType: "std::string",
              noThrow: true,
            },
            subtitle: {
              emit: "gea::host::PhoneLink.subtitle({args})",
              returnType: "std::string",
              noThrow: true,
            },
            message: {
              emit: "gea::host::PhoneLink.message({args})",
              returnType: "std::string",
              noThrow: true,
            },
            time: {
              emit: "gea::host::PhoneLink.time({args})",
              returnType: "double",
              noThrow: true,
            },
            category: {
              emit: "gea::host::PhoneLink.category({args})",
              returnType: "double",
              noThrow: true,
            },
            flags: {
              emit: "gea::host::PhoneLink.flags({args})",
              returnType: "double",
              noThrow: true,
            },
            positiveLabel: {
              emit: "gea::host::PhoneLink.positiveLabel({args})",
              returnType: "std::string",
              noThrow: true,
            },
            negativeLabel: {
              emit: "gea::host::PhoneLink.negativeLabel({args})",
              returnType: "std::string",
              noThrow: true,
            },
            performAction: {
              emit: "gea::host::PhoneLink.performAction({args})",
              returnType: "void",
            },
          },
          LocalNotifications: {
            permission: {
              emit: "gea::host::LocalNotifications.permission({args})",
              returnType: "std::string",
              noThrow: true,
            },
            requestPermission: {
              emit: "gea::host::LocalNotifications.requestPermission({args})",
              returnType: "void",
            },
            post: {
              emit: "gea::host::LocalNotifications.post({args})",
              returnType: "double",
              noThrow: true,
            },
            cancelAll: {
              emit: "gea::host::LocalNotifications.cancelAll({args})",
              returnType: "void",
            },
          },
          __gea_LocalNotifications: {
            permission: {
              emit: "gea::host::LocalNotifications.permission({args})",
              returnType: "std::string",
              noThrow: true,
            },
            requestPermission: {
              emit: "gea::host::LocalNotifications.requestPermission({args})",
              returnType: "void",
            },
            post: {
              emit: "gea::host::LocalNotifications.post({args})",
              returnType: "double",
              noThrow: true,
            },
            cancelAll: {
              emit: "gea::host::LocalNotifications.cancelAll({args})",
              returnType: "void",
            },
          },
          NotificationRelay: {
            supported: {
              emit: "gea::host::NotificationRelay.supported({args})",
              returnType: "bool",
              noThrow: true,
            },
            listenerEnabled: {
              emit: "gea::host::NotificationRelay.listenerEnabled({args})",
              returnType: "bool",
              noThrow: true,
            },
            openListenerSettings: {
              emit: "gea::host::NotificationRelay.openListenerSettings({args})",
              returnType: "void",
            },
            pair: {
              emit: "gea::host::NotificationRelay.pair({args})",
              returnType: "void",
            },
            paired: {
              emit: "gea::host::NotificationRelay.paired({args})",
              returnType: "bool",
              noThrow: true,
            },
            deviceName: {
              emit: "gea::host::NotificationRelay.deviceName({args})",
              returnType: "std::string",
              noThrow: true,
            },
            forget: {
              emit: "gea::host::NotificationRelay.forget({args})",
              returnType: "void",
            },
            link: {
              emit: "gea::host::NotificationRelay.link({args})",
              returnType: "std::string",
              noThrow: true,
            },
            enabled: {
              emit: "gea::host::NotificationRelay.enabled({args})",
              returnType: "bool",
              noThrow: true,
            },
            setEnabled: {
              emit: "gea::host::NotificationRelay.setEnabled({args})",
              returnType: "void",
            },
            mutedApps: {
              emit: "gea::host::NotificationRelay.mutedApps({args})",
              returnType: "std::string",
              noThrow: true,
            },
            setMutedApps: {
              emit: "gea::host::NotificationRelay.setMutedApps({args})",
              returnType: "void",
            },
            forwardedCount: {
              emit: "gea::host::NotificationRelay.forwardedCount({args})",
              returnType: "double",
              noThrow: true,
            },
            lastForwarded: {
              emit: "gea::host::NotificationRelay.lastForwarded({args})",
              returnType: "std::string",
              noThrow: true,
            },
            appCount: {
              emit: "gea::host::NotificationRelay.appCount({args})",
              returnType: "double",
              noThrow: true,
            },
            appIdAt: {
              emit: "gea::host::NotificationRelay.appIdAt({args})",
              returnType: "std::string",
              noThrow: true,
            },
            appNameAt: {
              emit: "gea::host::NotificationRelay.appNameAt({args})",
              returnType: "std::string",
              noThrow: true,
            },
            sendTest: {
              emit: "gea::host::NotificationRelay.sendTest({args})",
              returnType: "void",
            },
          },
          __gea_NotificationRelay: {
            supported: {
              emit: "gea::host::NotificationRelay.supported({args})",
              returnType: "bool",
              noThrow: true,
            },
            listenerEnabled: {
              emit: "gea::host::NotificationRelay.listenerEnabled({args})",
              returnType: "bool",
              noThrow: true,
            },
            openListenerSettings: {
              emit: "gea::host::NotificationRelay.openListenerSettings({args})",
              returnType: "void",
            },
            pair: {
              emit: "gea::host::NotificationRelay.pair({args})",
              returnType: "void",
            },
            paired: {
              emit: "gea::host::NotificationRelay.paired({args})",
              returnType: "bool",
              noThrow: true,
            },
            deviceName: {
              emit: "gea::host::NotificationRelay.deviceName({args})",
              returnType: "std::string",
              noThrow: true,
            },
            forget: {
              emit: "gea::host::NotificationRelay.forget({args})",
              returnType: "void",
            },
            link: {
              emit: "gea::host::NotificationRelay.link({args})",
              returnType: "std::string",
              noThrow: true,
            },
            enabled: {
              emit: "gea::host::NotificationRelay.enabled({args})",
              returnType: "bool",
              noThrow: true,
            },
            setEnabled: {
              emit: "gea::host::NotificationRelay.setEnabled({args})",
              returnType: "void",
            },
            mutedApps: {
              emit: "gea::host::NotificationRelay.mutedApps({args})",
              returnType: "std::string",
              noThrow: true,
            },
            setMutedApps: {
              emit: "gea::host::NotificationRelay.setMutedApps({args})",
              returnType: "void",
            },
            forwardedCount: {
              emit: "gea::host::NotificationRelay.forwardedCount({args})",
              returnType: "double",
              noThrow: true,
            },
            lastForwarded: {
              emit: "gea::host::NotificationRelay.lastForwarded({args})",
              returnType: "std::string",
              noThrow: true,
            },
            appCount: {
              emit: "gea::host::NotificationRelay.appCount({args})",
              returnType: "double",
              noThrow: true,
            },
            appIdAt: {
              emit: "gea::host::NotificationRelay.appIdAt({args})",
              returnType: "std::string",
              noThrow: true,
            },
            appNameAt: {
              emit: "gea::host::NotificationRelay.appNameAt({args})",
              returnType: "std::string",
              noThrow: true,
            },
            sendTest: {
              emit: "gea::host::NotificationRelay.sendTest({args})",
              returnType: "void",
            },
          },
          __gea_audioContext: {
            createOscillator: {
              emit: "gea::host::sharedAudioContext().createOscillator({args})",
              returnType: "gea::host::OscillatorNode",
            },
            createBuffer: {
              emit: "gea::host::sharedAudioContext().createBuffer({args})",
              returnType: "gea::host::AudioBuffer",
            },
            createBufferSource: {
              emit: "gea::host::sharedAudioContext().createBufferSource({args})",
              returnType: "gea::host::AudioBufferSourceNode",
            },
            decodeAudioData: {
              emit: "gea::host::sharedAudioContext().decodeAudioData({args})",
              returnType: "gea::host::AudioBuffer",
            },
          },
          audioContext: {
            createOscillator: {
              emit: "gea::host::sharedAudioContext().createOscillator({args})",
              returnType: "gea::host::OscillatorNode",
            },
            createBuffer: {
              emit: "gea::host::sharedAudioContext().createBuffer({args})",
              returnType: "gea::host::AudioBuffer",
            },
            createBufferSource: {
              emit: "gea::host::sharedAudioContext().createBufferSource({args})",
              returnType: "gea::host::AudioBufferSourceNode",
            },
            decodeAudioData: {
              emit: "gea::host::sharedAudioContext().decodeAudioData({args})",
              returnType: "gea::host::AudioBuffer",
            },
          },
          image: {
            make: {
              emit: "gea::host::image.make({args})",
              returnType: "gea::host::GeaEmbeddedImage",
            },
            // `image.readFile(path)` returns the raw file bytes; register the return
            // type so the binding stores as std::vector<std::uint8_t> (not a boxed
            // per-byte gea_cpp_value record) — same reasoning as FetchResponse.bytes().
            readFile: {
              emit: "gea::host::image.readFile({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            readMapArchive: {
              emit: "gea::host::image.readMapArchive({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            readFileRange: {
              emit: "gea::host::image.readFileRange({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            // `image.listFiles(dir)` returns the newline-joined regular-file names of
            // a directory (e.g. the EPUBs on a microSD).
            listFiles: {
              emit: "gea::host::image.listFiles({args})",
              returnType: "std::string",
            },
            fetchBytes: {
              emit: "gea::host::image.fetchBytes({args})",
              returnType: "std::vector<std::uint8_t>",
            },
            fetchText: {
              emit: "gea::host::image.fetchText({args})",
              returnType: "std::string",
            },
          },
          // `touch.read()` returns the native {touching,x,y} sample as a concrete
          // struct (not a boxed gea_cpp_value record) so device-touch polling reads
          // the real fields — on-screen buttons depend on it.
          touch: {
            read: {
              emit: "gea::host::touch.read({args})",
              returnType: "gea::host::TouchSample",
            },
          },
          // `http.createServer(handler)` yields the native HttpServer handle. The
          // handler is adapted directly from its typed callable; registering the
          // return type keeps `const server = ...` a
          // concrete `gea::host::HttpServer` instead of a gea_cpp_value record.
          http: {
            // create_server returns the numeric handle; wrap it in the HttpServer
            // handle type (its ctors are explicit) so the binding stores native.
            createServer: {
              emit: "gea::host::HttpServer(gea::host::http::create_typed_server({args}))",
              returnType: "gea::host::HttpServer",
            },
            close: {
              emit: "gea::host::http::close_server({args})",
              returnType: "void",
            },
          },
          __gea_http: {
            // create_server returns the numeric handle; wrap it in the HttpServer
            // handle type (its ctors are explicit) so the binding stores native.
            createServer: {
              emit: "gea::host::HttpServer(gea::host::http::create_typed_server({args}))",
              returnType: "gea::host::HttpServer",
            },
            close: {
              emit: "gea::host::http::close_server({args})",
              returnType: "void",
            },
          },
        },
        // Typed returns for methods on native struct receivers. The bundle erases the
        // TS signatures, so without these the storage type of `res.arrayBuffer()` is
        // unknown → `await` wraps it in gea_cpp_await_value and the binding stores as
        // gea_cpp_value — boxing the raw body bytes PER BYTE (a 25 KB tile becomes a
        // ~7 MB temporary; OOM-aborts on device). With the return type registered the
        // await elides and the bytes flow as std::vector<std::uint8_t> end to end.
        // returnType-only bindings (no `emit`) keep the normal direct method-call
        // emit; receiverTypes bound the match to FetchResponse.
        nativeMemberMethods: {
          setTransform: [{ receiverTypes: ["gea::embedded::ui::CanvasPattern", "CanvasPattern"], emit: "({receiver}).setTransform({arg0})", returnType: "void" }],
          addColorStop: [{ receiverTypes: ["gea::embedded::ui::CanvasGradient", "CanvasGradient"], emit: "({receiver}).addColorStop({arg0}, {arg1})", returnType: "void" }],
          moveTo: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).moveTo({args})", returnType: "void" }],
          lineTo: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).lineTo({args})", returnType: "void" }],
          closePath: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).closePath({args})", returnType: "void" }],
          rect: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).rect({args})", returnType: "void" }],
          arc: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).arc({args})", returnType: "void" }],
          arcTo: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).arcTo({args})", returnType: "void" }],
          ellipse: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).ellipse({args})", returnType: "void" }],
          roundRect: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).roundRect({args})", returnType: "void" }],
          quadraticCurveTo: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).quadraticCurveTo({args})", returnType: "void" }],
          bezierCurveTo: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).bezierCurveTo({args})", returnType: "void" }],
          addPath: [{ receiverTypes: ["gea::embedded::ui::Path2D", "Path2D"], emit: "({receiver}).addPath({args})", returnType: "void" }],

          scrollTo: [{ receiverTypes: ["gea::host::WindowFacade", "GeaWindow"], emit: "({receiver}).scrollTo({arg0}, {arg1})", returnType: "void" }],
          setTimeout: [{ receiverTypes: ["gea::host::WindowFacade", "GeaWindow"], emit: "gea::host::setTimeout({args})", returnType: "double" }],
          clearTimeout: [{ receiverTypes: ["gea::host::WindowFacade", "GeaWindow"], emit: "gea::host::clearTimeout({args})", returnType: "void" }],
          setInterval: [{ receiverTypes: ["gea::host::WindowFacade", "GeaWindow"], emit: "gea::host::setInterval({args})", returnType: "double" }],
          clearInterval: [{ receiverTypes: ["gea::host::WindowFacade", "GeaWindow"], emit: "gea::host::clearInterval({args})", returnType: "void" }],
          requestAnimationFrame: [{ receiverTypes: ["gea::host::WindowFacade", "GeaWindow"], emit: "gea::host::requestAnimationFrame({args})", returnType: "double" }],
          getSelection: [{ receiverTypes: ["gea::host::WindowFacade", "GeaWindow"], emit: "gea::host::window.getSelection()", returnType: "gea::host::SelectionFacade" }],
          setPointerCapture: [{ receiverTypes: NODE_HANDLE_RECEIVER_TYPES, emit: "({receiver}).setPointerCapture(static_cast<int>({arg0}))", returnType: "void" }],
          releasePointerCapture: [{ receiverTypes: NODE_HANDLE_RECEIVER_TYPES, emit: "({receiver}).releasePointerCapture(static_cast<int>({arg0}))", returnType: "void" }],
          select: [{ receiverTypes: NODE_HANDLE_RECEIVER_TYPES, emit: "({receiver}).select()", returnType: "void" }],
          selectAllChildren: [{ receiverTypes: ["gea::host::SelectionFacade"], emit: "({receiver}).selectAllChildren({arg0})", returnType: "void" }],
          removeAllRanges: [{ receiverTypes: ["gea::host::SelectionFacade"], emit: "({receiver}).removeAllRanges()", returnType: "void" }],
          now: [{
            receiverTypes: ["gea::host::PerformanceFacade"],
            emit: "gea::host::performance.now()",
            returnType: "double",
            noThrow: true,
          }],
          getEntriesByType: [{
            receiverTypes: ["gea::host::PerformanceFacade"],
            emit: "gea::host::performance.getEntriesByType({args})",
            returnType: "std::vector<gea::host::ResourceTiming>",
          }],
          compareDocumentPosition: [{
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            emit: "static_cast<double>(({receiver}).compareDocumentPosition({arg0}))",
            returnType: "double",
          }],
          item: [{
            emit: "({receiver}).item({arg0})",
            returnType: "gea::embedded::ui::NodeHandle",
            receiverTypes: ["gea::embedded::ui::ChildNodeList", "NodeList", "gea::embedded::ui::ElementTagCollection", "HTMLCollection"],
          }],
          namedItem: [{
            emit: "({receiver}).namedItem({arg0})",
            returnType: "gea::embedded::ui::NodeHandle",
            receiverTypes: ["gea::embedded::ui::ElementTagCollection", "HTMLCollection"],
            stringArguments: [0],
          }],
          matches: [{ receiverTypes: [...NODE_HANDLE_RECEIVER_TYPES, ...EVENT_TARGET_RECEIVER_TYPES], emit: "gea::embedded::ui::NodeHandle({receiver}).matches({arg0})", returnType: "bool" }],
          closest: [{ receiverTypes: [...NODE_HANDLE_RECEIVER_TYPES, ...EVENT_TARGET_RECEIVER_TYPES], emit: "gea::embedded::ui::NodeHandle({receiver}).closest({arg0})", returnType: "gea::embedded::ui::NodeHandle" }],
          querySelector: [{ receiverTypes: [...NODE_HANDLE_RECEIVER_TYPES, ...EVENT_TARGET_RECEIVER_TYPES], emit: "gea::embedded::ui::NodeHandle({receiver}).querySelector({arg0})", returnType: "gea::embedded::ui::NodeHandle" }],
          querySelectorAll: [{ receiverTypes: [...NODE_HANDLE_RECEIVER_TYPES, ...EVENT_TARGET_RECEIVER_TYPES], emit: "gea::embedded::ui::NodeHandle({receiver}).querySelectorAll({arg0})", returnType: "std::vector<gea::embedded::ui::NodeHandle>" }],

          // `Event.preventDefault()` / `.stopPropagation()` (index.d.ts:269-270),
          // which every event interface inherits. Both are real methods on the
          // engine's own event struct -- `PointerEvent::preventDefault` /
          // `::stopPropagation`, declared in `packages/core/include/events.h:86-87`
          // and used by the engine itself (`ui/virtual_keyboard.cpp:733`) -- so the
          // spelling is the method call, with no bridge and nothing boxed.
          //
          // The declaration was always there; the STATEMENT was not, so emission
          // refused `PointerEvent.preventDefault` by name ("claimed by no host
          // member table"). That is the fail-closed guard reporting this table as
          // the missing thing, exactly as it did for `TouchEvent.clientX` before
          // the getters below it were written.
          preventDefault: [
            {
              receiverTypes: EVENT_RECEIVER_TYPES,
              emit: "({receiver}).preventDefault()",
              returnType: "void",
            },
          ],
          stopPropagation: [
            {
              receiverTypes: EVENT_RECEIVER_TYPES,
              emit: "({receiver}).stopPropagation()",
              returnType: "void",
            },
          ],
          add: [
            { receiverTypes: NODE_HANDLE_RECEIVER_TYPES, emit: "gea_ir::domAppendChild({receiver}, {arg0})", returnType: "void" },
            classListMutation("add"),
          ],
          contains: [
            {
              receiverTypes: ["gea::embedded::ui::ClassList"],
              emit: "({receiver}).contains({arg0})",
              returnType: "bool",
            },
          ],
          toggle: [
            {
              receiverTypes: ["gea::embedded::ui::ClassList"],
              emit: "({receiver}).toggle({args})",
              returnType: "bool",
            },
          ],
          // Document values are allowed to flow through aliases (`rt`,
          // `ownerDocument`, conditional selection). This is therefore a typed
          // host-runtime member operation, not a special case for the ambient
          // `document` identifier. The receiver carrier and operation role are
          // authenticated by host-runtime-v1 before this physical symbol is used.
          addEventListener: [
            { receiverTypes: ["gea::host::DocumentFacade"], emit: "gea::embedded::ui::Document::instance().addEventListener({args})", returnType: "void", perNativeReceiver: true },
            // Explicit DOM registration is allocation-owned and preserves the
            // callback identity and capture options used by removeEventListener.
            // JSX attribute handlers keep their legacy delegation adapter.
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea::runtime::host::addDomEventListener({receiver}, {args})",
              returnType: "void",
              perNativeReceiver: true,
            },
          ],
          removeEventListener: [
            { receiverTypes: ["gea::host::DocumentFacade"], emit: "gea::embedded::ui::Document::instance().removeEventListener({args})", returnType: "void" },
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea::runtime::host::removeDomEventListener({receiver}, {args})",
              returnType: "void",
            },
          ],
          appendChild: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea_ir::domAppendChild({receiver}, {arg0})",
              checkedNativeArguments: { 0: "gea::embedded::ui::NodeHandle" },
            },
          ],
          // The actual native facade preserves allocation identity, validates the
          // reference and returns the inserted node (including an emptied Fragment).
          insertBefore: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "({receiver}).insertBefore({arg0}, {arg1})",
              checkedNativeArguments: { 0: "gea::embedded::ui::NodeHandle", 1: "gea::embedded::ui::NodeHandle" },
              nullableNativeArguments: [1],
              nativeArgumentBrandChecks: [0],
              returnType: "gea::embedded::ui::NodeHandle",
            },
          ],
          // The actual facade validates both allocation owners/direct parent,
          // detaches without retiring, and returns the same native child handle.
          removeChild: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "({receiver}).removeChild({arg0})",
              checkedNativeArguments: { 0: "gea::embedded::ui::NodeHandle" },
              returnType: "gea::embedded::ui::NodeHandle",
            },
          ],
          // `parent.replaceChild(replacement, child)`. Keep both operands on the
          // exact NodeHandle ABI and discard the DOM return because this configured
          // role is consumed only for its tree mutation. The runtime helper
          // rechecks that `child` belongs to `parent` before replacement.
          replaceChild: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea::runtime::host::domReplaceChild({receiver}, {arg0}, {arg1})",
              returnType: "void",
            },
          ],
          // The DOM patch runtime calls `Element.removeAttribute(name)` through
          // arbitrary NodeHandle aliases. Model it as one authenticated DOM
          // protocol operation, rather than teaching the compiler about the
          // source method name or the statement that happens to invoke it.
          removeAttribute: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea::runtime::host::domRemoveAttribute({receiver}, {arg0})",
              receiverPresenceTest: DOM_ELEMENT_METHOD_PRESENT,
              stringArguments: [0],
              returnType: "void",
            },
          ],
          hasAttribute: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea::runtime::host::domHasAttribute({receiver}, {arg0})",
              returnType: "bool",
            },
          ],
          remove: [
            classListMutation("remove"),
          ],
          setAttribute: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea::runtime::host::domSetAttribute({receiver}, {arg0}, {arg1})",
              receiverPresenceTest: DOM_ELEMENT_METHOD_PRESENT,
              stringArguments: [0, 1],
              returnType: "void",
            },
          ],
          toggleAttribute: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea::runtime::host::domToggleAttribute({receiver}, {arg0}, {arg1})",
              returnType: "void",
            },
          ],
          scrollIntoView: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "({receiver}).scrollIntoView()",
              returnType: "void",
            },
          ],
          // The read half of the attribute pair, whose write half
          // (`setAttribute`/`removeAttribute`) has been stated here all along.
          // `NodeHandle::getAttribute` returns `const char *` and NEVER null -- an
          // absent attribute, an out-of-range node and a null name all answer `""`
          // (engine/ui/tree_events.cpp, `NodeAttributeStore::get` and
          // `Tree::getAttribute`) -- so wrapping it in `std::string` is total, not
          // a guess, and the declared TypeScript return is an ordinary `string`.
          getAttribute: [
            {
              receiverTypes: EVENT_TARGET_RECEIVER_TYPES,
              emit: "std::string(({receiver}).getAttribute(std::string({arg0}).c_str()))",
              returnType: "std::string",
            },
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "std::string(({receiver}).getAttribute({arg0}))",
              returnType: "std::string",
            },
          ],
          getBoundingClientRect: [{
            receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
            returnType: "gea::host::DOMRect",
          }],
          // Text-input focus. `NodeHandle::focus()`/`blur()` (engine/ui/node.cpp)
          // set and clear `Tree`'s active input, which is what raises the virtual
          // keyboard and starts the caret blink. Without these rows the only way to
          // reach that state from an app was an untyped receiver, which is a boxed
          // dispatch for a call the engine has a direct method for.
          focus: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "({receiver}).focus({args})",
              returnType: "void",
            },
          ],
          blur: [
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "({receiver}).blur()",
              returnType: "void",
            },
          ],
          bytes: [
            {
              receiverTypes: ["gea::host::FetchResponse"],
              returnType: "std::vector<std::uint8_t>",
            },
            // A recorder's blob, as a browser's: `await blob.bytes()`.
            {
              receiverTypes: ["gea::host::GeaAudioBlob", "GeaAudioBlob"],
              emit: "gea::Promise<gea::Ref<gea::TypedArray<std::uint8_t>>>(gea::detail::hostTypedArrayResult<std::uint8_t>(({receiver}).bytes()))",
              returnType: "gea::Promise<gea::Ref<gea::TypedArray<std::uint8_t>>>",
            },
          ],
          listen: [
            {
              receiverTypes: ["gea::host::HttpServer"],
              emit: "({receiver}).listen({args})",
              returnType: "bool",
            },
          ],
          close: [
            {
              receiverTypes: ["gea::host::HttpServer"],
              emit: "({receiver}).close({args})",
              returnType: "void",
            },
            // `ws.close()` / `ws.close(code)` / `ws.close(code, reason)`
            // (index.d.ts `WebSocketInstance.close(code?, reason?)`) against the
            // THREE C++ overloads `packages/host/include/host/websocket.h`
            // declares -- `close()`, `close(double)`, `close(double,
            // const std::string&)`. No fixed arity describes that, and no
            // per-overload row could pick between them: `{args}` passes however
            // many the call wrote and C++'s own overload resolution decides at the
            // call, exactly as `ctx.fillRect`/`ctx.drawImage` already do.
            //
            // The declaration and the class both existed; the STATEMENT did not,
            // so emission refused `WebSocketInstance.close` by name and
            // `examples/dialer` -- whose `hangup()` is nothing but this call and
            // the peer's -- emitted no C++ at all.
            {
              receiverTypes: WEB_SOCKET_RECEIVER_TYPES,
              emit: "({receiver}).close({args})",
              returnType: "void",
            },
            // `pc.close()` -- `void close() const` on the engine class
            // (`packages/host/include/host/rtc.h`). One overload, no arguments,
            // and the TS declaration takes none either.
            {
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              emit: "({receiver}).close()",
              returnType: "void",
            },
          ],
          // `ws.send(data)` -- `void send(const std::string &) const`
          // (`host/websocket.h`). The TS declaration is `send(data: string): void`,
          // so both sides agree on one string parameter and the spelling is the
          // method call itself.
          send: [
            {
              receiverTypes: WEB_SOCKET_RECEIVER_TYPES,
              emit: "({receiver}).send({arg0})",
              returnType: "void",
            },
          ],
          // `pc.addTrack(track, stream)` -- `void addTrack(MediaStreamTrack,
          // MediaStream) const` (`host/rtc.h`). The declared parameters are the
          // two host carriers `nativeTypes` already maps (`gea::host::
          // MediaStreamTrack`, `gea::host::MediaStream`), so the arguments cross
          // as themselves and nothing is boxed or converted.
          addTrack: [
            {
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              emit: "({receiver}).addTrack({arg0}, {arg1})",
              returnType: "void",
            },
          ],
          // The four members where the DECLARED WebRTC API and the engine's own
          // signature genuinely disagree, routed through the typed adapters in the
          // compiler's runtime (`gea::runtime::hostrtc`, `gea_runtime.h`).
          //
          // The app is written against the standard WebRTC API -- an
          // `RTCSessionDescriptionInit` record in and out, a `Promise` around each
          // call -- and `host/rtc.h` implements a FLATTENED variant of the same
          // operations: `std::string createOffer()` (the SDP alone; the type is
          // implied by which method was called), `setLocalDescription(sdp_type,
          // sdp)`, `setRemoteDescription(sdp_type, sdp)`, `addIceCandidate(
          // candidate, sdp_mid, sdp_mline_index)`. Neither side is wrong: the host
          // deliberately keeps its boundary to strings and doubles, and the
          // program deliberately speaks the standard shape. What was missing is
          // the STATEMENT of the correspondence between them.
          //
          // This is the same joint -- and the same cure -- as the seven `on*`
          // handlers in `nativeMemberPropertySetters` above: the host ships flat
          // callback arguments (`on_ice_candidate(candidate, sdpMid, idx)`) and
          // the declaration names a record, so `gea::runtime::hostevent` builds
          // the record field by field. These are that adapter's argument-side
          // twins, and they live in the compiler's runtime for the identical
          // reason: they name the PROGRAM's own generated record type, which
          // neither the host package (which must not depend on runtime types) nor
          // a fixed `returnType` string here can spell.
          createOffer: [
            {
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              emit: "gea::runtime::hostrtc::createOffer({receiver})",
              returnType: "gea::runtime::hostrtc::SessionDescription",
            },
          ],
          createAnswer: [
            {
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              emit: "gea::runtime::hostrtc::createAnswer({receiver})",
              returnType: "gea::runtime::hostrtc::SessionDescription",
            },
          ],
          setLocalDescription: [
            {
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              emit: "gea::runtime::hostrtc::setLocalDescription({receiver}, {arg0})",
              returnType: "gea::Promise<void>",
            },
          ],
          setRemoteDescription: [
            {
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              emit: "gea::runtime::hostrtc::setRemoteDescription({receiver}, {arg0})",
              returnType: "gea::Promise<void>",
            },
          ],
          addIceCandidate: [
            {
              receiverTypes: RTC_PEER_CONNECTION_RECEIVER_TYPES,
              emit: "gea::runtime::hostrtc::addIceCandidate({receiver}, {arg0})",
              returnType: "gea::Promise<void>",
            },
          ],
          id: [
            {
              receiverTypes: ["gea::host::HttpServer"],
              emit: "({receiver}).id({args})",
              returnType: "double",
            },
          ],
          getAudioTracks: [
            {
              receiverTypes: ["gea::host::MediaStream", "MediaStream"],
              returnType: "std::vector<gea::host::MediaStreamTrack>",
            },
          ],
          getTracks: [
            {
              receiverTypes: ["gea::host::MediaStream", "MediaStream"],
              returnType: "std::vector<gea::host::MediaStreamTrack>",
            },
          ],
          play: [
            {
              // A receiver actually typed `HTMLAudioElement` already IS the real
              // `gea::host::HTMLAudioElement` object (an unboxed compiler holds it
              // by value/handle, never behind a raw NodeHandle id), so this row
              // calls straight on `{receiver}` -- the same direct-call convention
              // `AudioContext.createOscillator` etc. use lower in this same file.
              // This is distinct from the NODE_HANDLE_RECEIVER_TYPES row below,
              // which reconstructs the wrapper from a generic DOM node id and is
              // untouched.
              receiverTypes: [
                "gea::host::HTMLAudioElement",
                "HTMLAudioElement",
              ],
              emit: "gea::runtime::hostaudio::play({receiver})",
              returnType: "gea::Promise<void>",
            },
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea::host::HTMLAudioElement({receiver}).play()",
              returnType: "bool",
            },
            {
              receiverTypes: IMAGE_RECEIVER_TYPES,
              emit: "({receiver}).play()",
              returnType: "void",
            },
          ],
          pause: [
            {
              // See `play` above: a statically HTMLAudioElement-typed receiver
              // calls directly, no reconstruction from a node id.
              receiverTypes: [
                "gea::host::HTMLAudioElement",
                "HTMLAudioElement",
              ],
              emit: "({receiver}).pause()",
              returnType: "void",
            },
            {
              receiverTypes: NODE_HANDLE_RECEIVER_TYPES,
              emit: "gea::host::HTMLAudioElement({receiver}).pause()",
              returnType: "void",
            },
            {
              receiverTypes: IMAGE_RECEIVER_TYPES,
              emit: "({receiver}).pause()",
              returnType: "void",
            },
          ],
          // `GeaEmbeddedImage`'s own methods. The struct
          // (`core/packages/host/include/host/image.h:19-29`) is held by value --
          // `IMAGE_RECEIVER_TYPES` is what the property getters below already read
          // it through -- so each is a direct call on the receiver, exactly like
          // the statically-typed `HTMLAudioElement` rows above. `play`/`pause` are
          // stated as extra rows on the entries already here rather than as a
          // second entry of the same name, which is why they sit alongside rather
          // than below.
          //
          // Without `dispose` an e-reader that frees a decoded page refuses at
          // emission ("GeaEmbeddedImage.dispose is claimed by no host member
          // table"), which is correct of the compiler and a gap in this table: the
          // member exists in the header and in `index.d.ts`, and only the spelling
          // that joins them was missing.
          decode: [
            {
              receiverTypes: IMAGE_RECEIVER_TYPES,
              emit: "({receiver}).decode()",
              returnType: "bool",
            },
          ],
          dispose: [
            {
              receiverTypes: IMAGE_RECEIVER_TYPES,
              emit: "({receiver}).dispose()",
              returnType: "void",
            },
          ],
          seek: [
            {
              receiverTypes: IMAGE_RECEIVER_TYPES,
              emit: "({receiver}).seek({args})",
              returnType: "void",
            },
          ],
          createOscillator: [
            {
              receiverTypes: ["gea::host::AudioContext", "AudioContext"],
              emit: "({receiver}).createOscillator({args})",
              returnType: "gea::host::OscillatorNode",
            },
          ],
          getChannelData: [
            {
              receiverTypes: ["gea::host::AudioBuffer", "AudioBuffer"],
              emit: "({receiver}).getChannelData({args})",
              returnType: "gea::Ref<gea::TypedArray<float>>",
            },
          ],
          copyToChannel: [
            {
              receiverTypes: ["gea::host::AudioBuffer", "AudioBuffer"],
              emit: "({receiver}).copyToChannel({args})",
              returnType: "void",
            },
          ],
          copyFromChannel: [
            {
              receiverTypes: ["gea::host::AudioBuffer", "AudioBuffer"],
              emit: "({receiver}).copyFromChannel({args})",
              returnType: "void",
            },
          ],
          createBuffer: [
            {
              receiverTypes: ["gea::host::AudioContext", "AudioContext"],
              emit: "({receiver}).createBuffer({args})",
              returnType: "gea::host::AudioBuffer",
            },
          ],
          createBufferSource: [
            {
              receiverTypes: ["gea::host::AudioContext", "AudioContext"],
              emit: "({receiver}).createBufferSource({args})",
              returnType: "gea::host::AudioBufferSourceNode",
            },
          ],
          decodeAudioData: [
            {
              receiverTypes: ["gea::host::AudioContext", "AudioContext"],
              emit: "({receiver}).decodeAudioData({args})",
              returnType: "gea::host::AudioBuffer",
            },
          ],
          connect: [
            {
              receiverTypes: [
                "gea::host::AudioBufferSourceNode",
                "AudioBufferSourceNode",
              ],
              emit: "({receiver}).connect({args})",
              returnType: "gea::host::AudioDestinationNode",
            },
            {
              receiverTypes: ["gea::host::OscillatorNode", "OscillatorNode"],
              emit: "({receiver}).connect({args})",
              returnType: "void",
            },
          ],
          start: [
            {
              receiverTypes: [
                "gea::host::AudioBufferSourceNode",
                "AudioBufferSourceNode",
              ],
              emit: "({receiver}).start({args})",
              returnType: "void",
            },
            {
              receiverTypes: ["gea::host::OscillatorNode", "OscillatorNode"],
              emit: "({receiver}).start({args})",
              returnType: "void",
            },
            // `MediaRecorder.start(timeslice?)` -- `void start(double
            // timesliceMs = 0.0) const` on the engine class (`host/media.h`), the
            // optional argument carried by the C++ default rather than by an
            // overload, so `{args}` passes however many the call wrote.
            {
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
              emit: "({receiver}).start({args})",
              returnType: "void",
            },
          ],
          stop: [
            // `MediaStreamTrack.stop()` (index.d.ts:1693) -- the engine's own method
            // on the handle (`packages/host/include/host/media.h:37`). The
            // declaration existed and the STATEMENT did not, so emission refused
            // `dialer` by name on `MediaStreamTrack.stop`. One member name, three
            // receivers: the rows are keyed by receiver carrier, which is what lets
            // the audio nodes below share the spelling without sharing a type.
            {
              receiverTypes: [
                "gea::host::MediaStreamTrack",
                "MediaStreamTrack",
              ],
              emit: "({receiver}).stop()",
              returnType: "void",
            },
            {
              receiverTypes: [
                "gea::host::AudioBufferSourceNode",
                "AudioBufferSourceNode",
              ],
              emit: "({receiver}).stop({args})",
              returnType: "void",
            },
            {
              receiverTypes: ["gea::host::OscillatorNode", "OscillatorNode"],
              emit: "({receiver}).stop({args})",
              returnType: "void",
            },
            // `MediaRecorder.stop()` -- `void stop() const` on the engine class
            // (`host/media.h`), the third receiver under this one member name.
            // The recorder's whole method half was missing while its property half
            // (`state`, `mimeType`, the two callbacks) was stated, so
            // `recorder.stop()` refused by name against a class the package
            // otherwise describes in full.
            {
              receiverTypes: ["gea::host::MediaRecorder", "MediaRecorder"],
              emit: "({receiver}).stop()",
              returnType: "void",
            },
          ],
          setValueAtTime: [
            {
              receiverTypes: ["gea::host::AudioParam", "AudioParam"],
              emit: "({receiver}).setValueAtTime({args})",
              returnType: "void",
            },
          ],
          arrayBuffer: [
            {
              receiverTypes: ["gea::host::FetchResponse"],
              returnType: "std::vector<std::uint8_t>",
            },
            // A recorder's blob is a browser Blob: its reads are promises
            // (`GeaAudioBlob` in core/index.d.ts), already settled with the bytes.
            {
              receiverTypes: ["gea::host::GeaAudioBlob", "GeaAudioBlob"],
              emit: "gea::Promise<gea::Ref<gea::ArrayBuffer>>(gea::makeRef<gea::ArrayBuffer>(({receiver}).arrayBuffer()))",
              returnType: "gea::Promise<gea::Ref<gea::ArrayBuffer>>",
            },
          ],
          text: [
            {
              receiverTypes: ["gea::host::FetchResponse"],
              returnType: "std::string",
            },
            {
              receiverTypes: ["gea::host::GeaAudioBlob", "GeaAudioBlob"],
              emit: "gea::Promise<std::string>(({receiver}).text())",
              returnType: "gea::Promise<std::string>",
            },
          ],
          get: [
            {
              receiverTypes: ["gea::host::FetchHeaders"],
              // A header that was not sent is null, so the answer is the
              // compiler's own optional string and never a boxed value.
              emit: "([&]() { const std::string *found = ({receiver}).find({arg0}); return found ? gea::Optional<std::string>(*found) : gea::Optional<std::string>(); }())",
              returnType: "gea::Optional<std::string>",
              stringArguments: [0],
            },
          ],
          has: [
            {
              receiverTypes: ["gea::host::FetchHeaders"],
              emit: "({receiver}).has({arg0})",
              returnType: "bool",
              stringArguments: [0],
            },
          ],
          json: [
            {
              receiverTypes: ["gea::host::FetchResponse"],
              emit: "([&]() { const std::string text = ({receiver}).text(); gea::json::Reader reader(text); gea::Value value = reader.readDynamicValue(); reader.finish(); return value; }())",
              returnType: "gea::Value",
            },
          ],
          ...CSS_STYLE_DECLARATION_NATIVE_MEMBER_METHODS,
        },
        embeddedHostConstants: {
          devicePixelRatio: {
            emit: "gea::host::Display.getDevicePixelRatio()",
            type: "double",
          },
          audioContext: {
            emit: "gea::host::sharedAudioContext()",
            type: "gea::host::AudioContext",
          },
          __gea_audioContext: {
            emit: "gea::host::sharedAudioContext()",
            type: "gea::host::AudioContext",
          },
        },
        embeddedHostClasses: {
          Path2D: {
            wrapper: "gea::embedded::ui::Path2D",
            construct: "gea::embedded::ui::Path2D::create({args})",
            allowConcrete: true,
          },
          DOMRect: {
            wrapper: "gea::host::DOMRect",
            construct: "gea::host::DOMRect::create({args})",
            allowConcrete: true,
          },
          AudioContext: {
            wrapper: "gea::host::AudioContext",
            construct: "gea::host::AudioContext({args})",
            allowConcrete: true,
          },
          Audio: {
            wrapper: "gea::host::HTMLAudioElement",
            construct: "gea::host::HTMLAudioElement::create({args})",
            allowConcrete: true,
          },
          MediaStream: {
            wrapper: "gea::host::MediaStream",
            construct: "gea::host::media::create_media_stream({args})",
            allowConcrete: true,
          },
          MediaRecorder: {
            wrapper: "gea::host::MediaRecorder",
            construct: "gea::host::MediaRecorder({args})",
            allowConcrete: true,
          },
          WebSocket: {
            factory: "gea::host::websocket::create_handle",
            wrapper: "gea::host::WebSocket",
          },
          RTCPeerConnection: {
            factory: "gea::host::rtc::create_handle",
            wrapper: "gea::host::RTCPeerConnection",
          },
        },
      })),
    ),
  );
}

export const geaHostShims: HostShimDefinitions = createGeaHostShims();
