#include "Cli.h"

#include "ImageIo.h"

#include <print>

namespace lodlite::cli {

int topng(const Args& a)
{
	auto bytes = readAny(a);
	auto img = bytes ? render::loadDds(*bytes) : std::nullopt;
	if (!img) {
		std::println("{}: not found or not a readable DDS", a.target);
		return 1;
	}
	render::savePng(*img, a.out);
	std::println("{}x{} -> {}", img->width, img->height, a.out.string());
	return 0;
}

}
