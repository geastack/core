import {readFileSync} from 'node:fs'
const include=/^[ \t]*#\s*pragma\s+gea_ray_query\b/gm
// Use the native translator's exact GLSL and HLSL, including the driver's
// scene register. Load only when a program opts into inline ray queries.
const snippets=new Map<string,string>()
function snippet(name: string): string {
  if(!snippets.size){
    const header=readFileSync(new URL('./gea_ray_query.h', import.meta.url),'utf8').replaceAll('\r\n','\n')
    for(const [,key,source] of header.matchAll(/inline constexpr char (\w+)\[\] = R"gea\(([\s\S]*?)\)gea";/g))snippets.set(key,source)
  }
  const value=snippets.get(name)
  if(value===undefined)throw Error('Missing native ray query shader '+name)
  return value
}
export function prepareRayQuery(source: string){
  if(!source.includes('gea_ray_query'))return source
  const defined=snippet('enable')
  const version=/^\s*#\s*version[^\n]*\n/
  source=version.test(source)?source.replace(version,'$&'+defined):defined+source
  return source.replace(include,snippet('declarations'))
}

function intrinsic(closest: boolean){
  return snippet('query')
    .replace('@INIT@',closest?snippet('init'):'')
    .replace('@FLAGS@',closest?'':snippet('flags'))
    .replace('@HIT@',closest?snippet('hit'):'')
}
export function lowerRayQuery(source: string){
  let used=false
  for(const name of ['geaTraceRay','geaOccluded']){
    if(!source.includes(name+'('))continue
    const signature=new RegExp('bool '+name+'\\(([^)]*)\\)\\s*\\{[^{}]*\\}')
    const match=signature.exec(source)
    if(!match||!['geaOrigin','geaDirection','geaNear','geaFar',...(name==='geaTraceRay'?['geaTriangle','geaBary','geaDistance']:[])].every(k=>match[1].includes(k)))
      throw Error('Cannot translate native ray query '+name)
    source=source.replace(signature,'bool '+name+'('+match[1]+')\n'+intrinsic(name==='geaTraceRay'))
    used=true
  }
  return used?snippet('scene')+source:source
}
