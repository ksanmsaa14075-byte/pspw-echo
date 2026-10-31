// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// What the skater wears and rides now, read-only (ReSkate Extension/Customization/worn_items.cpp; customization step 2 of
// notes/customization_offline_plan.md).

typedef struct {
    char slot[40], name[88];
} WornItem;

#define RS_WORN_MAX 48

// Client tick (maintenance period), game thread: reads the selected preset into the snapshot.
void worn_items_tick(void);
// Any thread (the menu): copies the snapshot. Returns the row count, -1 before a first read; *preset the preset index.
int worn_items_copy(WornItem *out, int max, int *preset);
