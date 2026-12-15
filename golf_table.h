#ifndef GOLF_TABLE_H
#define GOLF_TABLE_H

/*
Where everything sits on the table. Built from a Golf_Game with no SDL or Vulkan
calls, so the renderer, mouse picking, animation and the tests all share it.

The table top is the XZ plane and Y is up. A card with no rotation lies face up
with the top of its picture toward -Z, so it reads upright to a player sitting
on the +Z side. Seats sit on a ring and play goes clockwise seen from above.
*/

#define CARD_WIDTH     1.4317f // the size of assets/geometry/card/card.obj
#define CARD_HEIGHT    2.0f
#define CARD_GAP       0.2f
#define CARD_THICKNESS 0.05f

#define HAND_WIDTH (HAND_COLUMNS * CARD_WIDTH + (HAND_COLUMNS - 1) * CARD_GAP)
#define HAND_DEPTH (2 * CARD_HEIGHT + CARD_GAP)

// ids stay the same while a game is on, so animations can be keyed by them
#define TABLE_CARD_ID(seat, position) ((seat) * HAND_SIZE + (position))
#define TABLE_DRAW_PILE_ID    (MAX_SEATS * HAND_SIZE)
#define TABLE_DISCARD_PILE_ID (TABLE_DRAW_PILE_ID + 1)
#define TABLE_HELD_CARD_ID    (TABLE_DRAW_PILE_ID + 2)
#define TABLE_FLYING_CARD_ID  (TABLE_DRAW_PILE_ID + 3) // only while animating
#define MAX_TABLE_CARDS       (TABLE_DRAW_PILE_ID + 4)

struct Table_Card {
  u8 id;
  u8 face;         // picture in the card atlas, 0 while face down
  bool8 highlight; // the viewer can act on it
  bool8 hidden;    // not on the table yet, while animating
  float32 thickness;

  Vector3 position; // the center
  float32 yaw;      // about Y
  float32 roll;     // about the card's long axis, 0 is face up and PI face down
};

struct Table_Layout {
  u32 count;
  Table_Card cards[MAX_TABLE_CARDS];

  float32 ring_radius;        // to the middle of a hand
  float32 table_radius;
  float32 seat_yaw[MAX_SEATS];
  float32 pile_yaw;           // the piles face the active player
};

struct Table_Camera {
  Vector3 position;
  Matrix_4x4 view_projection;
};

#endif // GOLF_TABLE_H
