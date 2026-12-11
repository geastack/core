import type { HostShimDefinitions } from './types.js'

const LOTTIE = 'gea::embedded::ui::LottieElement'
const EVENT = 'gea::framework::events::PointerEvent'

// `<lottie>`'s handle (engine/ui/lottie_element.h) and the events it raises.
// `ref={this.anim}` stores the created node as a LottieElement; its events are
// the engine's one event struct, carrying the frame and the marker name or
// error message.
export function extendLottieShims(shims: HostShimDefinitions): HostShimDefinitions {
  shims.nativeTypes!.LottieHandle = LOTTIE
  shims.nativeTypes!.LottieFrameEvent = EVENT
  shims.nativeTypes!.LottieEvent = EVENT
  shims.nativeViews = {
    ...shims.nativeViews,
    [LOTTIE]: { 'gea::embedded::ui::NodeHandle': `${LOTTIE}({value})` }
  }
  const handle = [LOTTIE, 'LottieHandle']
  const call = (name: string) =>
    (shims.nativeMemberMethods![name] ||= []).push({ receiverTypes: handle, returnType: 'void', emit: `({receiver}).${name}({args})` })
  const get = (receiverTypes: string[], name: string, returnType: string, emit: string) =>
    (shims.nativeMemberPropertyGetters![name] ||= []).push({ receiverTypes, returnType, emit })
  for (const name of ['play', 'pause', 'stop', 'seek', 'playSegments', 'setSpeed', 'setDirection', 'setLoop']) call(name)
  get(handle, 'state', 'std::string', '({receiver}).state()')
  get(handle, 'playableFrames', 'double', '({receiver}).playableFrames()')
  get(handle, 'playableDuration', 'double', '({receiver}).playableDuration()')
  get([EVENT, 'LottieFrameEvent', 'LottieEvent'], 'currentFrame', 'double', '(({receiver}).currentFrame)')
  get([EVENT, 'LottieEvent'], 'detail', 'std::string', '(({receiver}).detail)')
  return shims
}
