#ifndef GOLF_CONTROL_H
#define GOLF_CONTROL_H

/*
What a player can point at, and the move that pointing at it makes. Mouse clicks,
keys and the gamepad all end up as a target, so they cannot disagree about the
rules. Built on game_legal_moves(), with no SDL or Vulkan calls.

The focus grid, as the player sees it:

     draw   discard
      0 1 2 3
      4 5 6 7
*/

#define TARGET_NONE         (-1)
#define TARGET_DRAW_PILE    HAND_SIZE        // 8
#define TARGET_DISCARD_PILE (HAND_SIZE + 1)  // 9
#define TARGET_COUNT        (HAND_SIZE + 2)

enum Focus_Direction {
  FOCUS_UP,
  FOCUS_DOWN,
  FOCUS_LEFT,
  FOCUS_RIGHT,
};

#endif // GOLF_CONTROL_H
