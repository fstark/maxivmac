#pragma once

#include <cstdint>
#include <string>

void SoundStart();
void SoundStop();
bool SoundInit();
void SoundUnInit();
void SoundSecondNotify();

// Write everything the Mac plays to a WAV file, whether or not it is heard:
// 370 samples per tick, silence included.  False if the file can't be created.
bool SoundRecordTo(const std::string &path);

bool SoundAllocBuffer();
void SoundFreeBuffer();
