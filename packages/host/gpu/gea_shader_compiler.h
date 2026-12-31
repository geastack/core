// Public glslang and SPIRV-Cross APIs. Keep all compiler-specific types
// inside this DLL; only UTF-8 input/output is transferred to the host.
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <SPIRV/GlslangToSpv.h>
#define GEA_SHADER_SECTION 0
#include GEA_SHADER_BACKEND
#undef GEA_SHADER_SECTION
#include <algorithm>
#include <array>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <stdexcept>
using namespace std;

using spirv_cross::Resource;
using spirv_cross::SPIRType;

namespace {
thread_local array<string,3> result;
constexpr char globals[]="GeaDefaultUniforms";
int align16(int n){return (n+15)&~15;}
int width(spirv_cross::Compiler& h,const Resource& r) {
    auto& t=h.get_type(r.type_id);
    int w=t.columns;
    for(auto count:t.array) w*=count;
    return w;
}
string trimIndex(string s){
    if(s.size()>3 && s.compare(s.size()-3,3,"[0]")==0) s.resize(s.size()-3);
    return s;
}
struct Slots {
    int next=0;
    unordered_map<string,int> locations;
    int find(string name){
        auto it=locations.find(trimIndex(name));
        return it==locations.end()?-1:it->second;
    }
    int assign(const string& name,int count){
        int n=find(name);
        if(n>=0)return n;
        locations[trimIndex(name)]=next;
        next+=count;
        return next-count;
    }
};
struct Move {
    unsigned dst,size;
};
using Remap=map<unsigned,Move>;
struct Block {
    string name;
    int index,offset,bytes;
    Remap remap;
};
#define GEA_SHADER_SECTION 1
#include GEA_SHADER_BACKEND
#undef GEA_SHADER_SECTION
struct Pipeline {
    Slots samplers[2],varyings,attributes;
    vector<Block> blocks;
    unordered_set<string> activeDefaults;
    Remap uniformOffsets;
    int bytes=0;
    void layout(glslang::TProgram& program) {
        for(int i=0;i<program.getNumUniformBlocks();i++){
            auto& u=program.getUniformBlock(i);
            if(u.name==globals)bytes=align16(u.size);
        }
        for(int i=0;i<program.getNumUniformBlocks();i++){
            auto& u=program.getUniformBlock(i);
            if(u.name==globals)continue;
            blocks.push_back({u.name,i,bytes,align16(u.size)});
            bytes+=align16(u.size);
        }
    }
    string emit(glslang::TProgram& program,int stage,const char* bindings) {
        vector<unsigned> words;
        glslang::SpvOptions opts;
        opts.disableOptimizer=true;
        glslang::GlslangToSpv(*program.getIntermediate(stage?EShLangFragment:EShLangVertex),words,&opts);
        Compiler h(move(words));
        auto active=h.get_active_interface_variables();
        auto vary=h.get_shader_resources();
        auto resources=h.get_shader_resources(active);
        h.set_enabled_interface_variables(move(active));
#define GEA_SHADER_SECTION 2
#include GEA_SHADER_BACKEND
#undef GEA_SHADER_SECTION
        auto common=h.get_common_options();
        common.vertex.flip_vert_y=true;
        common.vertex.fixup_clipspace=true;
        h.set_common_options(common);
        auto bind=[&](const Resource& r,int slot){
            h.set_decoration(r.id,spv::DecorationDescriptorSet,0);
            h.set_decoration(r.id,spv::DecorationBinding,unsigned(slot));
        };
        for(auto& u:resources.uniform_buffers){
            int binding=0;
            for(int i=0;i<int(blocks.size());i++)if(trimIndex(blocks[i].name)==u.name)binding=i+1;
#define GEA_SHADER_SECTION 3
#include GEA_SHADER_BACKEND
#undef GEA_SHADER_SECTION
            bytes=max(bytes,int(align16(int(h.get_declared_struct_size(h.get_type(u.base_type_id))))));
        }
        for(auto& r:resources.sampled_images)bind(r,samplers[stage].assign(r.name,width(h,r)));
#define GEA_SHADER_SECTION 4
#include GEA_SHADER_BACKEND
#undef GEA_SHADER_SECTION
        if(samplers[stage].next>32)throw runtime_error("More than 32 sampled textures used in one shader stage");
        if(stage==0){
            unordered_map<string,int> requested;
            istringstream spec(bindings);
            string name;
            int idx=0;
            while(spec>>name>>idx)requested[name]=idx;
            constexpr int maxAttributes=32;
            vector<bool> occupied(maxAttributes,false);
            auto reserve=[&](const Resource& r,int index){
                int n=width(h,r);
                if(index<0||index>maxAttributes-n)throw runtime_error("Exceeded 32 attribute slots with "+r.name);
                for(int i=index;i<index+n;i++){
                    if(occupied[i])throw runtime_error("Overlapping attribute binding "+r.name);
                    occupied[i]=true;
                }
                attributes.locations[r.name]=index;
                h.set_decoration(r.id,spv::DecorationLocation,index);
            };
            for(auto& a:resources.stage_inputs)
                if(requested.count(a.name))reserve(a,requested.at(a.name));
            for(auto& a:resources.stage_inputs){
                if(requested.count(a.name))continue;
                int n=width(h,a);
                auto it=search_n(occupied.begin(),occupied.end(),n,false);
                reserve(a,int(it-occupied.begin()));
            }
            for(auto& r:vary.stage_outputs)
                h.set_decoration(r.id,spv::DecorationLocation,varyings.assign(r.name,width(h,r)));
        }else{
            for(auto& r:vary.stage_inputs)
                h.set_decoration(r.id,spv::DecorationLocation,varyings.assign(r.name,width(h,r)));
        }
        return h.compile();
    }
    string reflect(glslang::TProgram& program){
        ostringstream s;
        s<<"{\"byteLength\":"<<bytes<<",\"blocks\":[";
        for(int i=0;i<int(blocks.size());i++){
            auto& b=blocks[i];
            if(i)s<<',';
            s<<"{\"name\":\""<<b.name<<"\",\"offset\":"<<b.offset<<",\"byteLength\":"<<b.bytes;
            if(!b.remap.empty()){
                s<<",\"ranges\":[";
                int moved=0;
                for(auto& [src,d]:b.remap){
                    if(moved++)s<<',';
                    s<<"{\"src\":"<<src<<",\"dst\":"<<d.dst<<",\"size\":"<<d.size<<"}";
                }
                s<<']';
            }
            s<<'}';
        }
        s<<"],\"attributes\":[";
        int count=0;
        for(int i=0;i<program.getNumPipeInputs();i++){
            auto& a=program.getPipeInput(i);
            int loc=attributes.find(a.name);
            if(loc<0)continue;
            if(count++)s<<',';
            s<<"{\"name\":\""<<a.name<<"\",\"size\":"<<a.size<<",\"type\":"<<a.glDefineType<<",\"location\":"<<loc<<"}";
        }
        s<<"],\"uniforms\":[";
        count=0;
        for(int i=0;i<program.getNumUniformVariables();i++){
            auto& a=program.getUniform(i);
            int v=samplers[0].find(a.name),p=samplers[1].find(a.name);
            int idx=-1,offset=a.offset;
            for(int j=0;j<int(blocks.size());j++)if(a.index==blocks[j].index){
                idx=j;offset+=blocks[j].offset;
            }
            if(offset<0&&v<0&&p<0)continue;
            if(idx<0&&offset>=0){
                if(a.name.find("/*")!=string::npos)continue; // glslang's struct sampler placeholders
                if(!activeDefaults.count(a.name.substr(0,a.name.find_first_of(".["))))continue;
                auto it=uniformOffsets.find(offset);
                if(it!=uniformOffsets.end())offset=it->second.dst;
            }
            if(count++)s<<',';
            s<<"{\"name\":\""<<a.name<<"\",\"size\":"<<a.size<<",\"type\":"<<a.glDefineType
             <<",\"offset\":"<<offset<<",\"stride\":"<<a.arrayStride<<",\"matrixStride\":16"
             <<",\"vsSlot\":"<<v<<",\"psSlot\":"<<p<<",\"slot\":"<<max(v,p)<<",\"blockIndex\":"<<idx<<"}";
        }
        s<<"]}";
        return s.str();
    }
};
void parse(glslang::TShader& shader,EShLanguage stage,const char* const* src,EShMessages messages){
    shader.setStrings(src,1);
    shader.setAutoMapBindings(true);
    shader.setAutoMapLocations(true);
    shader.setGlobalUniformBlockName(globals);
    shader.setGlobalUniformSet(0);
    shader.setGlobalUniformBinding(0);
    shader.setEnvInput(glslang::EShSourceGlsl,stage,glslang::EShClientVulkan,100);
    shader.setEnvClient(glslang::EShClientVulkan,glslang::EShTargetVulkan_1_0);
    shader.setEnvTarget(glslang::EShTargetSpv,glslang::EShTargetSpv_1_0);
    shader.setEnvInputVulkanRulesRelaxed();
    if(!shader.parse(GetDefaultResources(),310,false,messages))
        throw runtime_error(string(stage==EShLangVertex?"vertex: ":"fragment: ")+shader.getInfoLog());
}
}
extern "C" GEA_EXPORT const char* geaShaderText(unsigned i){
    return i<result.size()?result[i].c_str():"";
}
extern "C" GEA_EXPORT int geaShaderCompile(const char* vs,const char* ps,const char* bindings){
    try{
        static bool ready=glslang::InitializeProcess();
        if(!ready)throw runtime_error("glslang initialization failed");
        glslang::TShader vertex(EShLangVertex),fragment(EShLangFragment);
        glslang::TProgram program;
        auto messages=EShMessages(EShMsgSpvRules | EShMsgVulkanRules);
        parse(vertex,EShLangVertex,&vs,messages);
        parse(fragment,EShLangFragment,&ps,messages);
        program.addShader(&vertex);
        program.addShader(&fragment);
        if(!program.link(messages)||!program.mapIO())throw runtime_error(string("link: ")+program.getInfoLog());
        if(!program.buildReflection(EShReflectionBasicArraySuffix|EShReflectionStrictArraySuffix|EShReflectionSharedStd140UBO))
            throw runtime_error("Cannot reflect default uniforms");
        Pipeline layout;
        layout.layout(program);
        result[1]=layout.emit(program,0,bindings);
        result[2]=layout.emit(program,1,bindings);
        result[0]=layout.reflect(program);
        return 1;
    }catch(const exception& e){result[0]=e.what();return 0;}
}
