// Reads the committed golden programs through lottie_program.h and checks the header and tables.
#include "lottie_program.h"

#include <cassert>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using gea::framework::lottie::Program;

static std::vector<std::uint8_t> readFile(const std::string &path) {
	std::ifstream in(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

static std::uint32_t u32(const std::vector<std::uint8_t> &b, std::uint32_t at) {
	return b[at] | (b[at + 1] << 8) | (b[at + 2] << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

// The frame `index` draws, found by walking back over "same" records.
static std::uint16_t walkBack(const std::vector<std::uint8_t> &b, std::uint16_t index) {
	const std::uint32_t table = u32(b, 36);
	while (index > 0 && (u32(b, u32(b, table + index * 4u)) & 0xFFFF) == Program::kSame) index--;
	return index;
}

static void check(const std::string &dir, const char *name, int width, int frames) {
	const std::vector<std::uint8_t> bytes = readFile(dir + "/" + name + ".bin");
	Program program;
	assert(program.load(bytes.data(), static_cast<std::uint32_t>(bytes.size())));
	assert(program.width() == width && program.height() == width);
	assert(program.frameCount() == frames);
	assert(program.fps() == 30.0f);

	if (program.scene()) {
		assert(program.shapeCount() > 0);
		for (unsigned i = 0; i < program.shapeCount(); ++i) {
			const auto *shape = program.shape(i);
			const auto *path = program.record(24, Program::u16(shape, 0));
			assert(Program::u16(path, 0) > 0 && path[4] == 0);
		}
		for (std::uint16_t f = 0; f < program.frameCount(); f++) assert(program.resolve(f) <= f);
		return;
	}
	for (std::uint16_t f = 0; f < program.frameCount(); f++) {
		assert(program.resolve(f) == walkBack(bytes, f));
		const auto frame = program.frame(f);
		for (std::uint16_t i = 0; i < frame.opCount; i++) {
			const auto path = program.path(frame.ops[i].path);
			assert(path.commandCount > 0 && path.commands[0] == 0);
			assert(program.paint(frame.ops[i].paint).a > 0);
		}
	}
	std::printf("%s: %d frames ok\n", name, frames);
}

int main(int argc, char **argv) {
	const std::string dir = argc > 1 ? argv[1] : "fixtures/lottie";
	if (argc > 2) {
		auto indexed = readFile(argv[2]);
		Program scene;
		assert(scene.load(indexed.data(), indexed.size()));
		assert(scene.shapeCount() == 11 && u32(indexed, 24) == 56);
		assert(scene.nextGroup(0, 2) >= scene.shapeCount());
		assert(scene.nextGroup(0, 3) == 0);
		assert(scene.nextGroup(8, 39) == 8);
		assert(scene.nextGroup(0, 40) >= scene.shapeCount());
		indexed[52] = 4;  // A corrupt interval would hide visible shapes.
		assert(!scene.load(indexed.data(), indexed.size()));
	}
	check(dir, "heart-v1", 160, 48);
	check(dir, "loader", 120, 60);
	check(dir, "check", 160, 45);
	check(dir, "heart", 160, 48);

	std::vector<std::uint8_t> bytes = readFile(dir + "/heart.bin");
	Program heart;
	heart.load(bytes.data(), static_cast<std::uint32_t>(bytes.size()));
	assert(heart.scene());
	assert(heart.markerCount() == 2);
	assert(std::string(heart.marker(1).name) == "burst" && heart.marker(1).from == 12 && heart.marker(1).to == 47);
	assert(heart.resolve(5) == 0);  // idle frames 1-11 repeat frame 0

	std::vector<std::uint8_t> shifted(bytes.size() + 1);
	std::copy(bytes.begin(), bytes.end(), shifted.begin() + 1);
	assert(!heart.load(shifted.data() + 1, static_cast<std::uint32_t>(bytes.size())));  // misaligned

	// Headers playback cannot use: no frames, a zero size, a section past the end.
	const auto rejects = [&](std::size_t at, std::vector<std::uint8_t> value) {
		std::vector<std::uint8_t> broken = bytes;
		std::copy(value.begin(), value.end(), broken.begin() + at);
		return !heart.load(broken.data(), static_cast<std::uint32_t>(broken.size()));
	};
	assert(rejects(6, {0, 0}));                // frame count
	assert(rejects(8, {0, 0, 0, 0}));          // fps
	assert(rejects(12, {0, 0}));               // width
	assert(rejects(14, {0, 0}));               // height
	assert(rejects(36, {0xff, 0xff, 0, 0}));   // frames offset
	assert(rejects(u32(bytes, 24), {0xfc, 0xff, 0xff, 0xff}));  // bad path pointer
	assert(rejects(u32(bytes, 24), {0xfd, 0xff, 0xff, 0xff}));  // bad tagged path pointer
	const unsigned tagged = u32(bytes, u32(bytes, 24));
	assert(tagged & 1);
	const unsigned path = tagged - 1;
	const unsigned coords = path + ((Program::u16(bytes.data(), path) + 7) & ~3u);
	assert(rejects(coords, {0, 0, 0x80, 0x7f}));  // non-finite fixed coordinate
	assert(rejects(u32(bytes, 28), {0xfc, 0xff, 0xff, 0xff}));  // bad track pointer
	assert(rejects(u32(bytes, 32), {0, 0}));  // cyclic transform
	assert(rejects(u32(bytes, 36) + 18, {0xff, 0xff}));  // invalid colour track
	assert(heart.load(bytes.data(), static_cast<std::uint32_t>(bytes.size())));

	bytes[4] = 9;  // wrong version
	assert(!heart.load(bytes.data(), static_cast<std::uint32_t>(bytes.size())));
	return 0;
}
