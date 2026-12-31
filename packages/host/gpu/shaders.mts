import {toString} from 'node:ffi'
import {resolve} from 'node:path'
import {createHash} from 'node:crypto'
import {readFileSync,writeFileSync,mkdirSync,renameSync,rmSync,utimesSync} from 'node:fs'
import {loadShaderCompiler,type ShaderCompilerApi} from './shader-abi.mts'
import {clipControl,fixVertexID,lowerIntegerSampling} from './shader-builtins.mts'
import {prepareRayQuery,lowerRayQuery} from './ray-query.mts'
import {adaptClipCullDistance,gateClipDistances,linkClipCullInputs} from './clip-distance.mts'

/** gea-shaders.dll reflection (shader/compiler.cpp), extended by the HLSL passes here. */
export interface ActiveAttribute {name: string, size: number, type: number, location: number}
export interface ActiveUniform {
  name: string
  size: number
  type: number
  offset: number
  stride: number
  matrixStride: number
  vsSlot: number
  psSlot: number
  slot: number
  blockIndex: number
  /** Integer sampler addressing state, added by lowerIntegerSampling. */
  samplingOffset?: number
}
export interface UniformBlock {
  name: string
  offset: number
  byteLength: number
  /** Fields whose SM 5.1 offsets differ from std140. */
  ranges?: {src: number, dst: number, size: number}[]
}
export interface Reflection {
  byteLength: number
  blocks: UniformBlock[]
  attributes: ActiveAttribute[]
  uniforms: ActiveUniform[]
  clipOffset?: number
  firstVertexOffset?: number
  drawIDOffset?: number
}
export interface CompiledProgram extends Reflection {
  vs: string
  ps: string
  gs?: string
  clipOffset: number
}
export interface ProgramOptions {
  directory?: string
  cacheDirectory?: string | false
  multiDraw?: boolean
  rayQuery?: boolean
}

const compilers=new Map<string,{compiler: ShaderCompilerApi, version: Buffer}>()
function load(directory: string){
  const dll=resolve(directory,process.env.GEA_THREE_ENGINE==='metal'?'libgea-metal-shaders.dylib':'gea-shaders.dll')
  let entry=compilers.get(dll)
  if(!entry){
    const compiler=loadShaderCompiler(dll)
    const version=createHash('sha256').update(readFileSync(dll)).update('gea-shaders-10').digest()
    compilers.set(dll,entry={compiler,version})
  }
  return entry
}

