// The system layer and the status bar (host/system.h).
//
// A device's own program can draw UI above every app it runs -- a status bar,
// a control center -- as an ordinary component, mounted with `mountSystem`.
// The firmware mounts it again over each app, after the app has mounted, so it
// is always the last thing in the document. Its styles are the files the
// firmware's manifest lists in `gea.systemStyles`.
//
// `StatusBar` is what an app says about the status bar: hidden or shown. Each
// app starts with it shown. On a device with no system layer it does nothing
// (host/system.h keeps the flag and no one draws a bar).

declare const __gea_SystemLayer: {
  setMount(mount: () => void): void
  onToggle(callback: () => void): void
  onStatusBarChange(callback: () => void): void
  statusBarHidden(): boolean
  setStatusBarHidden(hidden: boolean): void
  statusBarTransparent(): boolean
  setStatusBarTransparent(transparent: boolean): void
  onEdgeDrag(callback: () => void): void
  edgePhase(): number
  edgeX(): number
  edgeY(): number
  edgeGestureEnabled(): boolean
  setEdgeGestureEnabled(enabled: boolean): void
}

export const StatusBar = {
  /** Whether this app asked to hide the status bar. */
  hidden(): boolean {
    return __gea_SystemLayer.statusBarHidden()
  },
  /** Hides or shows the status bar while this app runs. */
  setHidden(hidden: boolean): void {
    __gea_SystemLayer.setStatusBarHidden(hidden)
  },
  /** Whether this app asked for a transparent status bar. */
  transparent(): boolean {
    return __gea_SystemLayer.statusBarTransparent()
  },
  /**
   * Opts in to a transparent status bar over this app's own content (it is
   * drawn on black otherwise). Each app starts with it black.
   */
  setTransparent(transparent: boolean): void {
    __gea_SystemLayer.setStatusBarTransparent(transparent)
  },
}

/**
 * The system's own gestures: the pull-down from the screen's top edge that
 * opens the control center. An app that needs that edge for itself (a game
 * played to the top of the screen) turns them off; each app starts with them on.
 */
export const SystemGestures = {
  /** Whether the system takes drags that start at the top edge. */
  enabled(): boolean {
    return __gea_SystemLayer.edgeGestureEnabled()
  },
  /** Turns the system's edge gestures off (or back on) while this app runs. */
  setEnabled(enabled: boolean): void {
    __gea_SystemLayer.setEdgeGestureEnabled(enabled)
  },
}

/** The phases of a system edge drag (SystemLayer.edgePhase()). */
export const EdgePhase = { Begin: 0, Move: 1, End: 2 }

/** What the system layer listens to. Registered again each time it mounts. */
export const SystemLayer = {
  /** The system asks the layer to open or close its panel (a long press of the system button). */
  onToggle(callback: () => void): void {
    __gea_SystemLayer.onToggle(callback)
  },
  /** The running app hid, showed, or changed the background of the status bar. */
  onStatusBarChange(callback: () => void): void {
    __gea_SystemLayer.onStatusBarChange(callback)
  },
  /**
   * A drag down from the top edge, taken from the app: called on its begin,
   * each move and its end. Read edgePhase()/edgeX()/edgeY() inside.
   */
  onEdgeDrag(callback: () => void): void {
    __gea_SystemLayer.onEdgeDrag(callback)
  },
  edgePhase(): number {
    return __gea_SystemLayer.edgePhase()
  },
  edgeX(): number {
    return __gea_SystemLayer.edgeX()
  },
  edgeY(): number {
    return __gea_SystemLayer.edgeY()
  },
}

/** Registers the system layer's mount; the firmware runs it over every app. */
export function registerSystemLayer(mount: () => void): void {
  __gea_SystemLayer.setMount(mount)
}
