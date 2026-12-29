#pragma once
#include "diorama.h"
#include "../../gfx_func.h"

namespace Diorama {
/** Match custom table rows to the surrounding widgets without changing Classic. */
inline void Fill(const Rect &r, Face face, PixelColour original)
{
	if (specialist) Surface(r,face);
	else GfxFillRect(r,original);
}

inline void EmptyList(const Rect &r, std::string_view message)
{
	if (r.Height() >= 2*GetCharacterHeight(FontSize::Normal)) {
		DrawStringMultiLineWithClipping(r.Shrink(5), message, TextColour::Silver, {AlignmentH::Centre,AlignmentV::Middle});
	}
}
}
