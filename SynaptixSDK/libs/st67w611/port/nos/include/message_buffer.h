#ifndef NOS_MESSAGE_BUFFER_H
#define NOS_MESSAGE_BUFFER_H
/* The vendor header w61_at_api.h includes this file but no built source uses a message buffer.
 * Nothing is provided here on purpose: a use of xMessageBuffer* is a build error. */
#include "FreeRTOS.h"
#include "task.h"
#endif
