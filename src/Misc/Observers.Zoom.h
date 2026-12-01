#pragma once

#include <GeneralStructures.h>

namespace ObserverZoom
{
	// The battlefield's part of the screen. Zoomed, DSurface::ViewBounds holds the size the battlefield
	// is drawn at outside the frame's interface drawing; anything placed on the screen itself - an
	// overlay, a panel - places itself in this instead.
	const RectangleStruct& ScreenViewBounds();

	// The screen's battlefield is about to change size - the sidebar hidden or shown: the game's view
	// goes back to it now, and the zoom is set up again for the new one on the next frame drawn.
	void ScreenChanging();
}
