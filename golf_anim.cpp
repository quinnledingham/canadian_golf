// 0 to 1, starting and stopping gently
internal float32
anim_ease(float32 u) {
  if (u <= 0) return 0;
  if (u >= 1) return 1;
  return u * u * (3.0f - 2.0f * u);
}

// the shortest way around from one angle to another
internal float32
anim_angle_delta(float32 from, float32 to) {
  return remainderf(to - from, 2.0f * PI);
}

internal Anim_Pose
anim_pose(const Table_Card *card) {
  return { card->position, card->yaw, card->roll };
}

// a pile's pose while the piles face another way
internal Anim_Pose
anim_turned(Anim_Pose pose, float32 angle) {
  pose.position = table_rotate(pose.position, angle);
  pose.yaw += angle;
  return pose;
}

internal void
anim_extend(Anim *anim, float32 end) {
  if (end > anim->end)
    anim->end = end;
}

internal Anim_Track*
anim_add(Anim *anim, u8 kind, u32 id, float32 start, float32 duration) {
  ASSERT(anim->count < MAX_ANIM_TRACKS);
  Anim_Track *track = &anim->tracks[anim->count++];
  *track = {};
  track->kind = kind;
  track->id = (u8)id;
  track->start = start;
  track->duration = duration;
  anim_extend(anim, start + duration);
  return track;
}

// turns the camera and the piles toward whoever is next, returns when that is done
internal float32
anim_add_swing(Anim *anim, const Table_Layout *before, const Table_Layout *after, float32 start) {
  bool8 camera_turns = fabsf(anim_angle_delta(anim->camera_from, anim->camera_to)) > 0.001f;
  bool8 piles_turn = fabsf(anim_angle_delta(before->pile_yaw, after->pile_yaw)) > 0.001f;
  if (!camera_turns && !piles_turn)
    return start;

  anim->camera_start = start;
  anim_extend(anim, start + ANIM_SWING_TIME);

  if (piles_turn) {
    for (u32 id = TABLE_DRAW_PILE_ID; id <= TABLE_DISCARD_PILE_ID; id++) {
      const Table_Card *card = table_find_card(after, id);
      if (!card)
        continue;

      Anim_Track *track = anim_add(anim, ANIM_ORBIT, id, start, ANIM_SWING_TIME);
      track->to = anim_pose(card);
      track->from = anim_turned(track->to, anim_angle_delta(after->pile_yaw, before->pile_yaw));
    }
  }

  return start + ANIM_SWING_TIME;
}

