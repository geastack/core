/// <reference path="../index.d.ts" />
async function checkWebGPU(): Promise<void> {
  const adapter = await navigator.gpu.requestAdapter()
  if (!adapter) throw new Error('No adapter')
  const device = await adapter.requestDevice()
  console.log('WebGPU host ready')
  device.destroy()
}
checkWebGPU()
