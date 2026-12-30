#pragma once

#include <furi.h>

typedef struct PipeSide PipeSide;
typedef enum {
    PipeStateOpen,
    PipeStateBroken,
} PipeState;

PipeState pipe_state(PipeSide* pipe);
size_t pipe_spaces_available(PipeSide* pipe);
size_t pipe_send(PipeSide* pipe, const void* data, size_t length);
