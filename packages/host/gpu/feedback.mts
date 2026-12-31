interface FeedbackInfo { name: string, size: number, type: number }
type GlTypeName='FLOAT'|'FLOAT_VEC2'|'FLOAT_VEC3'|'FLOAT_VEC4'|'INT'|'INT_VEC2'|'INT_VEC3'|'INT_VEC4'|
  'UNSIGNED_INT'|'UNSIGNED_INT_VEC2'|'UNSIGNED_INT_VEC3'|'UNSIGNED_INT_VEC4'|'FLOAT_MAT2'|'FLOAT_MAT3'|'FLOAT_MAT4'|
  'FLOAT_MAT2x3'|'FLOAT_MAT2x4'|'FLOAT_MAT3x2'|'FLOAT_MAT3x4'|'FLOAT_MAT4x2'|'FLOAT_MAT4x3'
const hlslTypes: Record<string,[GlTypeName,number,number?]>={
  float:['FLOAT',1],float2:['FLOAT_VEC2',2],float3:['FLOAT_VEC3',3],float4:['FLOAT_VEC4',4],
  int:['INT',1],int2:['INT_VEC2',2],int3:['INT_VEC3',3],int4:['INT_VEC4',4],
  uint:['UNSIGNED_INT',1],uint2:['UNSIGNED_INT_VEC2',2],uint3:['UNSIGNED_INT_VEC3',3],uint4:['UNSIGNED_INT_VEC4',4],
  float2x2:['FLOAT_MAT2',4,2],float3x3:['FLOAT_MAT3',9,3],float4x4:['FLOAT_MAT4',16,4],
  float2x3:['FLOAT_MAT2x3',6,2],float2x4:['FLOAT_MAT2x4',8,2],float3x2:['FLOAT_MAT3x2',6,3],
  float3x4:['FLOAT_MAT3x4',12,3],float4x2:['FLOAT_MAT4x2',8,4],float4x3:['FLOAT_MAT4x3',12,4]
}
const POSITION='geaFeedbackPosition'

// Parse "type name[n] : SEMANTICk;" lines of the vertex output struct.
interface OutputField {type: string, length: number, semantic: string, index: number}
function outputs(vs: string){
  const body=vs.match(/struct SPIRV_Cross_Output\s*\{([^}]*)\};/)?.[1]??''
  const fields=new Map<string,OutputField>()
  for(const m of body.matchAll(/(?:nointerpolation\s+|noperspective\s+|centroid\s+|sample\s+|precise\s+)*(\w+)\s+(\w+)(?:\[(\d+)\])?\s*:\s*([A-Za-z_]+?)(\d*)\s*;/g)){
    fields.set(m[2],{type:m[1],length:m[3]?Number(m[3]):0,semantic:m[4],index:Number(m[5]||0)})
  }
  return fields
}

// Returns the native layout string and the getTransformFeedbackVarying table.
export function feedbackLayout(gl: Record<'SEPARATE_ATTRIBS'|GlTypeName, number>,vs: string,varyings: string[],mode: number): {layout: string, info: FeedbackInfo[], strides: number[]}{
  const fields=outputs(vs)
  const separate=mode===gl.SEPARATE_ATTRIBS
  if(separate&&varyings.length>4)throw Error('At most 4 separate transform feedback varyings')
  const strides: number[]=[],entries: string[]=[],info: FeedbackInfo[]=[]
  let components=0
  varyings.forEach((name,v)=>{
    const element=name.match(/^(.*)\[(\d+)\]$/)
    const base=element?element[1]:name
    const key=base==='gl_Position'?POSITION:base
    const field=fields.get(key)??fields.get(key.replace(/\./g,'_'))
    if(!field)throw Error('Transform feedback varying '+name+' is not an active vertex output')
    const type=hlslTypes[field.type]
    if(!type)throw Error('Unsupported transform feedback varying type '+field.type+' for '+name)
    const [glType,size,columns=1]=type
    const perColumn=size/columns
    const first=element?Number(element[2]):0
    const count=element?1:Math.max(1,field.length)
    if(element&&first>=Math.max(1,field.length))throw Error('Transform feedback index outside '+base)
    const slot=separate?v:0
    for(let e=first;e<first+count;e++)for(let c=0;c<columns;c++){
      entries.push(field.semantic+','+(field.index+e*columns+c)+',0,'+perColumn+','+slot)
    }
    if(separate&&size*count>4)throw Error('Separate transform feedback varying '+name+' exceeds 4 components')
    const bytes=size*count*4
    components+=size*count
    if(separate)strides[v]=bytes
    else strides[0]=(strides[0]??0)+bytes
    info.push({name,size:count,type:gl[glType]})
  })
  if(!separate&&components>64)throw Error('More than 64 interleaved transform feedback components')
  return {layout:strides.join(',')+'|'+entries.join(';'),info,strides}
}

// Keep a copy of gl_Position before SPIRV-Cross applies the D3D Y flip and
// depth remap, by running the original entry point inside a wrapper.
export function capturePosition(source: string){
  const inject=(s: string,decl: string)=>s.replace(/^(#version[^\n]*\n(?:[ \t]*#extension[^\n]*\n)*)/m,'$1'+decl+'\n')
  return inject(source,'out highp vec4 '+POSITION+';')
    .replace(/\bvoid\s+main\s*\(/g,'void geaFeedbackMain(')+
    '\nvoid main(){geaFeedbackMain();'+POSITION+'=gl_Position;}\n'
}
