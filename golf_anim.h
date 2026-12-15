#ifndef GOLF_ANIM_H
#define GOLF_ANIM_H

/*
Moves the cards and the camera from how the table looked before a move to how it
looks after. The game has already changed by then, so the renderer builds the
layout from the game as usual and anim_apply() pulls the cards that are still on
their way back toward where they came from. No SDL or Vulkan calls.

One move animates at a time. Input waits while anim_busy().
*/

#define ANIM_FLIP_TIME    0.3f
#define ANIM_DRAW_TIME    0.3f
#define ANIM_REPLACE_TIME 0.3f
#define ANIM_DISCARD_TIME 0.25f
#define ANIM_SWING_TIME   0.5f  // the camera and the piles turning to the next player
#define ANIM_SHUFFLE_TIME 0.5f
#define ANIM_DEAL_TIME    0.25f
#define ANIM_DEAL_STAGGER 0.035f
#define ANIM_FLIP_STAGGER 0.08f // when a hole ends and every card turns over

#define MAX_ANIM_TRACKS (MAX_TABLE_CARDS * 2)

enum Anim_Kind {
  ANIM_MOVE,       // the card rests at `from` until it leaves for `to`
  ANIM_DEALT,      // same, but it is not on the table until it leaves
  ANIM_ORBIT,      // same as ANIM_MOVE, swinging around the middle of the table
  ANIM_FLYER,      // an extra card that only exists while it travels
  ANIM_SHOW_OLD,   // a pile keeps its old top card until the new one lands on it
  ANIM_SHOW_EMPTY, // the same for a pile that had no cards
};

struct Anim_Pose {
  Vector3 position;
  float32 yaw;
  float32 roll;
};

struct Anim_Track {
  u8 kind;
  u8 id;   // Table_Card id
  u8 face; // ANIM_FLYER and ANIM_SHOW_OLD
  float32 thickness;
  float32 start;
  float32 duration;
  float32 lift; // height of the arc above a straight line
  Anim_Pose from;
  Anim_Pose to;
};

// All zeros is nothing moving.
struct Anim {
  u32 count;
  Anim_Track tracks[MAX_ANIM_TRACKS];

  float32 time;
  float32 end;

  float32 camera_from;
  float32 camera_to;
  float32 camera_start;
};

#endif // GOLF_ANIM_H