// before and after are the layouts on either side of the move that made these events
internal void
anim_queue(Anim *anim, const Table_Layout *before, const Table_Layout *after,
           const Game_Events *events, u8 viewer_before, u8 viewer_after) {
  *anim = {};
  anim->camera_from = before->seat_yaw[viewer_before];
  anim->camera_to = after->seat_yaw[viewer_after];

  bool8 dealing = events->count > 0 && events->events[0].kind == EVENT_DEAL;
  // a new hole turns to the table before the cards come out, a move turns after
  float32 cursor = dealing ? anim_add_swing(anim, before, after, 0) : 0;
  // the piles stay facing the player who is moving until the swing
  float32 turn_back = dealing ? 0 : anim_angle_delta(after->pile_yaw, before->pile_yaw);

  for (u32 i = 0; i < events->count; i++) {
    const Game_Event *event = &events->events[i];
    u32 slot_id = TABLE_CARD_ID(event->seat, event->card); // for the events about a hand

    switch (event->kind) {
      case EVENT_DEAL: {
        const Table_Card *pile = table_find_card(after, TABLE_DRAW_PILE_ID);
        if (!pile)
          break;

        float32 start = cursor;
        for (u32 position = 0; position < HAND_SIZE; position++) {
          for (u32 seat = 0; seat < MAX_SEATS; seat++) {
            const Table_Card *card = table_find_card(after, TABLE_CARD_ID(seat, position));
            if (!card)
              continue;

            Anim_Track *track = anim_add(anim, ANIM_DEALT, card->id, start, ANIM_DEAL_TIME);
            track->from = anim_pose(pile);
            track->to = anim_pose(card);
            track->lift = 0.5f;
            start += ANIM_DEAL_STAGGER;
          }
        }
        cursor = start - ANIM_DEAL_STAGGER + ANIM_DEAL_TIME;
      } break;

      case EVENT_FLIP: {
        const Table_Card *card = table_find_card(after, slot_id);
        if (!card)
          break;

        Anim_Track *track = anim_add(anim, ANIM_MOVE, slot_id, cursor, ANIM_FLIP_TIME);
        track->to = anim_pose(card);
        track->from = track->to;
        track->from.roll = PI;
        track->lift = 0.8f; // high enough that the turning edge clears the table

        bool8 more = i + 1 < events->count && events->events[i + 1].kind == EVENT_FLIP;
        cursor += more ? ANIM_FLIP_STAGGER : ANIM_FLIP_TIME;
      } break;

      case EVENT_DRAW: {
        u32 pile_id = event->card == DRAW_FROM_DECK ? TABLE_DRAW_PILE_ID : TABLE_DISCARD_PILE_ID;
        // the draw pile may only just have been shuffled into being
        const Table_Card *pile = table_find_card(before, pile_id);
        if (!pile)
          pile = table_find_card(after, pile_id);
        const Table_Card *held = table_find_card(after, TABLE_HELD_CARD_ID);
        if (!pile || !held)
          break;

        Anim_Track *track = anim_add(anim, ANIM_MOVE, TABLE_HELD_CARD_ID, cursor, ANIM_DRAW_TIME);
        track->from = anim_pose(pile);
        track->to = anim_pose(held);
        track->lift = 0.5f;
        cursor += ANIM_DRAW_TIME;
      } break;

      case EVENT_REPLACE: {
        const Table_Card *held = table_find_card(before, TABLE_HELD_CARD_ID);
        const Table_Card *card = table_find_card(after, slot_id);
        if (!held || !card)
          break;

        // the discard that follows leaves at the same moment, so the cursor stays
        Anim_Track *track = anim_add(anim, ANIM_MOVE, slot_id, cursor, ANIM_REPLACE_TIME);
        track->from = anim_pose(held);
        track->to = anim_pose(card);
        track->lift = 0.3f;
      } break;

      case EVENT_DISCARD: {
        const Table_Card *pile = table_find_card(after, TABLE_DISCARD_PILE_ID);
        if (!pile)
          break;

        // where the card comes from depends on what happened just before
        const Game_Event *previous = i > 0 ? &events->events[i - 1] : NULL;
        const Table_Card *source = NULL;
        float32 lift = 0.6f;
        float32 duration = ANIM_DISCARD_TIME;
        float32 wait = ANIM_DISCARD_TIME;
        if (previous && previous->kind == EVENT_REPLACE) {
          source = table_find_card(before, TABLE_CARD_ID(previous->seat, previous->card));
          lift = 1.2f; // over the card coming the other way
          wait = ANIM_REPLACE_TIME;
        } else if (previous && previous->kind == EVENT_DEAL) {
          source = table_find_card(after, TABLE_DRAW_PILE_ID);
        } else {
          source = table_find_card(before, TABLE_HELD_CARD_ID);
        }
        if (!source)
          break;

        Anim_Track *track = anim_add(anim, ANIM_FLYER, TABLE_FLYING_CARD_ID, cursor, duration);
        track->face = pile->face;
        track->thickness = CARD_THICKNESS;
        track->from = anim_pose(source);
        track->to = anim_turned(anim_pose(pile), turn_back);
        track->lift = lift;

        // until it lands the pile shows what was there
        const Table_Card *old = dealing ? NULL : table_find_card(before, TABLE_DISCARD_PILE_ID);
        Anim_Track *under = anim_add(anim, (u8)(old ? ANIM_SHOW_OLD : ANIM_SHOW_EMPTY), TABLE_DISCARD_PILE_ID, 0, cursor + duration);
        under->face = old ? old->face : 0;

        cursor += wait;
      } break;

      case EVENT_RESHUFFLE: {
        const Table_Card *from = table_find_card(before, TABLE_DISCARD_PILE_ID);
        const Table_Card *to = table_find_card(after, TABLE_DRAW_PILE_ID);
        if (!from || !to)
          break;

        Anim_Track *track = anim_add(anim, ANIM_FLYER, TABLE_FLYING_CARD_ID, cursor, ANIM_SHUFFLE_TIME);
        track->face = from->face;
        track->thickness = from->thickness;
        track->from = anim_pose(from);
        track->to = anim_pose(to);
        track->lift = 1.0f;
        cursor += ANIM_SHUFFLE_TIME;
      } break;
    }
  }

  if (!dealing)
    anim_add_swing(anim, before, after, cursor);
}

