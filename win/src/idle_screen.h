#pragma once

#include <windows.h>

// What the window says when there is no picture: the PIN, the computer's name,
// the cable's state, and how much has gone through the tether.
void PaintIdleScreen(HDC dc, const RECT& rc);
