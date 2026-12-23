// Where cells, blocks and their pins are.

#include "chip.hpp"

#include "rcx/placed_pins.hpp"

using namespace rcx;
using namespace rcx::test;

namespace
{
    // A 30 by 10 cell whose box starts at (-5, 2): a turn that ignored the
    // box's corner would show.
    constexpr le::Rect kBox{{-5, 2}, {25, 12}};
    constexpr le::Point kPin{0, 4}; // 5 right of and 2 above the box's corner

    le::Point pin_at(le::Orientation orientation) { return place(orientation, kBox, {1000, 2000}).apply(kPin); }
}

TEST(Place, EachOrientationKeepsTheLowerLeftCorner)
{
    using enum le::Orientation;
    for (const le::Orientation orientation : {N, S, E, W, FN, FS, FE, FW})
    {
        const Transform transform = place(orientation, kBox, {1000, 2000});
        const le::Point a = transform.apply(kBox.ll), b = transform.apply(kBox.ur);
        EXPECT_EQ(std::min(a.x, b.x), 1000);
        EXPECT_EQ(std::min(a.y, b.y), 2000);
        const bool turned = orientation == E || orientation == W || orientation == FE || orientation == FW;
        EXPECT_EQ(std::max(a.x, b.x), turned ? 1010 : 1030);
        EXPECT_EQ(std::max(a.y, b.y), turned ? 2030 : 2010);
    }
}

// From the DEF reference: S is N turned by 180 degrees, W by 90 degrees
// anticlockwise, E by 90 degrees clockwise, FN is N mirrored about the Y axis,
// FS about the X axis, and FE and FW are E and W mirrored about the Y axis.
TEST(Place, WhereEachOrientationPutsAPin)
{
    using enum le::Orientation;
    EXPECT_EQ(pin_at(N), (le::Point{1005, 2002}));
    EXPECT_EQ(pin_at(S), (le::Point{1025, 2008}));
    EXPECT_EQ(pin_at(W), (le::Point{1008, 2005}));
    EXPECT_EQ(pin_at(E), (le::Point{1002, 2025}));
    EXPECT_EQ(pin_at(FN), (le::Point{1025, 2002}));
    EXPECT_EQ(pin_at(FS), (le::Point{1005, 2008}));
    EXPECT_EQ(pin_at(FE), (le::Point{1008, 2025}));
    EXPECT_EQ(pin_at(FW), (le::Point{1002, 2005}));
}

TEST(Place, OneInsideAnother)
{
    const Transform outer = place(le::Orientation::W, {{0, 0}, {500, 300}}, {7000, 100});
    const Transform inner = place(le::Orientation::FN, kBox, {40, 60});
    for (const le::Point point : {kPin, kBox.ll, kBox.ur, le::Point{0, 0}})
        EXPECT_EQ((outer * inner).apply(point), outer.apply(inner.apply(point)));
}
