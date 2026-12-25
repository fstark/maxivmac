#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>

/*
	External filesystem extension handler for the register-block interface.
	Called from regDispatch() in machine.cpp when command codes
	$200–$2FF are written to the register block.
*/
void ExtnExtFSDispatch(uint16_t cmd, uint32_t regParam[], uint16_t &regResult);

// Mount a host directory as a new shared drive.
// Returns the slot index, or -1 on failure.
int ExtFSMountDrive(const std::filesystem::path &hostDir);

// Unmount a shared drive by slot.  Closes all open forks.
// Returns false if the slot was already empty.
bool ExtFSUnmountDrive(int slot);

// Print all mounted shared drives to a callback.
// Callback: void(const char *line)
void ExtFSDriveList(void (*printFn)(void *ctx, const char *line), void *ctx);

// Invalidate all shared drive catalog caches so the next guest
// access re-scans from the host filesystem.  Happens by itself every
// two seconds of guest time, while an application asks for events.
void ExtFS_RefreshCatalogs();

// The Mac starts again: close the files it had open, and offer it all drives,
// ejected ones included.  Called at a reset and when the INIT starts.
void ExtFS_GuestRestarted();

// After a fork: stop sharing file positions with the other process.
void ExtFS_ReopenFiles();

// Queue a guest command for pickup by the SharedDrive INIT.
// cmd: 1=launch, 2=exittoshell, 3=shutdown
void ExtFS_QueueGuestCmd(uint16_t cmd, std::string_view path = {});