// RawShaderMaterial can also use unversioned GLSL ES 1.00. The normal
// Three.js ShaderMaterial path already performs this upgrade in WebGLProgram.
function legacy(source: string,fragment: boolean){
  source=source.replace(/^\s*#\s*version\s+100\b/m,'')
    .replace(/^\s*#\s*extension\s+GL_(?:OES_standard_derivatives|EXT_(?:frag_depth|shader_texture_lod|draw_buffers))\s*:\s*\w+/gm,'')
  let preamble='#version 310 es\n#define attribute in\n#define varying '+(fragment?'in':'out')+'\n'
  if(fragment){
    if(/\bgl_FragData\b/.test(source)){
      const indices=[...source.matchAll(/\bgl_FragData\s*\[\s*(\d+)\s*\]/g)].map(m=>Number(m[1]))
      preamble+='layout(location=0) out highp vec4 geaColors['+(1+Math.max(0,...indices))+'];\n#define gl_FragData geaColors\n'
    }else preamble+='layout(location=0) out highp vec4 geaColor;\n#define gl_FragColor geaColor\n'
  }
  return preamble+source.replace(/\bgl_FragDepthEXT\b/g,'gl_FragDepth')
    .replace(/\btexture(?:2D|Cube)(Proj)?(Lod|Grad)?(?:EXT)?\b/g,'texture$1$2')
}

function adapt(source: string,fragment: boolean){
  // The compiler's Vulkan input dialect starts at ESSL 310. WebGL's
  // gl_VertexID and gl_InstanceID correspond to its zero-based index builtins.
  // Three defines an average() helper, a reserved name in ESSL 310. In the
  // Vulkan dialect `sampler` is a type: r187's transmission chunk names a
  // textureBicubic() parameter so. Upstream's ShaderChunk and ShaderLib use no
  // other keyword of the dialect as an identifier.
  if(!/^\s*#\s*version\s+3\d\d\s+es/m.test(source))source=legacy(source,fragment)
  return adaptClipCullDistance(source.replace(/^\s*#\s*version\s+300\s+es/m,'#version 310 es'))
    .replace(/\baverage\b(?=\s*\()/g,'geaAverage')
    .replace(/\bsampler\b/g,'geaSampler')
    .replace(/\bgl_VertexID\b/g,'gl_VertexIndex')
    .replace(/\bgl_InstanceID\b/g,'gl_InstanceIndex')
}

// SM 5.1 matches packed signature registers as well as semantic names.
// A fragment shader may ignore vertex outputs or declare unused inputs.
// Preserve all vertex output slots in the fragment signature so a later
// float2 never moves into the .xy slot previously used by another field.
function linkVaryings(vs: string,ps: string){
  const output=vs.match(/struct SPIRV_Cross_Output\s*\{([^}]*)\};/)?.[1]
  const input=ps.match(/struct SPIRV_Cross_Input\s*\{([^}]*)\};/)?.[1]
  if(!output||!input)return ps
  const lines=(body: string)=>body.split('\n').filter(line=>line.trim())
  const semantic=(line: string)=>line.match(/:\s*(TEXCOORD\d+)\s*;/)?.[1]
  const inputs=lines(input)
  const unused=new Set(inputs.filter(semantic))
  const packed=lines(output).filter(semantic).map(line=>{
    const name=semantic(line)
    const field=inputs.find(other=>semantic(other)===name)
    if(!field)return line
    unused.delete(field)
    return field
  })
  const signature=[...packed,...inputs.filter(line=>!semantic(line))].join('\n')
  for(const field of unused){
    const name=field.match(/(\w+)(?:\[\d+\])?\s*:/)?.[1]
    if(!name)throw Error('Unknown varying declaration '+field)
    ps=ps.replace(new RegExp('^\\s*[^;\\n]+?= stage_input\\.'+name+'\\b[^;]*;','gm'),'')
  }
  return ps.replace(input,'\n'+signature+'\n')
}

// Bind all linked std140 blocks, including the default uniforms, at b0.
// The host copies each UniformsGroup into the corresponding aligned slice.
function packBlocks(source: string,blocks: UniformBlock[]){
  if(!blocks.length)return source
  // An array of blocks becomes a single array of HLSL structs. The host
  // copies each GL block binding to the corresponding array element.
  source=source.replace(/ConstantBuffer<(\w+)> (\w+)\[(\d+)\] : register\(b(\d+), space0\);/g,
    'cbuffer GeaArray : register(b$4, space0)\n{\n    $1 $2[$3] : packoffset(c0);\n};')
  const pattern=/cbuffer \w+ : register\(b(\d+), space0\)\s*\{([^}]*)\};/g
  const fields: string[]=[]
  let index=0,removed=0
  source=source.replace(pattern,(decl: string,slot: string,body: string,position: number)=>{
    // SPIRV-Cross may emit a struct declaration immediately before the
    // block that uses it. Insert the merged block after all such types.
    index=position-removed
    removed+=decl.length
    const base=Number(slot)===0?0:blocks[Number(slot)-1].offset/16
    fields.push(body.replace(/packoffset\(c(\d+)/g,(_: string,n: string)=>'packoffset(c'+(base+Number(n))))
    return ''
  })
  if(!fields.length)return source
  return source.slice(0,index)+'cbuffer GeaLinked : register(b0, space0)\n{'+fields.join('')+'};\n'+source.slice(index)
}

// D3D12 rasterizes native points as single pixels. A geometry stage
// expands the point before rasterization, reusing the linked varying layout.
function pointDeclarations(vs: string,fs: string): {vs: string, fs: string, points?: boolean}{
  const hasSize=/\bgl_PointSize\b/.test(vs)
  const hasCoords=/\bgl_PointCoord\b/.test(fs)
  if(!hasSize&&!hasCoords)return {vs,fs}
  const inject=(source: string,declarations: string)=>source.replace(/^(#version[^\n]*\n(?:[ \t]*#extension[^\n]*\n)*)/m,'$1'+declarations+'\n')
  vs=inject(vs,'out highp float geaPointSize; out highp vec2 geaPointCoord;')
    .replace(/\bgl_PointSize\b/g,'geaPointSize')
    .replace(/\bvoid\s+main\s*\(/g,'void geaPointMain(')
  vs+='\nvoid main(){geaPointSize=1.;geaPointCoord=vec2(.5);geaPointMain();}\n'
  if(hasCoords)fs=inject(fs,'in highp vec2 geaPointCoord;').replace(/\bgl_PointCoord\b/g,'geaPointCoord')
  return {vs,fs,points:true}
}

function pointGeometry(vs: string): string | undefined {
  const signature=vs.match(/struct SPIRV_Cross_Output\s*\{[^}]*\};/)?.[0]
  if(!signature?.includes('geaPointCoord')||!signature.includes('geaPointSize'))throw Error('Missing point varying')
  // Without a position nothing can be rasterized (e.g. a feedback-only pass).
  if(!/\bgl_Position\s*:\s*SV_Position/.test(signature))return undefined
  return signature+`
cbuffer GeaPointView : register(b1) { float2 viewportSize; };
[maxvertexcount(4)]
void main(point SPIRV_Cross_Output inputPoint[1],inout TriangleStream<SPIRV_Cross_Output> outputPoints) {
  SPIRV_Cross_Output p=inputPoint[0];
  float4 center=p.gl_Position;
  if(center.w<=0 || any(abs(center.xy)>center.w) || center.z<0 || center.z>center.w)return;
  float2 extent=center.w*clamp(p.geaPointSize,1.0,1024.0)/viewportSize;
  [unroll] for(uint j=0;j<4;j++){
    float2 uv=float2(j&1,j>>1);
    p.gl_Position.xy=center.xy+(2*uv-1)*extent;
    p.geaPointCoord=uv;
    outputPoints.Append(p);
  }
}
`
}

export function compileProgram(vs: string,fs: string,bindings: Record<string,number>={},{
  directory=process.cwd(),cacheDirectory=resolve(directory,'shader-cache'),multiDraw=false,rayQuery=false
}: ProgramOptions={}): CompiledProgram{
  const {compiler,version}=load(directory)
  const rays=rayQuery&&fs.includes('gea_ray_query')
  if(rays)fs=prepareRayQuery(fs)
  // ANGLE exposes gl_DrawID for multi-draw. The driver advances a
  // hidden constant for each draw. Three's own _gl_DrawID fallback stays
  // a regular user uniform whenever the extension was not requested.
  const directive=/^[ \t]*#\s*extension\s+GL_ANGLE_multi_draw\s*:\s*(?:require|enable)\b/m
  const drawID=multiDraw&&(directive.test(vs)||directive.test(fs))
  if(drawID){
    const adaptStage=(s: string)=>!directive.test(s)?s:
      s.replace(directive,'#define GEA_ANGLE_multi_draw 1\nuniform highp int geaNativeDrawID;')
      .replace(/\bGL_ANGLE_multi_draw\b/g,'GEA_ANGLE_multi_draw')
      .replace(/\bgl_DrawID\b/g,'geaNativeDrawID')
    vs=adaptStage(vs)
    fs=adaptStage(fs)
  }
  const requested: Record<string,number>={...bindings}
  for(const match of vs.matchAll(/\blayout\s*\(\s*location\s*=\s*(\d+)\s*\)\s*in\s+(?:(?:lowp|mediump|highp)\s+)?\w+\s+(\w+)/g)){
    requested[match[2]]=Number(match[1])
  }
  const attrs=Object.entries(requested).map(([name,value])=>name+' '+value).join('\n')
  const key=createHash('sha256').update(version).update(vs).update('\0').update(fs).update('\0').update(attrs).digest('hex')
  const file=cacheDirectory&&resolve(cacheDirectory,key+'.json')
  if(file)try{
    const cached: CompiledProgram=JSON.parse(readFileSync(file,'utf8'))
    // A hit is recent: the native side trims the folder least recently used first.
    try{const now=new Date();utimesSync(file,now,now)}catch{}
    return cached
  }catch{}
  const metal=process.env.GEA_THREE_ENGINE==='metal'
  const stages=metal?{vs:adapt(vs,false),fs:adapt(fs,true),points:false}:pointDeclarations(adapt(vs,false),adapt(fs,true))
  const ok=compiler.geaShaderCompile(stages.vs,stages.fs,attrs)
  const text=(i: number)=>toString(compiler.geaShaderText(i))
  if(!ok)throw Error(text(0))
  const reflection: Reflection=JSON.parse(text(0))
  if(drawID){
    const i=reflection.uniforms.findIndex(u=>u.name==='geaNativeDrawID')
    if(i>=0)reflection.drawIDOffset=reflection.uniforms.splice(i,1)[0].offset
  }
  if(metal)return {...reflection,clipOffset:-1,vs:text(1),ps:text(2)}
  let vertex=lowerIntegerSampling(packBlocks(text(1),reflection.blocks),'vs',reflection)
  vertex=fixVertexID(vertex,reflection)
  const clip=clipControl(vertex,reflection)
  vertex=gateClipDistances(clip.source)
  let pixel=linkVaryings(vertex,lowerIntegerSampling(packBlocks(text(2),reflection.blocks),'ps',reflection))
  pixel=linkClipCullInputs(vertex,pixel)
  if(rays)pixel=lowerRayQuery(pixel)
  const out: CompiledProgram={...reflection,clipOffset:clip.offset,vs:vertex,ps:pixel}
  if(stages.points)out.gs=pointGeometry(vertex)
  if(file){
    // A temp file renamed over the entry: another process never reads half of one.
    const temp=file+'.'+process.pid+'.'+Date.now()+'.tmp'
    try{
      mkdirSync(cacheDirectory,{recursive:true})
      writeFileSync(temp,JSON.stringify(out),{flag:'wx'})
      renameSync(temp,file)
    }catch{try{rmSync(temp,{force:true})}catch{}} // Caching is optional when the game is on read-only media.
  }
  return out
}
