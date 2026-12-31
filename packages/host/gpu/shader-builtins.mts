// Extra constants share b0 with default uniforms and UniformsGroups.
// Program reflection keeps these hidden from the WebGL application.
import type {Reflection} from './shaders.mts'

function insertFields(source: string,fields: string[]){
  if(!fields.length)return source
  const cbuffer=/cbuffer \w+ : register\(b0, space0\)\s*\{/
  const body='\n'+fields.join('\n')+'\n'
  if(cbuffer.test(source))return source.replace(cbuffer,'$&'+body)
  return 'cbuffer GeaBuiltins : register(b0, space0) {'+body+'};\n'+source
}

// SPIRV-Cross emits the OpenGL -> D3D coordinate fixup at each return.
// Make those same operations conditional so an already-linked program can
// switch clip conventions. Zero is the usual ES lower-left, -1..1 mode.
export function clipControl(source: string,out: Reflection): {source: string, offset: number}{
  // A vertex shader may leave gl_Position unwritten, e.g. a transform
  // feedback pass with RASTERIZER_DISCARD. It still gets the clip field.
  const positioned=/\bgl_Position\b/.test(source)
  if(positioned&&(!source.includes('gl_Position.y = -gl_Position.y;')||
     !source.includes('gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;')))
    throw Error('Missing vertex coordinate conversion')
  const offset=out.byteLength
  out.clipOffset=offset
  out.byteLength+=16
  const field='    uint geaClip : packoffset(c'+offset/16+');'
  return {offset,source:insertFields(source,[field])
    .replaceAll('gl_Position.y = -gl_Position.y;','if (!(geaClip & 1u)) gl_Position.y = -gl_Position.y;')
    .replaceAll('gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;',
      'if (!(geaClip & 2u)) gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;')}
}

// SV_VertexID is relative to the first non-indexed vertex on D3D12.
// For indexed draws, the GPU already supplies the actual index value.
export function fixVertexID(source: string,out: Reflection){
  if(!source.includes('SV_VertexID'))return source
  const offset=out.byteLength
  out.firstVertexOffset=offset
  out.byteLength+=16
  const declaration='    int geaFirstVertex : packoffset(c'+offset/16+');'
  return insertFields(source,[declaration]).replace(/gl_VertexIndex = /,'gl_VertexIndex = geaFirstVertex + ')
}

// SM 5.1 has typed integer Load but no integer Sample. WebGL permits
// nearest filtering for these formats. Apply addressing after computing
// the texel offset, in particular at mirrored-repeat boundaries.
const address=`
int geaTexel(float coord,int size,int offset,int mode) {
    float x=floor(coord*size)+offset;
    if(mode!=33071) {
        float period=(mode==33648 ? 2 : 1)*size;
        x-=floor(x/period)*period;
        if(mode==33648) x=min(x,period-1-x);
    }
    return clamp((int)clamp(x,0.0,float(size-1)),0,size-1);
}
`
const cube=`
float3 geaCubeUV(float3 d) {
    float3 a=abs(d);
    float3 uv;
    if(a.x>=a.y && a.x>=a.z)
        uv=float3(d.x>=0 ? -d.z : d.z,-d.y,d.x>=0 ? 0 : 1);
    else if(a.y>=a.z)
        uv=float3(d.x,d.y>=0 ? d.z : -d.z,d.y>=0 ? 2 : 3);
    else
        uv=float3(d.z>=0 ? d.x : -d.x,-d.y,d.z>=0 ? 4 : 5);
    uv.xy=uv.xy*(0.5/max(1e-20,max(a.x,max(a.y,a.z))))+0.5;
    return uv;
}
`

// Emit only the overloads the linked program actually calls.
type SamplingOp='Sample'|'SampleLevel'|'SampleBias'|'SampleGrad'
interface TypedTexture {dim: string, type: string}
const ops: Record<SamplingOp,true>={Sample:true,SampleLevel:true,SampleBias:true,SampleGrad:true}
const isOp=(op: string): op is SamplingOp=>Object.hasOwn(ops,op)
function helper(name: string,{dim,type}: TypedTexture,op: SamplingOp){
  const isCube=dim==='Cube', volume=dim==='3D',array=dim==='2DArray'||isCube
  const n=volume?3:2,c=dim==='2D'?2:3
  const coord=volume?'xyz':'xy'
  const args={Sample:'',SampleLevel:',float lod',SampleBias:',float bias',
    SampleGrad:',float'+(isCube?3:n)+' gx,float'+(isCube?3:n)+' gy'}[op]
  const grad=(axis: string)=>{
    if(op==='SampleGrad')return isCube?'geaCubeUV(p+g'+axis+').xy-uv.xy':'g'+axis
    return 'dd'+axis+'(uv.'+coord+')'
  }
  const offsets=isCube?'':',int'+n+' shift=0'
  const lod=op==='SampleLevel'?'':`
    float${n} dx=(${grad('x')})*extent.${coord};
    float${n} dy=(${grad('y')})*extent.${coord};
    float lod=0.5*log2(max(1.e-20,max(dot(dx,dx),dot(dy,dy))))${op==='SampleBias'?'+bias':''};`
  const xy=isCube?'int2 ij=clamp(int2(uv.xy*extent.xy),0,int2(extent.xy)-1);':`
    int2 ij=int2(geaTexel(uv.x,extent.x,shift.x,state.x),geaTexel(uv.y,extent.y,shift.y,state.y));`
  const layer=array?'int z=clamp(int(floor(uv.z+0.5)),0,int(extent.z)-1);':
    volume?'int z=geaTexel(uv.z,extent.z,shift.z,state.z);':''
  return `
${type} ${name}(Texture${isCube?'2DArray':dim}<${type}> tex,int4 state,float${c} p${args}${offsets}) {
    uint${c} extent;
    uint levels;
    tex.GetDimensions(0,extent.x,extent.y,${c===3?'extent.z,':''}levels);
    bool valid=levels!=0&&all(extent!=0);
    levels=max(levels,1u);
    extent=max(extent,1u);
    float${c} uv=${isCube?'geaCubeUV(p)':'p'};${lod}
    uint mip=state.w==9984 ? uint(clamp(floor(lod+0.5),0.0,float(levels-1))) : 0;
    extent.${coord}=max(1u,extent.${coord}>>mip);
    ${xy}
    ${layer}
    return valid ? tex.Load(int${c+1}(ij,${c===3?'z,':''}mip)) : ${type}(0,0,0,1);
}
`
}

const typed=/Texture(2DArray|2D|3D|Cube)<(u?int4)>\s+(\w+)/
export function lowerIntegerSampling(source: string,stage: 'vs'|'ps',out: Reflection){
  if(!typed.test(source))return source
  const globals=new Map<string,TypedTexture>(), slots=new Map<number,number>(), helpers=new Map<string,string>()
  const declaration=new RegExp(typed.source+/((?:\[\d+\])?) : register\(t(\d+), space0\);/.source,'g')
  for(const [,dim,type,name,array,slot] of source.matchAll(declaration)){
    globals.set(name,{dim,type})
    slots.set(Number(slot),array?Number(array.slice(1,-1)):1)
  }

  // Resolve types per function. GLSL may pass integer and regular samplers
  // through overloaded functions using the same argument name.
  const transformed=source.replace(/^([^;{}\n]+\([^;{}\n]*\))\n\{([\s\S]*?)^\}/gm,(_: string,signature: string,body: string)=>{
    const vars=new Map(globals)
    for(const [,dim,type,id] of signature.matchAll(new RegExp(typed.source,'g')))vars.set(id,{dim,type})
    signature=signature.replace(/(Texture\w+<u?int4>\s+\w+\s*,\s*)SamplerState\b/g,'$1int4')
    if(/spvTextureSize\(TextureCube<u?int4>/.test(signature)){
      signature=signature.replace('spvTextureSize','geaCubeSize')
      body=body.replace('uint2 ret;','uint2 ret; uint slices;').replace('ret.y, Param','ret.y, slices, Param')
    }
    body=body.replace(/spvTextureSize\((\w+)/g,(call: string,id: string)=>vars.get(id)?.dim==='Cube'?'geaCubeSize('+id:call)
    body=body.replace(/\b(\w+)((?:\[[^\]\n]+\])?)\.(Sample(?:Level|Bias|Grad)?)\(/g,(call: string,id: string,index: string,op: string)=>{
      const texture=vars.get(id)
      if(!texture||!isOp(op))return call
      const name='gea'+texture.type+texture.dim+op
      if(!helpers.has(name))helpers.set(name,helper(name,texture,op))
      return name+'('+id+index+', '
    })
    return signature+'\n{'+body+'}'
  })
  // Native integer cube SRVs expose six array slices for typed Load.
  // Existing texelFetch-only programs do not need sampler metadata.
  if(!helpers.size&&!/TextureCube<u?int4>/.test(source))return source
  source=transformed.replace(/TextureCube<(u?int4)>/g,'Texture2DArray<$1>')
  const fields: string[]=[]
  source=source.replace(/SamplerState (\w+)(\[\d+\])? : register\(s(\d+), space0\);/g,(decl: string,name: string,array: string|undefined,slot: string)=>{
    const count=slots.get(Number(slot))
    if(!count)return decl
    const u=out.uniforms.find(u=>(stage==='vs'?u.vsSlot:u.psSlot)===Number(slot))
    if(!u)throw Error('Missing integer sampler reflection for '+name)
    if(u.samplingOffset===undefined){
      u.samplingOffset=out.byteLength
      out.byteLength+=16*count
    }
    fields.push('    int4 '+name+(array||'')+' : packoffset(c'+u.samplingOffset/16+');')
    return ''
  })
  return address+(source.includes('geaCubeSize')||[...helpers.keys()].some(n=>n.includes('Cube'))?cube:'')+
    [...helpers.values()].join('')+insertFields(source,fields)
}
