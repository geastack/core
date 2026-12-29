import type {} from '../index'

// HTMLAudioElement file playback members, lowered natively.
const audio = new Audio('clip.wav')
const length: number = audio.duration
audio.currentTime = length / 2
const position: number = audio.currentTime
const done: boolean = audio.ended
const stopped: boolean = audio.paused
console.log(String(length) + ' ' + String(position) + ' ' + String(done) + ' ' + String(stopped))