internal bool8
anim_busy(const Anim *anim) {
  return anim->time < anim->end;
}

internal void
anim_advance(Anim *anim, float32 seconds) {
  anim->time += seconds;
  if (anim->time > anim->end)
    anim->time = anim->end;
}

internal void
anim_finish(Anim *anim) {
  anim->time = anim->end;
}

// idle_yaw is where the camera looks from when nothing is moving
internal float32
anim_camera_yaw(const Anim *anim, float32 idle_yaw) {
  if (!anim_busy(anim))
    return idle_yaw;

  float32 u = anim_ease((anim->time - anim->camera_start) / ANIM_SWING_TIME);
  return anim->camera_from + anim_angle_delta(anim->camera_from, anim->camera_to) * u;
}

// u from 0 to 1 along the track
internal void
anim_place(Table_Card *card, const Anim_Track *track, float32 u) {
  float32 s = anim_ease(u);
  const Anim_Pose *from = &track->from;
  const Anim_Pose *to = &track->to;

  if (track->kind == ANIM_ORBIT) {
    float32 angle = anim_angle_delta(to->yaw, from->yaw) * (1.0f - s);
    float32 y = from->position.y + (to->position.y - from->position.y) * s;
    card->position = table_rotate(to->position, angle);
    card->position.y = y;
    card->yaw = to->yaw + angle;
    card->roll = to->roll;
    return;
  }

  card->position = from->position + (to->position - from->position) * s;
  card->position.y += track->lift * 4.0f * s * (1.0f - s);
  card->yaw = from->yaw + anim_angle_delta(from->yaw, to->yaw) * s;
  card->roll = from->roll + (to->roll - from->roll) * s;
}

// Changes a layout built from the game into how the table looks right now.
internal void
anim_apply(const Anim *anim, Table_Layout *layout) {
  if (!anim_busy(anim))
    return;

  // nothing can be acted on until the cards stop
  for (u32 i = 0; i < layout->count; i++) {
    layout->cards[i].highlight = false;
  }

  for (u32 i = 0; i < anim->count; i++) {
    const Anim_Track *track = &anim->tracks[i];
    float32 elapsed = anim->time - track->start;
    if (elapsed >= track->duration)
      continue; // it has arrived, the layout already has it there

    if (track->kind == ANIM_FLYER) {
      if (elapsed < 0)
        continue;
      ASSERT(layout->count < MAX_TABLE_CARDS);
      Table_Card *card = &layout->cards[layout->count++];
      *card = {};
      card->id = track->id;
      card->face = track->face;
      card->thickness = track->thickness;
      anim_place(card, track, elapsed / track->duration);
      continue;
    }

    Table_Card *card = table_find_card(layout, track->id);
    if (!card)
      continue;

    switch (track->kind) {
      case ANIM_SHOW_OLD:   card->face = track->face; break;
      case ANIM_SHOW_EMPTY: card->hidden = true; break;
      case ANIM_DEALT:
        if (elapsed < 0) {
          card->hidden = true;
          break;
        }
        anim_place(card, track, elapsed / track->duration);
        break;
      default:
        anim_place(card, track, elapsed / track->duration);
        break;
    }
  }
}
