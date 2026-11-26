// Copyright (c) 2026 ceil.dev
// SPDX-License-Identifier: MIT

// Portals for SensWear: the env "senswear", of type `persistence`, over Bluetooth LE. Its thread
// starts at boot.
#ifndef PORTALS_LBS_H_
#define PORTALS_LBS_H_

// Registers the battery's listener with the device manager, after device_manager_start(). 0, or
// its error. It registers once: a later call answers 0, and a call after an error tries again.
int portals_lbs_register_streams(void);

#if defined(CONFIG_SENSWEAR_PORTALS_BOARD)
// A board's own properties, as one object of the env. The board's own file defines it, by its
// fields, as the makers of rows give pointers to rows without a name:
//   const persistence_row portals_lbs_board = {
//       .object = {.type = PERSISTENCE_TYPE_OBJECT, .key = "board", PERSISTENCE_ROWS(...)}};
union persistence_row;
extern const union persistence_row portals_lbs_board;
#endif

#endif
