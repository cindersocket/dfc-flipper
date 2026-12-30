#pragma once

#include <toolbox/pipe.h>

typedef struct CliRegistry CliRegistry;
typedef enum {
    CliCommandFlagParallelSafe = 1,
    CliCommandFlagUseShellThread = 8,
} CliCommandFlag;
typedef void (*CliCommandExecuteCallback)(PipeSide* pipe, FuriString* args, void* context);

void cli_registry_add_command(
    CliRegistry* registry,
    const char* name,
    CliCommandFlag flags,
    CliCommandExecuteCallback callback,
    void* context);
void cli_registry_delete_command(CliRegistry* registry, const char* name);
