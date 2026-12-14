#include <gtest/gtest.h>

#include <helpers/ui/tdeck/Trackball.h>

#include <algorithm>
#include <cmath>

using trackball::Filter;

namespace {

// Drives a filter like the device's loop does: an update every millisecond, with edges when due.
struct Rig {
  Filter f;
  uint32_t now = 1000;
  int rows = 0, tabs = 0, tab_events = 0;
  float pan = 0;
  int pan_frames = 0;  // updates that moved the pan

  void tick(int up = 0, int down = 0, int left = 0, int right = 0) {
    now++;
    f.update(up, down, left, right, now);
    rows += f.takeRows();
    const int t = f.takeTab();
    if (t != 0) tab_events++;
    tabs += t;
    const float p = f.takePan();
    if (p != 0) pan_frames++;
    pan += p;
  }
  void idle(int ms) {
    for (int i = 0; i < ms; i++) tick();
  }
  // `edges` edges, one every `gap_ms`, in one direction (0 up, 1 down, 2 left, 3 right).
  void roll(int dir, int edges, int gap_ms) {
    for (int i = 0; i < edges; i++) {
      tick(dir == 0, dir == 1, dir == 2, dir == 3);
      idle(gap_ms - 1);
    }
  }
};

}  // namespace

TEST(TdeckTrackball, SlowRollMovesOneRowPerFourEdges) {
  Rig r;
  r.roll(1, 8, 60);
  EXPECT_EQ(r.rows, 2);
  r.idle(500);
  r.roll(0, 4, 60);
  EXPECT_EQ(r.rows, 1);
}

TEST(TdeckTrackball, QuickRollCoversMore) {
  Rig slow, fast;
  slow.roll(1, 40, 60);
  fast.roll(1, 40, 3);
  EXPECT_EQ(slow.rows, 10);
  EXPECT_GT(fast.rows, 20);
}

TEST(TdeckTrackball, StoppingDropsTheRest) {
  Rig r;
  r.roll(1, 3, 40);
  r.idle(400);
  r.roll(1, 3, 40);
  EXPECT_EQ(r.rows, 0);  // two short nudges, each under a row
}

TEST(TdeckTrackball, SidewaysJitterInAnUpDownRollIsIgnored) {
  Rig r;
  for (int i = 0; i < 30; i++) {
    r.tick(0, 1, i % 4 == 0 ? 1 : 0, 0);
    r.idle(30);
  }
  EXPECT_EQ(r.tab_events, 0);
  EXPECT_GT(r.rows, 0);
}

TEST(TdeckTrackball, SidewaysRollChangesTabOncePerRoll) {
  Rig r;
  r.roll(3, 40, 20);
  EXPECT_EQ(r.tab_events, 1);
  EXPECT_EQ(r.tabs, 1);
  EXPECT_EQ(r.rows, 0);
  r.idle(400);
  r.roll(2, 12, 20);
  EXPECT_EQ(r.tab_events, 2);
  EXPECT_EQ(r.tabs, 0);
}

TEST(TdeckTrackball, ShortSidewaysNudgeDoesNothing) {
  Rig r;
  r.roll(3, 5, 30);
  r.idle(400);
  EXPECT_EQ(r.tab_events, 0);
}

TEST(TdeckTrackball, PanningIsEasedAcrossFrames) {
  Rig r;
  r.f.setPanning(true);
  r.roll(3, 10, 80);  // slow: no acceleration, no glide
  r.idle(1000);
  EXPECT_NEAR(r.pan, 10 * 1.5f, 0.2f);
  EXPECT_GT(r.pan_frames, 10 * 20);  // spread over many updates, not ten jumps
  EXPECT_EQ(r.tab_events, 0);
  EXPECT_EQ(r.rows, 0);
}

TEST(TdeckTrackball, FlickGlidesThenStops) {
  Rig r;
  r.f.setPanning(true);
  r.roll(2, 30, 3);
  const float at_release = r.pan;
  r.idle(3000);
  EXPECT_LT(r.pan, at_release - 5);  // carried on to the left after the ball stopped
  const float settled = r.pan;
  r.idle(1000);
  EXPECT_EQ(r.pan, settled);
  EXPECT_FALSE(r.f.moving());
}

TEST(TdeckTrackball, ResetStopsARoll) {
  Rig r;
  r.roll(1, 3, 20);
  r.f.reset();
  r.roll(1, 2, 20);
  EXPECT_EQ(r.rows, 0);
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// While the screen is being sent the loop is held up and edges arrive in bunches: they shouldn't count
// for much more than the same roll seen edge by edge.
TEST(TdeckTrackball, BunchedEdgesDontJump) {
  Rig even, bunched;
  even.roll(1, 60, 4);  // 250 edges a second, one at a time
  for (int i = 0; i < 6; i++) {
    bunched.tick(0, 10, 0, 0);  // the same, ten at a time every 40 ms
    bunched.idle(39);
  }
  EXPECT_GT(bunched.rows, 0);
  EXPECT_LE(bunched.rows, even.rows + 2);
}

TEST(TdeckTrackball, PanNeverMovesTooFarInOneUpdate) {
  Rig r;
  r.f.setPanning(true);
  float most = 0, last = 0;
  for (int i = 0; i < 30; i++) {
    r.tick(0, 0, 0, 12);
    most = std::max(most, std::fabs(r.pan - last));
    last = r.pan;
    for (int k = 0; k < 9; k++) {
      r.tick();
      most = std::max(most, std::fabs(r.pan - last));
      last = r.pan;
    }
  }
  EXPECT_GT(r.pan, 100);
  EXPECT_LE(most, trackball::Config().max_pan_px_s / 1000.0f + 0.01f);  // per millisecond update
}
