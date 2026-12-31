// WEBGL_clip_cull_distance. ANGLE's GLSL extension has the same builtins
// and rules as GL_EXT_clip_cull_distance, which the compiler implements for
// ESSL, including the fragment stage reading interpolated distances.
export function adaptClipCullDistance(source: string){
  return source.replace(/\bGL_ANGLE_clip_cull_distance\b/g,'GL_EXT_clip_cull_distance')
}

// D3D12 always clips against every SV_ClipDistance component written by
// the vertex stage. GL only clips against planes enabled with
// CLIP_DISTANCEi_WEBGL, so a disabled distance is made non-negative. The
// enable mask is bits 8-15 of the hidden geaClip constant, written by the
// host for each draw. Cull distances are not affected by these enables.
export function gateClipDistances(source: string){
  return source.replace(/^(\s*stage_output\.gl_ClipDistance\d+(?:\.[xyzw])?) = gl_ClipDistance\[(\d+)\];/gm,
    (_: string,target: string,i: string)=>{
      if(Number(i)>7)throw Error('More than 8 clip distances')
      return target+' = (geaClip & '+(256<<Number(i))+'u) != 0u ? gl_ClipDistance['+i+'] : max(gl_ClipDistance['+i+'], 0.0);'
    })
}

// A fragment stage reading gl_ClipDistance or gl_CullDistance consumes
// system values from the middle of the vertex output signature. D3D12
// matches the pixel input signature by register, so mirror the complete
// vertex output order, keeping the pixel shader's own fields where the
// semantics agree. Pixel-only system values follow, as before.
export function linkClipCullInputs(vs: string,ps: string){
  const input=ps.match(/struct SPIRV_Cross_Input\s*\{([^}]*)\};/)?.[1]
  if(!input||!/SV_(?:Clip|Cull)Distance/.test(input))return ps
  const output=vs.match(/struct SPIRV_Cross_Output\s*\{([^}]*)\};/)?.[1]
  if(!output)throw Error('Missing vertex output signature')
  const lines=(body: string)=>body.split('\n').filter(line=>line.trim())
  const semantic=(line: string)=>line.match(/:\s*(\w+)\s*;/)?.[1]
  const own=lines(input)
  const used=new Set<string>()
  const mirrored=lines(output).map(line=>{
    const field=own.find(other=>semantic(other)===semantic(line))
    if(!field)return line
    used.add(field)
    return field
  })
  return ps.replace(input,'\n'+[...mirrored,...own.filter(line=>!used.has(line))].join('\n')+'\n')
}
