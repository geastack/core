// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cctype>
#include <string>
#include <string_view>

namespace gea::gpu::ray_query {

// Shared shader source. ray-query.mts reads these named literals.
// glslang checks the GLSL signatures. The placeholder bodies must be lowered
// before DXC runs. The pixel shader's scene is the driver's RaySlot root SRV.
inline constexpr char enable[] = R"gea(#define GEA_RAY_QUERY 1
)gea";
inline constexpr char declarations[] = R"gea(
bool geaTraceRay(highp vec3 geaOrigin,highp vec3 geaDirection,highp float geaNear,highp float geaFar,
                 out highp uint geaTriangle,out highp vec2 geaBary,out highp float geaDistance){
  geaTriangle=0u;geaBary=vec2(0.);geaDistance=geaFar;return false;
}
bool geaOccluded(highp vec3 geaOrigin,highp vec3 geaDirection,highp float geaNear,highp float geaFar){
  return false;
}
)gea";
inline constexpr char scene[] = R"gea(RaytracingAccelerationStructure geaScene : register(t0, space1);
)gea";
inline constexpr char query[] = R"gea({
    @INIT@
    if (!(geaNear >= 0.0 && geaFar > geaNear) || !all(isfinite(geaOrigin)) ||
        !all(isfinite(geaDirection)) || dot(geaDirection,geaDirection)==0.0) return false;
    RayDesc ray;
    ray.Origin=geaOrigin;
    ray.Direction=geaDirection;
    ray.TMin=geaNear;
    ray.TMax=geaFar;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES@FLAGS@> query;
    query.TraceRayInline(geaScene, RAY_FLAG_NONE, 255, ray);
    query.Proceed();
    if (query.CommittedStatus()!=COMMITTED_TRIANGLE_HIT) return false;
    @HIT@
    return true;
})gea";
inline constexpr char init[] = R"gea(geaTriangle=0; geaBary=float2(0,0); geaDistance=geaFar;)gea";
inline constexpr char flags[] = R"gea( | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH)gea";
inline constexpr char hit[] = R"gea(geaTriangle=query.CommittedPrimitiveIndex();
    geaBary=query.CommittedTriangleBarycentrics();
    geaDistance=query.CommittedRayT();)gea";

// Read a preprocessor token, allowing indentation and spaces after the '#'.
inline bool consume(std::string_view &line, std::string_view token)
{
	const auto at = line.find_first_not_of(" \t");
	if (at == line.npos || line.substr(at, token.size()) != token) return false;
	const auto end = at + token.size();
	if (token != "#" && end < line.size() && (std::isalnum(static_cast<unsigned char>(line[end])) || line[end] == '_')) return false;
	line.remove_prefix(end);
	return true;
}

inline void prepare(std::string &source)
{
	if (source.find("gea_ray_query") == std::string::npos) return;
	std::string_view header(source);
	header.remove_prefix(header.find_first_not_of(" \t\r\n\f\v"));
	std::size_t insertion = 0;
	if (consume(header, "#") && consume(header, "version")) {
		const auto end = source.find('\n', source.size() - header.size());
		if (end != source.npos) insertion = end + 1;
	}
	source.insert(insertion, enable);
	for (std::size_t start = 0; start < source.size();) {
		const auto newline = source.find('\n', start);
		const auto end = newline == source.npos ? source.size() : newline;
		std::string_view line(source.data() + start, end - start);
		if (consume(line, "#") && consume(line, "pragma") && consume(line, "gea_ray_query")) {
			const auto tail = line.size();
			source.replace(start, end - start - tail, declarations);
			start += sizeof(declarations) + tail;
		} else start = end + 1;
	}
}

inline std::string intrinsic(bool closest)
{
	std::string body = query;
	body.replace(body.find("@INIT@"), 6, closest ? init : "");
	body.replace(body.find("@FLAGS@"), 7, closest ? "" : flags);
	body.replace(body.find("@HIT@"), 5, closest ? hit : "");
	return body;
}

// SPIRV-Cross omits dead functions. Only stages retaining a query need a TLAS.
// Require the declarations above so a renamed parameter or missing definition
// can never leave a GLSL placeholder running as if all rays missed.
inline bool lower(std::string &source, std::string &error)
{
	bool used = false;
	for (const bool closest : {true, false}) {
		const std::string name = closest ? "geaTraceRay" : "geaOccluded";
		if (source.find(name + "(") == std::string::npos) continue;
		const std::string prefix = "bool " + name + "(";
		const auto start = source.find(prefix);
		const auto args = start == std::string::npos ? start : start + prefix.size();
		const auto close = source.find(')', args);
		const auto body = close == std::string::npos ? close : source.find_first_not_of(" \t\r\n", close + 1);
		const auto end = body == std::string::npos ? body : source.find_first_of("{}", body + 1);
		if (end == std::string::npos || source[body] != '{' || source[end] != '}') {
			error = "Cannot translate native ray query " + name;
			return false;
		}
		constexpr const char *names[] = {"geaOrigin", "geaDirection", "geaNear", "geaFar", "geaTriangle", "geaBary", "geaDistance"};
		for (int i = 0; i < (closest ? 7 : 4); ++i) {
			if (source.find(names[i], args) >= close) {
				error = "Cannot translate native ray query " + name;
				return false;
			}
		}
		source.replace(close + 1, end - close, "\n" + intrinsic(closest));
		used = true;
	}
	if (used) source.insert(0, scene);
	return true;
}

} // namespace gea::gpu::ray_query
