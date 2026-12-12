/* Declarations in the annotated form: the generator reads them, and they compile as C. */
#pragma once

#include <nexus.h>

#include "../forma.h"

typedef uint32 EntityId FORMA_STRICT;

enum Mood {
  MOOD_CALM  = 0,
  MOOD_ALERT = 4
};

FORMA_OPAQUE(Guid, 16, 8);

typedef struct Item {
  char         *name; /* shown in the inventory */
  real32 weight FORMA_DEFAULT(1.5) FORMA_UNIT("kg") FORMA_RANGE(0, 500);
} Item;

union Payload {
  int64 number;
  char *words;
  Item  item;
};

/* NOLINTBEGIN(bugprone-tagged-union-member-count): the union carries its own tag. */
typedef struct Agent Agent;

struct Agent {
  EntityId      id;
  char *name    FORMA_DEFAULT("nobody");
  enum Mood     mood;
  boolean awake FORMA_DEFAULT(TRUE);
  uint64        seen;
  real64        position[3] FORMA_DEFAULT((1, 2, 3));
  int32         grid[2][4];
  FORMA_LIST(Item) items;
  FORMA_LIST(int32) scores;
  FORMA_LIST(FORMA_LIST(uint8)) rows;
  FORMA_REF(Agent) friend_of;
  Agent        *enemy;
  union Payload payload;
  Guid          guid;
  uint8         tag;
  uint128       big;
  Item          held;
  f_real        energy;
  uint16        flags[3];
};
/* NOLINTEND(bugprone-tagged-union-member-count) */
