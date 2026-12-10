#include "placement.h"
#include <algorithm>

namespace {

// Free space on one side: where it starts, and how wide the widget may be there.
struct Side {
    long from = 0;
    int room = 0;
};

// After the Widgets button if that sits left of Start, else the bar's edge.
Side LeftSide(const PlacementInput& in) {
    const bool widgetsLeftOfStart = in.hasWidgetsButton && in.widgetsRight <= in.startLeft;
    const long from = widgetsLeftOfStart ? in.widgetsRight : in.barLeft;
    return {from, static_cast<int>(in.startLeft - from) - 2 * in.margin - in.offset};
}

// From the end of the icons to the tray, another app's window, or the bar's edge.
Side RightSide(const PlacementInput& in) {
    const long to = std::min(in.rightObstacleLeft, in.barRight);
    return {in.iconsRight, static_cast<int>(to - in.iconsRight) - 2 * in.margin - in.offset};
}

Placement PlaceIn(const Side& side, bool rightOfIcons, const PlacementInput& in) {
    Placement result;
    result.fits = true;
    result.rightOfIcons = rightOfIcons;
    result.available = side.room;
    result.width = std::min(in.preferredWidth, side.room);
    result.left = side.from + in.margin + in.offset;
    return result;
}

} // namespace

Placement ChoosePlacement(const PlacementInput& in) {
    const Side left = LeftSide(in);
    const bool tryLeft = in.side != PlacementSide::Right;
    if (tryLeft && left.room >= in.minWidth) return PlaceIn(left, false, in);

    // Without the icons' extent, there's no telling where the right side starts.
    const bool tryRight = in.side != PlacementSide::Left && in.hasIcons;
    const Side right = tryRight ? RightSide(in) : Side{};
    if (tryRight && right.room >= in.minWidth) return PlaceIn(right, true, in);

    Placement none;
    none.available = tryLeft && tryRight ? std::max(left.room, right.room) : tryRight ? right.room : left.room;
    return none;
}
