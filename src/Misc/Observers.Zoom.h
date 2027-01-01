#pragma once

#include <GeneralStructures.h>

namespace ObserverZoom
{
	// The battlefield's part of the screen. Zoomed, DSurface::ViewBounds holds the size the battlefield
	// is drawn at outside the frame's interface drawing; anything placed on the screen itself - an
	// overlay, a panel - places itself in this instead.
	const RectangleStruct& ScreenViewBounds();

	// Zoomed, moves a centre for the camera so that the view drawn stays on the map. A replay's recorded
	// centre was kept to the map for the recording player's view, and a zoomed out one is larger.
	void KeepToMap(Point2D& centre);

	// The screen's battlefield is about to change size - the sidebar hidden or shown: the game's view
	// goes back to it now, and the zoom is set up again for the new one on the next frame drawn.
	void ScreenChanging();
}
