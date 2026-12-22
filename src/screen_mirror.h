#pragma once
#include <cstdint>
#include <vector>

// The main screen shrunk to 48-95 pixels wide, for maps that mirror the screen (Ambient). The GPU averages each
// block of the screen (DXGI Desktop Duplication + mipmaps), so it costs next to nothing even in games.
namespace mirror {

// The latest small picture as BGRA, a frame behind the screen; the previous one again while the screen is still.
// False until there is a first picture (and while the screen cannot be read, such as on the secure desktop).
bool Grab(std::vector<uint8_t>& px, int& w, int& h);

// Lets go of the screen and the GPU; Grab opens them again.
void Close();

}  // namespace mirror
