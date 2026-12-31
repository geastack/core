// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cctype>
#include <string>
#include <vector>
namespace gea::gpu {
namespace {
bool isWordChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// Every whole-word `from` (optionally only when followed, after spaces, by `before`) -> `to`.
std::string replaceWord(const std::string &s, const std::string &from, const std::string &to, char before = 0)
{
	std::string out;
	out.reserve(s.size());
	std::size_t at = 0;
	for (;;) {
		const std::size_t i = s.find(from, at);
		if (i == std::string::npos) break;
		const std::size_t end = i + from.size();
		bool whole = (i == 0 || !isWordChar(s[i - 1])) && (end >= s.size() || !isWordChar(s[end]));
		if (whole && before) {
			std::size_t j = end;
			while (j < s.size() && (s[j] == ' ' || s[j] == '\t')) j++;
			whole = j < s.size() && s[j] == before;
		}
		out.append(s, at, i - at);
		out += whole ? to : from;
		at = end;
	}
	out.append(s, at, std::string::npos);
	return out;
}

std::string replaceAll(std::string s, const std::string &from, const std::string &to)
{
	std::size_t at = 0;
	while ((at = s.find(from, at)) != std::string::npos) {
		s.replace(at, from.size(), to);
		at += to.size();
	}
	return s;
}

// The offset just past a source's #version and #extension lines.
std::size_t afterHeader(const std::string &s)
{
	std::size_t at = 0;
	bool first = true;
	while (at < s.size()) {
		std::size_t end = s.find('\n', at);
		if (end == std::string::npos) end = s.size();
		std::size_t k = at;
		while (k < end && (s[k] == ' ' || s[k] == '\t')) k++;
		const bool directive = s.compare(k, 1, "#") == 0;
		std::size_t d = k + 1;
		while (d < end && (s[d] == ' ' || s[d] == '\t')) d++;
		const bool version = directive && first && s.compare(d, 7, "version") == 0;
		const bool extension = directive && s.compare(d, 9, "extension") == 0;
		if (!version && !extension) break;
		first = false;
		at = end < s.size() ? end + 1 : end;
	}
	return at;
}

// shaders.mts adapt() for ESSL 3.00 (built-in rows are): the compiler's Vulkan dialect starts at 3.10.
bool adaptStage(std::string &s)
{
	const std::size_t v = s.find("#version 300 es");
	if (v == std::string::npos) return false;
	s.replace(v, 15, "#version 310 es");
	s = replaceWord(s, "average", "geaAverage", '(');
	s = replaceWord(s, "sampler", "geaSampler");
	s = replaceWord(s, "gl_VertexID", "gl_VertexIndex");
	s = replaceWord(s, "gl_InstanceID", "gl_InstanceIndex");
	s = replaceWord(s, "GL_ANGLE_clip_cull_distance", "GL_EXT_clip_cull_distance");
	return true;
}

}
}
